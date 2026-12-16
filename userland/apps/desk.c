// SPDX-License-Identifier: GPL-2.0-only
/*
 * desk: the Moose Linux desktop, PDA style (Phase 8 milestone 2).
 *
 * One process owns both screens:
 *   top     the front task, full screen (8 bpp, /dev/fb0)
 *   bottom  task tabs, launcher buttons and a keyboard (16 bpp, /dev/fb1;
 *           holding it open makes the kernel's keyboard step aside)
 *
 * Tasks are terminals (a shell on its own pty, drawn from a 64x32 text grid
 * the terminal keeps, so switching back redraws it) and Info (memory and
 * tasks). Terminals scroll by panning the top screen in hardware.
 *
 * Bottom screen:
 *   y   0-23   tabs, one per task: tap to bring it to the front
 *   y  24-71   +TERM (new terminal), INFO, CLOSE (front task), QUIT
 *   y  72-191  keyboard, the same layout as the kernel's; Shift and Ctrl
 *              latch for the next key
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
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "font4x6.h"

#define W		256
#define H		192
#define VYRES		512		/* top screen rows to pan through */
#define COLS		64
#define ROWS		32
#define MAX_TASKS	4

/* top screen palette: 0-15 VGA-style text colours */
#define C_BLACK		0
#define C_GREY		7
#define C_WHITE		15
#define C_YELLOW		11

/* bottom screen colours, BGR555 with bit 15 (opaque) */
#define RGB(r, g, b)	(0x8000 | ((b) << 10) | ((g) << 5) | (r))	/* 0-31 */
#define B_BG		RGB(3, 3, 4)
#define B_KEY		RGB(9, 9, 11)
#define B_EDGE		RGB(14, 14, 16)
#define B_DOWN		RGB(28, 18, 4)
#define B_LATCH		RGB(6, 12, 24)
#define B_FRONT		RGB(6, 12, 24)
#define B_TEXT		RGB(31, 31, 31)
#define B_DIM		RGB(18, 18, 20)
#define B_QUIT		RGB(20, 5, 5)

static volatile unsigned short *top, *bot;	/* halfword access only */
static int fb0 = -1, fb1 = -1, tty = -1;
static size_t bot_len;
static int base;				/* top screen pan, in pixel rows */

/* ---- tasks ---- */

enum { T_FREE, T_TERM, T_INFO };

struct task {
	int kind;
	int pid, fd;			/* terminal: shell and pty master */
	char name[12];
	unsigned char ch[ROWS][COLS], fg[ROWS][COLS];
	int cx, cy, color;
	int esc, par[4], npar;		/* escape sequence parser */
};

static struct task tasks[MAX_TASKS];
static int front = -1;			/* index into tasks, or -1 */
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

static void top_clear_rows(int y, int n)
{
	volatile unsigned int *p = (volatile unsigned int *)(top + y * 256);
	int i;

	for (i = 0; i < n * 128; i++)		/* 128 words a row (512 B) */
		p[i] = 0;
}

static void top_text(int col, int row, const char *s, int fg)
{
	for (; *s && col < COLS; s++, col++)
		top_glyph(col, base + row * 6, (unsigned char)*s, fg, C_BLACK);
}

static void pan(int y)
{
	struct fb_var_screeninfo var;

	base = y;
	if (ioctl(fb0, FBIOGET_VSCREENINFO, &var))
		return;
	var.xoffset = 0;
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
		 label, B_TEXT);
}

/* ---- keyboard (the kernel keyboard's layout, sending bytes) ---- */

#define UNIT	8
#define KEY_ROW	24
#define KB_Y	72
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
static const struct key *held;		/* key under the stylus */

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

	if (k == held)
		c = B_DOWN;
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

	pan(0);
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
		if (t == &tasks[front])
			term_draw_cell(t, c, row);
	}
}

static void term_scroll(struct task *t)
{
	memmove(t->ch[0], t->ch[1], (ROWS - 1) * COLS);
	memmove(t->fg[0], t->fg[1], (ROWS - 1) * COLS);
	memset(t->ch[ROWS - 1], ' ', COLS);
	memset(t->fg[ROWS - 1], C_GREY, COLS);
	if (t != &tasks[front])
		return;
	if (base + 6 + H > VYRES) {
		term_redraw(t);			/* back to the top of VRAM */
	} else {
		top_clear_rows(base + H, 6);	/* the line coming into view */
		pan(base + 6);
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
	if (t == &tasks[front])
		term_draw_cell(t, t->cx, t->cy);
	t->cx++;
}

/* ---- tasks ---- */

static void draw_tabs(void);

static void draw_info(void)
{
	char line[64];
	long total = 0, avail = 0, freek = 0;
	FILE *f;
	int up = 0, i, row = 4;

	top_clear_rows(base, H);
	top_text(1, 1, "Moose Linux desk", C_WHITE);
	f = fopen("/proc/uptime", "r");
	if (f) {
		if (fscanf(f, "%d", &up) != 1)
			up = 0;
		fclose(f);
	}
	f = fopen("/proc/meminfo", "r");
	if (f) {
		while (fgets(line, sizeof(line), f)) {
			sscanf(line, "MemTotal: %ld", &total);
			sscanf(line, "MemFree: %ld", &freek);
			sscanf(line, "MemAvailable: %ld", &avail);
		}
		fclose(f);
	}
	snprintf(line, sizeof(line), "up %d:%02d", up / 60, up % 60);
	top_text(1, 3, line, C_GREY);
	snprintf(line, sizeof(line), "memory: %ld KB free of %ld KB", freek, total);
	top_text(1, 4, line, C_GREY);
	top_text(1, 6, "tasks:", C_YELLOW);
	for (i = 0; i < MAX_TASKS; i++) {
		if (tasks[i].kind == T_FREE)
			continue;
		if (tasks[i].kind == T_TERM)
			snprintf(line, sizeof(line), "%-6s shell, pid %d",
				 tasks[i].name, tasks[i].pid);
		else
			snprintf(line, sizeof(line), "%-6s this page",
				 tasks[i].name);
		top_text(3, 3 + row++, line, C_GREY);
	}
}

static void show_front(void)
{
	pan(0);
	if (front < 0) {
		top_clear_rows(0, H);
		top_text(1, 1, "No tasks. Tap +TERM for a shell.", C_GREY);
	} else if (tasks[front].kind == T_TERM) {
		term_redraw(&tasks[front]);
		term_cursor(&tasks[front], 1);
	} else {
		draw_info();
	}
	draw_tabs();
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
	t = &tasks[i];
	memset(t, 0, sizeof(*t));
	t->kind = T_TERM;
	t->pid = pid;
	t->fd = fd;
	t->color = C_GREY;
	memset(t->ch, ' ', sizeof(t->ch));
	memset(t->fg, C_GREY, sizeof(t->fg));
	snprintf(t->name, sizeof(t->name), "sh %d", ++term_count % 100);
	front = i;
	show_front();
}

static void start_info(void)
{
	int i;

	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind == T_INFO) {
			front = i;
			show_front();
			return;
		}
	i = free_slot();
	if (i < 0)
		return;
	memset(&tasks[i], 0, sizeof(tasks[i]));
	tasks[i].kind = T_INFO;
	tasks[i].fd = -1;
	strcpy(tasks[i].name, "info");
	front = i;
	show_front();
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

static void task_gone(int i)
{
	if (tasks[i].kind == T_TERM && tasks[i].fd >= 0)
		close(tasks[i].fd);
	tasks[i].kind = T_FREE;
	if (front == i) {
		front = -1;
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind != T_FREE)
				front = i;
	}
	show_front();
}

static void close_front(void)
{
	if (front < 0)
		return;
	if (tasks[front].kind == T_TERM)
		hang_up(&tasks[front]);		/* reaped in the loop */
	else
		task_gone(front);
}

static void reap(void)
{
	int pid, st, i;

	while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind == T_TERM && tasks[i].pid == pid)
				task_gone(i);
}

/* ---- bottom screen: tabs and launcher ---- */

#define TAB_W	64
#define TAB_H	24
#define LAUNCH_Y	24
#define LAUNCH_H	48
#define LAUNCH_W	64

static const char *const buttons[] = { "+TERM", "INFO", "CLOSE", "QUIT" };

static void draw_tabs(void)
{
	int i;

	for (i = 0; i < MAX_TASKS; i++) {
		if (tasks[i].kind == T_FREE)
			bot_fill(i * TAB_W, 0, TAB_W, TAB_H, B_BG);
		else
			bot_button(i * TAB_W, 0, TAB_W, TAB_H, tasks[i].name,
				   i == front ? B_FRONT : B_KEY);
	}
}

static void draw_bottom(void)
{
	int i;

	bot_fill(0, 0, W, H, B_BG);
	draw_tabs();
	for (i = 0; i < 4; i++)
		bot_button(i * LAUNCH_W, LAUNCH_Y, LAUNCH_W, LAUNCH_H, buttons[i],
			   i == 3 ? B_QUIT : B_KEY);
	draw_keyboard();
}

/* ---- input ---- */

static void send(const char *s, int n)
{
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
	char c;

	if (k->kind == K_SEQ) {
		send(k->hi, strlen(k->hi));
	} else {
		c = *s;
		if (ctrl)
			c &= 0x1f;
		send(&c, 1);
	}
}

static int quit;

static void touch(int pen, int x, int y)
{
	static int was;
	const struct key *k;
	int was_shift = shift, was_ctrl = ctrl;

	if (!pen) {
		was = 0;
		if (held) {
			k = held;
			held = NULL;
			draw_key(k);
		}
		return;
	}
	if (was)
		return;				/* act on the press only */
	was = 1;
	if (y < TAB_H) {
		int i = x / TAB_W;

		if (i < MAX_TASKS && tasks[i].kind != T_FREE && i != front) {
			front = i;
			show_front();
		}
		return;
	}
	if (y < LAUNCH_Y + LAUNCH_H) {
		switch (x / LAUNCH_W) {
		case 0: start_term(); break;
		case 1: start_info(); break;
		case 2: close_front(); break;
		case 3: quit = 1; break;
		}
		return;
	}
	k = key_at(x, y);
	if (!k)
		return;
	held = k;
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

static void button(int code)
{
	static const struct { int code; const char *s; } map[] = {
		{ KEY_ENTER, "\r" }, { KEY_BACKSPACE, "\x7f" },
		{ KEY_TAB, "\t" }, { KEY_ESC, "\x1b" },
		{ KEY_UP, "\x1b[A" }, { KEY_DOWN, "\x1b[B" },
		{ KEY_RIGHT, "\x1b[C" }, { KEY_LEFT, "\x1b[D" },
		{ KEY_SPACE, " " }, { KEY_SLASH, "/" },
	};
	unsigned int i;

	if (code == KEY_LEFTSHIFT || code == KEY_LEFTCTRL) {
		if (code == KEY_LEFTSHIFT)
			shift = !shift;
		else
			ctrl = !ctrl;
		draw_keyboard();
		return;
	}
	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (map[i].code == code)
			send(map[i].s, strlen(map[i].s));
}

/* ---- setup ---- */

static void *map_fb(const char *dev, int *fd, size_t *len)
{
	struct fb_fix_screeninfo fix;
	void *p;

	*fd = open(dev, O_RDWR);
	if (*fd < 0 || ioctl(*fd, FBIOGET_FSCREENINFO, &fix))
		return NULL;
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
		    !strcmp(name, want))
			return fd;
		close(fd);
	}
	return -1;
}

static void palette(void)
{
	static const unsigned char rgb[16][3] = {
		{ 0, 0, 0 }, { 170, 0, 0 }, { 0, 170, 0 }, { 170, 85, 0 },
		{ 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 },
		{ 170, 170, 170 }, { 85, 85, 85 }, { 255, 85, 85 },
		{ 85, 255, 85 }, { 255, 255, 85 }, { 85, 85, 255 },
		{ 255, 85, 255 }, { 85, 255, 255 }, { 255, 255, 255 },
	};
	unsigned short r[16], g[16], b[16];
	struct fb_cmap cmap = { 0, 16, r, g, b, NULL };
	int i;

	for (i = 0; i < 16; i++) {
		r[i] = rgb[i][0] * 257;
		g[i] = rgb[i][1] * 257;
		b[i] = rgb[i][2] * 257;
	}
	ioctl(fb0, FBIOPUTCMAP, &cmap);
}

static void restore_console(void)
{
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

int main(void)
{
	struct pollfd pfd[2 + MAX_TASKS];
	int slot[2 + MAX_TASKS];
	struct input_event ev[16];
	int touch_fd, keys_fd, x = 0, y = 0, pen = 0, next_info = 0, i;
	size_t top_len;
	char buf[256];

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
	tty = ioctl(0, KDSETMODE, KD_GRAPHICS) ? open("/dev/tty0", O_RDWR) : 0;
	if (tty > 0)
		ioctl(tty, KDSETMODE, KD_GRAPHICS);
	palette();
	draw_bottom();
	start_term();

	while (!quit) {
		int n, np = 0;
		struct timespec now;

		pfd[np].fd = touch_fd;
		pfd[np].events = POLLIN;
		slot[np++] = -1;
		if (keys_fd >= 0) {
			pfd[np].fd = keys_fd;
			pfd[np].events = POLLIN;
			slot[np++] = -2;
		}
		for (i = 0; i < MAX_TASKS; i++)
			if (tasks[i].kind == T_TERM && tasks[i].fd >= 0) {
				pfd[np].fd = tasks[i].fd;
				pfd[np].events = POLLIN;
				slot[np++] = i;
			}
		poll(pfd, np, 250);
		reap();

		clock_gettime(CLOCK_MONOTONIC, &now);
		if (front >= 0 && tasks[front].kind == T_INFO &&
		    now.tv_sec >= next_info) {
			draw_info();
			next_info = now.tv_sec + 1;
		}

		for (i = 0; i < np; i++) {
			int j;

			if (!(pfd[i].revents & (POLLIN | POLLHUP)))
				continue;
			if (slot[i] >= 0) {
				struct task *t = &tasks[slot[i]];

				if (t->kind != T_TERM)
					continue;
				n = read(t->fd, buf, sizeof(buf));
				if (n <= 0)
					continue;	/* EIO once the shell is gone */
				if (t == &tasks[front])
					term_cursor(t, 0);
				for (j = 0; j < n; j++)
					term_put(t, buf[j]);
				if (t == &tasks[front])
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
				else if (e->type == EV_KEY && e->value)
					button(e->code);
				else if (e->type == EV_SYN && slot[i] == -1)
					touch(pen, x, y);
			}
		}
	}

	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind == T_TERM)
			hang_up(&tasks[i]);
	for (i = 0; i < 40 && waitpid(-1, NULL, WNOHANG) >= 0; i++)
		usleep(50000);			/* up to 2 s to exit */
	for (i = 0; i < MAX_TASKS; i++)
		if (tasks[i].kind == T_TERM)
			kill(-tasks[i].pid, SIGKILL);
	while (waitpid(-1, NULL, 0) > 0)
		;
	munmap((void *)bot, bot_len);
	close(fb1);				/* the keyboard comes back */
	restore_console();
	return 0;
}
