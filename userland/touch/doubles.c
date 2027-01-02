// SPDX-License-Identifier: GPL-2.0-only
/*
 * doubles: slide the tiles; two that meet with the same number become one,
 * doubled. For desk, on the touch screen. After Nugget Linux's Doubles
 * (GPL-2.0, github.com/ActionRetro/nugget-linux), made again for the DS.
 *
 *   Stylus   a stroke across the board, the way the tiles should go
 *   D-pad    the same      Start twice, or NEW twice: a new game
 *
 * The game and the best score are kept in /home/doubles.sav.
 */
#include <string.h>
#include <time.h>

#include "../sdk/paint.h"

#define N	4
#define CELL	38
#define GAP	3
#define STEP	(CELL + GAP)
#define BX	3
#define SIZE	(N * STEP + GAP)	/* 167 */
#define PX	(BX + SIZE + 8)		/* the panel beside it */
#define PW	(DK_W - PX - 4)
#define SLIDE_MS 110

enum { LEFT, RIGHT, UP, DOWN };

static int board[N][N], over, sure, changed;
static int new_at;			/* the newest tile, or -1 */
static long score, best;

/* the last move: where each tile came from and went, for the slide */
static struct { signed char fr, fc, tr, tc; int v; } mv[N * N];
static int nmv, lanes, sideways;	/* lanes: rows or columns that changed */
static int part = 16;			/* of the slide, in 16ths: 16, done */
static unsigned int slide_t0;

/* ---- the rules ---- */

static unsigned int rnd(void)
{
	return dk_rand() >> 7;
}

static void add_tile(void)
{
	int i, n = 0, k;

	new_at = -1;
	for (i = 0; i < N * N; i++)
		n += !board[i / N][i % N];
	if (!n)
		return;
	k = rnd() % n;
	for (i = 0; i < N * N; i++)
		if (!board[i / N][i % N] && !k--)
			break;
	board[i / N][i % N] = rnd() % 10 ? 2 : 4;
	new_at = i;
}

static int *at(int dir, int line, int k, int *r, int *c)
{
	if (dir == RIGHT || dir == DOWN)
		k = N - 1 - k;
	*r = dir <= RIGHT ? line : k;
	*c = dir <= RIGHT ? k : line;
	return &board[*r][*c];
}

/* slide everything dir; 0 if nothing could */
static int move(int dir)
{
	int line, k, r, c;

	nmv = lanes = 0;
	sideways = dir <= RIGHT;
	for (line = 0; line < N; line++) {
		int out[N] = { 0 }, joined[N] = { 0 }, n = 0;

		for (k = 0; k < N; k++) {
			int v = *at(dir, line, k, &r, &c);

			if (!v)
				continue;
			mv[nmv].fr = r;
			mv[nmv].fc = c;
			mv[nmv].v = v;
			if (n && out[n - 1] == v && !joined[n - 1]) {
				out[n - 1] = 2 * v;
				joined[n - 1] = 1;
				score += 2 * v;
			} else {
				out[n++] = v;
			}
			at(dir, line, n - 1, &r, &c);
			mv[nmv].tr = r;
			mv[nmv].tc = c;
			nmv++;
		}
		for (k = 0; k < N; k++) {
			int *p = at(dir, line, k, &r, &c);

			if (*p != out[k])
				lanes |= 1 << line;
			*p = out[k];
		}
	}
	if (score > best)
		best = score;
	return lanes != 0;
}

static int can_move(void)
{
	int r, c;

	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			if (!board[r][c] ||
			    (c + 1 < N && board[r][c] == board[r][c + 1]) ||
			    (r + 1 < N && board[r][c] == board[r + 1][c]))
				return 1;
	return 0;
}

static void new_game(void)
{
	memset(board, 0, sizeof(board));
	score = over = sure = 0;
	add_tile();
	add_tile();
	new_at = -1;
	part = 16;
	changed = 1;
}

/* ---- the saved game: "doubles1", score, best, the 16 numbers ---- */

static char text[160];
#define FILE_NAME	"doubles.sav"
#define MAGIC		"doubles1 "

static int save_text(char *b)
{
	char *o = dk_fmt(dk_cat(b, MAGIC), score, 0);
	int i;

	*o++ = ' ';
	o = dk_fmt(o, best, 0);
	for (i = 0; i < N * N; i++) {
		*o++ = i % N ? ' ' : '\n';
		o = dk_fmt(o, board[i / N][i % N], 0);
	}
	*o++ = '\n';
	return o - b;
}

static int load_text(const char *b)
{
	int i, tiles = 0;

	if (strncmp(b, MAGIC, sizeof(MAGIC) - 1))
		return 0;
	b += sizeof(MAGIC) - 1;
	score = dk_num(&b);
	best = dk_num(&b);
	for (i = 0; i < N * N; i++) {
		long v;

		while (*b == ' ' || *b == '\n')
			b++;
		if (*b < '0' || *b > '9')
			return 0;		/* cut short */
		v = dk_num(&b);
		if (v && (v < 2 || v > 131072 || v & (v - 1)))
			return 0;
		board[i / N][i % N] = v;
		tiles += v != 0;
	}
	if (score < 0 || best < score)
		best = score = score < 0 ? 0 : score;
	over = !can_move();
	new_at = -1;
	part = 16;
	return tiles > 0;
}

static void save(void)
{
	if (changed && pt_save(FILE_NAME, text, save_text(text)))
		changed = 0;
}

/* ---- drawing ---- */

#define C_BG	DK_GREY(3)
#define C_BOARD	DK_GREY(8)
#define C_EMPTY	DK_GREY(5)

static const unsigned char paper[] = {	/* 2, 4, 8 ... */
	DK_RGB(5, 5, 4), DK_RGB(5, 4, 3), DK_RGB(5, 3, 1), DK_RGB(5, 2, 1),
	DK_RGB(5, 1, 1), DK_RGB(4, 0, 0), DK_RGB(5, 5, 1), DK_RGB(4, 4, 0),
	DK_RGB(1, 4, 1), DK_RGB(0, 3, 2), DK_RGB(1, 3, 5), DK_RGB(1, 1, 4),
	DK_RGB(3, 1, 4), DK_RGB(2, 0, 3), DK_GREY(1), DK_GREY(1), DK_GREY(1),
};

static int log_of(int v)
{
	int k = 0;

	while (v > 2)
		v >>= 1, k++;
	return k;
}

static void tile(int x, int y, int v, int fresh)
{
	char s[12];
	int n, z, k = log_of(v);

	if (!pt_hits(x, y, CELL, CELL))
		return;
	pt_fill(x, y, CELL, CELL, paper[k]);
	if (fresh)
		pt_frame(x, y, CELL, CELL, 2, DK_WHITE);
	dk_fmt(s, v, 0);
	n = dk_len(s);
	z = n <= 2 ? 4 : n == 3 ? 3 : n <= 5 ? 2 : 1;
	if (n == 2)
		z = 3;
	pt_text(x + (CELL - (4 * n - 1) * z) / 2, y + (CELL - 5 * z) / 2, s, z,
		k < 3 || k == 6 || k == 7 ? DK_GREY(1) : DK_WHITE);
}

static int cell_x(int c) { return BX + GAP + c * STEP; }
static int cell_y(int r) { return GAP + r * STEP; }

static void number(int y, const char *what, long v)
{
	char s[12];

	pt_text(PX, y, what, 2, DK_GREY(14));
	dk_fmt(s, v, 0);
	pt_text(PX, y + 14, s, 2, DK_WHITE);
}

static void draw(void)
{
	int i;

	pt_fill(0, 0, DK_W, DK_LOWER_H, C_BG);
	pt_fill(BX, 0, SIZE, SIZE, C_BOARD);
	for (i = 0; i < N * N; i++)
		pt_fill(cell_x(i % N), cell_y(i / N), CELL, CELL, C_EMPTY);
	if (part < 16) {
		for (i = 0; i < nmv; i++)
			tile(cell_x(mv[i].fc) + (mv[i].tc - mv[i].fc) * STEP * part / 16,
			     cell_y(mv[i].fr) + (mv[i].tr - mv[i].fr) * STEP * part / 16,
			     mv[i].v, 0);
	} else {
		for (i = 0; i < N * N; i++)
			if (board[i / N][i % N])
				tile(cell_x(i % N), cell_y(i / N),
				     board[i / N][i % N], i == new_at);
	}
	pt_button(PX, 3, PW, 26, sure ? "SURE?" : "NEW",
		  sure ? DK_YELLOW : DK_GREY(8), sure ? DK_BLACK : DK_WHITE);
	number(42, "Score", score);
	number(80, "Best", best);
	if (over) {
		pt_text(PX, 124, "No moves", 2, DK_YELLOW);
		pt_text(PX, 138, "left", 2, DK_YELLOW);
	}
}

static int in_front;

static void paint_panel(void)
{
	if (in_front)
		pt_paint(PX, 0, DK_W - PX, DK_LOWER_H, draw);
}

static void paint_lanes(void)		/* only what the slide changes */
{
	int i, j;

	for (i = 0; i < N && in_front; i = j + 1) {
		for (j = i; j < N && lanes & 1 << j; j++)
			;
		if (j == i)
			continue;
		if (sideways)
			pt_paint(BX, cell_y(i), SIZE, (j - i) * STEP, draw);
		else
			pt_paint(cell_x(i), 0, (j - i) * STEP, SIZE, draw);
	}
}

static void upper(void)
{
	static const char *const help[] = {
		"Stroke across the board, or press the D-pad: every tile",
		"slides that way. Two the same that meet become one,",
		"doubled. How far past 2048 can you get?",
		"",
		"NEW or Start, twice: a new game",
	};
	unsigned int i;

	dk_screen(DK_UPPER);
	dk_fill(0, 0, DK_W, DK_H, C_BG);
	dk_text2(100, 30, "Doubles", DK_YELLOW, C_BG);
	for (i = 0; i < sizeof(help) / sizeof(help[0]); i++)
		dk_text(16, 100 + 12 * i, help[i], DK_GREY(18), C_BG);
}

/* ---- playing ---- */

static void settle(void)		/* the slide is over: the new tile */
{
	if (part >= 16)
		return;
	part = 16;
	over = !can_move();
	paint_lanes();
	if (in_front && new_at >= 0)
		pt_paint(cell_x(new_at % N), cell_y(new_at / N), CELL, CELL, draw);
	paint_panel();
}

static void set_sure(int on)
{
	if (sure == on)
		return;
	sure = on;
	paint_panel();
}

static void go(int dir)
{
	int old = new_at;

	settle();
	set_sure(0);
	if (!move(dir))
		return;
	add_tile();
	changed = 1;
	part = 0;
	slide_t0 = dk_ms();
	if (in_front && old >= 0)	/* its frame goes */
		pt_paint(cell_x(old % N), cell_y(old / N), CELL, CELL, draw);
}

static void ask_new(void)
{
	settle();
	if (!sure && !over) {
		set_sure(1);
		return;
	}
	new_game();
	if (in_front)
		pt_paint(0, 0, DK_W, DK_LOWER_H, draw);
}

static int down, used, down_x, down_y;

static void pen(int is_down, int x, int y)
{
	int dx = x - down_x, dy = y - down_y, ax = dx < 0 ? -dx : dx;
	int ay = dy < 0 ? -dy : dy;

	if (!is_down) {
		down = 0;
	} else if (!down) {
		down = 1;
		used = 0;
		down_x = x;
		down_y = y;
		if (x >= PX) {
			used = 1;
			if (y < 32)
				ask_new();
		}
	} else if (!used && (ax >= 20 || ay >= 20)) {
		used = 1;
		go(ax > ay ? dx < 0 ? LEFT : RIGHT : dy < 0 ? UP : DOWN);
	}
}

int main(void)
{
	struct dk_event e;

	if (dk_init("doubles"))
		return 1;
	if (pt_load(FILE_NAME, text, sizeof(text)) <= 0 || !load_text(text)) {
		best = 0;
		new_game();
	}
	dk_input(DK_BOTTOM);
	upper();
	for (;;) {
		int r = dk_wait(&e, part < 16 ? 12 : -1);

		if (r < 0 || (r && e.type == DK_EV_QUIT)) {
			save();
			return 0;
		}
		if (r && e.type == DK_EV_SHOW) {
			in_front = 0;
			settle();
			down = 0;
			in_front = e.down;
			if (in_front)
				pt_paint(0, 0, DK_W, DK_LOWER_H, draw);
			else
				save();
		} else if (r && e.type == DK_EV_TOUCH) {
			pen(e.down, e.x, e.y);
		} else if (r && e.type == DK_EV_KEY && e.down) {
			switch (e.code) {
			case DK_K_LEFT:	 go(LEFT); break;
			case DK_K_RIGHT: go(RIGHT); break;
			case DK_K_UP:	 go(UP); break;
			case DK_K_DOWN:	 go(DOWN); break;
			case DK_K_START: ask_new(); break;
			default:	 set_sure(0);
			}
		}
		if (part < 16) {
			int p = (dk_ms() - slide_t0) * 16 / SLIDE_MS;

			if (p >= 16) {
				settle();
			} else if (p > part) {
				part = p;
				paint_lanes();
			}
		}
	}
}
