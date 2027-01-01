// SPDX-License-Identifier: GPL-2.0-only
/*
 * cardstest: the card game's rules and drawing, tested on the build machine
 * (the boot test plays it on the emulated DS). Made-up taps, drags and
 * buttons are played into the real program; after each:
 *   - every card is in one place, and the columns are as they can be;
 *   - the touch screen is what drawing all of it afresh gives, so no change
 *     was left undrawn;
 * and at the end of a game, undoing it all gives the deal back, and the
 * saved text reads back the same. Also a game won.
 *
 *   cc -I DIR-WITH-font4x6.h -o cardstest userland/tests/cardstest.c
 *   cardstest [PICTURE-PREFIX]
 */
#include <stdio.h>
#include <stdlib.h>

#define CARDS_TEST
#include "../cards/cards.c"

static unsigned char scr[2][DK_W * DK_H];
static int at_screen;
static unsigned int seed = 1;
static int games, steps, wins, drags, seen_moves;
static const char *prefix;

static void die(const char *what)
{
	fprintf(stderr, "FAIL: %s (game %d, step %d)\n", what, games, steps);
	exit(1);
}

/* ---- the app library, drawing into memory ---- */

int dk_len(const char *s) { return strlen(s); }
char *dk_cat(char *o, const char *s) { return strcpy(o, s) + strlen(s); }
char *dk_fmt(char *o, long v, int w) { return o + sprintf(o, "%*ld", w, v); }
long dk_num(const char **p) { while (**p && (**p < '0' || **p > '9')) ++*p; return strtol(*p, (char **)p, 10); }
int dk_read(const char *p, char *b, int n) { (void)p; (void)b; (void)n; return -1; }
unsigned int dk_rand(void)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	return seed ^= seed << 5;
}
int dk_init(const char *t) { (void)t; return 0; }
void dk_input(int m) { (void)m; }
void dk_screen(int s) { at_screen = s; }
void dk_fill(int x, int y, int w, int h, int c)
{
	for (int r = y; r < y + h; r++)
		memset(scr[at_screen] + r * DK_W + x, c, w);
}
static void glyphs(int x, int y, const char *s, int fg, int bg, int z)
{
	for (; *s; s++, x += 4 * z)
		for (int r = 0; r < 6 * z; r++)
			for (int i = 0; i < 4 * z; i++) {
				if (x + i >= DK_W || y + r >= DK_H)
					die("text off the screen");
				scr[at_screen][(y + r) * DK_W + x + i] =
					font4x6[(unsigned char)*s * 6 + r / z] & (0x80 >> i / z) ? fg : bg;
			}
}
void dk_text(int x, int y, const char *s, int f, int b) { glyphs(x, y, s, f, b, 1); }
void dk_text2(int x, int y, const char *s, int f, int b) { glyphs(x, y, s, f, b, 2); }
void dk_blit(int x, int y, int w, int h, const unsigned char *p)
{
	if (w * h > DK_BLIT_MAX || x < 0 || y < 0 || x + w > DK_W ||
	    y + h > (at_screen ? DK_LOWER_H : DK_H))
		die("a picture too big or off the screen");
	for (int r = 0; r < h; r++)
		memcpy(scr[at_screen] + (y + r) * DK_W + x, p + r * w, w);
}

/* ---- checks ---- */

static void picture(const char *name)
{
	char path[256];
	FILE *f;

	if (!prefix)
		return;
	snprintf(path, sizeof(path), "%s%s.ppm", prefix, name);
	f = fopen(path, "wb");
	if (!f)
		die(path);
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

static void check(void)
{
	static unsigned char was[DK_W * DK_LOWER_H];
	unsigned char seen[NCARDS] = { 0 };
	int p, i, n = 0;

	for (p = 0; p < NPILES; p++) {
		for (i = 0; i < num[p]; i++, n++)
			if (seen[card[p][i]]++)
				die("a card twice");
		if (p >= FOUND && p < TAB)
			for (i = 0; i < num[p]; i++)
				if (card[p][i] != (p - FOUND) * 13 + i)
					die("a foundation out of order");
		if (p >= TAB) {
			if (num[p] ? up[p] >= num[p] : up[p])
				die("a column with no card face up");
			for (i = up[p] + 1; i < num[p]; i++)
				if (RED(card[p][i]) == RED(card[p][i - 1]) ||
				    RANK(card[p][i]) + 1 != RANK(card[p][i - 1]))
					die("a column out of order");
			if (num[p] && card_y(p, num[p] - 1) + CH > DK_LOWER_H)
				die("a column off the screen");
		}
	}
	if (n != NCARDS)
		die("cards missing");
	if (!in_front)
		return;
	memcpy(was, scr[1], sizeof(was));
	at_screen = DK_LOWER;
	paint(0, 0, DK_W, DK_LOWER_H);
	if (memcmp(was, scr[1], sizeof(was))) {
		picture("bad");
		die("a change left undrawn");
	}
}

/* ---- made-up playing ---- */

#define STEPS	3000
static struct dk_event queue[16];
static int q_at, q_n;

static void put(int type, int dn, int code, int x, int y)
{
	queue[q_n++] = (struct dk_event){ type, dn, code, x, y };
}

static void centre(int p, int k, int *x, int *y)
{
	*x = pile_x(p) + CW / 2;
	*y = card_y(p, k) + (p < TAB ? 15 : 3);
}

static void some_move(void)		/* one that's allowed, if there is one */
{
	int try, p, k, d, x, y, x1, y1;

	for (try = 0; try < 60; try++) {
		p = WASTE + dk_rand() % (NPILES - 1);
		d = FOUND + dk_rand() % (NPILES - FOUND);
		k = p < TAB ? num[p] - 1 : up[p] + (num[p] ? (int)(dk_rand() % (num[p] - up[p])) : 0);
		if (p == d || !can_pick(p, k) || !fits(card[p][k], d, num[p] - k) ||
		    (p >= FOUND && p < TAB))
			continue;
		centre(p, k, &x, &y);
		centre(d, num[d] ? num[d] - 1 : 0, &x1, &y1);
		put(DK_EV_TOUCH, 1, 0, x, y);
		if (dk_rand() & 1) {			/* dragged */
			put(DK_EV_TOUCH, 1, 0, (x + x1) / 2, (y + y1) / 2);
			put(DK_EV_TOUCH, 1, 0, x1, y1);
			put(DK_EV_TOUCH, 0, 0, x1, y1);
			drags++;
		} else {				/* tapped, and where to */
			put(DK_EV_TOUCH, 0, 0, x, y);
			put(DK_EV_TOUCH, 1, 0, x1, y1);
			put(DK_EV_TOUCH, 0, 0, x1, y1);
		}
		return;
	}
	put(DK_EV_KEY, 1, DK_K_L, 0, 0);
}

static void made_up(void)
{
	int i, x, y, r = dk_rand() % 20;

	q_at = q_n = 0;
	if (r < 9) {
		some_move();
	} else if (r < 13) {				/* any stroke at all */
		x = dk_rand() % DK_W, y = dk_rand() % DK_LOWER_H;
		if (x >= NEW_X && x < NEW_X + CW && y < 20)
			x = 10;
		for (i = dk_rand() % 5; i >= 0; i--) {
			put(DK_EV_TOUCH, 1, 0, x, y);
			x = dk_rand() % DK_W, y = dk_rand() % DK_LOWER_H;
		}
		put(DK_EV_TOUCH, 0, 0, x, y);
	} else if (r < 19) {
		static const int keys[] = { DK_K_A, DK_K_A, DK_K_A, DK_K_B, DK_K_X,
			DK_K_Y, DK_K_L, DK_K_UP, DK_K_DOWN, DK_K_LEFT, DK_K_RIGHT };

		for (i = dk_rand() % 6; i >= 0; i--)
			put(DK_EV_KEY, 1, keys[dk_rand() % (sizeof(keys) / sizeof(keys[0]))], 0, 0);
	} else {					/* another task, and back */
		put(DK_EV_SHOW, 0, 0, 0, 0);
		put(DK_EV_SHOW, 1, 0, 0, 0);
	}
}

static void game_over(void)
{
	static unsigned char c0[NPILES][NCARDS], n0[NPILES], u0[NPILES];
	int p, m = moves;

	seen_moves += m;
	memcpy(c0, card, sizeof(card));
	memcpy(n0, num, sizeof(num));
	memcpy(u0, up, sizeof(up));
	text[save_text(text)] = 0;
	if (strlen(text) >= sizeof(text) - 1 || !load_text(text) || moves != m ||
	    memcmp(n0, num, sizeof(num)) || memcmp(u0, up, sizeof(up)))
		die("the saved game read back differently");
	for (p = 0; p < NPILES; p++)
		if (memcmp(c0[p], card[p], num[p]))
			die("the saved game's cards read back differently");
	p = text[20];
	text[20] = text[21];
	if (load_text(text))
		die("a damaged saved game was taken");
	text[20] = p;
	p = nhist;			/* (reading a game back forgets its moves) */
	load_text(text);
	nhist = p;
}

/* the deal back, by undoing (as long as the ring has it all) */
static void undo_all(void)
{
	int p;

	while (undo())
		check();
	if (moves)
		return;
	for (p = TAB; p < NPILES; p++)
		if (num[p] != p - TAB + 1 || up[p] != p - TAB)
			die("undoing it all didn't give the deal back");
	if (num[STOCK] != 24 || num[WASTE])
		die("undoing it all didn't give the deck back");
}

static const char almost[] = "cards1 99\n0M\n0\n0ABCDEFGHIJKL\n0NOPQRSTUVWXYZ\n"
	"0[\\]^_`abcdefg\n0hijklmnopqr\n1ts\n0\n0\n0\n0\n0\n0\n";

int dk_wait(struct dk_event *e, int ms)
{
	static int playing, last;

	if (!playing) {
		playing = 1;
		*e = (struct dk_event){ DK_EV_SHOW, 1, 0, 0, 0 };
		return 1;
	}
	if (ms == 0 && q_at == q_n)
		return 0;
	if (q_at < q_n) {
		if (!dragging && ms)
			check();
		*e = queue[q_at++];
		return 1;
	}
	check();
	if (ms > 0)				/* sending cards home */
		return 0;
	if (won() && !last)
		wins++;
	if (++steps == 40 && !games)
		picture("play");
	if (last) {
		if (!won())
			die("the almost won game wasn't won");
		picture("won");
		*e = (struct dk_event){ DK_EV_QUIT, 0, 0, 0, 0 };
		return 1;
	}
	if (steps >= STEPS || won()) {
		game_over();
		if (nhist == moves)
			undo_all();
		steps = 0;
		q_at = q_n = 0;
		if (++games == 100) {
			if (!load_text(almost))
				die("the almost won game isn't a game");
			at_screen = DK_LOWER;
			paint(0, 0, DK_W, DK_LOWER_H);
			last = 1;
			put(DK_EV_TOUCH, 1, 0, 20, 20);		/* the king turned */
			put(DK_EV_TOUCH, 0, 0, 20, 20);
			put(DK_EV_TOUCH, 1, 0, 56, 20);		/* dragged to a place */
			put(DK_EV_TOUCH, 1, 0, 100, 60);
			put(DK_EV_TOUCH, 1, 0, 128, 70);
			put(DK_EV_TOUCH, 0, 0, 128, 70);
			put(DK_EV_TOUCH, 1, 0, 20, 50);		/* the queen, twice */
			put(DK_EV_TOUCH, 0, 0, 20, 50);
			put(DK_EV_TOUCH, 1, 0, 20, 50);
			put(DK_EV_TOUCH, 0, 0, 20, 50);
		} else {
			put(DK_EV_KEY, 1, DK_K_START, 0, 0);
			put(DK_EV_KEY, 1, DK_K_START, 0, 0);
		}
	} else {
		made_up();
	}
	*e = queue[q_at++];
	return 1;
}

int main(int argc, char **argv)
{
	prefix = argc > 1 ? argv[1] : NULL;
	cards_main();
	printf("cardstest: %d games, %d moves, %d by dragging, %d won: all as it should be\n",
	       games, seen_moves, drags, wins);
	return 0;
}
