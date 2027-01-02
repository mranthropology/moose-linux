/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * fakedesk.h: for testing the apps in userland/touch on the build machine.
 * The app library's calls draw into memory, and the clock only moves when
 * the app waits. A test includes this, then the app's own source, and gives
 * its events from its dk_wait().
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../sdk/desk.h"

static unsigned char scr[2][DK_W * DK_H];
static int at_screen, steps;
static unsigned int seed = 1, clock_ms = 1000;
static const char *prefix;		/* for pictures; NULL: none */

static inline void picture(const char *name);

static inline void die(const char *what)
{
	picture("bad");
	fprintf(stderr, "FAIL: %s (step %d)\n", what, steps);
	exit(1);
}

int dk_len(const char *s) { return strlen(s); }
char *dk_cat(char *o, const char *s) { return strcpy(o, s) + strlen(s); }
char *dk_fmt(char *o, long v, int w) { return o + sprintf(o, "%*ld", w, v); }
long dk_num(const char **p)
{
	while (**p && (**p < '0' || **p > '9'))
		++*p;
	return strtol(*p, (char **)p, 10);
}
int dk_read(const char *p, char *b, int n) { (void)p; (void)n; b[0] = 0; return -1; }
unsigned int dk_ms(void) { return clock_ms; }
unsigned int dk_rand(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}
int dk_init(const char *t) { (void)t; return 0; }
void dk_input(int m) { (void)m; }
void dk_screen(int s) { at_screen = s; }

static inline void inside(int x, int y, int w, int h)
{
	if (x < 0 || y < 0 || w < 0 || h < 0 || x + w > DK_W ||
	    y + h > (at_screen ? DK_LOWER_H : DK_H))
		die("drawing off the screen");
}
void dk_fill(int x, int y, int w, int h, int c)
{
	inside(x, y, w, h);
	for (int r = y; r < y + h; r++)
		memset(scr[at_screen] + r * DK_W + x, c, w);
}
static const unsigned char font4x6[];
static inline void glyphs(int x, int y, const char *s, int fg, int bg, int z)
{
	inside(x, y, 4 * z * strlen(s), 6 * z);
	for (; *s; s++, x += 4 * z)
		for (int r = 0; r < 6 * z; r++)
			for (int i = 0; i < 4 * z; i++)
				scr[at_screen][(y + r) * DK_W + x + i] =
					font4x6[(unsigned char)*s * 6 + r / z] & (0x80 >> i / z) ? fg : bg;
}
void dk_text(int x, int y, const char *s, int f, int b) { glyphs(x, y, s, f, b, 1); }
void dk_text2(int x, int y, const char *s, int f, int b) { glyphs(x, y, s, f, b, 2); }
void dk_blit(int x, int y, int w, int h, const unsigned char *p)
{
	inside(x, y, w, h);
	if (w * h > DK_BLIT_MAX)
		die("a picture too big");
	for (int r = 0; r < h; r++)
		memcpy(scr[at_screen] + (y + r) * DK_W + x, p + r * w, w);
}

static inline void picture(const char *name)
{
	char path[256];
	FILE *f;

	if (!prefix)
		return;
	snprintf(path, sizeof(path), "%s%s.ppm", prefix, name);
	f = fopen(path, "wb");
	if (!f)
		exit(1);
	fprintf(f, "P6 %d %d 255\n", DK_W, DK_H + DK_LOWER_H);
	for (int i = 0; i < DK_W * (DK_H + DK_LOWER_H); i++) {
		int c = i < DK_W * DK_H ? scr[0][i] : scr[1][i - DK_W * DK_H], v[3];

		if (c >= 232)
			v[0] = v[1] = v[2] = 8 + (c - 232) * 10;
		else if (c >= 16)
			v[0] = (c - 16) / 36 * 51, v[1] = (c - 16) / 6 % 6 * 51, v[2] = (c - 16) % 6 * 51;
		else
			v[0] = v[1] = c ? 255 : 0, v[2] = c == 11 ? 85 : v[0];
		fprintf(f, "%c%c%c", v[0], v[1], v[2]);
	}
	fclose(f);
}

#include "../sdk/paint.c"

/* drawing all of it afresh must change nothing left of x1 */
static inline void check_drawn(void (*all)(void), int x1)
{
	static unsigned char was[DK_W * DK_LOWER_H];
	int y;

	memcpy(was, scr[1], sizeof(was));
	pt_paint(0, 0, DK_W, DK_LOWER_H, all);
	for (y = 0; y < DK_LOWER_H; y++)
		if (memcmp(was + y * DK_W, scr[1] + y * DK_W, x1)) {
			memcpy(scr[1], was, sizeof(was));
			die("a change left undrawn");
		}
	memcpy(scr[1], was, sizeof(was));
}

/* events waiting to be given to the app */
static struct dk_event queue[64];
static int q_at, q_n;

static inline void put(int type, int dn, int code, int x, int y)
{
	if (q_at == q_n)
		q_at = q_n = 0;
	queue[q_n++] = (struct dk_event){ type, dn, code, x, y };
}
static inline void put_key(int code) { put(DK_EV_KEY, 1, code, 0, 0); }
static inline void put_tap(int x, int y)
{
	put(DK_EV_TOUCH, 1, 0, x, y);
	put(DK_EV_TOUCH, 0, 0, x, y);
}
static inline void put_drag(int x, int y, int x1, int y1)
{
	for (int i = 0; i <= 4; i++)
		put(DK_EV_TOUCH, 1, 0, x + (x1 - x) * i / 4, y + (y1 - y) * i / 4);
	put(DK_EV_TOUCH, 0, 0, x1, y1);
}
