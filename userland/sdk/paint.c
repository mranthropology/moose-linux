// SPDX-License-Identifier: GPL-2.0-only
/* paint: see paint.h. */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include "font4x6.h"
#include "paint.h"

static unsigned char piece[DK_BLIT_MAX];
static int px0, py0, pw, ph;		/* the part of the screen in it */

int pt_hits(int x, int y, int w, int h)
{
	return x < px0 + pw && x + w > px0 && y < py0 + ph && y + h > py0;
}

void pt_fill(int x, int y, int w, int h, int c)
{
	int x1 = x + w, y1 = y + h;

	if (x < px0) x = px0;
	if (y < py0) y = py0;
	if (x1 > px0 + pw) x1 = px0 + pw;
	if (y1 > py0 + ph) y1 = py0 + ph;
	if (x >= x1)
		return;
	for (; y < y1; y++)
		memset(piece + (y - py0) * pw + x - px0, c, x1 - x);
}

void pt_frame(int x, int y, int w, int h, int t, int c)
{
	pt_fill(x, y, w, t, c);
	pt_fill(x, y + h - t, w, t, c);
	pt_fill(x, y + t, t, h - 2 * t, c);
	pt_fill(x + w - t, y + t, t, h - 2 * t, c);
}

void pt_text(int x, int y, const char *s, int z, int c)
{
	int r, i;

	for (; *s; s++, x += 4 * z) {
		const unsigned char *g = font4x6 + (unsigned char)*s * 6;

		if (!pt_hits(x, y, 4 * z, 6 * z))
			continue;
		for (r = 0; r < 6; r++)
			for (i = 0; i < 4; i++)
				if (g[r] & (0x80 >> i))
					pt_fill(x + i * z, y + r * z, z, z, c);
	}
}

void pt_button(int x, int y, int w, int h, const char *s, int paper, int ink)
{
	if (!pt_hits(x, y, w, h))
		return;
	pt_fill(x, y, w, h, paper);
	pt_text(x + (w - 8 * dk_len(s)) / 2, y + (h - 11) / 2, s, 2, ink);
}

void pt_pic(int x, int y, int w, int h, const unsigned char *p)
{
	int r, i;

	if (!pt_hits(x, y, w, h))
		return;
	for (r = 0; r < h; r++) {
		if (y + r < py0 || y + r >= py0 + ph)
			continue;
		for (i = 0; i < w; i++) {
			int c = p[r * w + i], at = x + i - px0;

			if (c && at >= 0 && at < pw)
				piece[(y + r - py0) * pw + at] = c;
		}
	}
}

void pt_paint(int x, int y, int w, int h, void (*draw)(void))
{
	int x1 = x + w, y1 = y + h, tw, th;

	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > DK_W) x1 = DK_W;
	if (y1 > DK_LOWER_H) y1 = DK_LOWER_H;
	if (x >= x1 || y >= y1)
		return;
	dk_screen(DK_LOWER);
	tw = x1 - x > 128 ? 128 : x1 - x;
	th = DK_BLIT_MAX / tw;
	for (py0 = y; py0 < y1; py0 += th) {
		ph = y1 - py0 < th ? y1 - py0 : th;
		for (px0 = x; px0 < x1; px0 += tw) {
			pw = x1 - px0 < tw ? x1 - px0 : tw;
			draw();
			dk_blit(px0, py0, pw, ph, piece);
		}
	}
}

const char *pt_home(const char *name, char *b)
{
	if (access("/home/", W_OK))
		return NULL;
	dk_cat(dk_cat(b, "/home/"), name);
	return b;
}

int pt_save(const char *name, const char *text, int n)
{
	char b[40];
	const char *path = pt_home(name, b);
	int fd = path ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644) : -1, ok;

	if (fd < 0)
		return 0;
	ok = write(fd, text, n) == n;
	close(fd);
	return ok;
}

int pt_load(const char *name, char *text, int size)
{
	char b[40];
	const char *path = pt_home(name, b);

	return path ? dk_read(path, text, size) : -1;
}
