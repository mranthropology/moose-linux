// SPDX-License-Identifier: GPL-2.0-only
/*
 * worm: steer a growing worm to the berries without hitting the walls or
 * itself. D-pad or the touch pad steers (tap on the side you want to turn
 * to); A or Start starts and pauses. It pauses itself when not in front.
 *
 * Each step draws only what changed: the new head, the old head turned to
 * body, the tail cleared (one small batch).
 */
#include "../../sdk/desk.h"

#define CELL		8
#define GW		32
#define GH		22
#define TOP		16		/* score line above the field */

#define C_FIELD		DK_RGB(0, 1, 0)
#define C_HEAD		DK_RGB(3, 5, 1)
#define C_BODY		DK_RGB(1, 4, 0)
#define C_BERRY		DK_RGB(5, 1, 2)
#define C_BAR		DK_GREY(3)

enum { WAIT, RUN, PAUSE, OVER };

static unsigned short body[GW * GH];	/* ring of cells, y * GW + x */
static unsigned char used[GW * GH];
static int head, len, grow, dir, next_dir, berry, score, best, state;
static unsigned int next;		/* when the next step is due */

static const int dx[4] = { 1, 0, -1, 0 }, dy[4] = { 0, 1, 0, -1 };

static void cell(int c, int colour)
{
	dk_fill(c % GW * CELL, TOP + c / GW * CELL, CELL, CELL, colour);
	if (colour == C_BERRY) {
		dk_fill(c % GW * CELL, TOP + c / GW * CELL, CELL, 1, C_FIELD);
		dk_fill(c % GW * CELL + 3, TOP + c / GW * CELL, 2, 1, DK_RGB(1, 3, 0));
	}
}

static void status(const char *msg)
{
	char line[64], *o;

	o = dk_cat(line, "worm   score ");
	o = dk_fmt(o, score, 0);
	o = dk_cat(o, "   best ");
	dk_fmt(o, best, 0);
	dk_fill(0, 0, DK_W, TOP, C_BAR);
	dk_text(4, 6, line, DK_WHITE, C_BAR);
	dk_text(DK_W - 4 - 4 * dk_len(msg), 6, msg, DK_YELLOW, C_BAR);
}

static void place_berry(void)
{
	do
		berry = dk_rand() % (GW * GH);
	while (used[berry]);
	cell(berry, C_BERRY);
}

static void new_game(void)
{
	int i;

	for (i = 0; i < GW * GH; i++)
		used[i] = 0;
	dk_fill(0, TOP, DK_W, DK_H - TOP, C_FIELD);
	len = 3;
	head = len - 1;
	for (i = 0; i < len; i++) {
		body[i] = GH / 2 * GW + 8 + i;
		used[body[i]] = 1;
		cell(body[i], i == head ? C_HEAD : C_BODY);
	}
	dir = next_dir = 0;
	grow = score = 0;
	place_berry();
}

static void step(void)
{
	int h = body[head], x = h % GW + dx[next_dir], y = h / GW + dy[next_dir];
	int tail = body[(head - len + 1 + GW * GH) % (GW * GH)], c;

	dir = next_dir;
	c = y * GW + x;
	if (x < 0 || x >= GW || y < 0 || y >= GH || (used[c] && c != tail)) {
		state = OVER;
		if (score > best)
			best = score;
		status("game over: A");
		return;
	}
	if (grow) {
		grow--;
		len++;
	} else {
		used[tail] = 0;
		cell(tail, C_FIELD);
	}
	cell(h, C_BODY);
	head = (head + 1) % (GW * GH);
	body[head] = c;
	used[c] = 1;
	cell(c, C_HEAD);
	if (c == berry) {
		score++;
		grow += 2;
		status("");
		place_berry();
	}
}

static void turn(int d)
{
	if (state == RUN && d != (dir + 2) % 4)
		next_dir = d;
}

/* a tap on the pad: turn toward the side tapped, from the pad's centre */
static void tap(int x, int y)
{
	x -= DK_PAD_W / 2;
	y -= DK_PAD_H / 2;
	if (x * x > y * y)
		turn(x > 0 ? 0 : 2);
	else
		turn(y > 0 ? 1 : 3);
}

static void start_or_pause(void)
{
	if (state == RUN) {
		state = PAUSE;
		status("paused: A");
		return;
	}
	if (state != PAUSE)
		new_game();
	state = RUN;
	next = dk_ms() + 160;
	status("");
}

int worm_main(void)
{
	struct dk_event e;

	if (dk_init("worm"))
		return 1;
	dk_input(DK_PAD);
	new_game();
	status("A or tap: start");
	for (;;) {
		int speed = 160 - 4 * (score < 20 ? score : 20);
		int left = state == RUN ? (int)(next - dk_ms()) : -1, r;

		r = dk_wait(&e, state == RUN ? (left > 0 ? left : 0) : -1);
		if (r < 0 || (r && e.type == DK_EV_QUIT))
			return 0;
		if (r == 0) {
			step();
			next += speed;
			continue;
		}
		if (e.type == DK_EV_SHOW && !e.down && state == RUN) {
			state = PAUSE;
			status("paused: A");
		} else if (e.type == DK_EV_TOUCH && e.down) {
			if (state == RUN)
				tap(e.x, e.y);
			else
				start_or_pause();
		} else if (e.type == DK_EV_KEY && e.down) {
			switch (e.code) {
			case DK_K_RIGHT: turn(0); break;
			case DK_K_DOWN:	 turn(1); break;
			case DK_K_LEFT:	 turn(2); break;
			case DK_K_UP:	 turn(3); break;
			case DK_K_A:
			case DK_K_START: start_or_pause(); break;
			}
		}
	}
}
