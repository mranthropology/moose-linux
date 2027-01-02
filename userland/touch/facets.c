// SPDX-License-Identifier: GPL-2.0-only
/*
 * facets: swap two gems side by side to line up three or more of a kind.
 * They go, those above fall, and new ones drop in. For desk, on the touch
 * screen. After Nugget Linux's Facets (GPL-2.0,
 * github.com/ActionRetro/nugget-linux): its rules and the shapes of its
 * gems, made again for the DS.
 *
 *   Stylus   drag a gem onto its neighbour, or tap one and then the other
 *   D-pad    moves the frame; A picks the gem up, and the D-pad then says
 *            which way to swap it; B lets go
 *   X        a hint      Start twice, or NEW twice: a new game
 *
 * The game and the best score are kept in /home/facets.sav.
 */
#include <string.h>

#include "../sdk/paint.h"

#define N	8
#define KINDS	7
#define NONE	-1
#define CELL	21
#define GEM	17
#define IN	((CELL - GEM) / 2)
#define BX	3
#define SIZE	(N * CELL)		/* 168 */
#define PX	(BX + SIZE + 7)		/* the panel beside it */
#define PW	(DK_W - PX - 4)

static signed char board[N][N];
static unsigned char matched[N][N];
static signed char drop[N][N];		/* falling: rows above its place */
static long score, best;
static int chain, sure, changed;
static const char *note = "";

/* what's going on: one thing at a time, each drawn by the clock */
enum { IDLE, SWAP, BACK, VANISH, FALL };
static int phase, far;			/* far: the longest fall, in pixels */
static unsigned int t0;
static int part;			/* SWAP, BACK, VANISH: 0-16; FALL: pixels */
static int ar, ac, br, bc;		/* the two being swapped */

static int sel = -1;			/* picked up, as row * N + column */
static int cur = 3 * N + 3, cur_on;	/* the D-pad's frame */
static int hint_a = -1, hint_b;

/* ---- the rules ---- */

static int find_matches(void)		/* marks them; how many gems */
{
	int r, c, k, n = 0;

	memset(matched, 0, sizeof(matched));
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++) {
			int v = board[r][c];

			if (v == NONE)
				continue;
			if (c + 2 < N && board[r][c + 1] == v && board[r][c + 2] == v)
				for (k = 0; k < 3; k++)
					matched[r][c + k] = 1;
			if (r + 2 < N && board[r + 1][c] == v && board[r + 2][c] == v)
				for (k = 0; k < 3; k++)
					matched[r + k][c] = 1;
		}
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			n += matched[r][c];
	return n;
}

static void swap(int r0, int c0, int r1, int c1)
{
	int t = board[r0][c0];

	board[r0][c0] = board[r1][c1];
	board[r1][c1] = t;
}

/* a swap that makes a match: 1, and the two */
static int find_move(int *a, int *b)
{
	int i, d, ok;

	for (i = 0; i < N * N; i++)
		for (d = 0; d < 2; d++) {
			int r = i / N, c = i % N, r1 = r + d, c1 = c + !d;

			if (r1 >= N || c1 >= N)
				continue;
			swap(r, c, r1, c1);
			ok = find_matches();
			swap(r, c, r1, c1);
			if (ok) {
				memset(matched, 0, sizeof(matched));
				*a = i;
				*b = r1 * N + c1;
				return 1;
			}
		}
	memset(matched, 0, sizeof(matched));
	return 0;
}

static int any_gem(void)
{
	return (dk_rand() >> 9) % KINDS;
}

static void deal(void)			/* no match on it, and a move to make */
{
	int r, c, a, b;

	do {
		for (r = 0; r < N; r++)
			for (c = 0; c < N; c++)
				do
					board[r][c] = any_gem();
				while ((c > 1 && board[r][c] == board[r][c - 1] &&
					board[r][c] == board[r][c - 2]) ||
				       (r > 1 && board[r][c] == board[r - 1][c] &&
					board[r][c] == board[r - 2][c]));
	} while (!find_move(&a, &b));
}

/* the matched ones taken out, the rest let down, new ones over them;
 * drop[] says how far each comes. Returns the longest, in rows. */
static int let_fall(void)
{
	int r, c, w, most = 0;

	memset(drop, 0, sizeof(drop));
	for (c = 0; c < N; c++) {
		for (w = r = N - 1; r >= 0; r--) {
			if (matched[r][c])
				continue;
			board[w][c] = board[r][c];
			drop[w][c] = w - r;
			w--;
		}
		for (r = w; r >= 0; r--) {	/* w + 1 new ones */
			board[r][c] = any_gem();
			drop[r][c] = w + 1;
		}
		for (r = 0; r < N; r++)
			if (drop[r][c] > most)
				most = drop[r][c];
	}
	memset(matched, 0, sizeof(matched));
	return most;
}

/* ---- the saved game: "facets1", score, best, the gems as letters ---- */

static char text[128];
#define FILE_NAME	"facets.sav"
#define MAGIC		"facets1 "

static int save_text(char *b)
{
	char *o = dk_fmt(dk_cat(b, MAGIC), score, 0);
	int i;

	*o++ = ' ';
	o = dk_fmt(o, best, 0);
	for (i = 0; i < N * N; i++) {
		if (i % N == 0)
			*o++ = '\n';
		*o++ = 'A' + board[i / N][i % N];
	}
	*o++ = '\n';
	return o - b;
}

static int load_text(const char *b)
{
	int i, x, y;

	if (strncmp(b, MAGIC, sizeof(MAGIC) - 1))
		return 0;
	b += sizeof(MAGIC) - 1;
	score = dk_num(&b);
	best = dk_num(&b);
	for (i = 0; i < N * N; i++) {
		while (*b == '\n' || *b == '\r')
			b++;
		if (*b < 'A' || *b >= 'A' + KINDS)
			return 0;
		board[i / N][i % N] = *b++ - 'A';
	}
	if (score < 0)
		score = 0;
	if (best < score)
		best = score;
	return !find_matches() && find_move(&x, &y);
}

static void save(void)
{
	if (changed && pt_save(FILE_NAME, text, save_text(text)))
		changed = 0;
}

/* ---- the gems, made from their shapes at the start ---- */

static unsigned char gem[KINDS][GEM * GEM];

static int in_shape(int k, int x, int y)	/* -100 to 100 across */
{
	int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, r2 = x * x + y * y;

	switch (k) {
	case 0:  return r2 <= 97 * 97;				/* a disc */
	case 1:  return ax + ay <= 102;				/* a diamond */
	case 2:  return ax <= 84 && ay <= 84;			/* a square */
	case 3:  return y <= 84 && ax * 20 <= (y + 102) * 11;	/* a triangle */
	case 4:  return ax <= 96 && ay <= 96 && ax + ay <= 136;	/* an octagon */
	case 5:  return (ax <= 36 && ay <= 96) || (ay <= 36 && ax <= 96); /* a cross */
	default: return r2 <= 99 * 99 && r2 >= 42 * 42;		/* a ring */
	}
}

static const unsigned char hue[KINDS][3] = {	/* lit, plain, in shade */
	{ DK_RGB(5, 3, 3), DK_RGB(5, 0, 0), DK_RGB(3, 0, 0) },
	{ DK_RGB(3, 5, 5), DK_RGB(1, 3, 5), DK_RGB(0, 1, 4) },
	{ DK_RGB(3, 5, 3), DK_RGB(0, 4, 1), DK_RGB(0, 2, 0) },
	{ DK_RGB(5, 5, 4), DK_RGB(5, 5, 0), DK_RGB(3, 3, 0) },
	{ DK_RGB(5, 3, 5), DK_RGB(4, 1, 5), DK_RGB(2, 0, 3) },
	{ DK_RGB(5, 4, 2), DK_RGB(5, 2, 0), DK_RGB(3, 1, 0) },
	{ DK_RGB(5, 5, 5), DK_RGB(4, 4, 4), DK_RGB(2, 2, 2) },
};

static void make_gems(void)
{
	int k, r, c;

#define INSIDE(r, c) ((r) >= 0 && (c) >= 0 && (r) < GEM && (c) < GEM && \
	in_shape(k, (2 * (c) + 1) * 100 / GEM - 100, (2 * (r) + 1) * 100 / GEM - 100))
	for (k = 0; k < KINDS; k++)
		for (r = 0; r < GEM; r++)
			for (c = 0; c < GEM; c++)
				gem[k][r * GEM + c] = !INSIDE(r, c) ? 0 :
					!INSIDE(r - 2, c) || !INSIDE(r, c - 2) ? hue[k][0] :
					!INSIDE(r + 2, c) || !INSIDE(r, c + 2) ? hue[k][2] :
					hue[k][1];
}

/* ---- drawing ---- */

#define C_BG	DK_GREY(3)
#define C_CELL	DK_GREY(1)
#define C_CELL2	DK_GREY(2)

static void small_gem(int x, int y, int k, int s)	/* s pixels across */
{
	int r, c, in = (GEM - s) / 2;

	for (r = 0; r < s; r++)
		for (c = 0; c < s; c++) {
			int v = gem[k][r * GEM / s * GEM + c * GEM / s];

			if (v)
				pt_fill(x + in + c, y + in + r, 1, 1, v);
		}
}

static void draw_gem(int r, int c)
{
	int x = BX + c * CELL + IN, y = r * CELL + IN, k = board[r][c], d;

	if (phase == SWAP || phase == BACK) {	/* each comes from the other's */
		if (r == ar && c == ac) {
			x += (bc - ac) * CELL * (16 - part) / 16;
			y += (br - ar) * CELL * (16 - part) / 16;
		} else if (r == br && c == bc) {
			x += (ac - bc) * CELL * (16 - part) / 16;
			y += (ar - br) * CELL * (16 - part) / 16;
		}
	} else if (phase == FALL && drop[r][c]) {
		d = drop[r][c] * CELL - part;
		if (d > 0)
			y -= d;
	}
	if (!pt_hits(x, y, GEM, GEM))
		return;
	if (phase == VANISH && matched[r][c]) {
		if (part < 16)
			small_gem(x, y, k, GEM * (16 - part) / 16);
		return;
	}
	pt_pic(x, y, GEM, GEM, gem[k]);
}

static void number(int y, const char *what, long v)
{
	char s[12];

	pt_text(PX, y, what, 2, DK_GREY(14));
	dk_fmt(s, v, 0);
	pt_text(PX, y + 13, s, 2, DK_WHITE);
}

static void mark(int cell, int colour)
{
	pt_frame(BX + cell % N * CELL, cell / N * CELL, CELL, CELL, 2, colour);
}

static void draw(void)
{
	int r, c;
	char s[20];

	pt_fill(0, 0, DK_W, DK_LOWER_H, C_BG);
	for (r = 0; r < N; r++)
		for (c = 0; c < N; c++)
			pt_fill(BX + c * CELL, r * CELL, CELL, CELL,
				(r + c) & 1 ? C_CELL : C_CELL2);
	if (pt_hits(BX, 0, SIZE, SIZE)) {
		for (r = 0; r < N; r++)
			for (c = 0; c < N; c++)
				draw_gem(r, c);
		if (hint_a >= 0) {
			mark(hint_a, DK_RGB(0, 5, 5));
			mark(hint_b, DK_RGB(0, 5, 5));
		}
		if (cur_on)
			mark(cur, DK_RGB(5, 3, 0));
		if (sel >= 0)
			mark(sel, DK_WHITE);
	}
	if (!pt_hits(PX, 0, DK_W - PX, DK_LOWER_H))
		return;
	pt_button(PX, 3, PW, 24, sure ? "SURE?" : "NEW",
		  sure ? DK_YELLOW : DK_GREY(8), sure ? DK_BLACK : DK_WHITE);
	pt_button(PX, 31, PW, 24, "HINT", DK_GREY(8), DK_WHITE);
	number(64, "Score", score);
	number(97, "Best", best);
	if (chain > 1) {
		dk_fmt(dk_cat(s, "chain "), chain, 0);
		pt_text(PX, 132, s, 2, DK_YELLOW);
	}
	pt_text(PX, 150, note, 2, DK_YELLOW);
}

static int in_front;

static void paint(int x, int y, int w, int h)
{
	if (in_front)
		pt_paint(x, y, w, h, draw);
}

static void paint_cell(int i)
{
	if (i >= 0)
		paint(BX + i % N * CELL, i / N * CELL, CELL, CELL);
}

static void paint_panel(void)
{
	paint(PX, 0, DK_W - PX, DK_LOWER_H);
}

/* what the phase going on has changed since it was last drawn */
static void paint_moving(void)
{
	int r, c, x, y;

	if (phase == SWAP || phase == BACK) {
		x = ac < bc ? ac : bc;
		y = ar < br ? ar : br;
		paint(BX + x * CELL, y * CELL, (ac == bc ? 1 : 2) * CELL,
		      (ar == br ? 1 : 2) * CELL);
	} else if (phase == VANISH) {
		for (r = 0; r < N; r++)
			for (c = 0; c < N; c++)
				if (matched[r][c])
					paint_cell(r * N + c);
	} else if (phase == FALL) {
		for (c = 0; c < N; c++) {
			for (r = N; r > 0 && !drop[r - 1][c]; r--)
				;
			if (r)
				paint(BX + c * CELL, 0, CELL, r * CELL);
		}
	}
}

static void upper(void)
{
	static const char *const help[] = {
		"Swap two gems side by side to line up three or more.",
		"",
		"Stylus    drag a gem onto its neighbour,",
		"          or tap one and then the other",
		"D-pad     move the frame; A picks the gem up, and then",
		"          the D-pad swaps it that way; B lets go",
		"X         show a move",
		"Start     a new game (press it twice)",
	};
	unsigned int i;

	dk_screen(DK_UPPER);
	dk_fill(0, 0, DK_W, DK_H, C_BG);
	dk_text2(104, 24, "Facets", DK_YELLOW, C_BG);
	for (i = 0; i < sizeof(help) / sizeof(help[0]); i++)
		dk_text(16, 84 + 12 * i, help[i], DK_GREY(18), C_BG);
}

/* ---- playing ---- */

static void start(int p)
{
	phase = p;
	part = 0;
	t0 = dk_ms();
}

static void vanish(int n)
{
	chain++;
	score += 10L * n * chain;
	if (score > best)
		best = score;
	changed = 1;
	start(VANISH);
	paint_panel();
}

/* the phase is over: draw its end, and go on to what follows */
static void next_phase(void)
{
	int n, a, b;

	part = phase == FALL ? far : 16;
	paint_moving();
	switch (phase) {
	case SWAP:
		n = find_matches();
		if (n) {
			vanish(n);
		} else {
			swap(ar, ac, br, bc);
			start(BACK);
		}
		break;
	case VANISH:
		far = let_fall() * CELL;
		start(FALL);
		break;
	case FALL:
		n = find_matches();
		if (n) {
			vanish(n);
			break;
		}
		phase = IDLE;
		memset(drop, 0, sizeof(drop));
		if (!find_move(&a, &b)) {
			note = "Shuffled";
			deal();
			paint(0, 0, DK_W, DK_LOWER_H);
		}
		break;
	default:
		phase = IDLE;
	}
}

static void tick(void)
{
	static const unsigned char ms[] = { 1, 130, 130, 160 };
	int t = dk_ms() - t0, p;

	if (phase == IDLE)
		return;
	/* a fall: a row in 100 ms, and faster as it goes */
	p = phase == FALL ? (t > 1000 ? far : t * t * CELL / 10000) :
	    t > 1000 ? 16 : t * 16 / ms[phase];
	if (p >= (phase == FALL ? far : 16)) {
		next_phase();
	} else if (p > part) {
		part = p;
		paint_moving();
	}
}

static void settle(void)		/* all of it at once, unseen */
{
	int was = in_front;

	in_front = 0;
	while (phase != IDLE)
		next_phase();
	in_front = was;
}

static void clear_marks(void)
{
	int a = hint_a, s = sel;

	hint_a = sel = -1;
	paint_cell(s);
	if (a >= 0) {
		paint_cell(a);
		paint_cell(hint_b);
	}
	if (sure || *note || chain) {
		sure = chain = 0;
		note = "";
		paint_panel();
	}
}

static void try_swap(int from, int dr, int dc)
{
	int r = from / N + dr, c = from % N + dc;

	clear_marks();
	if (r < 0 || c < 0 || r >= N || c >= N)
		return;
	ar = from / N, ac = from % N, br = r, bc = c;
	swap(ar, ac, br, bc);
	start(SWAP);
}

static void pick(int i)
{
	clear_marks();
	sel = i;
	paint_cell(i);
}

static void hint(void)
{
	int a, b;

	clear_marks();
	if (!find_move(&a, &b))
		return;
	hint_a = a;
	hint_b = b;
	paint_cell(a);
	paint_cell(b);
}

static void ask_new(void)
{
	int was = sure;

	clear_marks();
	if (!was) {
		sure = 1;
		paint_panel();
		return;
	}
	score = 0;
	changed = 1;
	deal();
	paint(0, 0, DK_W, DK_LOWER_H);
}

static int down, down_at, down_x, down_y;

static void pen(int is_down, int x, int y)
{
	int i, dx, dy, ax, ay, s;

	if (!is_down) {
		down = 0;
		return;
	}
	if (!down) {
		down = 1;
		down_at = -1;
		if (phase != IDLE)
			return;
		if (cur_on) {
			cur_on = 0;
			paint_cell(cur);
		}
		if (x >= PX) {
			if (y < 29)
				ask_new();
			else if (y < 57)
				hint();
			return;
		}
		if (x < BX || x >= BX + SIZE || y < 0 || y >= SIZE)
			return;
		i = y / CELL * N + (x - BX) / CELL;
		s = sel;
		dy = i / N - s / N;
		dx = i % N - s % N;
		if (s >= 0 && dx * dx + dy * dy == 1) {
			try_swap(s, dy, dx);
		} else if (i == s) {
			clear_marks();		/* again: let go, or drag it */
			down_at = i;
		} else {
			pick(i);
			down_at = i;
		}
		down_x = x;
		down_y = y;
		return;
	}
	dx = x - down_x;
	dy = y - down_y;
	ax = dx < 0 ? -dx : dx;
	ay = dy < 0 ? -dy : dy;
	if (down_at >= 0 && phase == IDLE && (ax > CELL / 2 || ay > CELL / 2)) {
		i = down_at;
		down_at = -1;
		if (ax > ay)
			try_swap(i, 0, dx < 0 ? -1 : 1);
		else
			try_swap(i, dy < 0 ? -1 : 1, 0);
	}
}

static void arrow(int dr, int dc)
{
	int old = cur;

	if (!cur_on) {				/* the first press shows it */
		clear_marks();
		cur_on = 1;
	} else if (sel >= 0) {
		try_swap(sel, dr, dc);
		return;
	} else {
		clear_marks();
		cur = (cur / N + dr + N) % N * N + (cur % N + dc + N) % N;
		paint_cell(old);
	}
	paint_cell(cur);
}

static void key(int code)
{
	if (phase != IDLE)
		return;
	switch (code) {
	case DK_K_UP:	 arrow(-1, 0); break;
	case DK_K_DOWN:	 arrow(1, 0); break;
	case DK_K_LEFT:	 arrow(0, -1); break;
	case DK_K_RIGHT: arrow(0, 1); break;
	case DK_K_A:
		if (!cur_on)
			arrow(0, 0);
		else if (sel == cur)
			clear_marks();
		else
			pick(cur);
		break;
	case DK_K_X:	 hint(); break;
	case DK_K_START: ask_new(); break;
	default:	 clear_marks();
	}
}

int main(void)
{
	struct dk_event e;

	if (dk_init("facets"))
		return 1;
	make_gems();
	if (pt_load(FILE_NAME, text, sizeof(text)) <= 0 || !load_text(text)) {
		score = best = 0;
		changed = 1;
		deal();
	}
	dk_input(DK_BOTTOM);
	upper();
	for (;;) {
		int r = dk_wait(&e, phase != IDLE ? 12 : -1);

		if (r < 0 || (r && e.type == DK_EV_QUIT)) {
			settle();
			save();
			return 0;
		}
		if (r && e.type == DK_EV_SHOW) {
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
			key(e.code);
		}
		tick();
	}
}
