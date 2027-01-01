// SPDX-License-Identifier: GPL-2.0-only
/*
 * libdesk: the app side of desk's protocol (see desk.h). No stdio, no
 * malloc: one 2 KB command buffer and one event buffer.
 */
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include "desk.h"

static unsigned char out[2048];
static int used;
static int screen_h = DK_H;		/* of the screen being drawn on */
static unsigned char in[8 * sizeof(struct dk_event)];
static int have;
static unsigned int seed;

static void put16(unsigned char *p, int v)
{
	p[0] = v;
	p[1] = v >> 8;
}

void dk_flush(void)
{
	int done = 0;

	while (done < used) {
		int n = write(DK_DRAW_FD, out + done, used - done);

		if (n <= 0)
			break;			/* desk is gone: dk_wait says so */
		done += n;
	}
	used = 0;
}

static unsigned char *room(int n)
{
	unsigned char *p;

	if (used + n > (int)sizeof(out))
		dk_flush();
	p = out + used;
	used += n;
	return p;
}

static int clip(int *x, int *y, int *w, int *h)
{
	if (*x < 0) { *w += *x; *x = 0; }
	if (*y < 0) { *h += *y; *y = 0; }
	if (*x + *w > DK_W) *w = DK_W - *x;
	if (*y + *h > screen_h) *h = screen_h - *y;
	return *w > 0 && *h > 0;
}

void dk_fill(int x, int y, int w, int h, int c)
{
	unsigned char *p;

	if (!clip(&x, &y, &w, &h))
		return;
	p = room(10);
	p[0] = DK_OP_FILL;
	put16(p + 1, x);
	put16(p + 3, y);
	put16(p + 5, w);
	put16(p + 7, h);
	p[9] = c;
}

static void text(int op, int cw, int x, int y, const char *s, int fg, int bg)
{
	int n = dk_len(s);
	unsigned char *p;

	while (n > 0) {
		int k = n > 64 ? 64 : n, i;

		p = room(8 + k);
		p[0] = op;
		put16(p + 1, x);
		put16(p + 3, y);
		p[5] = fg;
		p[6] = bg;
		p[7] = k;
		for (i = 0; i < k; i++)
			p[8 + i] = s[i];
		s += k;
		n -= k;
		x += cw * k;
	}
}

void dk_text(int x, int y, const char *s, int fg, int bg)
{
	text(DK_OP_TEXT, 4, x, y, s, fg, bg);
}

void dk_text2(int x, int y, const char *s, int fg, int bg)
{
	text(DK_OP_TEXT2, 8, x, y, s, fg, bg);
}

void dk_blit(int x, int y, int w, int h, const unsigned char *px)
{
	unsigned char *p;
	int i;

	if (w <= 0 || h <= 0 || w * h > DK_BLIT_MAX)
		return;
	p = room(9 + w * h);
	p[0] = DK_OP_BLIT;
	put16(p + 1, x);
	put16(p + 3, y);
	put16(p + 5, w);
	put16(p + 7, h);
	for (i = 0; i < w * h; i++)
		p[9 + i] = px[i];
}

void dk_title(const char *s)
{
	int n = dk_len(s), i;
	unsigned char *p;

	if (n > 7)
		n = 7;
	p = room(2 + n);
	p[0] = DK_OP_TITLE;
	p[1] = n;
	for (i = 0; i < n; i++)
		p[2 + i] = s[i];
}

void dk_input(int mode)
{
	unsigned char *p = room(2);

	p[0] = DK_OP_INPUT;
	p[1] = mode;
}

void dk_screen(int screen)
{
	unsigned char *p = room(2);

	p[0] = DK_OP_SCREEN;
	p[1] = screen;
	screen_h = screen == DK_LOWER ? DK_LOWER_H : DK_H;
}

int dk_wait(struct dk_event *e, int ms)
{
	return dk_wait_fd(e, ms, -1);
}

int dk_wait_fd(struct dk_event *e, int ms, int fd)
{
	struct pollfd pfd[2] = { { DK_EVENTS_FD, POLLIN, 0 }, { fd, POLLIN, 0 } };
	unsigned int until = dk_ms() + ms;

	dk_flush();
	for (;;) {
		if (have >= (int)sizeof(*e)) {
			unsigned char *d = (unsigned char *)e;
			int i;

			for (i = 0; i < (int)sizeof(*e); i++)
				d[i] = in[i];
			for (i = sizeof(*e); i < have; i++)
				in[i - sizeof(*e)] = in[i];
			have -= sizeof(*e);
			return 1;
		}
		if (poll(pfd, fd >= 0 ? 2 : 1, ms) == 0)
			return 0;
		if (fd >= 0 && pfd[1].revents)
			return 2;
		if (pfd[0].revents & POLLIN) {
			int n = read(DK_EVENTS_FD, in + have, sizeof(in) - have);

			if (n <= 0)
				return -1;
			have += n;
		} else if (pfd[0].revents) {
			return -1;		/* hung up: desk is gone */
		}
		if (ms >= 0) {
			int left = (int)(until - dk_ms());

			ms = left > 0 ? left : 0;
		}
	}
}

int dk_init(const char *title)
{
	if (fcntl(DK_EVENTS_FD, F_GETFD) < 0 || fcntl(DK_DRAW_FD, F_GETFD) < 0) {
		static const char msg[] = "this is a desk app: start it from desk\n";

		write(2, msg, sizeof(msg) - 1);
		return -1;
	}
	signal(SIGPIPE, SIG_IGN);
	seed = dk_ms() * 2654435761u;
	if (title)
		dk_title(title);
	return 0;
}

/* ---- helpers ---- */

unsigned int dk_ms(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

unsigned int dk_rand(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed;
}

int dk_read(const char *path, char *buf, int size)
{
	int fd = open(path, O_RDONLY), n = 0, r;

	if (fd < 0) {
		buf[0] = 0;
		return -1;
	}
	while (n < size - 1 && (r = read(fd, buf + n, size - 1 - n)) > 0)
		n += r;
	close(fd);
	buf[n] = 0;
	return n;
}

long dk_num(const char **p)
{
	const char *s = *p;
	long v = 0;

	while (*s && (*s < '0' || *s > '9'))
		s++;
	while (*s >= '0' && *s <= '9')
		v = v * 10 + *s++ - '0';
	*p = s;
	return v;
}

char *dk_fmt(char *out, long v, int width)
{
	char tmp[12];
	int n = 0, neg = v < 0;
	unsigned long u = neg ? -v : v;

	do {
		tmp[n++] = '0' + u % 10;
		u /= 10;
	} while (u);
	if (neg)
		tmp[n++] = '-';
	while (width-- > n)
		*out++ = ' ';
	while (n)
		*out++ = tmp[--n];
	*out = 0;
	return out;
}

char *dk_cat(char *out, const char *s)
{
	while (*s)
		*out++ = *s++;
	*out = 0;
	return out;
}

int dk_len(const char *s)
{
	int n = 0;

	while (s[n])
		n++;
	return n;
}
