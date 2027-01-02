// SPDX-License-Identifier: GPL-2.0-only
/*
 * facetstest: Facets played on the build machine. Every frame of its slides
 * and falls is checked against drawing it all afresh; at rest the board must
 * be full, have no three in a row, and have a move to make.
 */
#include "fakedesk.h"
#define main app_main
#include "../touch/facets.c"
#undef main

static signed char before[N][N];
static int swaps, backs, chains, shuffles, want_a = -1, want_b, want_ok;
static long score0;

static int three(signed char b[N][N])	/* a run of three, found plainly */
{
	for (int i = 0; i < N * N; i++) {
		int r = i / N, c = i % N;

		if ((c < N - 2 && b[r][c] == b[r][c + 1] && b[r][c] == b[r][c + 2]) ||
		    (r < N - 2 && b[r][c] == b[r + 1][c] && b[r][c] == b[r + 2][c]))
			return 1;
	}
	return 0;
}

static void at_rest(void)
{
	int i, a, b;

	for (i = 0; i < N * N; i++)
		if (board[i / N][i % N] < 0 || board[i / N][i % N] >= KINDS || matched[i / N][i % N])
			die("a hole in the board");
	if (three(board))
		die("a line left on the board");
	if (!find_move(&a, &b))
		die("no move left");
	if (want_a < 0)
		return;
	if (!want_ok) {
		backs++;
		if (memcmp(before, board, sizeof(board)) || score != score0)
			die("a swap that makes no line wasn't undone");
	} else {
		swaps++;
		if (score < score0 + 30 || score % 10 || best < score)
			die("the score is wrong");
		chains += chain > 1;
		shuffles += *note != 0;
	}
	want_a = -1;
}

static void check_saved(void)
{
	signed char b[N][N];
	long s = score, t = best;
	int n = save_text(text);

	text[n] = 0;
	memcpy(b, board, sizeof(b));
	if (n >= (int)sizeof(text) || !load_text(text) || memcmp(b, board, sizeof(b)) ||
	    s != score || t != best)
		die("the saved game read back differently");
	text[n - 9] = 0;
	if (load_text(text) || load_text("facets1 1 2\nAAAAAAAA"))
		die("a damaged saved game was taken");
	memcpy(board, b, sizeof(b));
	memset(matched, 0, sizeof(matched));
	score = s;
	best = t;
}

static void swap_with(int a, int b)	/* by the stylus or the D-pad */
{
	int ax = BX + a % N * CELL + 10, ay = a / N * CELL + 10;
	int bx = BX + b % N * CELL + 10, by = b / N * CELL + 10;
	signed char t[N][N];

	memcpy(t, board, sizeof(t));
	t[a / N][a % N] = board[b / N][b % N];
	t[b / N][b % N] = board[a / N][a % N];
	memcpy(before, board, sizeof(board));
	score0 = score;
	want_a = a;
	want_b = b;
	want_ok = three(t);
	put_key(DK_K_B);			/* nothing picked up */
	switch (dk_rand() % 3) {
	case 0:
		put_drag(ax, ay, bx, by);
		break;
	case 1:
		put_tap(ax, ay);
		put_tap(bx, by);
		break;
	default:
		if (!cur_on)
			put_key(DK_K_A);
		for (int c = cur; c % N != a % N; c = c / N * N + (c + 1) % N)
			put_key(DK_K_RIGHT);
		for (int r = cur / N; r != a / N; r = (r + 1) % N)
			put_key(DK_K_DOWN);
		put_key(DK_K_A);
		put_key(b == a + 1 ? DK_K_RIGHT : b == a - 1 ? DK_K_LEFT :
			b > a ? DK_K_DOWN : DK_K_UP);
	}
}

int dk_wait(struct dk_event *e, int ms)
{
	static int shown, vanished, fell;
	int a, b, r;

	if (!shown) {
		shown = 1;
		*e = (struct dk_event){ DK_EV_SHOW, 1, 0, 0, 0 };
		return 1;
	}
	if (in_front)
		check_drawn(draw, DK_W);
	if (q_at < q_n) {
		*e = queue[q_at++];
		return 1;
	}
	if (phase != IDLE) {
		if (phase == VANISH && part > 4 && !vanished++)
			picture("vanish");
		if (phase == FALL && part > 20 && !fell++)
			picture("fall");
		if (dk_rand() % 200) {
			clock_ms += ms;
			return 0;
		}
		put(DK_EV_SHOW, 0, 0, 0, 0);	/* away in the middle of it */
		put(DK_EV_SHOW, 1, 0, 0, 0);
		*e = queue[q_at++];
		return 1;
	}
	at_rest();
	if (++steps == 30)
		picture("play");
	if (steps % 100 == 0)
		check_saved();
	if (steps == 6000) {
		*e = (struct dk_event){ DK_EV_QUIT, 0, 0, 0, 0 };
		return 1;
	}
	r = dk_rand() % 20;
	if (r < 12 && find_move(&a, &b)) {
		swap_with(a, b);
	} else if (r < 16) {			/* any two side by side */
		a = dk_rand() % (N * N);
		b = dk_rand() & 1 ? (a % N ? a - 1 : a + 1) : a / N ? a - N : a + N;
		swap_with(a, b);
	} else if (r == 16) {
		put_key(DK_K_X);
	} else if (r == 17) {
		put_tap(PX + 10, 40);
	} else if (r == 18) {			/* NEW, sometimes for good */
		put_tap(PX + 10, 10);
		put_tap(dk_rand() & 1 ? PX + 10 : 20, 10);
	} else {
		put_tap(dk_rand() % DK_W, 60 + dk_rand() % (DK_LOWER_H - 60));
	}
	*e = queue[q_at++];
	return 1;
}

int main(int argc, char **argv)
{
	prefix = argc > 1 ? argv[1] : NULL;
	app_main();
	if (!chains || !backs || !swaps)
		die("the test didn't play enough");
	printf("facetstest: %d swaps, %d with chains, %d undone, %d shuffles: all as it should be\n",
	       swaps, chains, backs, shuffles);
	return 0;
}
