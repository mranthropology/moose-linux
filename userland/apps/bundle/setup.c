// SPDX-License-Identifier: GPL-2.0-only
/*
 * setup: settings. For now, the date and time: shows the clock, and sets
 * both the system time and the DS's real-time clock (/dev/rtc0, kept by
 * the ARM7) so the time survives a reboot.
 *
 * D-pad (or the keyboard's arrow keys): left and right choose a field, up
 * and down change it. A or RET sets the clock; B or DEL undoes the edit.
 * The clock holds local time; no time zone is configured.
 */
#include <fcntl.h>
#include <linux/rtc.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "../../sdk/desk.h"

#define BG		DK_BLACK
#define BAR		DK_GREY(3)
#define LABEL		DK_GREY(20)
#define DIGIT		DK_WHITE
#define CHOSEN		DK_YELLOW
#define SCALE		5		/* big digits: 3x5 font, 5x */

enum { YEAR, MONTH, DAY, HOUR, MIN, FIELDS };

static int v[FIELDS], sec, field, editing;
static char status[64];

/* ---- calendar arithmetic (days since 1970-01-01; H. Hinnant's) ---- */

static long days_from_civil(int y, int m, int d)
{
	long era, yoe, doy;

	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = y - era * 400;
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static void civil_from_days(long z, int *y, int *m, int *d)
{
	long era, doe, yoe, doy, mp;

	z += 719468;
	era = (z >= 0 ? z : z - 146096) / 146097;
	doe = z - era * 146097;
	yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	mp = (5 * doy + 2) / 153;
	*d = doy - (153 * mp + 2) / 5 + 1;
	*m = mp < 10 ? mp + 3 : mp - 9;
	*y = yoe + era * 400 + (*m <= 2);
}

static int month_days(int y, int m)
{
	static const unsigned char n[12] = { 31, 28, 31, 30, 31, 30,
					     31, 31, 30, 31, 30, 31 };

	return n[m - 1] + (m == 2 && y % 4 == 0 && (y % 100 || y % 400 == 0));
}

static void read_clock(void)
{
	struct timespec t;
	long s;

	clock_gettime(CLOCK_REALTIME, &t);
	s = t.tv_sec;
	civil_from_days(s / 86400, &v[YEAR], &v[MONTH], &v[DAY]);
	v[HOUR] = s % 86400 / 3600;
	v[MIN] = s % 3600 / 60;
	sec = s % 60;
}

static void set_clock(void)
{
	long days = days_from_civil(v[YEAR], v[MONTH], v[DAY]);
	struct timespec t = { days * 86400 + v[HOUR] * 3600 + v[MIN] * 60, 0 };
	struct rtc_time rt = {
		.tm_sec = 0, .tm_min = v[MIN], .tm_hour = v[HOUR],
		.tm_mday = v[DAY], .tm_mon = v[MONTH] - 1,
		.tm_year = v[YEAR] - 1900, .tm_wday = (days + 4) % 7,
	};
	int fd;

	if (clock_settime(CLOCK_REALTIME, &t)) {
		dk_cat(status, "Couldn't set the system time.");
		return;
	}
	fd = open("/dev/rtc0", O_RDONLY);
	if (fd < 0) {
		dk_cat(status, "System time set; no clock chip (/dev/rtc0).");
		return;
	}
	if (ioctl(fd, RTC_SET_TIME, &rt))
		dk_cat(status, "System time set; the clock chip refused it.");
	else
		dk_cat(status, "Clock set. It keeps time while switched off.");
	close(fd);
}

/* ---- drawing ---- */

/* 3x5 digits, '-' and ':', one row per 3 bits */
static const unsigned char font[12][5] = {
	{ 7, 5, 5, 5, 7 }, { 2, 6, 2, 2, 7 }, { 7, 1, 7, 4, 7 },
	{ 7, 1, 3, 1, 7 }, { 5, 5, 7, 1, 1 }, { 7, 4, 7, 1, 7 },
	{ 7, 4, 7, 5, 7 }, { 7, 1, 1, 2, 2 }, { 7, 5, 7, 5, 7 },
	{ 7, 5, 7, 1, 7 }, { 0, 0, 7, 0, 0 }, { 0, 2, 0, 2, 0 },
};

static void big(int x, int y, const char *s, int colour)
{
	for (; *s; s++, x += 4 * SCALE) {
		int g = *s == '-' ? 10 : *s == ':' ? 11 : *s - '0', r, c;

		dk_fill(x, y, 3 * SCALE, 5 * SCALE, BG);
		for (r = 0; r < 5; r++)
			for (c = 0; c < 3; c++)
				if (font[g][r] & (4 >> c))
					dk_fill(x + c * SCALE, y + r * SCALE,
						SCALE, SCALE, colour);
	}
}

static char *two(char *o, int n)
{
	*o++ = '0' + n / 10 % 10;
	*o++ = '0' + n % 10;
	*o = 0;
	return o;
}

/* field f drawn at character position pos of a big line */
static void big_field(int x, int y, int pos, int f, const char *s)
{
	int w = dk_len(s) * 4 * SCALE - SCALE;

	big(x + pos * 4 * SCALE, y, s, field == f ? CHOSEN : DIGIT);
	dk_fill(x + pos * 4 * SCALE, y + 6 * SCALE, w, 2,
		field == f ? CHOSEN : BG);
}

#define DATE_X	28
#define DATE_Y	54
#define TIME_X	78
#define TIME_Y	102

static void draw(void)
{
	char line[64], *o, n[8];

	dk_fill(0, 0, DK_W, 18, BAR);
	dk_text(4, 6, "Settings", DK_WHITE, BAR);
	dk_text(DK_W - 4 - 4 * 13, 6, "date and time", LABEL, BAR);

	o = dk_fmt(line, v[YEAR], 4);
	*o++ = '-';
	o = two(o, v[MONTH]);
	*o++ = '-';
	o = two(o, v[DAY]);
	*o++ = ' ';
	o = two(o, v[HOUR]);
	*o++ = ':';
	o = two(o, v[MIN]);
	*o++ = ':';
	o = two(o, editing ? 0 : sec);
	dk_cat(o, editing ? "   editing" : "   (UTC: no time zone set)");
	dk_fill(0, 24, DK_W, 6, BG);
	dk_text(8, 24, line, LABEL, BG);

	dk_fmt(n, v[YEAR], 4);
	big_field(DATE_X, DATE_Y, 0, YEAR, n);
	big(DATE_X + 4 * 4 * SCALE, DATE_Y, "-", DIGIT);
	big_field(DATE_X, DATE_Y, 5, MONTH, (two(n, v[MONTH]), n));
	big(DATE_X + 7 * 4 * SCALE, DATE_Y, "-", DIGIT);
	big_field(DATE_X, DATE_Y, 8, DAY, (two(n, v[DAY]), n));
	big_field(TIME_X, TIME_Y, 0, HOUR, (two(n, v[HOUR]), n));
	big(TIME_X + 2 * 4 * SCALE, TIME_Y, ":", DIGIT);
	big_field(TIME_X, TIME_Y, 3, MIN, (two(n, v[MIN]), n));

	dk_fill(0, 144, DK_W, 48, BG);
	dk_text(8, 150, "D-pad left/right: choose   up/down: change", LABEL, BG);
	dk_text(8, 156, "A or RET: set the clock    B or DEL: undo", LABEL, BG);
	dk_text(8, 174, status, DK_YELLOW, BG);
}

static void change(int by)
{
	static const int lo[FIELDS] = { 2000, 1, 1, 0, 0 };
	int hi[FIELDS] = { 2099, 12, month_days(v[YEAR], v[MONTH]), 23, 59 };
	int span = hi[field] - lo[field] + 1;

	v[field] = lo[field] + (v[field] - lo[field] + by + span) % span;
	if (v[DAY] > month_days(v[YEAR], v[MONTH]))
		v[DAY] = month_days(v[YEAR], v[MONTH]);
	editing = 1;
	status[0] = 0;
}

int setup_main(void)
{
	struct dk_event e;
	unsigned int next;

	if (dk_init("setup"))
		return 1;
	dk_fill(0, 0, DK_W, DK_H, BG);
	read_clock();
	draw();
	next = dk_ms() + 1000;
	for (;;) {
		int left = (int)(next - dk_ms()), r;

		r = dk_wait(&e, left > 0 ? left : 0);
		if (r < 0 || (r && e.type == DK_EV_QUIT))
			return 0;
		if (r == 0) {
			if (!editing)
				read_clock();
			draw();
			next += 1000;
			continue;
		}
		if (e.type != DK_EV_KEY || !e.down)
			continue;
		switch (e.code) {
		case DK_K_LEFT:	 field = (field + FIELDS - 1) % FIELDS; break;
		case DK_K_RIGHT: field = (field + 1) % FIELDS; break;
		case DK_K_UP:	 change(1); break;
		case DK_K_DOWN:	 change(-1); break;
		case DK_K_A: case '\r':
			status[0] = 0;
			set_clock();
			editing = 0;
			read_clock();
			break;
		case DK_K_B: case 0x7f:
			editing = 0;
			status[0] = 0;
			read_clock();
			break;
		default:
			continue;
		}
		draw();
	}
}
