// SPDX-License-Identifier: GPL-2.0-only
/*
 * calctest: the calculator, on the build machine: sums with known answers,
 * its numbers against printf's, and keys at random.
 */
#include <math.h>
#include "fakedesk.h"
#define main app_main
#include "../touch/calc.c"
#undef main

static const struct { const char *keys, *want; } sums[] = {
	{ "12+3=", "15" }, { "2+3*4=", "20" }, { ".1+.2=", "0.3" },
	{ ".1+.2-.3=", "0" }, { "1/3=*3=", "1" }, { "7-10=", "-3" },
	{ "5+*3=", "15" }, { "5+=", "10" }, { "5N+2=", "-3" }, { "5+2N=", "3" },
	{ "123<<4=", "14" }, { "1/0=", "Can't divide by 0" }, { "1/0=7", "7" },
	{ "1/0=+2=", "2" }, { "1.5.2=", "1.52" }, { "0005=", "5" }, { "00.05", "0.05" },
	{ "99999*99999=", "9999800001" }, { "9999999999+1=", "1e+10" },
	{ "1/8=", "0.125" }, { "2/3=", "0.6666666667" }, { "1/100000=", "0.00001" }, { "1/1000000=", "1e-6" },
	{ "3=4", "4" }, { "3+4=5", "5" }, { "6*7=+1=", "43" }, { "8N<", "0" },
	{ "1234567890123456", "123456789012345" }, { "9/3=C", "0" },
	{ "100*1.1=", "110" }, { "4.35*100=", "435" }, { "3+4==", "7" },
};

int dk_wait(struct dk_event *e, int ms)
{
	static int shown, k;
	static const int pad[] = { DK_K_UP, DK_K_DOWN, DK_K_LEFT, DK_K_RIGHT, DK_K_A, DK_K_B, DK_K_START };

	(void)ms;
	if (!shown) {
		shown = 1;
		*e = (struct dk_event){ DK_EV_SHOW, 1, 0, 0, 0 };
		return 1;
	}
	check_drawn(draw, DK_W);
	if (q_at == q_n) {
		if (k == 12)
			picture("play");
		if (++k == 20000) {
			*e = (struct dk_event){ DK_EV_QUIT, 0, 0, 0, 0 };
			return 1;
		}
		steps = k;
		if (k <= 12)			/* 12.5 x 8 = - 3 */
			put_tap(key_x(strchr(keys, "12.5*8=-3/7="[k - 1]) - keys) + 30,
				key_y(strchr(keys, "12.5*8=-3/7="[k - 1]) - keys) + 10);
		else if (dk_rand() % 4)
			put_tap(dk_rand() % DK_W, dk_rand() % DK_LOWER_H);
		else
			put_key(pad[dk_rand() % 7]);
	}
	*e = queue[q_at++];
	return 1;
}

int main(int argc, char **argv)
{
	unsigned int i;
	char a[40], b[40];

	prefix = argc > 1 ? argv[1] : NULL;
	for (i = 0; i < sizeof(sums) / sizeof(sums[0]); i++) {
		clear();
		for (const char *k = sums[i].keys; *k; k++)
			press(*k);
		if (strcmp(shown, sums[i].want)) {
			fprintf(stderr, "%s gives %s, not %s\n", sums[i].keys, shown, sums[i].want);
			die("a sum is wrong");
		}
	}
	for (i = 0; i < 200000; i++) {		/* numbers of every size */
		double v = ((int)dk_rand() / 7.0) * pow(10, (int)(dk_rand() % 60) - 35), w, x;

		if (i % 4 == 0)
			v = (int)(dk_rand() % 2000000) - 1000000;
		if (i % 4 == 1)
			v = ((int)(dk_rand() % 2000000) - 1000000) / 1000.0;
		format(v, a);
		if (strlen(a) > SHOW)
			die("a number too long");
		w = strtod(a, NULL);
		snprintf(b, sizeof(b), "%.10g", v);
		x = strtod(b, NULL);
		if (fabs(w - x) > fabs(x) * 1.1e-9 || (i % 4 < 2 && w != x)) {
			fprintf(stderr, "%s, not %s\n", a, b);
			die("a number is shown wrong");
		}
	}
	clear();
	ntape = 0;
	app_main();
	printf("calctest: %d sums, 200000 numbers, %d keys: all as it should be\n",
	       (int)(sizeof(sums) / sizeof(sums[0])), steps);
	return 0;
}
