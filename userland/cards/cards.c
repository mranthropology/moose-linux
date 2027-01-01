// SPDX-License-Identifier: GPL-2.0-only
/*
 * cards: Solitaire (Klondike, one card turned at a time) for desk, played on
 * the touch screen. After Nugget Linux's Solitaire (GPL-2.0,
 * github.com/ActionRetro/nugget-linux): its rules, made again for the DS.
 *
 *   Stylus   drag a card, with those on it; or tap it, then where it goes.
 *            Tap a card twice: to its foundation. Tap the deck: turn a card.
 *   D-pad    moves the frame; A picks up and puts down, B lets go
 *   X        the framed card to its foundation
 *   L or R   turn a card       Y  undo       Start twice: a new deal
 *
 * Once every card is face up and the deck is used up, the rest go home by
 * themselves. The game is kept in $HOME/cards.sav (/home on the card) when
 * it leaves the front or is closed, and goes on from there.
 *
 * Drawing: nothing but the cards themselves is kept. paint() makes any part
 * of the table, a 1 KB piece at a time, from the piles up, and sends each
 * piece finished, so a card dragged over others never flickers.
 */
#include <fcntl.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "font4x6.h"
#include "../sdk/desk.h"

/* ---- the cards ---- */

#define NCARDS		52
#define SUIT(c)		((c) / 13)	/* 0 spades, 1 hearts, 2 diamonds, 3 clubs */
#define RANK(c)		((c) % 13)	/* 0 ace ... 12 king */
#define RED(c)		(SUIT(c) == 1 || SUIT(c) == 2)

/* piles: the deck, what's turned over, four foundations, seven columns */
#define STOCK		0
#define WASTE		1
#define FOUND		2		/* 2-5 */
#define TAB		6		/* 6-12 */
#define NPILES		13

static unsigned char card[NPILES][NCARDS], num[NPILES];
static unsigned char up[NPILES];	/* a column's first card face up */
static int moves, changed;

#define NUNDO		256		/* a ring: the oldest go */
static struct { unsigned char from, to, n, turned; } hist[NUNDO];
static int nhist, hist_at;

static unsigned int dirty;		/* piles to draw again, a bit each */
#define ALL_PILES	((1u << NPILES) - 1)

static int top_card(int p)
{
	return num[p] ? card[p][num[p] - 1] : -1;
}

static void deal(void)
{
	unsigned int r = dk_rand() ^ (unsigned int)time(NULL) * 2654435761u;
	unsigned char d[NCARDS];
	int i, j, k = 0;

	for (i = 0; i < NCARDS; i++)
		d[i] = i;
	r |= !r;
	for (i = NCARDS - 1; i > 0; i--) {
		unsigned char t;

		r ^= r << 13;
		r ^= r >> 17;
		r ^= r << 5;
		j = (r >> 8) % (i + 1);
		t = d[i], d[i] = d[j], d[j] = t;
	}
	memset(num, 0, sizeof(num));
	memset(up, 0, sizeof(up));
	for (i = 0; i < 7; i++) {
		for (j = 0; j <= i; j++)
			card[TAB + i][j] = d[k++];
		num[TAB + i] = i + 1;
		up[TAB + i] = i;
	}
	while (k < NCARDS)
		card[STOCK][num[STOCK]++] = d[k++];
	moves = nhist = 0;
	changed = 1;
	dirty = ALL_PILES;
}

static int home_for(int c)		/* its foundation: one to a suit */
{
	return FOUND + SUIT(c);
}

/* may card c, with n - 1 cards on it, go onto pile p? (any foundation
 * stands for the card's own) */
static int fits(int c, int p, int n)
{
	int t = top_card(p);

	if (p >= TAB)
		return t < 0 ? RANK(c) == 12 :
		       RED(t) != RED(c) && RANK(c) + 1 == RANK(t);
	if (p >= FOUND)
		return n == 1 && RANK(c) == num[home_for(c)];
	return 0;
}

static void shift_cards(int from, int to, int n)
{
	int i, k = num[from] - n;

	/* the deck to the waste and back: turned over, so in reverse */
	for (i = 0; i < n; i++)
		card[to][num[to] + i] =
			card[from][from <= WASTE && to <= WASTE ? k + n - 1 - i : k + i];
	num[to] += n;
	num[from] = k;
	dirty |= 1u << from | 1u << to;
	changed = 1;
}

static void move(int from, int to, int n)
{
	int turned = 0;

	shift_cards(from, to, n);
	if (from >= TAB) {
		if (!num[from]) {
			up[from] = 0;
		} else if (up[from] >= num[from]) {
			up[from] = num[from] - 1;
			turned = 1;
		}
	}
	hist[hist_at].from = from;
	hist[hist_at].to = to;
	hist[hist_at].n = n;
	hist[hist_at].turned = turned;
	hist_at = (hist_at + 1) % NUNDO;
	if (nhist < NUNDO)
		nhist++;
	moves++;
}

static int undo(void)
{
	int from, to;

	if (!nhist)
		return 0;
	nhist--;
	hist_at = (hist_at + NUNDO - 1) % NUNDO;
	from = hist[hist_at].from;
	to = hist[hist_at].to;
	if (hist[hist_at].turned)
		up[from] = num[from];
	shift_cards(to, from, hist[hist_at].n);
	moves--;
	return 1;
}

/* a card turned from the deck, or the waste turned back over */
static int turn(void)
{
	if (num[STOCK])
		move(STOCK, WASTE, 1);
	else if (num[WASTE])
		move(WASTE, STOCK, num[WASTE]);
	else
		return 0;
	return 1;
}

static int won(void)
{
	return num[FOUND] + num[FOUND + 1] + num[FOUND + 2] + num[FOUND + 3] ==
	       NCARDS;
}

/* nothing hidden, and the deck used up: only the sending home is left */
static int finishing(void)
{
	int p;

	if (num[STOCK] || num[WASTE] || won())
		return 0;
	for (p = TAB; p < NPILES; p++)
		if (num[p] && up[p])
			return 0;
	return 1;
}

static int send_one(void)		/* finishing(): the next card home */
{
	int p, c;

	for (p = TAB; p < NPILES; p++) {
		c = top_card(p);
		if (c >= 0 && fits(c, home_for(c), 1)) {
			move(p, home_for(c), 1);
			return 1;
		}
	}
	return 0;
}

/* ---- the saved game: text, a line a pile ---- */

static const char magic[] = "cards1 ";

static const char *save_path(void)
{
	return access("/home/", W_OK) ? NULL : "/home/cards.sav";
}

/* "cards1 MOVES", then each pile: '0' + its first card face up, its cards
 * as 'A' + card. Returns the length. */
static int save_text(char *b)
{
	char *o = dk_fmt(dk_cat(b, magic), moves, 0);
	int p, i;

	*o++ = '\n';
	for (p = 0; p < NPILES; p++) {
		*o++ = '0' + up[p];
		for (i = 0; i < num[p]; i++)
			*o++ = 'A' + card[p][i];
		*o++ = '\n';
	}
	return o - b;
}

/* 0 unless b is a whole game: every card once, each pile as it can be */
static int load_text(const char *b)
{
	unsigned char seen[NCARDS];
	int p, c, total = 0;

	memset(seen, 0, sizeof(seen));
	if (strncmp(b, magic, sizeof(magic) - 1))
		return 0;
	b += sizeof(magic) - 1;		/* past the 1 in it */
	moves = dk_num(&b);
	b = strchr(b, '\n');
	for (p = 0; p < NPILES; p++) {
		if (!b || !*b || !b[1])
			return 0;
		up[p] = b[1] - '0';
		num[p] = 0;
		for (b += 2; *b && *b != '\n'; b++) {
			c = *b - 'A';
			if (c < 0 || c >= NCARDS || seen[c]++)
				return 0;
			if (p >= FOUND && p < TAB && c != (p - FOUND) * 13 + num[p])
				return 0;
			card[p][num[p]++] = c;
			total++;
		}
		if (up[p] && (p < TAB || up[p] >= num[p]))
			return 0;
	}
	nhist = 0;
	return total == NCARDS;
}

static char text[128];			/* a game saved is under 100 characters */

static void save(void)
{
	const char *path = save_path();
	int fd, n;

	if (!changed || !path)
		return;
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return;
	n = save_text(text);
	if (write(fd, text, n) == n)
		changed = 0;
	close(fd);
}

static int load(void)
{
	const char *path = save_path();

	return path && dk_read(path, text, sizeof(text)) > 0 && load_text(text) &&
	       !won();
}

/* ---- the layout: 7 places across, 36 pixels each ---- */

#define CW		34
#define CH		36
#define PITCH		36
#define LEFT		3
#define TOP_Y		3
#define TAB_Y		43
#define DOWN_STEP	3
#define UP_STEP		13

#define C_FELT		DK_RGB(0, 2, 1)
#define C_PLACE		DK_RGB(0, 3, 1)
#define C_EDGE		DK_GREY(3)
#define C_RED		DK_RGB(4, 0, 0)
#define C_INK		DK_GREY(1)
#define C_BACK		DK_RGB(1, 2, 4)
#define C_BACK2		DK_RGB(2, 3, 5)
#define C_PICKED	DK_RGB(5, 5, 2)
#define C_FRAME		DK_RGB(5, 3, 0)

static int pile_x(int p)
{
	int col = p == STOCK ? 0 : p == WASTE ? 1 : p < TAB ? 3 + p - FOUND :
		  p - TAB;

	return LEFT + col * PITCH;
}

/* a column's step for its cards face up: less when it's long, to fit */
static int up_step(int p)
{
	int n = num[p] - up[p], s;

	if (n < 2)
		return UP_STEP;
	s = (DK_LOWER_H - 1 - TAB_Y - CH - up[p] * DOWN_STEP) / (n - 1);
	return s < UP_STEP ? s : UP_STEP;
}

static int card_y(int p, int k)
{
	if (p < TAB)
		return TOP_Y;
	return k <= up[p] ? TAB_Y + k * DOWN_STEP :
	       TAB_Y + up[p] * DOWN_STEP + (k - up[p]) * up_step(p);
}

/* ---- what the player holds and points at ---- */

static int pick_p = -1, pick_k;		/* picked up: a pile, its first card */
static int dragging, drag_x, drag_y;	/* the picked cards' place, dragged */
static int cur_p = STOCK, cur_k, cur_on;	/* the D-pad's frame */
static int sure;			/* New was asked for once */
static const char *note = "";

/* ---- drawing ---- */

#define PIECE		1024		/* = DK_BLIT_MAX */
static unsigned char piece[PIECE];
static int px0, py0, pw, ph;		/* the part of the table in it */

static void fill(int x, int y, int w, int h, int c)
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

/* rows of bits, the leftmost the top one of 8, each s pixels square */
static void bits(int x, int y, const unsigned char *b, int w, int h, int s, int c)
{
	int r, i;

	if (x >= px0 + pw || x + w * s <= px0 || y >= py0 + ph || y + h * s <= py0)
		return;
	for (r = 0; r < h; r++)
		for (i = 0; i < w; i++)
			if (b[r] & (0x80 >> i))
				fill(x + i * s, y + r * s, s, s, c);
}

static void label(int x, int y, const char *s, int c)	/* 8x12 a character */
{
	for (; *s; s++, x += 8)
		bits(x, y, font4x6 + (unsigned char)*s * 6, 4, 6, 2, c);
}

static const unsigned char suits[4][7] = {	/* 7x7 */
	{ 0x10, 0x38, 0x7c, 0xfe, 0xfe, 0x10, 0x38 },
	{ 0x6c, 0xfe, 0xfe, 0xfe, 0x7c, 0x38, 0x10 },
	{ 0x10, 0x38, 0x7c, 0xfe, 0x7c, 0x38, 0x10 },
	{ 0x38, 0x38, 0xd6, 0xfe, 0xd6, 0x10, 0x38 },
};
static const char *const ranks[13] = {
	"A", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K"
};

static void box(int x, int y, int edge, int inside)	/* corners left off */
{
	fill(x + 1, y, CW - 2, CH, edge);
	fill(x, y + 1, CW, CH - 2, edge);
	fill(x + 1, y + 1, CW - 2, CH - 2, inside);
}

static void frame(int x, int y, int h)
{
	fill(x, y, CW, 2, C_FRAME);
	fill(x, y + h - 2, CW, 2, C_FRAME);
	fill(x, y, 2, h, C_FRAME);
	fill(x + CW - 2, y, 2, h, C_FRAME);
}

/* room: how much of its height shows, for the size of its rank */
static void face(int x, int y, int c, int picked, int room)
{
	int ink = RED(c) ? C_RED : C_INK, s = SUIT(c);
	const char *r = ranks[RANK(c)];

	box(x, y, C_EDGE, picked ? C_PICKED : DK_WHITE);
	if (room < UP_STEP) {		/* squeezed: the font's own size */
		for (; *r; r++, x += 4)
			bits(x + 3, y + 1, font4x6 + (unsigned char)*r * 6, 4, 6, 1, ink);
		bits(x + 5, y + 1, suits[s], 7, 7, 1, ink);
		return;
	}
	label(x + 3, y + 1, r, ink);
	bits(x + CW - 10, y + 3, suits[s], 7, 7, 1, ink);
	bits(x + CW / 2 - 7, y + 18, suits[s], 7, 7, 2, ink);
}

static void back(int x, int y)
{
	int i;

	box(x, y, C_EDGE, DK_WHITE);
	fill(x + 2, y + 2, CW - 4, CH - 4, C_BACK);
	for (i = 4; i < CH - 5; i += 4)
		fill(x + 4, y + i, CW - 8, 1, C_BACK2);
}

static void place(int x, int y)
{
	box(x, y, C_PLACE, C_FELT);
}

#define NEW_X		(LEFT + 2 * PITCH)	/* two buttons, in the gap */
#define BTN_H		17

static void button(int y, const char *s)
{
	fill(NEW_X, y, CW, BTN_H, C_PLACE);
	label(NEW_X + (CW - 8 * dk_len(s)) / 2, y + 3, s, DK_WHITE);
}

static void draw_pile(int p)
{
	int x = pile_x(p), n = num[p], k, step;

	if (x >= px0 + pw || x + PITCH <= px0)
		return;
	if (p < TAB ? py0 >= TAB_Y : py0 + ph <= TAB_Y)
		return;
	if (dragging && p == pick_p)
		n = pick_k;		/* the rest are in the hand */
	if (p == STOCK) {
		if (n)
			back(x, TOP_Y);
		else
			place(x, TOP_Y);
	} else if (p < TAB) {
		if (n) {
			k = card[p][n - 1];
			face(x, TOP_Y, k, p == pick_p && !dragging, CH);
		} else {
			place(x, TOP_Y);
			if (p >= FOUND)
				bits(x + CW / 2 - 7, TOP_Y + CH / 2 - 7,
				     suits[p - FOUND], 7, 7, 2, C_PLACE);
		}
	} else if (!n) {
		place(x, TAB_Y);
	} else {
		step = up_step(p);
		for (k = 0; k < n; k++)
			if (k < up[p])
				back(x, card_y(p, k));
			else
				face(x, card_y(p, k), card[p][k],
				     p == pick_p && k >= pick_k && !dragging,
				     k == n - 1 ? CH : step);
	}
	if (cur_on && p == cur_p) {
		k = p < TAB ? 0 : cur_k;
		frame(x, card_y(p, k), p < TAB || k >= num[p] - 1 ? CH :
		      card_y(p, num[p] - 1) + CH - card_y(p, k));
	}
}

static int hand_step(void)
{
	return pick_p >= TAB ? up_step(pick_p) : UP_STEP;
}

/* any part of the table, made from the bottom up */
static void paint(int x, int y, int w, int h)
{
	int x1 = x + w, y1 = y + h, tw, th, p, k;

	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > DK_W) x1 = DK_W;
	if (y1 > DK_LOWER_H) y1 = DK_LOWER_H;
	if (x >= x1 || y >= y1)
		return;
	tw = x1 - x > 128 ? 128 : x1 - x;
	th = PIECE / tw;
	for (py0 = y; py0 < y1; py0 += th) {
		ph = y1 - py0 < th ? y1 - py0 : th;
		for (px0 = x; px0 < x1; px0 += tw) {
			pw = x1 - px0 < tw ? x1 - px0 : tw;
			fill(px0, py0, pw, ph, C_FELT);
			button(TOP_Y, sure ? "YES?" : "NEW");
			button(TOP_Y + CH - BTN_H, "UNDO");
			for (p = 0; p < NPILES; p++)
				draw_pile(p);
			if (dragging)
				for (k = pick_k; k < num[pick_p]; k++)
					face(drag_x, drag_y + (k - pick_k) * hand_step(),
					     card[pick_p][k], 0,
					     k == num[pick_p] - 1 ? CH : hand_step());
			dk_blit(px0, py0, pw, ph, piece);
		}
	}
}

static int in_front, drawn_moves = -1, drawn_won;
static const char *drawn_note;

static void upper(void)			/* the top screen */
{
	static const char *const help[] = {
		"Stylus    drag cards, or tap one and then where it goes",
		"          tap one twice: to its foundation",
		"          tap the deck: turn a card",
		"D-pad     move the frame      A  pick up, put down",
		"X         to its foundation   B  let go",
		"L or R    turn a card         Y  undo",
		"Start     a new deal (press it twice)",
	};
	char s[40];
	unsigned int i;

	if (drawn_moves < 0) {
		dk_fill(0, 0, DK_W, DK_H, C_FELT);
		dk_text2(92, 18, "Solitaire", DK_WHITE, C_FELT);
		for (i = 0; i < 4; i++) {
			px0 = 96 + 18 * i, py0 = 42, pw = ph = 14;
			fill(px0, py0, pw, ph, C_FELT);
			bits(px0, py0, suits[i], 7, 7, 2,
			     i == 1 || i == 2 ? DK_RGB(5, 1, 1) : DK_WHITE);
			dk_blit(px0, py0, pw, ph, piece);
		}
		for (i = 0; i < sizeof(help) / sizeof(help[0]); i++)
			dk_text(16, 108 + 12 * i, help[i],
				DK_RGB(3, 5, 4), C_FELT);
	}
	if (moves != drawn_moves) {
		dk_fmt(dk_cat(s, "moves "), moves, 0);
		dk_fill(0, 66, DK_W, 12, C_FELT);
		dk_text(112, 66, s, DK_WHITE, C_FELT);
		drawn_moves = moves;
	}
	if (note != drawn_note || won() != drawn_won) {
		drawn_won = won();
		drawn_note = note;
		dk_fill(0, 84, DK_W, 12, C_FELT);
		if (drawn_won)
			dk_text2(92, 84, "You won!", DK_YELLOW, C_FELT);
		else
			dk_text(128 - 4 * (dk_len(note) / 2), 84, note, DK_YELLOW, C_FELT);
	}
}

static void show(void)			/* what changed */
{
	int p;

	dk_screen(DK_UPPER);
	upper();
	dk_screen(DK_LOWER);
	for (p = 0; p < NPILES && in_front; p++)
		if (dirty & 1u << p)
			paint(pile_x(p) - 1, p < TAB ? 0 : TAB_Y, PITCH,
			      p < TAB ? TAB_Y : DK_LOWER_H - TAB_Y);
	dirty = 0;
}

static void set_sure(int on)
{
	if (on == sure)
		return;
	sure = on;
	note = on ? "Again for a new deal" : "";
	if (in_front) {
		dk_screen(DK_LOWER);
		paint(NEW_X, TOP_Y, CW, BTN_H);
	}
}

/* ---- playing ---- */

static void mark(int p)
{
	if (p >= 0)
		dirty |= 1u << p;
}

static void let_go(void)
{
	mark(pick_p);
	pick_p = -1;
	dragging = 0;
}

/* may card k of pile p be picked up? */
static int can_pick(int p, int k)
{
	if (p == STOCK || k < 0 || k >= num[p])
		return 0;
	return p >= TAB ? k >= up[p] : k == num[p] - 1;
}

static void pick(int p, int k)
{
	let_go();
	pick_p = p;
	pick_k = k;
	mark(p);
}

static int drop(int p)			/* the picked cards onto p, if they fit */
{
	int from = pick_p, n = num[from] - pick_k;

	if (p >= FOUND && p < TAB)
		p = home_for(card[from][pick_k]);
	if (p == from || !fits(card[from][pick_k], p, n))
		return 0;
	let_go();
	move(from, p, n);
	return 1;
}

static int go_home(int p)		/* p's top card to its foundation */
{
	int c = top_card(p);

	if (p == STOCK || (p >= FOUND && p < TAB) || c < 0 ||
	    !fits(c, home_for(c), 1))
		return 0;
	let_go();
	move(p, home_for(c), 1);
	return 1;
}

static int step_on;			/* finishing: send cards home on a clock */

static void frame_ok(void)		/* the frame stays on a card */
{
	if (cur_p >= TAB) {
		if (cur_k >= num[cur_p])
			cur_k = num[cur_p] ? num[cur_p] - 1 : 0;
		if (cur_k < up[cur_p])
			cur_k = up[cur_p];
	}
}

static void played(int ok, const char *why)
{
	note = ok ? "" : why;
	frame_ok();
	if (ok && finishing())
		step_on = 1;
}

static void do_turn(void)
{
	let_go();
	played(turn(), "No cards left to turn");
}

static void do_undo(void)
{
	let_go();
	step_on = 0;
	note = undo() ? "" : "Nothing to undo";
	frame_ok();
}

static void do_new(void)
{
	if (!sure && !won()) {
		let_go();
		set_sure(1);
		return;
	}
	set_sure(0);
	let_go();
	step_on = 0;
	deal();
	note = "";
	frame_ok();
}

/* the pile and card at x, y: -1 none; *k may be past the last (a place) */
static int hit(int x, int y, int *k)
{
	int col = (x - LEFT + 1) / PITCH, p, i;

	if (x < LEFT - 1 || col > 6)
		return -1;
	if (y < TAB_Y - 1) {
		static const signed char row[7] = { 0, 1, -1, 2, 3, 4, 5 };

		p = row[col];
		if (p >= 0)
			*k = num[p] - 1;
		return p;
	}
	p = TAB + col;
	*k = num[p] - 1;
	for (i = num[p] - 1; i >= 0 && y < card_y(p, i); i--)
		*k = i - 1;
	if (*k < 0)
		*k = 0;
	return p;
}

/* dragged cards let go: of the piles under them where they fit, the one
 * they cover most */
static int drop_at(int x, int y)
{
	int p, best = -1, most = 0;

	for (p = FOUND; p < NPILES; p++) {
		int dx = x - pile_x(p), dy, y0 = p < TAB ? TOP_Y : TAB_Y;
		int y1 = p < TAB ? TOP_Y + CH : DK_LOWER_H, a = y, b = y + CH;

		if (dx < 0)
			dx = -dx;
		if (a < y0) a = y0;
		if (b > y1) b = y1;
		dy = b - a;
		if (p == pick_p || dx >= CW || dy <= 0 || (CW - dx) * dy <= most ||
		    !fits(card[pick_p][pick_k], p, num[pick_p] - pick_k))
			continue;
		most = (CW - dx) * dy;
		best = p;
	}
	return best;
}

/* the hand moves to x, y: draw where it was and where it is, in one piece
 * if they're near each other */
static void drag_to(int x, int y)
{
	int h = CH + (num[pick_p] - 1 - pick_k) * hand_step(), ox = drag_x, oy = drag_y;
	int ux = x < ox ? x : ox, uy = y < oy ? y : oy;
	int uw = (x > ox ? x - ox : ox - x) + CW, uh = (y > oy ? y - oy : oy - y) + h;

	drag_x = x;
	drag_y = y;
	if (!in_front)
		return;
	dk_screen(DK_LOWER);
	if (uw * uh < 3 * CW * h) {
		paint(ux, uy, uw, uh);
	} else {
		paint(ox, oy, CW, h);
		paint(x, y, CW, h);
	}
}

static int down, down_x, down_y, down_p, down_k, was_picked;

static void pen_down(int x, int y)
{
	int k = 0, p = hit(x, y, &k);

	down = 1;
	down_x = x;
	down_y = y;
	down_p = -1;
	if (cur_on) {
		cur_on = 0;
		mark(cur_p);
	}
	if (x >= NEW_X && x < NEW_X + CW && y < TAB_Y - 1) {
		if (y < TOP_Y + CH / 2) {
			do_new();
		} else {
			set_sure(0);
			do_undo();
		}
		return;
	}
	set_sure(0);
	step_on = 0;
	if (p < 0) {
		let_go();
		return;
	}
	if (p == STOCK) {
		do_turn();
		return;
	}
	was_picked = pick_p == p && pick_k == k;
	if (pick_p >= 0 && !was_picked && drop(p)) {
		played(1, "");
		return;
	}
	if (!can_pick(p, k)) {
		let_go();
		return;
	}
	note = "";
	pick(p, k);
	down_p = p;
	down_k = k;
}

static void pen_move(int x, int y)
{
	int dx = x - down_x, dy = y - down_y;

	if (down_p < 0)
		return;
	if (!dragging) {
		if (dx * dx + dy * dy < 16)	/* a tap may slip a little */
			return;
		dragging = 1;
		drag_x = pile_x(down_p);
		drag_y = card_y(down_p, down_k);
		mark(down_p);		/* drawn again without its cards */
		show();
	}
	dx += pile_x(down_p);
	dy += card_y(down_p, down_k);
	if (dx != drag_x || dy != drag_y)
		drag_to(dx, dy);
}

static void pen_up(void)
{
	int x = drag_x, y = drag_y, h, p;

	down = 0;
	if (down_p < 0)
		return;
	if (!dragging) {
		if (was_picked) {	/* tapped twice: home with it, or let go */
			if (down_k != num[down_p] - 1 || !go_home(down_p))
				let_go();
			played(pick_p < 0, "");
		}
		return;
	}
	h = CH + (num[pick_p] - 1 - pick_k) * hand_step();
	p = drop_at(x, y);
	if (p >= 0)
		played(drop(p), "");
	else
		let_go();
	dk_screen(DK_LOWER);
	if (in_front)
		paint(x, y, CW, h);	/* the table where the hand was */
}

/* the D-pad: the frame goes along a row; in a column, up and down its cards
 * face up, and from its last card up to the row above */
static void frame_move(int dx, int dy)
{
	static const unsigned char above[7] = { 0, 1, 1, 2, 3, 4, 5 };

	if (!cur_on) {			/* the first press only shows it */
		cur_on = 1;
		frame_ok();
		mark(cur_p);
		return;
	}
	mark(cur_p);
	if (cur_p < TAB) {
		if (dx)
			cur_p = (cur_p + dx + TAB) % TAB;
		if (dy > 0) {
			cur_p = TAB + (pile_x(cur_p) - LEFT) / PITCH;
			cur_k = NCARDS;
		}
	} else if (dx) {
		cur_p = TAB + (cur_p - TAB + dx + 7) % 7;
		cur_k = NCARDS;
	} else if (dy > 0) {
		cur_k++;
	} else if (cur_k > up[cur_p] && pick_p < 0) {
		cur_k--;
	} else {
		cur_p = above[cur_p - TAB];
	}
	frame_ok();
	mark(cur_p);
}

static void press_a(void)
{
	int k = cur_p < TAB ? num[cur_p] - 1 : cur_k;

	if (!cur_on) {
		frame_move(0, 0);
		return;
	}
	mark(cur_p);
	if (pick_p >= 0) {
		if (cur_p == pick_p)
			let_go();
		else
			played(drop(cur_p), "That doesn't go there");
	} else if (cur_p == STOCK) {
		do_turn();
	} else if (can_pick(cur_p, k)) {
		pick(cur_p, k);
	}
}

static void key(int code)
{
	if (down)			/* a card in the hand: one thing at a time */
		return;
	if (code == DK_K_START) {
		do_new();
		return;
	}
	set_sure(0);
	if (code != DK_K_Y)
		note = "";
	switch (code) {
	case DK_K_LEFT:	 frame_move(-1, 0); break;
	case DK_K_RIGHT: frame_move(1, 0); break;
	case DK_K_UP:	 frame_move(0, -1); break;
	case DK_K_DOWN:	 frame_move(0, 1); break;
	case DK_K_A:	 press_a(); break;
	case DK_K_B:	 let_go(); break;
	case DK_K_X:
		if (cur_on) {
			mark(cur_p);
			played(go_home(cur_p), "That can't go home yet");
		}
		break;
	case DK_K_Y:	 do_undo(); break;
	case DK_K_L:
	case DK_K_R:	 do_turn(); break;
	}
	mark(cur_on ? cur_p : -1);
}

#ifndef CARDS_TEST
int main(void)
#else
int cards_main(void)
#endif
{
	struct dk_event e;
	int move_x = 0, move_y = 0, moved = 0;

	if (dk_init("cards"))
		return 1;
	if (!load())
		deal();
	dk_input(DK_BOTTOM);
	show();
	for (;;) {
		/* pen moves that queued up are played as the last of them */
		int r = dk_wait(&e, moved ? 0 : step_on ? 90 : -1);

		if (moved && (r <= 0 || e.type != DK_EV_TOUCH || !e.down)) {
			pen_move(move_x, move_y);
			moved = 0;
			if (r == 0)
				continue;
		}
		if (r < 0 || (r && e.type == DK_EV_QUIT)) {
			save();
			return 0;
		}
		if (r == 0) {
			step_on = step_on && finishing() && send_one();
			frame_ok();
		} else if (e.type == DK_EV_SHOW) {
			in_front = e.down;
			if (in_front) {
				dk_screen(DK_LOWER);
				paint(0, 0, DK_W, DK_LOWER_H);
			} else {
				down = 0;
				let_go();
				save();
			}
		} else if (e.type == DK_EV_TOUCH) {
			if (e.down && down) {
				move_x = e.x;
				move_y = e.y;
				moved = 1;
				continue;
			}
			if (e.down)
				pen_down(e.x, e.y);
			else if (down)
				pen_up();
		} else if (e.type == DK_EV_KEY && e.down) {
			key(e.code);
		}
		show();
	}
}
