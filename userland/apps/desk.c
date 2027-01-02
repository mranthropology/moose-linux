// SPDX-License-Identifier: GPL-2.0-only
/*
 * desk: the Moose Linux desktop, PDA style (Phase 8 milestones 2 and 3).
 *
 * One process owns both screens:
 *   top     the front task, full screen (8 bpp, /dev/fb0)
 *   bottom  task tabs, launcher buttons and a keyboard (16 bpp, /dev/fb1;
 *           holding it open makes the kernel's keyboard step aside)
 *
 * Tasks are terminals and apps.
 *   terminal  a shell on its own pty, drawn from a 64x32 text grid the
 *             terminal keeps, so switching back redraws it. Terminals use
 *             the left half of the 512x512 top-screen bitmap and scroll by
 *             panning it in hardware.
 *   app       a separate program speaking desk's protocol (../sdk/desk.h):
 *             batched drawing commands in, events out, over two pipes. Its
 *             picture lives in the right half of the bitmap (two slots of
 *             256x192), so bringing it to the front is one pan and the app
 *             never redraws for a switch.
 *
 * Bottom screen, in dark ink on a pale LCD green, in two views:
 *   home   y 0-19 a title bar (the clock; tap its right half for the next
 *          category of icons), y 20-163 the icons, 4 by 3, the last one
 *          More when they don't all fit: tap one, or
 *          move the highlight with the D-pad and press A. The top screen
 *          shows the clock and status meanwhile.
 *   task   y 0-23 tabs, one per task: tap to bring it to the front;
 *          y 24-47 notes and the clock; y 48-167 the keyboard, laid out as
 *          the kernel's; Shift and Ctrl latch for the next key. The D-pad
 *          moves a highlight over the keys and A types the highlighted one;
 *          Start is RET. An app can ask for a touch pad here instead, or
 *          for all of it (y 0-167, no tabs) to draw on itself.
 *   both   y 168-191 the button strip: HOME (on the home view: the next
 *          category), TASK (home: back to the front task; task view: the
 *          next task), CLOSE (the front task), OFF (tap twice: ends the
 *          tasks, then init powers the DS off).
 *
 * desk -s FILE runs a script of input (tap, drag, press, type, enter, wait,
 * log, state, quit) for tests, like NugDesk's NUGDESK_SCRIPT. Started as
 * desktest, it runs /sd/desktest. Started as padtest, it presses buttons
 * through the keypad's input device, as the hardware would (boot test).
 * Buttons: A Enter, B Backspace, Select Tab, Start Esc, D-pad arrows,
 * L Shift, R Ctrl, X space, Y '/'.
 *
 * VRAM takes 16- and 32-bit writes only (8-bit writes are dropped on the
 * DS), so everything here writes halfwords.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/vfs.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "font4x6.h"
#include "icons.h"
#include "../sdk/desk.h"

#define W		256
#define H		192
#define VYRES		512		/* top screen rows to pan through */
#define COLS		64
#define ROWS		32
#define MAX_TASKS	4
#define APP_SLOTS	2		/* app pictures in the right half of VRAM */

/* top screen palette: 0-15 VGA-style text colours */
#define C_BLACK		0
#define C_GREY		7
#define C_WHITE		15
#define C_YELLOW		11

/* bottom screen colours, BGR555 with bit 15 (opaque) */
#define RGB(r, g, b)	(0x8000 | ((b) << 10) | ((g) << 5) | (r))	/* 0-31 */
/* an LCD look: dark ink on pale green-grey (the top screen's T_ colors match) */
#define B_BG		RGB(25, 25, 19)		/* paper */
#define B_INK		RGB(4, 4, 3)
#define B_MID		RGB(13, 13, 10)
#define B_KEY		B_BG
#define B_EDGE		B_INK
#define B_TEXT		B_INK
#define B_DOWN		B_INK			/* a key held: inverted */
#define B_SEL		B_MID			/* the D-pad's highlight */
#define B_LATCH		RGB(19, 19, 14)		/* Shift or Ctrl latched */
#define B_FRONT		B_INK
#define B_DIM		B_MID
#define B_PAD		RGB(22, 22, 17)
/* the top screen's status page, from the palette() cube: 16 + 36r + 6g + b */
#define T_BG		(16 + 36 * 4 + 6 * 4 + 3)	/* 204,204,153 */
#define T_INK		(232 + 2)			/* grey 28 */
#define T_MID		(16 + 36 * 2 + 6 * 2 + 1)	/* 102,102,51 */

static volatile unsigned short *top, *bot;	/* halfword access only */
static int fb0 = -1, fb1 = -1, tty = -1;
static size_t bot_len;
static int base;				/* top screen pan, in pixel rows */

/* ---- tasks ---- */

enum { T_FREE, T_TERM, T_APP };

struct task {
	int kind;
	int pid, fd;			/* terminal: pty master; app: drawing pipe */
	char name[12];
	const char *path;		/* app: its program */
	union {
		struct {		/* terminal */
			unsigned char ch[ROWS][COLS], fg[ROWS][COLS];
			int cx, cy, color;
			int esc, par[4], npar;	/* escape sequence parser */
		};
		struct {		/* app */
			int ev;		/* events pipe to the app */
			int slot;	/* picture at x 256, y slot * H */
			int input;	/* DK_KEYBOARD, DK_PAD ... */
			int lower;	/* drawing goes to the bottom screen */
			unsigned int kill_at;	/* ms: SIGKILL if still running */
			int have;
			unsigned char buf[16 + DK_BLIT_MAX];
		};
	};
};

static struct task tasks[MAX_TASKS];
static int front = -1;			/* index into tasks, or -1 */
static int home;			/* the home view: the top shows status */
#define ON_TOP(t)	(!home && (t) == &tasks[front])
#define STRIP_Y		168		/* the button strip; above it, the view */
static int pad_shown = -1;		/* what's above the strip: DK_KEYBOARD,
					 * DK_PAD or DK_BOTTOM; -1: to be drawn */

/* the front app draws the bottom screen itself, down to the strip */
static int app_has_bottom(void)
{
	return !home && front >= 0 && tasks[front].kind == T_APP &&
	       tasks[front].input == DK_BOTTOM;
}
static int term_count;

/* ---- drawing: top screen (8 bpp, 512-byte rows) ---- */

static void top_glyph(int col, int y, int c, int fg, int bg)
{
	const unsigned char *g = font4x6 + c * 6;
	volatile unsigned short *p = top + y * 256 + col * 2;
	int r;

	for (r = 0; r < 6; r++, p += 256) {
		int b = g[r] >> 4;

		p[0] = (b & 8 ? fg : bg) | (b & 4 ? fg : bg) << 8;
		p[1] = (b & 2 ? fg : bg) | (b & 1 ? fg : bg) << 8;
	}
}

/* the left half only: the right half holds app pictures */
static void top_clear_rows(int y, int n)
{
	volatile unsigned int *p = (volatile unsigned int *)(top + y * 256);
	int i, r;

	for (r = 0; r < n; r++, p += 128)	/* 128 words a row (512 B) */
		for (i = 0; i < 64; i++)
			p[i] = 0;
}

static void pan(int x, int y)
{
	struct fb_var_screeninfo var;

	if (!x)
		base = y;
	if (ioctl(fb0, FBIOGET_VSCREENINFO, &var))
		return;
	var.xoffset = x;
	var.yoffset = y;
	ioctl(fb0, FBIOPAN_DISPLAY, &var);
}

/* ---- drawing: bottom screen (16 bpp) ---- */

static void bot_fill(int x0, int y0, int w, int h, unsigned short c)
{
	int x, y;

	for (y = y0; y < y0 + h; y++)
		for (x = x0; x < x0 + w; x++)
			bot[y * 256 + x] = c;
}

/* text at twice the font size: 8x12 a character */
static void bot_text(int x, int y, const char *s, unsigned short c)
{
	for (; *s; s++, x += 8) {
		const unsigned char *g = font4x6 + (unsigned char)*s * 6;
		int r, i;

		for (r = 0; r < 6; r++)
			for (i = 0; i < 4; i++)
				if (g[r] & (0x80 >> i))
					bot_fill(x + 2 * i, y + 2 * r, 2, 2, c);
	}
}

static void bot_button(int x, int y, int w, int h, const char *label,
		       unsigned short fill)
{
	bot_fill(x, y, w, h, B_EDGE);
	bot_fill(x + 1, y + 1, w - 2, h - 2, fill);
	bot_text(x + (w - 8 * (int)strlen(label)) / 2, y + (h - 12) / 2,
		 label, fill == B_INK || fill == B_MID ? B_BG : B_TEXT);
}

/* ---- keyboard (the kernel keyboard's layout, sending bytes) ---- */

#define UNIT	8
#define KEY_ROW	24
#define KB_Y	48
#define KB_ROWS	5

enum { K_CHAR, K_SHIFT, K_CTRL, K_SEQ };

struct key {
	const char *lo, *hi;	/* label and output, without and with Shift */
	unsigned char kind, w;	/* w in UNITs */
};

#define C(l, h)		{ l, h, K_CHAR, 2 }
static const struct key keys[KB_ROWS][15] = {
	{ C("`", "~"), C("1", "!"), C("2", "@"), C("3", "#"), C("4", "$"),
	  C("5", "%"), C("6", "^"), C("7", "&"), C("8", "*"), C("9", "("),
	  C("0", ")"), C("-", "_"), C("=", "+"), { "DEL", "\x7f", K_SEQ, 6 } },
	{ { "TAB", "\t", K_SEQ, 4 }, C("q", "Q"), C("w", "W"), C("e", "E"),
	  C("r", "R"), C("t", "T"), C("y", "Y"), C("u", "U"), C("i", "I"),
	  C("o", "O"), C("p", "P"), C("[", "{"), C("]", "}"),
	  { "\\", "|", K_CHAR, 4 } },
	{ { "CTRL", "", K_CTRL, 5 }, C("a", "A"), C("s", "S"), C("d", "D"),
	  C("f", "F"), C("g", "G"), C("h", "H"), C("j", "J"), C("k", "K"),
	  C("l", "L"), C(";", ":"), C("'", "\""), { "RET", "\r", K_SEQ, 5 } },
	{ { "SHIFT", "", K_SHIFT, 6 }, C("z", "Z"), C("x", "X"), C("c", "C"),
	  C("v", "V"), C("b", "B"), C("n", "N"), C("m", "M"), C(",", "<"),
	  C(".", ">"), C("/", "?"), { "SHIFT", "", K_SHIFT, 6 } },
	{ { "ESC", "\x1b", K_SEQ, 4 }, { "SPACE", " ", K_SEQ, 16 },
	  { "<", "\x1b[D", K_SEQ, 3 }, { "v", "\x1b[B", K_SEQ, 3 },
	  { "^", "\x1b[A", K_SEQ, 3 }, { ">", "\x1b[C", K_SEQ, 3 } },
};

static int shift, ctrl;			/* latched for the next key */
static const struct key *held;		/* key under the stylus or A */
static int held_by_a;
static const struct key *sel = &keys[2][5];	/* the D-pad's highlight: "g" */
static int sel_shown;			/* after the first D-pad or A press */

static void key_rect(const struct key *k, int *x, int *y, int *w)
{
	int r, i, u;

	for (r = 0; r < KB_ROWS; r++)
		for (i = 0, u = 0; keys[r][i].lo; u += keys[r][i++].w)
			if (&keys[r][i] == k) {
				*x = u * UNIT;
				*y = KB_Y + r * KEY_ROW;
				*w = k->w * UNIT;
				return;
			}
}

static void draw_key(const struct key *k)
{
	int x = 0, y = 0, w = 0;
	unsigned short c = B_KEY;
	const char *label = shift && k->kind == K_CHAR ? k->hi : k->lo;

	if (app_has_bottom())
		return;
	if (k == held)
		c = B_DOWN;
	else if (sel_shown && k == sel)
		c = B_SEL;
	else if ((k->kind == K_SHIFT && shift) || (k->kind == K_CTRL && ctrl))
		c = B_LATCH;
	key_rect(k, &x, &y, &w);
	bot_button(x, y, w, KEY_ROW, label, c);
}

static void draw_keyboard(void)
{
	int r, i;

	for (r = 0; r < KB_ROWS; r++)
		for (i = 0; keys[r][i].lo; i++)
			draw_key(&keys[r][i]);
}

static const struct key *key_at(int x, int y)
{
	int r = (y - KB_Y) / KEY_ROW, i, u;

	if (y < KB_Y || r >= KB_ROWS)
		return NULL;
	for (i = 0, u = 0; keys[r][i].lo; u += keys[r][i++].w)
		if (x < (u + keys[r][i].w) * UNIT)
			return &keys[r][i];
	return NULL;
}

/* ---- terminal ---- */

static void term_draw_cell(struct task *t, int col, int row)
{
	top_glyph(col, base + row * 6, t->ch[row][col], t->fg[row][col],
		  C_BLACK);
}

static void term_redraw(struct task *t)
{
	int r, c;

	pan(0, 0);
	for (r = 0; r < ROWS; r++)
		for (c = 0; c < COLS; c++)
			term_draw_cell(t, c, r);
}

/* cursor: a bar on the cell's bottom pixel row (blank in this font) */
static void term_cursor(struct task *t, int on)
{
	int col = t->cx < COLS ? t->cx : COLS - 1;
	volatile unsigned short *p = top + (base + t->cy * 6 + 5) * 256 + col * 2;

	if (on) {
		p[0] = C_WHITE | C_WHITE << 8;
		p[1] = C_WHITE | C_WHITE << 8;
	} else {
		term_draw_cell(t, col, t->cy);
	}
}

static void term_clear(struct task *t, int row, int from, int to)
{
	int c;

	for (c = from; c < to; c++) {
		t->ch[row][c] = ' ';
		t->fg[row][c] = C_GREY;
		if (ON_TOP(t))
			term_draw_cell(t, c, row);
	}
}

static void term_scroll(struct task *t)
{
	memmove(t->ch[0], t->ch[1], (ROWS - 1) * COLS);
	memmove(t->fg[0], t->fg[1], (ROWS - 1) * COLS);
	memset(t->ch[ROWS - 1], ' ', COLS);
	memset(t->fg[ROWS - 1], C_GREY, COLS);
	if (!ON_TOP(t))
		return;
	if (base + 6 + H > VYRES) {
		term_redraw(t);			/* back to the top of VRAM */
	} else {
		top_clear_rows(base + H, 6);	/* the line coming into view */
		pan(0, base + 6);
	}
}

static void term_newline(struct task *t)
{
	if (t->cy < ROWS - 1)
		t->cy++;
	else
		term_scroll(t);
}

static int clampi(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* the subset of VT100/ANSI that BusyBox sh and its tools use */
static void term_csi(struct task *t, int c)
{
	int p0 = t->par[0], n = p0 ? p0 : 1, i;

	switch (c) {
	case 'A': t->cy = clampi(t->cy - n, 0, ROWS - 1); break;
	case 'B': t->cy = clampi(t->cy + n, 0, ROWS - 1); break;
	case 'C': t->cx = clampi(t->cx + n, 0, COLS - 1); break;
	case 'D': t->cx = clampi(t->cx - n, 0, COLS - 1); break;
	case 'G': t->cx = clampi(n - 1, 0, COLS - 1); break;
	case 'd': t->cy = clampi(n - 1, 0, ROWS - 1); break;
	case 'H': case 'f':
		t->cy = clampi((p0 ? p0 : 1) - 1, 0, ROWS - 1);
		t->cx = clampi((t->par[1] ? t->par[1] : 1) - 1, 0, COLS - 1);
		break;
	case 'J':
		if (p0 == 2 || p0 == 3) {
			for (i = 0; i < ROWS; i++)
				term_clear(t, i, 0, COLS);
		} else if (p0 == 0) {
			term_clear(t, t->cy, t->cx < COLS ? t->cx : COLS, COLS);
			for (i = t->cy + 1; i < ROWS; i++)
				term_clear(t, i, 0, COLS);
		}
		break;
	case 'K':
		if (p0 == 0)
			term_clear(t, t->cy, t->cx < COLS ? t->cx : COLS, COLS);
		else if (p0 == 1)
			term_clear(t, t->cy, 0, t->cx + 1 < COLS ? t->cx + 1 : COLS);
		else
			term_clear(t, t->cy, 0, COLS);
		break;
	case 'm':
		for (i = 0; i <= t->npar && i < 4; i++) {
			int a = t->par[i];

			if (a == 0)
				t->color = C_GREY;
			else if (a == 1 && t->color < 8)
				t->color += 8;
			else if (a >= 30 && a <= 37)
				t->color = a - 30 + (t->color >= 8 ? 8 : 0);
			else if (a >= 90 && a <= 97)
				t->color = a - 90 + 8;
			else if (a == 39)
				t->color = C_GREY;
		}
		/* ls --color uses 34 (blue) for directories: too dark */
		if (t->color == 4)
			t->color = 12;
		break;
	}
}

static void term_put(struct task *t, unsigned char c)
{
	if (t->esc == 1) {
		t->esc = c == '[' ? 2 : 0;
		t->npar = 0;
		memset(t->par, 0, sizeof(t->par));
		return;
	}
	if (t->esc == 2) {
		if (c >= '0' && c <= '9') {
			if (t->npar < 4)
				t->par[t->npar] = t->par[t->npar] * 10 + c - '0';
		} else if (c == ';') {
			t->npar++;
		} else if (c != '?') {
			term_csi(t, c);
			t->esc = 0;
		}
		return;
	}
	switch (c) {
	case 0x1b: t->esc = 1; return;
	case '\r': t->cx = 0; return;
	case '\n': term_newline(t); return;
	case '\b': if (t->cx > 0) t->cx--; return;
	case '\t': t->cx = clampi((t->cx + 8) & ~7, 0, COLS - 1); return;
	}
	if (c < 32)
		return;
	if (t->cx >= COLS) {			/* deferred wrap */
		t->cx = 0;
		term_newline(t);
	}
	t->ch[t->cy][t->cx] = c;
	t->fg[t->cy][t->cx] = t->color;
	if (ON_TOP(t))
		term_draw_cell(t, t->cx, t->cy);
	t->cx++;
}

/* ---- tasks ---- */

static void draw_tabs(void);
static void draw_input(void);

static unsigned int now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void cloexec(int fd)
{
	fcntl(fd, F_SETFD, FD_CLOEXEC);
}

/* ---- apps: drawing into an app's picture ---- */

/* byte offset of an app's pixel in the top-screen bitmap */
#define APP_OFF(t, x, y)	(((t)->slot * H + (y)) * 512 + 256 + (x))

static void put_px(int off, int c)
{
	volatile unsigned short *p = top + (off >> 1);

	*p = off & 1 ? (*p & 0x00ff) | c << 8 : (*p & 0xff00) | c;
}

static void row_fill(int off, int w, int c)
{
	volatile unsigned short *p;

	if (w > 0 && (off & 1)) {
		put_px(off++, c);
		w--;
	}
	for (p = top + (off >> 1); w >= 2; w -= 2, off += 2)
		*p++ = c | c << 8;
	if (w > 0)
		put_px(off, c);
}

static int clip(int *x, int *y, int *w, int *h)
{
	if (*x >= W || *y >= H)
		return 0;
	if (*x + *w > W)
		*w = W - *x;
	if (*y + *h > H)
		*h = H - *y;
	return *w > 0 && *h > 0;
}

/*
 * The bottom screen, for the app in front that has it: desk keeps no copy
 * (42 KB), so an app that isn't in front draws nothing there, and draws it
 * all again on DK_EV_SHOW.
 */
static unsigned short pal555[256];	/* the top screen's palette, for here */

static int lower_ok(struct task *t)
{
	return app_has_bottom() && t == &tasks[front];
}

static int clip_lower(int *x, int *y, int *w, int *h)
{
	if (!clip(x, y, w, h) || *y >= STRIP_Y)
		return 0;
	if (*y + *h > STRIP_Y)
		*h = STRIP_Y - *y;
	return 1;
}

static void app_px(struct task *t, int x, int y, int c)
{
	if (!t->lower)
		put_px(APP_OFF(t, x, y), c);
	else if (y < STRIP_Y)
		bot[y * W + x] = pal555[c];
}

static void app_fill(struct task *t, int x, int y, int w, int h, int c)
{
	if (t->lower) {
		if (lower_ok(t) && clip_lower(&x, &y, &w, &h))
			bot_fill(x, y, w, h, pal555[c]);
		return;
	}
	if (!clip(&x, &y, &w, &h))
		return;
	for (; h > 0; h--, y++)
		row_fill(APP_OFF(t, x, y), w, c);
}

/* sh 0: the font's size, 4x6; 1: twice that */
static void app_text(struct task *t, int x, int y, int fg, int bg,
		     const unsigned char *s, int n, int sh)
{
	int r, i;

	if (t->lower && !lower_ok(t))
		return;
	for (; n > 0 && x + (4 << sh) <= W; n--, s++, x += 4 << sh) {
		const unsigned char *g = font4x6 + *s * 6;

		for (r = 0; r < 6 << sh && y + r < H; r++)
			for (i = 0; i < 4 << sh; i++)
				app_px(t, x + i, y + r,
				       g[r >> sh] & (0x80 >> (i >> sh)) ? fg : bg);
	}
}

static void app_blit(struct task *t, int x, int y, int w, int h,
		     const unsigned char *px)
{
	int r, i;

	if (t->lower) {
		int cw = w, ch = h;

		if (!lower_ok(t) || !clip_lower(&x, &y, &cw, &ch))
			return;
		for (r = 0; r < ch; r++) {
			volatile unsigned short *p = bot + (y + r) * W + x;
			const unsigned char *q = px + r * w;

			for (i = 0; i < cw; i++)
				*p++ = pal555[*q++];
		}
		return;
	}
	for (r = 0; r < h && y + r < H; r++)
		for (i = 0; i < w; i++)
			if (x + i < W)
				put_px(APP_OFF(t, x + i, y + r), px[r * w + i]);
}

static int u16(const unsigned char *p)
{
	return p[0] | p[1] << 8;
}

static void app_event(struct task *t, int type, int down, int code, int x, int y)
{
	struct dk_event e = { type, down, code, x, y };

	if (t->kind == T_APP && t->ev >= 0)
		write(t->ev, &e, sizeof(e));	/* non-blocking: dropped if full */
}

static void kill_app(struct task *t)
{
	kill(-t->pid, SIGKILL);
	kill(t->pid, SIGKILL);
}

/* apply every complete command in the app's buffer; return 0 on nonsense */
static int app_commands(struct task *t)
{
	int at = 0;

	for (;;) {
		unsigned char *p = t->buf + at;
		int left = t->have - at, need;

		if (left < 2)
			break;
		switch (p[0]) {
		case DK_OP_FILL:  need = 10; break;
		case DK_OP_TEXT:
		case DK_OP_TEXT2: need = left < 8 ? 8 : 8 + p[7]; break;
		case DK_OP_TITLE: need = 2 + p[1]; break;
		case DK_OP_INPUT:
		case DK_OP_SCREEN: need = 2; break;
		case DK_OP_BLIT:
			if (left < 9) {		/* wait for its size */
				need = 9;
				break;
			}
			if (u16(p + 5) * u16(p + 7) > DK_BLIT_MAX)
				return 0;
			need = 9 + u16(p + 5) * u16(p + 7);
			break;
		default:
			return 0;
		}
		if (left < need)
			break;
		switch (p[0]) {
		case DK_OP_FILL:
			app_fill(t, u16(p + 1), u16(p + 3), u16(p + 5), u16(p + 7), p[9]);
			break;
		case DK_OP_TEXT:
		case DK_OP_TEXT2:
			app_text(t, u16(p + 1), u16(p + 3), p[5], p[6], p + 8, p[7],
				 p[0] == DK_OP_TEXT2);
			break;
		case DK_OP_BLIT:
			app_blit(t, u16(p + 1), u16(p + 3), u16(p + 5), u16(p + 7), p + 9);
			break;
		case DK_OP_TITLE: {
			int n = p[1] < 7 ? p[1] : 7;

			memcpy(t->name, p + 2, n);
			t->name[n] = 0;
			draw_tabs();
			break;
		}
		case DK_OP_INPUT:
			t->input = p[1] <= DK_BOTTOM ? p[1] : DK_KEYBOARD;
			if (t == &tasks[front]) {
				if (pad_shown == DK_BOTTOM && p[1] != DK_BOTTOM)
					draw_tabs();
				draw_input();
			}
			break;
		case DK_OP_SCREEN:
			t->lower = p[1] == DK_LOWER;
			break;
		}
		at += need;
	}
	memmove(t->buf, t->buf + at, t->have - at);
	t->have -= at;
	return 1;
}

static void app_read(struct task *t)
{
	int n = read(t->fd, t->buf + t->have, sizeof(t->buf) - t->have);

	if (n < 0)
		return;
	if (n == 0) {			/* the app closed its end: it is ending */
		close(t->fd);
		t->fd = -1;
		return;
	}
	t->have += n;
	if (!app_commands(t)) {
		static const char msg[] = "desk: an app broke the protocol\n";

		write(2, msg, sizeof(msg) - 1);
		t->have = 0;
		kill_app(t);		/* reaped in the loop */
	}
}

/* ---- tasks ---- */

static void go_home(void);
static void draw_bottom(void);

static void show_front(void)
{
	if (front < 0) {
		go_home();
		return;
	}
	if (home) {
		home = 0;
		draw_bottom();
	}
	if (tasks[front].kind == T_TERM) {
		term_redraw(&tasks[front]);
		term_cursor(&tasks[front], 1);
	} else {
		pan(256, tasks[front].slot * H);
	}
	draw_tabs();
	draw_input();
}

static void set_front(int i)
{
	if (front >= 0 && front != i)
		app_event(&tasks[front], DK_EV_SHOW, 0, 0, 0, 0);
	front = i;
	if (i >= 0)
		app_event(&tasks[i], DK_EV_SHOW, 1, 0, 0, 0);
	show_front();
}

static int free_slot(void)
{
	int i;

	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind == T_FREE)
			return i;
	return -1;
}

static void start_term(void)
{
	struct winsize ws = { ROWS, COLS, W, H };
	char pts[20];
	int i = free_slot(), fd, n, unlock = 0, pid;
	struct task *t;

	if (i < 0)
		return;
	fd = open("/dev/ptmx", O_RDWR | O_NOCTTY);
	if (fd < 0 || ioctl(fd, TIOCSPTLCK, &unlock) || ioctl(fd, TIOCGPTN, &n)) {
		if (fd >= 0)
			close(fd);
		return;
	}
	snprintf(pts, sizeof(pts), "/dev/pts/%d", n);
	ioctl(fd, TIOCSWINSZ, &ws);
	pid = vfork();
	if (pid == 0) {
		static char *const env[] = {
			"TERM=vt102", "HOME=/", "PATH=/bin:/sbin:/usr/bin", NULL
		};
		int s;

		setsid();
		s = open(pts, O_RDWR);
		if (s < 0)
			_exit(127);
		ioctl(s, TIOCSCTTY, 0);
		dup2(s, 0);
		dup2(s, 1);
		dup2(s, 2);
		if (s > 2)
			close(s);
		close(fd);
		execle("/bin/sh", "-sh", (char *)NULL, env);
		_exit(127);
	}
	if (pid < 0) {
		close(fd);
		return;
	}
	fcntl(fd, F_SETFL, O_NONBLOCK);
	cloexec(fd);
	t = &tasks[i];
	memset(t, 0, sizeof(*t));
	t->kind = T_TERM;
	t->pid = pid;
	t->fd = fd;
	t->color = C_GREY;
	memset(t->ch, ' ', sizeof(t->ch));
	memset(t->fg, C_GREY, sizeof(t->fg));
	snprintf(t->name, sizeof(t->name), "sh %d", ++term_count % 100);
	set_front(i);
}

/* a note for a few seconds (home: in the title bar; a task: under the
 * tabs): why an app didn't start */
static char note[40];
static unsigned int note_until;		/* 0: no note */
static void kmsg(const char *a, const char *b);

static void set_note(const char *s)
{
	snprintf(note, sizeof(note), "%s", s);
	note_until = (now_ms() + 5000) | 1;
	kmsg("note: ", note);
	draw_tabs();
}

/*
 * Free the kernel's cache of file data before starting an app: on the DS
 * (no MMU) a program needs unbroken pieces of free RAM, and cached pages
 * scattered through memory break them up. The kernel drops clean ones itself
 * when it must (patch 0007); this also writes out the dirty ones first.
 */
static void drop_caches(void)
{
	int fd = open("/proc/sys/vm/drop_caches", O_WRONLY);

	if (fd >= 0) {
		sync();
		write(fd, "3", 1);
		close(fd);
	}
}

static void start_app(const char *path)
{
	int i = free_slot(), ev[2], dr[2], used[APP_SLOTS] = { 0 }, slot, pid;
	const char *name = strrchr(path, '/') + 1;
	struct task *t;

	for (slot = 0; slot < MAX_TASKS; slot++)
		if (tasks[slot].kind == T_APP && !strcmp(tasks[slot].path, path)) {
			set_front(slot);	/* one of each: bring it forward */
			return;
		}
	if (i < 0) {
		set_note("4 tasks open: CLOSE one first");
		return;
	}
	for (slot = 0; slot < MAX_TASKS; slot++)
		if (tasks[slot].kind == T_APP)
			used[tasks[slot].slot] = 1;
	for (slot = 0; slot < APP_SLOTS && used[slot]; slot++)
		;
	if (slot == APP_SLOTS) {	/* no room for a third app picture */
		set_note("2 apps open: CLOSE one first");
		return;
	}
	drop_caches();
	if (pipe(ev))
		return;
	if (pipe(dr)) {
		close(ev[0]);
		close(ev[1]);
		return;
	}
	cloexec(ev[0]);
	cloexec(ev[1]);
	cloexec(dr[0]);
	cloexec(dr[1]);
	pid = vfork();
	if (pid == 0) {
		/* move the app's ends clear of 3 and 4 first: they may be 3 or 4 */
		int e = fcntl(ev[0], F_DUPFD, 10), d = fcntl(dr[1], F_DUPFD, 10);

		dup2(e, DK_EVENTS_FD);
		dup2(d, DK_DRAW_FD);
		close(e);
		close(d);
		setsid();
		execl(path, name, (char *)NULL);
		_exit(errno == ENOMEM ? 126 : 127);	/* reap() says which */
	}
	close(ev[0]);
	close(dr[1]);
	if (pid < 0) {
		close(ev[1]);
		close(dr[0]);
		return;
	}
	fcntl(ev[1], F_SETFL, O_NONBLOCK);
	fcntl(dr[0], F_SETFL, O_NONBLOCK);
	t = &tasks[i];
	memset(t, 0, sizeof(*t));
	t->kind = T_APP;
	t->pid = pid;
	t->fd = dr[0];
	t->ev = ev[1];
	t->slot = slot;
	t->input = DK_KEYBOARD;
	t->path = path;
	strncpy(t->name, name, 7);
	app_fill(t, 0, 0, W, H, C_BLACK);
	set_front(i);
}

/* like a terminal window closing: hang up the pty, then SIGHUP */
static void hang_up(struct task *t)
{
	if (t->fd >= 0) {
		close(t->fd);
		t->fd = -1;
	}
	kill(-t->pid, SIGHUP);
	kill(-t->pid, SIGCONT);
}

/* ask: an app gets DK_EV_QUIT and 2 s to exit; a shell is hung up */
static void end_task(struct task *t)
{
	if (t->kind == T_TERM) {
		hang_up(t);
	} else if (t->kind == T_APP && !t->kill_at) {
		app_event(t, DK_EV_QUIT, 0, 0, 0, 0);
		t->kill_at = (now_ms() + 2000) | 1;
	}
}

static void draw_grid(void);

static void task_gone(int i)
{
	struct task *t = &tasks[i];
	int j, next = -1;

	if (t->fd >= 0)
		close(t->fd);
	if (t->kind == T_APP && t->ev >= 0)
		close(t->ev);
	t->kind = T_FREE;
	if (front != i) {
		draw_tabs();
		if (home)
			draw_grid();
		return;
	}
	for (j = 0; j < MAX_TASKS; j++)
		if (tasks[j].kind != T_FREE)
			next = j;
	front = -1;
	if (home) {			/* stay home; TASK goes to the next one */
		front = next;
		draw_grid();
		return;
	}
	set_front(next);
}

static void reap(void)
{
	int pid, st, i;

	while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind != T_FREE && tasks[i].pid == pid) {
				int code = WIFEXITED(st) ? WEXITSTATUS(st) : 0;

				if (tasks[i].kind == T_APP &&
				    (code == 126 || code == 127)) {
					char s[40];

					snprintf(s, sizeof(s), "%s: %s",
						 strrchr(tasks[i].path, '/') + 1,
						 code == 126 ? "not enough free memory" :
						 "not on the card");
					set_note(s);
				}
				task_gone(i);
				draw_tabs();
			}
}

/* ---- bottom screen: home view, task view, button strip ---- */

#define TAB_W		64
#define TAB_H		24
#define INFO_Y		24		/* task view: notes and the clock */
#define TITLE_H		20		/* home view */
#define GRID_Y		20
#define CELL_W		64
#define CELL_H		48
#define STRIP_W		64

enum { I_APP, I_TERM, I_EXIT, I_MORE };

struct icon {
	const char *label, *path;
	int kind, cat;
	const unsigned char *pic;	/* icons.h */
};

static const char *const cats[] = { "All", "Tools", "Net", "System", "Games" };
#define N_CATS		5
static const struct icon icons[] = {
	{ "Term", NULL, I_TERM, 1, pic_term },
	{ "Edit", "/opt/bin/edit", I_APP, 1, pic_edit },
	{ "Files", "/opt/bin/files", I_APP, 1, pic_files },
	{ "Web", "/opt/bin/web", I_APP, 2, pic_web },
	{ "Sysmon", "/bin/sysmon", I_APP, 3, pic_sysmon },
	{ "Setup", "/bin/setup", I_APP, 3, pic_setup },
	{ "Worm", "/bin/worm", I_APP, 4, pic_worm },
	{ "Exit", NULL, I_EXIT, 3, pic_exit },	/* leave desk for the console */
	{ "Cards", "/opt/bin/cards", I_APP, 4, pic_cards },
	{ "WiFi", "/opt/bin/wifiset", I_APP, 2, pic_wifi },
	{ "Calc", "/opt/bin/calc", I_APP, 1, pic_calc },
	{ "Doubles", "/opt/bin/doubles", I_APP, 4, pic_doubles },
	{ "Facets", "/opt/bin/facets", I_APP, 4, pic_facets },
	{ "More", NULL, I_MORE, -1, pic_more },	/* the last: the next page */
};
#define N_ICONS		((int)(sizeof(icons) / sizeof(icons[0])))
#define CELLS		12

static int cat, page;			/* cat 0: all */
static int home_sel = -1;		/* the D-pad's icon, -1: not shown yet */
static unsigned int off_armed;	/* when OFF was tapped once; 0: not armed */

/* the icons in the category, in order; returns how many. Over 12, this is
 * one page of them: 11, and More. */
static int shown_icons(int *list)
{
	int i, n = 0, from;

	for (i = 0; i < N_ICONS - 1; i++)
		if (!cat || icons[i].cat == cat)
			list[n++] = i;
	if (n <= CELLS)
		return n;
	from = page * (CELLS - 1);
	if (from >= n)
		from = page = 0;
	n -= from;
	if (n > CELLS - 1)
		n = CELLS - 1;
	memmove(list, list + from, n * sizeof(*list));
	list[n] = N_ICONS - 1;
	return n + 1;
}

static int running(const struct icon *ic)
{
	int i;

	for (i = 0; ic->path && i < MAX_TASKS; i++)
		if (tasks[i].kind == T_APP && !strcmp(tasks[i].path, ic->path))
			return 1;
	return 0;
}

static void bot_pic(int x, int y, const unsigned char *pic,
		    unsigned short ink, unsigned short paper)
{
	int r, c;

	for (r = 0; r < 24; r++)
		for (c = 0; c < 24; c++)
			bot[(y + r) * W + x + c] =
				pic[r * 3 + c / 8] & (0x80 >> c % 8) ? ink : paper;
}

static void draw_icon(int pos)
{
	int list[N_ICONS], n = shown_icons(list);
	int x = pos % 4 * CELL_W, y = GRID_Y + pos / 4 * CELL_H, lw;
	unsigned short paper = pos == home_sel ? B_INK : B_BG;
	unsigned short ink = pos == home_sel ? B_BG : B_INK;
	const struct icon *ic;

	bot_fill(x, y, CELL_W, CELL_H, B_BG);
	if (pos >= n)
		return;
	ic = &icons[list[pos]];
	lw = 8 * strlen(ic->label);
	bot_fill(x + 2, y + 1, CELL_W - 4, CELL_H - 2, paper);
	bot_pic(x + 20, y + 4, ic->pic, ink, paper);
	bot_text(x + (CELL_W - lw) / 2, y + 31, ic->label, ink);
	if (running(ic))			/* underlined: open already */
		bot_fill(x + (CELL_W - lw) / 2, y + 44, lw, 1, ink);
}

/*
 * The date and time from time(), in the system's time (UTC, as set by
 * setup), without localtime() and strftime(): they'd add kilobytes to the
 * ROM image, which sits in RAM. Days to a date: H. Hinnant's civil_from_days.
 */
struct when { int y, mon, d, wday, h, min; };

static void when_now(struct when *w)
{
	long t = (long)time(NULL), days = t / 86400, era, doe, yoe, doy, mp;

	w->h = t % 86400 / 3600;
	w->min = t % 3600 / 60;
	w->wday = (days + 4) % 7;		/* 1970-01-01 was a Thursday */
	days += 719468;
	era = days / 146097;
	doe = days - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	w->d = doy - (153 * mp + 2) / 5 + 1;
	w->mon = mp < 10 ? mp + 3 : mp - 9;
	w->y = yoe + era * 400 + (w->mon <= 2);
}

static void clock_text(char *s, int n)
{
	struct when w;

	when_now(&w);
	snprintf(s, n, "%d:%02d", w.h, w.min);
}

static char title_clock[8];

static void draw_title(void)
{
	char c[8], s[16];

	bot_fill(0, 0, W, TITLE_H, B_BG);
	bot_fill(0, TITLE_H - 1, W, 1, B_INK);
	if (note_until) {
		bot_text(4, 4, note, B_INK);
		return;
	}
	bot_fill(0, 0, 52, TITLE_H - 1, B_INK);	/* the title, as a tab */
	bot_text(10, 4, "Home", B_BG);
	clock_text(c, sizeof(c));
	strcpy(title_clock, c);
	bot_text(108, 4, c, B_INK);
	snprintf(s, sizeof(s), "v %s", cats[cat]);
	bot_text(W - 4 - 8 * strlen(s), 4, s, B_INK);
}

static void draw_strip(void)
{
	static const char *const lab[4] = { "HOME", "TASK", "CLOSE", "OFF" };
	int i;

	bot_fill(0, STRIP_Y, W, H - STRIP_Y, B_INK);
	for (i = 0; i < 4; i++) {
		const char *t = i == 3 && off_armed ? "SURE?" : lab[i];
		int x = i * STRIP_W;

		if (i == 3 && off_armed)
			bot_fill(x + 2, STRIP_Y + 2, STRIP_W - 4, H - STRIP_Y - 4, B_BG);
		else if (i)
			bot_fill(x, STRIP_Y + 5, 1, H - STRIP_Y - 10, B_MID);
		bot_text(x + (STRIP_W - 8 * strlen(t)) / 2, STRIP_Y + 6, t,
			 i == 3 && off_armed ? B_INK : B_BG);
	}
}

/* task view, y 24-47: a note, or free memory and the clock */
static int meminfo_kb(const char *key)
{
	char b[161], *p;
	int fd = open("/proc/meminfo", O_RDONLY), n, have = 0, kb = -1;

	if (fd < 0)
		return -1;
	while ((n = read(fd, b + have, sizeof(b) - 1 - have)) > 0) {
		have += n;
		b[have] = 0;
		p = strstr(b, key);
		if (p && strchr(p, '\n')) {
			kb = atoi(p + strlen(key));
			break;
		}
		n = have < 40 ? have : 40;	/* a line is 28 characters */
		memmove(b, b + have - n, n);
		have = n;
	}
	close(fd);
	return kb;
}

static char info_shown[40], info_clock[8];

static void draw_info(int force)
{
	char s[40], c[8];

	if (app_has_bottom())
		return;
	c[0] = 0;
	if (note_until) {
		snprintf(s, sizeof(s), "%s", note);
	} else {
		clock_text(c, sizeof(c));
		snprintf(s, sizeof(s), "%d KB free", meminfo_kb("MemFree:"));
	}
	if (!force && !strcmp(s, info_shown) && !strcmp(c, info_clock))
		return;
	strcpy(info_shown, s);
	strcpy(info_clock, c);
	bot_fill(0, INFO_Y, W, KB_Y - INFO_Y, B_BG);
	bot_text(note_until ? 0 : 4, INFO_Y + 6, s, note_until ? B_INK : B_MID);
	bot_text(W - 4 - 8 * strlen(c), INFO_Y + 6, c, B_MID);
}

static void draw_tabs(void)
{
	int i;

	if (home) {
		draw_title();
		return;
	}
	if (app_has_bottom())
		return;
	for (i = 0; i < MAX_TASKS; i++) {
		if (tasks[i].kind == T_FREE)
			bot_fill(i * TAB_W, 0, TAB_W, TAB_H, B_BG);
		else
			bot_button(i * TAB_W, 0, TAB_W, TAB_H, tasks[i].name,
				   i == front ? B_FRONT : B_KEY);
	}
	draw_info(1);
}

static void draw_input(void)
{
	int pad = front >= 0 && tasks[front].kind == T_APP ?
		  tasks[front].input : DK_KEYBOARD;

	if (pad == DK_TYPING)
		pad = DK_KEYBOARD;

	if (home || pad == pad_shown)
		return;
	pad_shown = pad;
	if (pad == DK_BOTTOM) {			/* the app draws it */
		bot_fill(0, 0, W, STRIP_Y, B_BG);
	} else if (pad) {
		bot_fill(0, KB_Y, W, DK_PAD_H, B_EDGE);
		bot_fill(1, KB_Y + 1, W - 2, DK_PAD_H - 2, B_PAD);
		bot_text(W / 2 - 36, KB_Y + 54, "touch pad", B_DIM);
	} else {
		draw_keyboard();
	}
}

static void draw_grid(void)
{
	int i;

	for (i = 0; i < CELLS; i++)
		draw_icon(i);
}

static void draw_bottom(void)
{
	bot_fill(0, 0, W, H, B_BG);
	if (home) {
		draw_title();
		draw_grid();
	} else {
		draw_tabs();
		pad_shown = -1;
		draw_input();
	}
	draw_strip();
}

/* ---- top screen at home: the clock and status ---- */

/* text at s times the font size; x and s even (VRAM takes halfwords) */
static void top_big(int x, int y, const char *str, int sc, int fg, int bg)
{
	for (; *str; str++, x += 4 * sc) {
		const unsigned char *g = font4x6 + (unsigned char)*str * 6;
		int r, i, k;

		for (r = 0; r < 6 * sc; r++) {
			volatile unsigned short *p = top + (y + r) * 256 + x / 2;
			int bits = g[r / sc] >> 4;

			for (i = 0; i < 4; i++) {
				unsigned short v = bits & (8 >> i) ? fg : bg;

				v |= v << 8;
				for (k = 0; k < sc / 2; k++)
					*p++ = v;
			}
		}
	}
}

static void top_band(int y, int h, int c)
{
	int r, i;

	for (r = y; r < y + h; r++)
		for (i = 0; i < 128; i++)
			top[r * 256 + i] = c | c << 8;
}

#define N_STATUS	6
static char status_shown[N_STATUS][34];

/* the status page on the left half of the top bitmap (a front terminal
 * redraws it when it comes back); only lines that changed are drawn */
static void draw_status(int force)
{
	static const struct { int y, sc; } at[N_STATUS] = {
		{ 4, 2 }, { 30, 8 }, { 86, 2 }, { 118, 2 }, { 136, 2 }, { 154, 2 },
	};
	static const char days[] = "SunMonTueWedThuFriSat";
	static const char mons[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
	char l[N_STATUS][34];
	struct when w;
	struct statfs sf;
	int i, n;

	if (force) {
		pan(0, 0);
		top_band(0, H, T_BG);
		top_band(22, 1, T_INK);
		memset(status_shown, 0, sizeof(status_shown));
	}
	when_now(&w);
	snprintf(l[0], sizeof(l[0]), "Moose Linux");
	snprintf(l[1], sizeof(l[1]), "%02d:%02d", w.h, w.min);
	snprintf(l[2], sizeof(l[2]), "%.3s %d %.3s %d", days + 3 * w.wday,
		 w.d, mons + 3 * (w.mon - 1), w.y);
	snprintf(l[3], sizeof(l[3]), "memory %d KB, largest %d",
		 meminfo_kb("MemFree:"), meminfo_kb("FreeRun:"));
	if (!statfs("/sd", &sf) && sf.f_type == 0x4d44)	/* FAT: the card */
		snprintf(l[4], sizeof(l[4]), "card   %lu KB free",
			 (unsigned long)((unsigned long long)sf.f_bavail *
					 sf.f_bsize / 1024));
	else
		snprintf(l[4], sizeof(l[4]), "card   none");
	strcpy(l[5], "tasks  ");
	for (i = 0, n = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind != T_FREE && strlen(l[5]) + 9 < sizeof(l[5])) {
			if (n++)
				strcat(l[5], ", ");
			strcat(l[5], tasks[i].name);
		}
	if (!n)
		strcat(l[5], "none");
	for (i = 0; i < N_STATUS; i++) {
		int w = 4 * at[i].sc * strlen(l[i]);

		if (!strcmp(l[i], status_shown[i]))
			continue;
		top_band(at[i].y, 6 * at[i].sc, T_BG);
		top_big(i < 3 ? (W - w) / 2 & ~1 : 16, at[i].y, l[i], at[i].sc,
			i == 0 ? T_MID : T_INK, T_BG);
		strcpy(status_shown[i], l[i]);
	}
}

static void go_home(void)
{
	if (front >= 0 && !home)
		app_event(&tasks[front], DK_EV_SHOW, 0, 0, 0, 0);
	home = 1;
	if (page) {
		page = 0;
		home_sel = -1;
	}
	draw_bottom();
	draw_status(1);
}

/* ---- input ---- */

static struct task *front_app(void)
{
	return front >= 0 && tasks[front].kind == T_APP ? &tasks[front] : NULL;
}

static void send(const char *s, int n)
{
	struct task *a = front_app();

	if (a) {			/* an app gets characters as key events */
		for (; n > 0; n--, s++)
			app_event(a, DK_EV_KEY, 1, (unsigned char)*s, 0, 0);
		return;
	}
	if (front >= 0 && tasks[front].kind == T_TERM)
		while (n > 0) {
			int w = write(tasks[front].fd, s, n);

			if (w <= 0)
				break;
			s += w;
			n -= w;
		}
}

static void send_key(const struct key *k)
{
	const char *s = shift ? k->hi : k->lo;
	struct task *a = front_app();
	char c;

	if (k->kind == K_SEQ) {
		if (a && k->hi[0] == 0x1b && k->hi[1] == '[') {	/* arrows */
			int code = k->hi[2] == 'A' ? DK_K_UP :
				   k->hi[2] == 'B' ? DK_K_DOWN :
				   k->hi[2] == 'C' ? DK_K_RIGHT : DK_K_LEFT;

			/* a press and a release, as from the D-pad */
			app_event(a, DK_EV_KEY, 1, code, 0, 0);
			app_event(a, DK_EV_KEY, 0, code, 0, 0);
		} else
			send(k->hi, strlen(k->hi));
	} else {
		c = *s;
		if (ctrl)
			c &= 0x1f;
		send(&c, 1);
	}
}

static int quit;

/*
 * Switch the DS off: end every task (shells are hung up, apps get QUIT),
 * then ask init (SIGUSR2: poweroff). Its shutdown actions stop what's left,
 * unmount the SD card cleanly and the kernel asks the ARM7 to cut the power.
 */
static void power_off(void)
{
	int i;

	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind != T_FREE)
			end_task(&tasks[i]);
	bot_fill(0, TITLE_H, W, STRIP_Y - TITLE_H, B_BG);
	bot_text(W / 2 - 64, 90, "switching off...", B_TEXT);
	sync();
	kill(1, SIGUSR2);
}

static void next_page(void)
{
	page++;				/* shown_icons() goes round */
	if (home_sel >= 0)
		home_sel = 0;
	draw_grid();
}

static void open_icon(const struct icon *ic)
{
	if (ic->kind == I_TERM)
		start_term();
	else if (ic->kind == I_EXIT)
		quit = 1;
	else if (ic->kind == I_MORE)
		next_page();
	else
		start_app(ic->path);	/* if it's open, it comes to the front */
}

static void next_category(void)
{
	cat = (cat + 1) % N_CATS;
	page = 0;
	home_sel = -1;
	draw_title();
	draw_grid();
}

/* TASK: from home, back to the front task (a shell if there's none);
 * in the task view, the next task along */
static void next_task(void)
{
	int i, j;

	if (home || front < 0) {
		if (front >= 0)
			set_front(front);
		else
			start_term();
		return;
	}
	for (i = 1; i < MAX_TASKS; i++) {
		j = (front + i) % MAX_TASKS;
		if (tasks[j].kind != T_FREE) {
			set_front(j);
			return;
		}
	}
}

static void strip_tap(int x)
{
	int b = x / STRIP_W;

	if (b == 3) {				/* OFF: twice in 3 s */
		if (off_armed && now_ms() - off_armed < 3000) {
			power_off();
			return;
		}
		off_armed = now_ms() | 1;
		draw_strip();
		return;
	}
	if (b == 0) {
		if (home)
			next_category();	/* HOME again, as on a PDA */
		else
			go_home();
	} else if (b == 1) {
		next_task();
	} else if (home) {
		set_note("CLOSE ends the task in front");
	} else if (front >= 0) {
		end_task(&tasks[front]);
	}
}

static void home_tap(int x, int y)
{
	int list[N_ICONS], n = shown_icons(list), pos;

	if (y < TITLE_H) {
		if (x >= W / 2)
			next_category();
		return;
	}
	pos = (y - GRID_Y) / CELL_H * 4 + x / CELL_W;
	if (y < GRID_Y + 3 * CELL_H && pos < n)
		open_icon(&icons[list[pos]]);
}

/* the D-pad moves the highlight, A opens; B goes back to the front task,
 * Select to the next category */
static void home_button(int code, int value)
{
	int list[N_ICONS], n = shown_icons(list), old = home_sel, s = home_sel;

	if (!value)
		return;
	if (code == BTN_A) {
		if (value == 1 && s >= 0 && s < n)
			open_icon(&icons[list[s]]);
		else if (s < 0)
			s = 0;
	} else if (code == KEY_BACKSPACE && value == 1) {
		next_task();
		return;
	} else if (code == KEY_TAB && value == 1) {
		next_category();
		return;
	} else if (s < 0) {
		s = 0;			/* the first move only shows it */
	} else if (code == BTN_DPAD_LEFT) {
		s = (s + n - 1) % n;
	} else if (code == BTN_DPAD_RIGHT) {
		s = (s + 1) % n;
	} else if (code == BTN_DPAD_UP) {
		s = s >= 4 ? s - 4 : s;
	} else if (code == BTN_DPAD_DOWN) {
		s = s + 4 < n ? s + 4 : s;
	}
	if (!home || s == old)
		return;
	home_sel = s;
	if (old >= 0)
		draw_icon(old);
	draw_icon(s);
}

/* a key goes down, by the stylus or A: latch Shift/Ctrl, or send it */
static void key_press(const struct key *k, int by_a)
{
	int was_shift = shift, was_ctrl = ctrl;

	held = k;
	held_by_a = by_a;
	if (k->kind == K_SHIFT) {
		shift = !shift;
	} else if (k->kind == K_CTRL) {
		ctrl = !ctrl;
	} else {
		send_key(k);
		shift = ctrl = 0;
	}
	if (was_shift != shift || was_ctrl != ctrl)
		draw_keyboard();
	else
		draw_key(k);
}

static void key_release(void)
{
	const struct key *k = held;

	held = NULL;
	if (k)
		draw_key(k);
}

/* the key dx to the side (wrapping in its row), or dy rows up or down
 * (wrapping), under the middle of k */
static const struct key *key_step(const struct key *k, int dx, int dy)
{
	int r, i, n, x = 0, y = 0, w = 0;

	key_rect(k, &x, &y, &w);
	r = (y - KB_Y) / KEY_ROW;
	if (dy)
		return key_at(x + w / 2, KB_Y + ((r + dy + KB_ROWS) % KB_ROWS) * KEY_ROW);
	for (i = 0; &keys[r][i] != k; i++)
		;
	for (n = 0; keys[r][n].lo; n++)
		;
	return &keys[r][(i + dx + n) % n];
}

/* A and the D-pad on the keyboard (no app in front) */
static void pad_key(int code, int value)
{
	const struct key *old = sel, *k;
	int dx = code == BTN_DPAD_LEFT ? -1 : code == BTN_DPAD_RIGHT ? 1 : 0;
	int dy = code == BTN_DPAD_UP ? -1 : code == BTN_DPAD_DOWN ? 1 : 0;

	if (code == BTN_A) {
		if (value == 1 && !held) {
			if (sel_shown) {
				key_press(sel, 1);
			} else {	/* the first press only shows it */
				sel_shown = 1;
				draw_key(sel);
			}
		} else if (!value && held && held_by_a) {
			key_release();
		}
		return;
	}
	if (!value)			/* moves on the press and on auto-repeat */
		return;
	if (!sel_shown) {
		sel_shown = 1;
	} else {
		k = key_step(old, dx, dy);
		if (k)
			sel = k;
	}
	if (old != sel)
		draw_key(old);
	draw_key(sel);
}

static void touch(int pen, int x, int y)
{
	static int was, on_pad;
	struct task *a = front_app();
	const struct key *k;
	int y0 = a && a->input == DK_BOTTOM ? 0 : KB_Y;

	/* the pad, or the app's own picture, gets the whole stroke: press,
	 * moves and release */
	if (!home && a && (a->input == DK_PAD || a->input == DK_BOTTOM) &&
	    (on_pad || (pen && !was && y >= y0 && y < STRIP_Y))) {
		if (pen && off_armed) {
			off_armed = 0;
			draw_strip();
		}
		on_pad = pen;
		was = pen;
		app_event(a, DK_EV_TOUCH, pen, 0, x, clampi(y, y0, STRIP_Y - 1) - y0);
		return;
	}
	on_pad = 0;
	if (!pen) {
		was = 0;
		if (held && !held_by_a)
			key_release();
		return;
	}
	if (was)
		return;				/* act on the press only */
	was = 1;
	if (off_armed && !(y >= STRIP_Y && x >= 3 * STRIP_W)) {
		off_armed = 0;			/* any other tap disarms OFF */
		draw_strip();
	}
	if (y >= STRIP_Y) {
		strip_tap(x);
		return;
	}
	if (home) {
		home_tap(x, y);
		return;
	}
	if (y < TAB_H) {
		int i = x / TAB_W;

		if (i < MAX_TASKS && tasks[i].kind != T_FREE && i != front)
			set_front(i);
		return;
	}
	if (y < KB_Y || pad_shown)
		return;
	k = key_at(x, y);
	if (k && !held)
		key_press(k, 0);
}

/*
 * hardware buttons: raw presses and releases for apps. With the keyboard
 * (a shell in front), A and the D-pad type through the highlight (s "");
 * the rest send bytes, and L and R latch Shift and Ctrl (s NULL).
 */
static void button(int code, int value)
{
	static const struct { int code, app; const char *s; } map[] = {
		{ BTN_A, DK_K_A, "" }, { KEY_BACKSPACE, DK_K_B, "\x7f" },
		{ KEY_SPACE, DK_K_X, " " }, { KEY_SLASH, DK_K_Y, "/" },
		{ KEY_LEFTSHIFT, DK_K_L, NULL }, { KEY_LEFTCTRL, DK_K_R, NULL },
		{ KEY_ENTER, DK_K_START, "\r" }, { KEY_TAB, DK_K_SELECT, "\t" },
		{ BTN_DPAD_UP, DK_K_UP, "" }, { BTN_DPAD_DOWN, DK_K_DOWN, "" },
		{ BTN_DPAD_RIGHT, DK_K_RIGHT, "" }, { BTN_DPAD_LEFT, DK_K_LEFT, "" },
	};
	struct task *a = front_app();
	unsigned int i;

	if (home) {
		home_button(code, value);
		return;
	}
	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (map[i].code == code)
			break;
	if (i == sizeof(map) / sizeof(map[0]))
		return;
	if ((!a || a->input == DK_TYPING) && map[i].s && !map[i].s[0]) {
		pad_key(code, value);
		return;
	}
	if (value == 2)
		return;				/* auto-repeat */
	if (a) {
		app_event(a, DK_EV_KEY, value, map[i].app, 0, 0);
		return;
	}
	if (!value)
		return;
	if (!map[i].s) {			/* L and R latch Shift and Ctrl */
		if (code == KEY_LEFTSHIFT)
			shift = !shift;
		else
			ctrl = !ctrl;
		draw_keyboard();
		return;
	}
	send(map[i].s, strlen(map[i].s));
}

/* ---- script mode (desk -s FILE), for tests ---- */

static char script[4096];	/* the build checks the boot test's fits */
static char *script_at;
static unsigned int script_next;

static void kmsg(const char *a, const char *b)
{
	static int fd = -2;
	char line[96];

	if (fd == -2) {
		fd = open("/dev/kmsg", O_WRONLY);
		if (fd >= 0)
			cloexec(fd);
	}
	snprintf(line, sizeof(line), "desk: %s%s\n", a, b);
	if (fd >= 0)
		write(fd, line, strlen(line));
}

static void log_state(void)
{
	char s[64] = "front=";
	int i;

	strcat(s, front >= 0 ? tasks[front].name : "-");
	strcat(s, " tasks=");
	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind != T_FREE) {
			strcat(s, tasks[i].name);
			strcat(s, ",");
		}
	kmsg(s, "");
}

/* run lines until a wait; returns ms until the next line is due */
static void run_script(void)
{
	static const struct { const char *name; int code; } names[] = {
		{ "a", BTN_A }, { "b", KEY_BACKSPACE }, { "x", KEY_SPACE },
		{ "y", KEY_SLASH }, { "l", KEY_LEFTSHIFT }, { "r", KEY_LEFTCTRL },
		{ "start", KEY_ENTER }, { "select", KEY_TAB }, { "up", BTN_DPAD_UP },
		{ "down", BTN_DPAD_DOWN }, { "left", BTN_DPAD_LEFT },
		{ "right", BTN_DPAD_RIGHT },
	};

	while (script_at && *script_at && (int)(now_ms() - script_next) >= 0) {
		char *line = script_at, *end = strchr(line, '\n'), *arg;
		unsigned int i;

		if (end)
			*end = 0;
		script_at = end ? end + 1 : NULL;
		arg = strchr(line, ' ');
		arg = arg ? arg + 1 : line + strlen(line);
		if (!strncmp(line, "tap ", 4)) {
			int x = atoi(arg), y = atoi(strchr(arg, ' ') ? strchr(arg, ' ') : arg);

			touch(1, x, y);
			touch(0, x, y);
		} else if (!strncmp(line, "drag ", 5)) {	/* X0 Y0 X1 Y1 */
			int v[4] = { 0 }, n;

			for (n = 0; n < 4 && *arg; n++)
				v[n] = strtol(arg, &arg, 10);
			for (n = 0; n <= 8; n++)
				touch(1, v[0] + (v[2] - v[0]) * n / 8,
				      v[1] + (v[3] - v[1]) * n / 8);
			touch(0, v[2], v[3]);
		} else if (!strncmp(line, "icon ", 5)) {	/* HOME, then the icon */
			int list[N_ICONS], n, pos, x, y;

			if (!home) {
				touch(1, STRIP_W / 2, STRIP_Y + 12);
				touch(0, STRIP_W / 2, STRIP_Y + 12);
			}
			if (cat || page) {
				cat = page = 0;
				draw_bottom();
			}
			for (i = 0; i < N_ICONS - 1 && strcasecmp(icons[i].label, arg); i++)
				;
			while (page < (int)i / (CELLS - 1))	/* More, to its page */
				next_page();
			n = shown_icons(list);
			for (pos = 0; pos < n; pos++)
				if (!strcasecmp(icons[list[pos]].label, arg)) {
					x = pos % 4 * CELL_W + CELL_W / 2;
					y = GRID_Y + pos / 4 * CELL_H + CELL_H / 2;
					touch(1, x, y);
					touch(0, x, y);
				}
		} else if (!strncmp(line, "strip ", 6)) {	/* home task close off */
			static const char *const b[4] = { "home", "task", "close", "off" };

			for (i = 0; i < 4; i++)
				if (!strcmp(arg, b[i])) {
					touch(1, i * STRIP_W + STRIP_W / 2, STRIP_Y + 12);
					touch(0, i * STRIP_W + STRIP_W / 2, STRIP_Y + 12);
				}
		} else if (!strncmp(line, "press ", 6)) {
			for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
				if (!strcmp(arg, names[i].name)) {
					button(names[i].code, 1);
					button(names[i].code, 0);
				}
		} else if (!strncmp(line, "type ", 5)) {
			send(arg, strlen(arg));
		} else if (!strncmp(line, "enter", 5)) {
			send("\r", 1);
		} else if (!strncmp(line, "wait ", 5)) {
			script_next = now_ms() + atoi(arg);
		} else if (!strncmp(line, "log ", 4)) {
			kmsg(arg, "");
		} else if (!strncmp(line, "state", 5)) {
			log_state();
		} else if (!strncmp(line, "quit", 4)) {
			quit = 1;
		}
	}
}

/* ---- setup ---- */

static void *map_fb(const char *dev, int *fd, size_t *len)
{
	struct fb_fix_screeninfo fix;
	void *p;

	*fd = open(dev, O_RDWR);
	if (*fd < 0 || ioctl(*fd, FBIOGET_FSCREENINFO, &fix))
		return NULL;
	cloexec(*fd);
	p = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0);
	if (p == MAP_FAILED)
		return NULL;
	*len = fix.smem_len;
	return p;
}

static int find_input(const char *want)
{
	char path[24], name[32];
	int i, fd;

	for (i = 0; i < 8; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		fd = open(path, O_RDONLY | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (ioctl(fd, EVIOCGNAME(sizeof(name)), name) > 0 &&
		    !strcmp(name, want)) {
			cloexec(fd);
			return fd;
		}
		close(fd);
	}
	return -1;
}

/*
 * padtest [NAME...]: press and release each button (a, b, start, up, down,
 * left, right; by default left left a right a start: from "g", type "df"
 * and Enter) by writing events to the keypad's input device: every
 * handler gets them as if from the hardware, the console's keyboard and
 * the on-screen keyboard's D-pad typing included.
 */
static int padtest(int argc, char **argv)
{
	static const struct { const char *name; int code; } names[] = {
		{ "a", BTN_A }, { "b", KEY_BACKSPACE }, { "start", KEY_ENTER },
		{ "up", BTN_DPAD_UP }, { "down", BTN_DPAD_DOWN },
		{ "left", BTN_DPAD_LEFT }, { "right", BTN_DPAD_RIGHT },
	};
	static char *dflt[] = { "padtest", "left", "left", "a", "right", "a",
				"start", NULL };
	int fd = -1, i, v;
	unsigned int n;
	char path[24], name[32];

	if (argc < 2) {
		argc = 7;
		argv = dflt;
	}

	for (i = 0; i < 8 && fd < 0; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		fd = open(path, O_WRONLY);
		if (fd >= 0 && (ioctl(fd, EVIOCGNAME(sizeof(name)), name) <= 0 ||
				strcmp(name, "nds-keypad"))) {
			close(fd);
			fd = -1;
		}
	}
	if (fd < 0) {
		fprintf(stderr, "padtest: no nds-keypad\n");
		return 1;
	}
	usleep(500000);			/* let the shell wait on the tty */
	for (i = 1; i < argc; i++) {
		for (n = 0; n < sizeof(names) / sizeof(names[0]); n++)
			if (!strcmp(argv[i], names[n].name))
				break;
		if (n == sizeof(names) / sizeof(names[0])) {
			fprintf(stderr, "padtest: no button %s\n", argv[i]);
			return 1;
		}
		for (v = 1; v >= 0; v--) {
			struct input_event e[2] = {
				{ .type = EV_KEY, .code = names[n].code, .value = v },
				{ .type = EV_SYN, .code = SYN_REPORT },
			};

			write(fd, e, sizeof(e));
			usleep(100000);
		}
	}
	return 0;
}

/* the shared palette: 16 terminal colours, a 6x6x6 cube, 24 greys (desk.h) */
static void palette(void)
{
	static const unsigned char vga[16][3] = {
		{ 0, 0, 0 }, { 170, 0, 0 }, { 0, 170, 0 }, { 170, 85, 0 },
		{ 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 },
		{ 170, 170, 170 }, { 85, 85, 85 }, { 255, 85, 85 },
		{ 85, 255, 85 }, { 255, 255, 85 }, { 85, 85, 255 },
		{ 255, 85, 255 }, { 85, 255, 255 }, { 255, 255, 255 },
	};
	static unsigned short r[256], g[256], b[256];
	struct fb_cmap cmap = { 0, 256, r, g, b, NULL };
	int i;

	for (i = 0; i < 256; i++) {
		int rr, gg, bb;

		if (i < 16) {
			rr = vga[i][0], gg = vga[i][1], bb = vga[i][2];
		} else if (i < 232) {
			rr = (i - 16) / 36 * 51;
			gg = (i - 16) / 6 % 6 * 51;
			bb = (i - 16) % 6 * 51;
		} else {
			rr = gg = bb = 8 + (i - 232) * 10;
		}
		r[i] = rr * 257;
		g[i] = gg * 257;
		b[i] = bb * 257;
		pal555[i] = RGB(rr >> 3, gg >> 3, bb >> 3);
	}
	ioctl(fb0, FBIOPUTCMAP, &cmap);
}

static void restore_console(void)
{
	pan(0, 0);
	ioctl(tty, KDSETMODE, KD_TEXT);
	tcflush(0, TCIFLUSH);		/* buttons also typed into the console */
}

static void on_signal(int sig)
{
	static const char msg[] = "desk: killed by a signal\n";

	restore_console();
	write(2, msg, sizeof(msg) - 1);
	_exit(128 + sig);
}

int main(int argc, char **argv)
{
	struct pollfd pfd[2 + MAX_TASKS];
	int slot[2 + MAX_TASKS];
	struct input_event ev[16];
	int touch_fd, keys_fd, x = 0, y = 0, pen = 0, i;
	unsigned int tick = 0;
	size_t top_len;
	char buf[256];

	if (strstr(argv[0], "padtest"))
		return padtest(argc, argv);
	if (strstr(argv[0], "desktest")) {	/* /bin/desktest: the boot test */
		static char *test[] = { "desk", "-s", "/sd/desktest", NULL };

		argc = 3;
		argv = test;
	}
	if (argc == 3 && !strcmp(argv[1], "-s")) {
		int fd = open(argv[2], O_RDONLY), n = -1;

		if (fd >= 0) {
			n = read(fd, script, sizeof(script) - 1);
			close(fd);
		}
		if (n < 0) {
			fprintf(stderr, "desk: can't read %s\n", argv[2]);
			return 1;
		}
		script[n] = 0;
		script_at = script;
	}
	top = map_fb("/dev/fb0", &fb0, &top_len);
	bot = map_fb("/dev/fb1", &fb1, &bot_len);
	touch_fd = find_input("nds-arm7");
	keys_fd = find_input("nds-keypad");
	if (!top || !bot || touch_fd < 0) {
		fprintf(stderr, "desk: need /dev/fb0, /dev/fb1 and /dev/input\n");
		return 1;
	}
	signal(SIGSEGV, on_signal);
	signal(SIGBUS, on_signal);
	signal(SIGILL, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	signal(SIGHUP, on_signal);
	signal(SIGPIPE, SIG_IGN);
	tty = ioctl(0, KDSETMODE, KD_GRAPHICS) ? open("/dev/tty0", O_RDWR) : 0;
	if (tty > 0)
		ioctl(tty, KDSETMODE, KD_GRAPHICS);
	palette();
	draw_bottom();
	start_term();
	script_next = now_ms();

	while (!quit) {
		int n, np = 0, wait = 250;
		unsigned int now;

		pfd[np].fd = touch_fd;
		pfd[np].events = POLLIN;
		slot[np++] = -1;
		if (keys_fd >= 0) {
			pfd[np].fd = keys_fd;
			pfd[np].events = POLLIN;
			slot[np++] = -2;
		}
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind != T_FREE && tasks[i].fd >= 0) {
				pfd[np].fd = tasks[i].fd;
				pfd[np].events = POLLIN;
				slot[np++] = i;
			}
		if (script_at && *script_at) {
			int left = (int)(script_next - now_ms());

			wait = left < 0 ? 0 : left < wait ? left : wait;
		}
		poll(pfd, np, wait);
		reap();

		now = now_ms();
		if (note_until && (int)(now - note_until) >= 0) {
			note_until = 0;
			draw_tabs();
		}
		if (now - tick >= 1000) {
			char c[8];

			tick = now;
			clock_text(c, sizeof(c));
			if (home) {
				draw_status(0);
				if (strcmp(c, title_clock)) {
					strcpy(title_clock, c);
					draw_title();
				}
			} else {
				draw_info(0);
			}
		}
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind == T_APP && tasks[i].kill_at &&
			    (int)(now - tasks[i].kill_at) >= 0) {
				kill_app(&tasks[i]);
				tasks[i].kill_at = 0;
			}

		for (i = 0; i < np; i++) {
			int j;

			if (!(pfd[i].revents & (POLLIN | POLLHUP)))
				continue;
			if (slot[i] >= 0) {
				struct task *t = &tasks[slot[i]];

				if (t->kind == T_APP) {
					app_read(t);
					continue;
				}
				if (t->kind != T_TERM || t->fd < 0)
					continue;
				n = read(t->fd, buf, sizeof(buf));
				if (n <= 0)
					continue;	/* EIO once the shell is gone */
				if (ON_TOP(t))
					term_cursor(t, 0);
				for (j = 0; j < n; j++)
					term_put(t, buf[j]);
				if (ON_TOP(t))
					term_cursor(t, 1);
				continue;
			}
			n = read(pfd[i].fd, ev, sizeof(ev));
			for (j = 0; j < n / (int)sizeof(ev[0]); j++) {
				struct input_event *e = &ev[j];

				if (e->type == EV_ABS && e->code == ABS_X)
					x = e->value;
				else if (e->type == EV_ABS && e->code == ABS_Y)
					y = e->value;
				else if (e->type == EV_KEY && e->code == BTN_TOUCH)
					pen = e->value;
				else if (e->type == EV_KEY)
					button(e->code, e->value);
				else if (e->type == EV_SYN && slot[i] == -1)
					touch(pen, x, y);
			}
		}
		run_script();
	}

	for (i = 0; i < MAX_TASKS; i++)
		end_task(&tasks[i]);
	for (i = 0; i < 40 && waitpid(-1, NULL, WNOHANG) >= 0; i++)
		usleep(50000);			/* up to 2 s to exit */
	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind != T_FREE)
			kill(-tasks[i].pid, SIGKILL);
	while (waitpid(-1, NULL, 0) > 0)
		;
	munmap((void *)bot, bot_len);
	close(fb1);				/* the keyboard comes back */
	restore_console();
	return 0;
}
