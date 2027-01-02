// SPDX-License-Identifier: GPL-2.0-only
/*
 * calc: a calculator with large keys, for desk, on the touch screen. After
 * Nugget Linux's Calculator (GPL-2.0, github.com/ActionRetro/nugget-linux).
 *
 *   Stylus   tap the keys
 *   D-pad    moves the frame; A presses that key
 *   B  takes back a digit      X  clears      Start  =
 *
 * The sums done are listed on the top screen. Ten digits are shown; what's
 * carried on with is the whole number behind them.
 */
#include <string.h>

#include "../sdk/paint.h"

#define MAX_TYPED	15		/* digits a double keeps */
#define SHOW		20		/* characters, at most */

static char shown[SHOW + 4] = "0";	/* the number as typed or worked out */
static double value, acc;		/* shown's, and the sum so far */
static char op;				/* waiting for its second number, or 0 */
static int typing;			/* shown is being typed */
static int given;			/* a number was given since op */

/* ---- numbers as text: no stdio, whose floats are big ---- */

static void format(double v, char *o)	/* as %.10g */
{
	char dig[11];
	int e = 0, i, n;

	if (v < 0) {
		*o++ = '-';
		v = -v;
	}
	if (v == 0) {
		dk_cat(o, "0");
		return;
	}
	while (v >= 10)
		v /= 10, e++;
	while (v < 1)
		v *= 10, e--;
	v += 5e-10;			/* rounded to ten digits */
	if (v >= 10)
		v /= 10, e++;
	for (i = 0; i < 10; i++) {
		int d = (int)v;

		d = d > 9 ? 9 : d;
		dig[i] = '0' + d;
		v = (v - d) * 10;
	}
	for (n = 10; n > 1 && dig[n - 1] == '0'; n--)
		;
	if (e < -5 || e > 9) {			/* 1.5e+12 */
		*o++ = dig[0];
		if (n > 1)
			*o++ = '.';
		for (i = 1; i < n; i++)
			*o++ = dig[i];
		*o++ = 'e';
		*o++ = e < 0 ? '-' : '+';
		dk_fmt(o, e < 0 ? -e : e, 0);
		return;
	}
	if (e < 0) {
		*o++ = '0';
		*o++ = '.';
		for (i = -1; i > e; i--)
			*o++ = '0';
	}
	for (i = 0; i < n || i <= e; i++) {
		if (i == e + 1 && e >= 0)
			*o++ = '.';
		*o++ = i < n ? dig[i] : '0';
	}
	*o = 0;
}

static double parse(const char *s)	/* only what's been typed */
{
	double v = 0, scale = 1;
	int neg = *s == '-', dot = 0;

	for (s += neg; *s; s++) {
		if (*s == '.') {
			dot = 1;
			continue;
		}
		v = v * 10 + (*s - '0');
		if (dot)
			scale *= 10;
	}
	v /= scale;			/* once: 0.1 is as near as it can be */
	return neg ? -v : v;
}

/* ---- the sums done, for the top screen ---- */

#define TAPE	11
static char tape[TAPE][64];
static int ntape, tape_new;

static char *symbol(char *o, char c)
{
	*o++ = ' ';
	*o++ = c == '*' ? 'x' : c;
	*o++ = ' ';
	*o = 0;
	return o;
}

static void note_sum(double a, char c, double b, const char *result)
{
	char s[SHOW + 4], *o;

	if (ntape == TAPE) {
		memmove(tape[0], tape[1], sizeof(tape) - sizeof(tape[0]));
		ntape--;
	}
	format(a, s);
	o = symbol(dk_cat(tape[ntape], s), c);
	format(b, s);
	o = symbol(dk_cat(o, s), '=');
	dk_cat(o, result);
	ntape++;
	tape_new = 1;
}

/* ---- the keys ---- */

static void clear(void)
{
	dk_cat(shown, "0");
	value = acc = 0;
	op = typing = given = 0;
}

static void error(const char *why)
{
	clear();
	dk_cat(shown, why);
}

static double size_of(double v) { return v < 0 ? -v : v; }

static int work_out(void)		/* acc op value; 0 if it can't be */
{
	double a = acc, b = value, v;
	int c = op;

	if (c == '/' && b == 0) {
		note_sum(a, c, b, "can't");
		error("Can't divide by 0");
		return 0;
	}
	v = c == '+' ? a + b : c == '-' ? a - b : c == '*' ? a * b : a / b;
	/* 0.1 + 0.2 - 0.3: what's left is only the last bits' error */
	if ((c == '+' || c == '-') && size_of(v) < size_of(a) * 4e-15)
		v = 0;
	if (size_of(v) >= 1e100) {
		note_sum(a, c, b, "too big");
		error("Too big");
		return 0;
	}
	if (size_of(v) < 1e-99)
		v = 0;
	format(v, shown);
	note_sum(a, c, b, shown);
	value = v;
	return 1;
}

static void press(char k)
{
	int l, digits = 0, i;

	if (shown[0] > '9')			/* a message: any key clears it */
		clear();
	l = dk_len(shown);
	for (i = 0; i < l; i++)
		digits += shown[i] >= '0' && shown[i] <= '9';
	if (k == 'C') {
		clear();
	} else if (k == '+' || k == '-' || k == '*' || k == '/') {
		if (op && given && !work_out())
			return;
		acc = value;
		op = k;
		typing = given = 0;
	} else if (k == '=') {
		if (op && !work_out())
			return;
		op = typing = given = 0;
	} else if (k == 'N') {			/* +/- */
		if (shown[0] == '-')
			memmove(shown, shown + 1, l);
		else if (strcmp(shown, "0")) {
			memmove(shown + 1, shown, l + 1);
			shown[0] = '-';
		}
		value = -value;
		given = 1;
	} else if (k == '<') {
		if (!typing || l == 1 || (l == 2 && shown[0] == '-'))
			dk_cat(shown, "0");
		else
			shown[l - 1] = 0;
		value = parse(shown);
		typing = given = 1;
	} else {				/* a digit or the point */
		if (!typing) {
			dk_cat(shown, "0");
			l = digits = 1;
			typing = 1;
		}
		given = 1;
		if (k == '.' ? strchr(shown, '.') != NULL : digits >= MAX_TYPED)
			return;
		if (k != '.' && !strcmp(shown, "0"))
			l = 0;
		shown[l] = k;
		shown[l + 1] = 0;
		value = parse(shown);
	}
}

/* ---- the layout: a display, and five rows of keys ---- */

#define COLS	4
#define ROWS	5
#define TOP	28
#define KW	64
#define KH	28

static const char keys[ROWS * COLS + 1] =
	"C<N/"
	"789*"
	"456-"
	"123+"
	"00.=";			/* the 0 is two wide */

#define C_BG	DK_GREY(2)

static int held = -1, cur = 9, cur_on;

static int key_x(int i) { return i % COLS * KW; }
static int key_y(int i) { return TOP + i / COLS * KH; }

static void draw_key(int i)
{
	int w = keys[i] == '0' ? 2 * KW : KW, x = key_x(i), y = key_y(i);
	int k = keys[i], digit = (k >= '0' && k <= '9') || k == '.';
	int paper = k == '=' ? DK_RGB(5, 2, 0) : digit ? DK_GREY(9) :
		    k == 'C' || k == '<' || k == 'N' ? DK_GREY(5) : DK_RGB(1, 1, 3);
	char s[4] = { k, 0 };

	if (!pt_hits(x, y, w, KH))
		return;
	if (k == 'N')
		dk_cat(s, "+/-");
	else if (k == '<')
		dk_cat(s, "<-");
	else if (k == '*')
		s[0] = 'x';
	pt_fill(x + 1, y + 1, w - 2, KH - 2, held == i ? DK_WHITE : paper);
	if (op == k && !given)			/* waiting for its second number */
		pt_frame(x + 1, y + 1, w - 2, KH - 2, 2, DK_YELLOW);
	if (cur_on && cur == i)
		pt_frame(x + 1, y + 1, w - 2, KH - 2, 2, DK_RGB(5, 3, 0));
	pt_text(x + w / 2 - 4 * dk_len(s) + (dk_len(s) == 1 ? -1 : 1),
		y + (dk_len(s) == 1 ? 6 : 9), s, dk_len(s) == 1 ? 3 : 2,
		held == i ? DK_BLACK : DK_WHITE);
}

static void draw(void)
{
	int i, n = dk_len(shown), z = n <= 19 ? 3 : 2;

	pt_fill(0, 0, DK_W, DK_LOWER_H, C_BG);
	pt_fill(2, 1, DK_W - 4, TOP - 3, DK_RGB(4, 5, 4));
	pt_text(DK_W - 6 - 4 * z * n + z, z == 3 ? 6 : 8, shown, z, DK_BLACK);
	for (i = 0; i < ROWS * COLS; i++)
		if (i != 17)			/* the 0's other half */
			draw_key(i);
}

static int in_front;

static void paint(int x, int y, int w, int h)
{
	if (in_front)
		pt_paint(x, y, w, h, draw);
}

static void paint_key(int i)
{
	paint(key_x(i), key_y(i), keys[i] == '0' ? 2 * KW : KW, KH);
}

static void upper(int all)
{
	int i;

	dk_screen(DK_UPPER);
	if (all) {
		dk_fill(0, 0, DK_W, DK_H, C_BG);
		dk_text(8, DK_H - 12, "A  press    B  <-    X  clear    Start  =",
			DK_GREY(14), C_BG);
	}
	if (!tape_new)
		return;
	tape_new = 0;
	for (i = 0; i < ntape; i++) {
		int y = 168 - 14 * (ntape - i), n = dk_len(tape[i]);
		int w = n <= 30 ? 8 * n : 4 * n;

		dk_fill(0, y, DK_W - 8 - w, 12, C_BG);
		if (n <= 30) {
			dk_text2(DK_W - 8 - w, y, tape[i], DK_WHITE, C_BG);
		} else {
			dk_fill(DK_W - 8 - w, y, w, 12, C_BG);
			dk_text(DK_W - 8 - w, y + 3, tape[i], DK_WHITE, C_BG);
		}
	}
}

static void do_key(int k)
{
	int was = op && !given ? op : 0, now, i;

	press(k);
	now = op && !given ? op : 0;
	paint(0, 0, DK_W, TOP);
	for (i = 0; was != now && i < ROWS * COLS; i++)
		if (keys[i] == was || keys[i] == now)
			paint_key(i);
	upper(0);
}

static void arrow(int dx, int dy)
{
	int old = cur, c = cur % COLS, r = cur / COLS;

	if (!cur_on) {				/* the first press shows it */
		cur_on = 1;
		paint_key(cur);
		return;
	}
	if (dx && keys[cur] == '0')		/* two wide: step off its end */
		c = dx > 0 ? 1 : 0;
	c = (c + dx + COLS) % COLS;
	r = (r + dy + ROWS) % ROWS;
	cur = r * COLS + c;
	if (cur == 17)
		cur = 16;
	paint_key(old);
	paint_key(cur);
}

static void button(int code)
{
	switch (code) {
	case DK_K_LEFT:	 arrow(-1, 0); break;
	case DK_K_RIGHT: arrow(1, 0); break;
	case DK_K_UP:	 arrow(0, -1); break;
	case DK_K_DOWN:	 arrow(0, 1); break;
	case DK_K_A:
		if (cur_on)
			do_key(keys[cur]);
		else
			arrow(0, 0);
		break;
	case DK_K_B:	 do_key('<'); break;
	case DK_K_X:	 do_key('C'); break;
	case DK_K_START: do_key('='); break;
	}
}

static void pen(int is_down, int x, int y)
{
	static int down;
	int old = held;

	if (is_down && !down && y >= TOP && x >= 0 && x < DK_W) {
		held = (y - TOP) / KH * COLS + x / KW;
		if (held == 17)
			held = 16;
		if (cur_on) {
			cur_on = 0;
			paint_key(cur);
		}
		paint_key(held);
		do_key(keys[held]);	/* as it's touched: quick to use */
	} else if (!is_down && old >= 0) {
		held = -1;
		paint_key(old);
	}
	down = is_down;
}

int main(void)
{
	struct dk_event e;

	if (dk_init("calc"))
		return 1;
	dk_input(DK_BOTTOM);
	upper(1);
	while (dk_wait(&e, -1) > 0 && e.type != DK_EV_QUIT) {
		if (e.type == DK_EV_SHOW) {
			pen(0, 0, 0);
			in_front = e.down;
			paint(0, 0, DK_W, DK_LOWER_H);
		} else if (e.type == DK_EV_TOUCH) {
			pen(e.down, e.x, e.y);
		} else if (e.type == DK_EV_KEY && e.down) {
			button(e.code);
		}
	}
	return 0;
}
