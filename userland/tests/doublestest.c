// SPDX-License-Identifier: GPL-2.0-only
/*
 * doublestest: Doubles played on the build machine with made-up strokes and
 * buttons. Each move is checked against a second, plainer way to work it
 * out, and the touch screen against drawing it all afresh, mid-slide too.
 */
#include "fakedesk.h"
#define main app_main
#include "../touch/doubles.c"
#undef main

static int before[N][N], games, moves, biggest;
static long score0;

/* turn the board a quarter, so every direction is "left" */
static void quarter(int b[N][N])
{
	int t[N][N], r, c;

	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			t[r][c] = b[c][N - 1 - r];
	memcpy(b, t, sizeof(t));
}

static long plain_left(int b[N][N])
{
	long won = 0;

	for (int r = 0; r < N; r++) {
		for (int pass = 0; pass < N; pass++)
			for (int c = 0; c + 1 < N; c++)
				if (!b[r][c])
					b[r][c] = b[r][c + 1], b[r][c + 1] = 0;
		for (int c = 0; c + 1 < N; c++)
			if (b[r][c] && b[r][c] == b[r][c + 1]) {
				won += b[r][c] *= 2;
				for (int k = c + 1; k < N; k++)
					b[r][k] = k + 1 < N ? b[r][k + 1] : 0;
			}
	}
	return won;
}

static long plain(int b[N][N], int dir)
{
	static const int turns[] = { 0, 2, 1, 3 };	/* LEFT RIGHT UP DOWN */
	long won;
	int i;

	for (i = 0; i < turns[dir]; i++)
		quarter(b);
	won = plain_left(b);
	for (; i < 4; i++)
		quarter(b);
	return won;
}

static void check_move(int dir)
{
	int want[N][N], diff = 0, i;
	long won;

	memcpy(want, before, sizeof(want));
	won = plain(want, dir);
	if (score != score0 + won)
		die("the score is wrong");
	if (!memcmp(want, before, sizeof(want))) {
		if (memcmp(board, before, sizeof(board)))
			die("a move that does nothing did something");
		return;
	}
	moves++;
	for (i = 0; i < N * N; i++)
		if (board[i / N][i % N] != want[i / N][i % N]) {
			if (want[i / N][i % N] || i != new_at ||
			    (board[i / N][i % N] != 2 && board[i / N][i % N] != 4))
				die("the tiles went wrong");
			diff++;
		}
	if (diff != 1)
		die("not one new tile");
}

static void check_saved(void)
{
	int b[N][N], n;
	long s = score, t = best;

	memcpy(b, board, sizeof(b));
	n = save_text(text);
	text[n] = 0;
	if (n >= (int)sizeof(text) || !load_text(text) || memcmp(b, board, sizeof(b)) ||
	    s != score || t != best)
		die("the saved game read back differently");
	text[n - 3] = 0;
	text[n / 2] = 0;
	if (load_text(text) || load_text("doubles1 5 9\n3 0 0 0") || load_text(""))
		die("a damaged saved game was taken");
	memcpy(board, b, sizeof(b));
	score = s;
	best = t;
}

static int want_dir = -1;

int dk_wait(struct dk_event *e, int ms)
{
	static int shown;
	int i;

	if (!shown) {
		shown = 1;
		*e = (struct dk_event){ DK_EV_SHOW, 1, 0, 0, 0 };
		return 1;
	}
	if (in_front)
		check_drawn(draw, part < 16 ? PX : DK_W);
	if (q_at < q_n) {
		*e = queue[q_at++];
		return 1;
	}
	if (ms > 0 && dk_rand() % 8) {		/* let it slide; or cut it short */
		clock_ms += ms;
		return 0;
	}
	if (want_dir >= 0)
		check_move(want_dir);
	want_dir = -1;
	if (++steps == 150)
		picture("play");
	if (part == 16) {
		int any = 0;

		for (i = 0; i < 4; i++) {
			int t[N][N];

			memcpy(t, board, sizeof(t));
			plain(t, i);
			any |= memcmp(t, board, sizeof(t)) != 0;
		}
		if (over != !any)
			die("the end of the game is wrong");
		for (i = 0; i < N * N; i++)
			if (board[i / N][i % N] > biggest)
				biggest = board[i / N][i % N];
		if (over) {
			check_saved();
			if (!games)
				picture("over");
			if (++games == 200) {
				*e = (struct dk_event){ DK_EV_QUIT, 0, 0, 0, 0 };
				return 1;
			}
			over = 1;
			put_tap(PX + 20, 10);
			*e = queue[q_at++];
			return 1;
		}
	}
	memcpy(before, board, sizeof(board));
	score0 = score;
	i = dk_rand() % 100;
	if (i < 2) {
		put(DK_EV_SHOW, 0, 0, 0, 0);
		put(DK_EV_SHOW, 1, 0, 0, 0);
	} else if (i < 4) {			/* NEW once, and a change of mind */
		put_tap(PX + 20, 10);
		put_key(DK_K_B);
	} else {
		want_dir = dk_rand() % 10 < 9 ? (dk_rand() % 2 ? LEFT : DOWN) : (int)(dk_rand() % 4);
		if (i < 50)
			put_key(want_dir == LEFT ? DK_K_LEFT : want_dir == RIGHT ? DK_K_RIGHT :
				want_dir == UP ? DK_K_UP : DK_K_DOWN);
		else
			put_drag(80, 80, 80 + (want_dir == LEFT ? -50 : want_dir == RIGHT ? 50 : 9),
				 80 + (want_dir == UP ? -50 : want_dir == DOWN ? 50 : 9));
	}
	*e = queue[q_at++];
	return 1;
}

int main(int argc, char **argv)
{
	prefix = argc > 1 ? argv[1] : NULL;
	app_main();
	printf("doublestest: %d games, %d moves, biggest tile %d: all as it should be\n",
	       games, moves, biggest);
	return 0;
}
