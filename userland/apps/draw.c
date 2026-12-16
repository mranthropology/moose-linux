// SPDX-License-Identifier: GPL-2.0-only
/*
 * draw: the desktop groundwork in one small program (Phase 8, milestone 1).
 *
 * - Maps both screens: /dev/fb0 (top, 8 bpp paletted, 512-byte rows) and
 *   /dev/fb1 (bottom, 16 bpp BGR555 with bit 15 set, 512-byte rows).
 * - Takes them over: KD_GRAPHICS stops the console drawing on the top
 *   screen; opening fb1 makes the on-screen keyboard step aside.
 * - Reads the stylus from /dev/input (the "nds-arm7" device): strokes are
 *   drawn on the bottom screen, and a marker on the top screen follows it.
 * - Checks how VRAM takes 8-bit writes (the DS may ignore them).
 *
 * Tap the red box (top right of the bottom screen), or press B or Start, to
 * quit; or give "-t SECONDS" to quit on its own. On exit the console and the
 * keyboard come back, and a summary is printed. The last touch reports go
 * to /tmp/draw.log.
 *
 * Diagnostic modes, for a freeze seen on hardware:
 *   draw -e   no graphics: print touch and button events on the console
 *   draw -n   take over the screens and read touch, but draw nothing on it
 *   draw -l   on touch, draw lines on the bottom screen only
 *   draw -m   on touch, move the top-screen marker only
 *   draw -s   no touch needed: made-up strokes, 60 reports a second
 *
 * A white block in the top-left corner steps every quarter second while
 * draw is running: if it stops, draw is stuck; if it keeps going but the
 * stylus does nothing, touch reports have stopped arriving.
 */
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
#include <time.h>
#include <unistd.h>

#define W	256
#define H	192
#define RGB(r, g, b)	(0x8000 | ((b) << 10) | ((g) << 5) | (r))	/* 0-31 */
#define C_PAD	RGB(3, 3, 5)
#define C_PEN	RGB(31, 28, 4)
#define C_EXIT	RGB(24, 4, 4)
#define C_WHITE	RGB(31, 31, 31)
#define EXIT_X	(W - 32)		/* exit box: x >= EXIT_X, y < 32 */
#define PAL0	16			/* top palette: 16 bars, then white */
#define P_WHITE	(PAL0 + 16)

static volatile unsigned short *top, *bot;	/* halfword access only */
static int top_row, bot_row;			/* row length in halfwords */
static size_t bot_len;
static int tty = -1;

/* if draw dies, give the console back rather than look frozen */
static void on_signal(int sig)
{
	static const char msg[] = "draw: killed by a signal\n";

	ioctl(tty, KDSETMODE, KD_TEXT);
	write(2, msg, sizeof(msg) - 1);
	_exit(128 + sig);
}

static int now_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* top screen, 8 bpp: two pixels per halfword, so read-modify-write */
static void top_px(int x, int y, int c)
{
	volatile unsigned short *p = top + y * top_row + x / 2;

	if (x < 0 || x >= W || y < 0 || y >= H)
		return;
	*p = x & 1 ? (*p & 0x00ff) | (c << 8) : (*p & 0xff00) | c;
}

static int bar(int x)
{
	return PAL0 + x / 16;
}

static void top_bars(void)
{
	int x, y;

	for (y = 0; y < H; y++)
		for (x = 0; x < W; x += 2)
			top[y * top_row + x / 2] = bar(x) | bar(x) << 8;
}

/* marker on the top screen mirroring the stylus; old one painted over */
static void top_marker(int x, int y, int on)
{
	int i, j;

	for (j = -3; j <= 3; j++)
		for (i = -3; i <= 3; i++)
			top_px(x + i, y + j, on ? P_WHITE : bar(x + i));
}

/* heartbeat: an 8x6 white block stepping along the top-left 64 px */
static void heartbeat(int step)
{
	int x, y, at = (step & 7) * 8, was = ((step - 1) & 7) * 8;

	for (y = 0; y < 6; y++)
		for (x = 0; x < 8; x++) {
			top_px(was + x, y, bar(was + x));
			top_px(at + x, y, P_WHITE);
		}
}

static void bot_fill(int x0, int y0, int w, int h, unsigned short c)
{
	int x, y;

	for (y = y0; y < y0 + h; y++)
		for (x = x0; x < x0 + w; x++)
			bot[y * bot_row + x] = c;
}

static void bot_dot(int x, int y, unsigned short c)
{
	if (x < 0 || y < 0 || x > W - 2 || y > H - 2)
		return;
	bot_fill(x, y, 2, 2, c);
}

static void bot_line(int x0, int y0, int x1, int y1, unsigned short c)
{
	int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
	int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
	int e = dx + dy, e2;

	for (;;) {
		bot_dot(x0, y0, c);
		if (x0 == x1 && y0 == y1)
			break;
		e2 = 2 * e;	/* both tests use the error from before this step */
		if (e2 >= dy) {
			e += dy;
			x0 += sx;
		}
		if (e2 <= dx) {
			e += dx;
			y0 += sy;
		}
	}
}

static void bot_pad(void)
{
	int i;

	bot_fill(0, 0, W, H, C_PAD);
	bot_fill(EXIT_X, 0, 32, 32, C_EXIT);
	for (i = 8; i < 24; i++) {		/* an X in the exit box */
		bot_dot(EXIT_X + i, i, C_WHITE);
		bot_dot(EXIT_X + 31 - i, i, C_WHITE);
	}
}

/* 16 hues around the colour wheel, then white */
static void top_palette(int fd)
{
	unsigned short r[17], g[17], b[17];
	struct fb_cmap cmap = { PAL0, 17, r, g, b, NULL };
	int i;

	for (i = 0; i < 16; i++) {
		int h = i * 6 * 256 / 16, f = h & 255, s = h >> 8;
		int up = f * 257, down = 65535 - f * 257;
		int v[6][3] = {
			{ 65535, up, 0 }, { down, 65535, 0 }, { 0, 65535, up },
			{ 0, down, 65535 }, { up, 0, 65535 }, { 65535, 0, down },
		};
		r[i] = v[s][0];
		g[i] = v[s][1];
		b[i] = v[s][2];
	}
	r[16] = g[16] = b[16] = 65535;
	if (ioctl(fd, FBIOPUTCMAP, &cmap))
		perror("draw: FBIOPUTCMAP");
}

/* What does an 8-bit store to VRAM do? Off-screen in fb1 (row 200). */
static const char *byte_writes(unsigned short *seen)
{
	volatile unsigned short *p = bot + 200 * bot_row;

	*p = 0x1234;
	*(volatile unsigned char *)p = 0xab;
	*seen = *p;
	*p = 0;
	if (*seen == 0x12ab)
		return "work";
	if (*seen == 0x1234)
		return "ignored";
	if (*seen == 0xabab)
		return "doubled";
	return "odd";
}

static void *map_fb(const char *dev, int *fd, int *row, size_t *len,
		    struct fb_var_screeninfo *var)
{
	struct fb_fix_screeninfo fix;
	void *p;

	*fd = open(dev, O_RDWR);
	if (*fd < 0 || ioctl(*fd, FBIOGET_FSCREENINFO, &fix) ||
	    ioctl(*fd, FBIOGET_VSCREENINFO, var)) {
		perror(dev);
		return NULL;
	}
	p = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, *fd, 0);
	if (p == MAP_FAILED) {
		perror("draw: mmap");
		return NULL;
	}
	*row = fix.line_length / 2;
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

/* draw -e: touch and button events as text, console left in text mode */
static int events_only(int touch, int keys)
{
	struct input_event ev[16];
	struct pollfd pfd[2] = { { touch, POLLIN, 0 }, { keys, POLLIN, 0 } };
	int x = -1, y = -1, pen = -1, px = -2, py = -2, ppen = -2, n, i, j;

	printf("draw -e: touch above the keyboard; B or Start quits\n");
	for (;;) {
		if (poll(pfd, keys < 0 ? 1 : 2, 1000) <= 0)
			continue;
		for (j = 0; j < 2; j++) {
			if (pfd[j].fd < 0 || !(pfd[j].revents & POLLIN))
				continue;
			n = read(pfd[j].fd, ev, sizeof(ev));
			for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
				struct input_event *e = &ev[i];

				if (j == 1 && e->type == EV_KEY) {
					printf("%d.%03d key %d %d\n",
					       (int)e->input_event_sec % 1000,
					       (int)e->input_event_usec / 1000,
					       e->code, e->value);
					if (e->value == 1 && (e->code == KEY_BACKSPACE ||
							      e->code == KEY_ENTER))
						return 0;
					continue;
				}
				if (e->type == EV_ABS && e->code == ABS_X)
					x = e->value;
				else if (e->type == EV_ABS && e->code == ABS_Y)
					y = e->value;
				else if (e->type == EV_KEY && e->code == BTN_TOUCH)
					pen = e->value;
				else if (e->type == EV_SYN &&
					 (x != px || y != py || pen != ppen)) {
					printf("%d.%03d pen %d at %d,%d\n",
					       (int)e->input_event_sec % 1000,
					       (int)e->input_event_usec / 1000,
					       pen, x, y);
					px = x;
					py = y;
					ppen = pen;
				}
			}
		}
	}
}

#define DO_LINES	1
#define DO_MARK		2

/* what one touch report does on screen; returns 1 if it starts a stroke */
static int report(int x, int y, int pen, int mode)
{
	static int was, lx, ly, mx = -10, my = -10;
	int started = 0;

	if (pen && (mode & DO_LINES)) {
		if (was) {
			bot_line(lx, ly, x, y, C_PEN);
		} else {
			bot_dot(x, y, C_PEN);
			started = 1;
		}
	}
	if (pen && (mode & DO_MARK)) {
		top_marker(mx, my, 0);
		top_marker(x, y, 1);
		mx = x;
		my = y;
	}
	if (pen) {
		lx = x;
		ly = y;
	}
	was = pen;
	return started;
}

/* draw -s: a made-up stroke point for report number n */
static void synth(int n, int *x, int *y, int *pen)
{
	static unsigned int seed = 12345;
	static int cx = 128, cy = 96;

	seed = seed * 1103515245 + 12345;
	*pen = n % 40 < 34;			/* 34 frames down, 6 up */
	cx += (int)(seed >> 16) % 9 - 4;
	cy += (int)(seed >> 24) % 7 - 3;
	cx = cx < 8 ? 8 : cx > 210 ? 210 : cx;
	cy = cy < 40 ? 40 : cy > 184 ? 184 : cy;
	*x = cx;
	*y = cy;
}

int main(int argc, char **argv)
{
	struct fb_var_screeninfo var0, var1;
	struct input_event ev[16];
	struct pollfd pfd[2];
	struct { short x, y, pen; int ms; } ring[32];
	int fb0, fb1, secs = 0, reports = 0, strokes = 0, jumps = 0, beat = 0;
	int next_beat, i;
	FILE *log;
	int x = 0, y = 0, pen = 0, was = 0, lx = 0, ly = 0;
	const char *how = "timeout", *bw;
	unsigned short seen;
	size_t top_len;
	time_t end;

	int mode = DO_LINES | DO_MARK, fake = 0;

	for (i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "-t") && i + 1 < argc)
			secs = atoi(argv[++i]);
		else if (!strcmp(argv[i], "-n"))
			mode = 0;
		else if (!strcmp(argv[i], "-l"))
			mode = DO_LINES;
		else if (!strcmp(argv[i], "-m"))
			mode = DO_MARK;
		else if (!strcmp(argv[i], "-s"))
			fake = 1;
		else if (!strcmp(argv[i], "-e"))
			return events_only(find_input("nds-arm7"),
					   find_input("nds-keypad"));
	}
	top = map_fb("/dev/fb0", &fb0, &top_row, &top_len, &var0);
	bot = map_fb("/dev/fb1", &fb1, &bot_row, &bot_len, &var1);
	pfd[0].fd = find_input("nds-arm7");
	pfd[1].fd = find_input("nds-keypad");
	pfd[0].events = pfd[1].events = POLLIN;
	if (!top || !bot || pfd[0].fd < 0) {
		fprintf(stderr, "draw: need /dev/fb0, /dev/fb1 and the nds-arm7 input device\n");
		return 1;
	}

	signal(SIGSEGV, on_signal);
	signal(SIGBUS, on_signal);
	signal(SIGILL, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	tty = ioctl(0, KDSETMODE, KD_GRAPHICS) ? open("/dev/tty0", O_RDWR) : 0;
	if (tty > 0 && ioctl(tty, KDSETMODE, KD_GRAPHICS))
		perror("draw: KD_GRAPHICS");
	var0.xoffset = var0.yoffset = 0;		/* console may have panned */
	ioctl(fb0, FBIOPAN_DISPLAY, &var0);
	top_palette(fb0);
	top_bars();
	bot_pad();
	bw = byte_writes(&seen);

	memset(ring, 0, sizeof(ring));
	if (fake && !secs)
		secs = 20;
	end = time(NULL) + secs;
	next_beat = now_ms();
	while (!secs || time(NULL) < end) {
		int n;

		if (now_ms() - next_beat >= 0) {
			heartbeat(beat++);
			next_beat += 250;
		}
		if (fake) {
			/* keypad only; a made-up report every frame */
			if (pfd[1].fd >= 0 && poll(pfd + 1, 1, 16) > 0) {
				pfd[0].revents = 0;
			} else {
				synth(reports, &x, &y, &pen);
				reports++;
				strokes += report(x, y, pen, mode);
				continue;
			}
		} else if (poll(pfd, pfd[1].fd < 0 ? 1 : 2, 50) <= 0) {
			continue;
		}
		if (pfd[1].fd >= 0 && (pfd[1].revents & POLLIN)) {
			n = read(pfd[1].fd, ev, sizeof(ev));
			for (i = 0; i < n / (int)sizeof(ev[0]); i++)
				if (ev[i].type == EV_KEY && ev[i].value == 1 &&
				    (ev[i].code == KEY_BACKSPACE ||
				     ev[i].code == KEY_ENTER)) {
					how = "button";
					goto done;
				}
		}
		if (fake || !(pfd[0].revents & POLLIN))
			continue;
		n = read(pfd[0].fd, ev, sizeof(ev));
		for (i = 0; i < n / (int)sizeof(ev[0]); i++) {
			if (ev[i].type == EV_ABS && ev[i].code == ABS_X)
				x = ev[i].value;
			else if (ev[i].type == EV_ABS && ev[i].code == ABS_Y)
				y = ev[i].value;
			else if (ev[i].type == EV_KEY && ev[i].code == BTN_TOUCH)
				pen = ev[i].value;
			if (ev[i].type != EV_SYN || ev[i].code != SYN_REPORT)
				continue;
			ring[reports % 32].x = x;
			ring[reports % 32].y = y;
			ring[reports % 32].pen = pen;
			ring[reports % 32].ms = now_ms();
			reports++;
			if (pen && was && abs(x - lx) + abs(y - ly) > 48)
				jumps++;
			if (pen && !was && x >= EXIT_X && y < 32) {
				how = "tap";
				goto done;
			}
			strokes += report(x, y, pen, mode);
			if (pen) {
				lx = x;
				ly = y;
			}
			was = pen;
		}
	}
done:
	munmap((void *)bot, bot_len);		/* the mapping holds fb1 open */
	close(fb1);				/* the keyboard comes back */
	ioctl(tty, KDSETMODE, KD_TEXT);		/* and the console */
	printf("draw: fb0 at %p, fb1 at %p\n", (void *)top, (void *)bot);
	printf("draw: VRAM byte writes: %s (0x%04x)\n", bw, seen);
	printf("draw: %d touch reports, %d strokes, exit by %s\n",
	       reports, strokes, how);
	printf("draw: %d jumps over 48 px; last reports: /tmp/draw.log\n",
	       jumps);
	log = fopen("/tmp/draw.log", "w");
	if (log) {
		fprintf(log, "byte writes: %s (0x%04x)\nms x y pen\n", bw, seen);
		for (i = reports > 32 ? reports - 32 : 0; i < reports; i++)
			fprintf(log, "%d %d %d %d\n", ring[i % 32].ms,
				ring[i % 32].x, ring[i % 32].y, ring[i % 32].pen);
		fclose(log);
	}
	return 0;
}
