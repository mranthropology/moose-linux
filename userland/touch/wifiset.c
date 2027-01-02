// SPDX-License-Identifier: GPL-2.0-only
/*
 * wifiset: desk's WiFi panel, on the touch screen: the networks in range,
 * tap one to join it. It runs the wifi command (userland/apps/wifi.c) and
 * reads what that prints, so a network joined here is the one a plain
 * "wifi join" goes back to, and a search that takes 10 seconds doesn't stop
 * the panel from answering.
 *
 *   Stylus   tap a network to join it; the buttons are at the foot
 *   D-pad    moves the frame, A joins; X looks again; Y joins the last one
 *            used; B leaves
 */
#include <fcntl.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../sdk/paint.h"

#define MAX_NETS	16		/* what the ARM7 keeps */
#define NAME		33

static struct net {
	char name[NAME];
	unsigned char channel, locked;
	short sig;
} nets[MAX_NETS];
static int nnets, top, cur, cur_on;

enum { NOTHING, STATUS, SCAN, JOIN, LEAVE };
static int doing, next;			/* the command running, and one to follow */
static int looked;			/* there's been a scan */
static char joined[NAME];		/* the network we're on, or "" */
static char last[NAME];			/* the one wifi.conf remembers */
static char target[NAME];		/* the one being joined */
static char note[64], detail[64];

static char out[2048];			/* what the command printed */
static int have, from = -1;

/* ---- reading the command's answers ---- */

static void copy(char *to, const char *s, int n, int size)
{
	int i;

	if (n > size - 1)
		n = size - 1;
	for (i = 0; i < n; i++)
		to[i] = s[i];
	to[n] = 0;
}

static int line_len(const char *s)
{
	return strcspn(s, "\n");
}

/* "aa:bb:cc:dd:ee:ff ch sig sec NAME", the fields padded with spaces */
static void read_net(const char *s, int n)
{
	struct net t;
	const char *p = s, *end = s + n;
	int i;

	if (n < 32 || s[2] != ':' || s[14] != ':' || s[17] != ' ')
		return;
	p = s + 17;
	t.channel = dk_num(&p);
	t.sig = dk_num(&p);
	if (p != s + 25)
		return;
	t.locked = s[26] != 'o';
	p = s + 31;			/* past " open " or "  wep " */
	if (p >= end)
		return;			/* it doesn't say its name */
	copy(t.name, p, end - p, NAME);
	for (i = 0; i < nnets; i++)	/* more than one access point: the best */
		if (!strcmp(nets[i].name, t.name) && nets[i].locked == t.locked) {
			if (t.sig <= nets[i].sig)
				return;
			break;
		}
	if (i == nnets) {
		if (nnets == MAX_NETS)
			return;
		nnets++;
	}
	for (; i > 0 && nets[i - 1].sig < t.sig; i--)	/* strongest first */
		nets[i] = nets[i - 1];
	nets[i] = t;
}

static void read_last(void)
{
	dk_read("/sd/moose/wifi.conf", last, sizeof(last));
	last[strcspn(last, "\r\n")] = 0;
}

static void say(const char *a, const char *b)
{
	copy(note, a, dk_len(a), sizeof(note));
	copy(note + dk_len(note), b, dk_len(b), sizeof(note) - dk_len(note));
}

static void answer(void)		/* the command has ended */
{
	char *s, *p;
	int n;

	out[have] = 0;
	switch (doing) {
	case STATUS:
		n = joined[0];
		joined[0] = detail[0] = 0;
		if (n)				/* unless it still is */
			say("No longer joined", "");
		for (s = out; *s; s += n + (s[n] == '\n')) {
			n = line_len(s);
			if (strncmp(s, "joined: ", 8))
				continue;
			/* the name can hold anything; what follows it is fixed:
			 * " (MAC), channel N" */
			for (p = s + n; p > s + 8 && strncmp(p, " (", 2); p--)
				;
			copy(joined, s + 8, p - s - 8, NAME);
			copy(detail, p + 1, s + n - p - 1, sizeof(detail));
		}
		if (joined[0])
			say("Joined ", joined);
		else if (!looked)
			next = SCAN;
		break;
	case SCAN:
		nnets = top = cur = 0;
		looked = 1;
		note[0] = 0;
		for (s = out; *s; s += n + (s[n] == '\n')) {
			n = line_len(s);
			read_net(s, n);
			if (!strncmp(s, "scan: ", 6) || !strncmp(s, "radio: ", 7))
				copy(note, s, n, sizeof(note));	/* what's wrong */
		}
		if (!note[0])
			say(nnets ? "Tap a network to join it" : "No networks found", "");
		break;
	case JOIN:
		joined[0] = 0;
		if (strstr(out, ": joined")) {
			next = STATUS;		/* its address, for the top screen */
			read_last();
			break;
		}
		/* past the "looking for" line, the driver's reason */
		s = out;
		while ((p = strchr(s, '\n')) && p[1])
			s = p + 1;
		n = line_len(s);
		if (!strncmp(s, "join: no network named", 22))
			say("Can't find ", target);
		else if (n)
			copy(note, s, n, sizeof(note));
		else
			say("Couldn't join ", target);
		break;
	case LEAVE:
		joined[0] = detail[0] = 0;
		say("Left the network", "");
		if (!looked)
			next = SCAN;
		break;
	}
}

/* ---- running it ---- */

#ifndef WIFISET_TEST
static int child;

static int run(const char *cmd, const char *arg)	/* 1: started */
{
	int p[2];

	if (pipe(p))
		return 0;
	child = vfork();
	if (child == 0) {
		close(DK_EVENTS_FD);	/* desk sees us end even if it runs on */
		close(DK_DRAW_FD);
		dup2(p[1], 1);
		dup2(p[1], 2);
		close(p[0]);
		close(p[1]);
		execl("/bin/wifi", "wifi", cmd, arg, (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	if (child < 0) {
		close(p[0]);
		return 0;
	}
	from = p[0];
	return 1;
}

static int collect(void)		/* some more of its answer; 0: the end */
{
	char drop[64];
	int room = sizeof(out) - 1 - have, n;

	n = room ? read(from, out + have, room) : read(from, drop, sizeof(drop));
	if (n > 0) {
		if (room)
			have += n;
		return 1;
	}
	close(from);
	from = -1;
	waitpid(child, NULL, 0);
	return 0;
}
#else
static int run(const char *cmd, const char *arg);
static int collect(void);
#endif

static void begin(int what)
{
	static const char *const cmds[] = { "", "status", "scan", "join", "leave" };

	if (doing)
		return;
	have = 0;
	if (what == SCAN)
		say("Looking for networks...", "");
	else if (what == JOIN)
		say("Joining ", target);
	if (run(cmds[what], what == JOIN ? target : NULL))
		doing = what;
	else
		say("Couldn't run the wifi command", "");
}

/* ---- drawing ---- */

#define HEAD	24
#define ROW	20
#define ROWS	6
#define FOOT	(HEAD + ROWS * ROW)	/* 144 */
#define BTN_Y	(FOOT + 2)
#define BTN_H	(DK_LOWER_H - BTN_Y - 1)
#define BTN1_W	70
#define BTN2_X	(BTN1_W + 4)
#define BTN3_W	52
#define BTN3_X	(DK_W - BTN3_W - 2)
#define BTN2_W	(BTN3_X - BTN2_X - 4)

#define C_BG	DK_GREY(3)
#define C_ROW	DK_GREY(1)
#define C_DIM	DK_GREY(10)
#define C_ON	DK_RGB(1, 4, 1)
#define C_BTN	DK_RGB(1, 1, 3)

/* s in a space w wide: small if it must, and cut if even that won't do */
static void fit(int x, int y, int w, const char *s, int c)
{
	char t[NAME + 32];
	int z = 8 * dk_len(s) <= w ? 2 : 1;

	copy(t, s, w / (4 * z), sizeof(t));
	pt_text(x, z == 2 ? y : y + 3, t, z, c);
}

static void draw_row(int i)
{
	int y = HEAD + (i - top) * ROW, b, ink;
	struct net *t = &nets[i];

	if (!pt_hits(0, y, DK_W, ROW))
		return;
	ink = t->locked ? C_DIM : DK_WHITE;
	pt_fill(0, y, DK_W, ROW - 1, C_ROW);
	for (b = 0; b < 4; b++)		/* how strong: the number is the chip's */
		pt_fill(6 + 5 * b, y + 13 - 3 * b, 4, 3 + 3 * b,
			t->sig > 40 * b ? ink : DK_GREY(5));
	fit(32, y + 4, t->locked ? 176 : 190, t->name, ink);
	if (t->locked)
		pt_text(DK_W - 44, y + 4, "LOCK", 2, C_DIM);
	else if (!strcmp(t->name, joined))
		pt_text(DK_W - 28, y + 4, "ON", 2, C_ON);
	if (cur_on && i == cur)
		pt_frame(0, y, DK_W, ROW - 1, 2, DK_RGB(5, 3, 0));
}

static void draw(void)
{
	int i, paper = doing ? DK_GREY(5) : C_BTN, ink = doing ? C_DIM : DK_WHITE;

	pt_fill(0, 0, DK_W, DK_LOWER_H, C_BG);
	fit(6, 6, DK_W - 12, note, joined[0] ? C_ON : DK_YELLOW);
	for (i = top; i < nnets && i < top + ROWS; i++)
		draw_row(i);
	pt_button(2, BTN_Y, BTN1_W - 2, BTN_H, joined[0] ? "LEAVE" : "SCAN", paper, ink);
	if (last[0] && !joined[0]) {	/* the one used before, by name */
		pt_fill(BTN2_X, BTN_Y, BTN2_W, BTN_H, paper);
		pt_text(BTN2_X + 4, BTN_Y + 8, "JOIN", 1, ink);
		fit(BTN2_X + 24, BTN_Y + 5, BTN2_W - 26, last, ink);
	}
	if (nnets > ROWS)
		pt_button(BTN3_X, BTN_Y, BTN3_W, BTN_H, "MORE", C_BTN, DK_WHITE);
}

static int in_front;

static void paint(void)
{
	if (in_front)
		pt_paint(0, 0, DK_W, DK_LOWER_H, draw);
}

static void upper(int all)
{
	static const char *const help[] = {
		"Tap a network, or press A on it, to join it.",
		"Only open networks work so far, not those marked LOCK.",
		"",
		"X  look again     Y  join the last one used     B  leave",
	};
	unsigned int i;

	dk_screen(DK_UPPER);
	if (all) {
		dk_fill(0, 0, DK_W, DK_H, C_BG);
		dk_text2(112, 24, "WiFi", DK_WHITE, C_BG);
		for (i = 0; i < sizeof(help) / sizeof(help[0]); i++)
			dk_text(16, 120 + 12 * i, help[i], DK_GREY(18), C_BG);
	}
	dk_fill(0, 52, DK_W, 44, C_BG);
	dk_text((128 - 2 * dk_len(note)) & ~3, 54, note, DK_YELLOW, C_BG);
	dk_text(128 - 2 * dk_len(detail), 72, detail, DK_GREY(18), C_BG);
}

/* ---- what the user does ---- */

static void join(const char *name)
{
	if (doing || !name[0])
		return;
	copy(target, name, dk_len(name), NAME);
	begin(JOIN);
}

static void choose(int i)
{
	if (i < 0 || i >= nnets || doing)
		return;
	if (nets[i].locked)
		say("Only open networks work so far", "");
	else if (strcmp(nets[i].name, joined))
		join(nets[i].name);
}

static void look(void)
{
	if (joined[0])
		say("Leave the network to look for others", "");
	else
		begin(SCAN);
}

static void more(void)
{
	top = top + ROWS < nnets ? top + ROWS : 0;
	cur = top;
}

static void tap(int x, int y)
{
	cur_on = 0;
	if (y >= HEAD && y < FOOT) {
		choose(top + (y - HEAD) / ROW);
	} else if (y >= FOOT) {
		if (x < BTN1_W)
			begin(joined[0] ? LEAVE : SCAN);
		else if (x >= BTN3_X)
			more();
		else if (!joined[0])
			join(last);
	}
}

static void key(int code)
{
	switch (code) {
	case DK_K_UP:
	case DK_K_DOWN:
		if (!nnets)
			break;
		if (cur_on)
			cur = (cur + (code == DK_K_DOWN ? 1 : nnets - 1)) % nnets;
		cur_on = 1;
		top = cur / ROWS * ROWS;
		break;
	case DK_K_A:
		if (cur_on)
			choose(cur);
		else
			cur_on = nnets > 0;
		break;
	case DK_K_X:	look(); break;
	case DK_K_Y:
		if (!joined[0])
			join(last);
		break;
	case DK_K_B:
		if (joined[0])
			begin(LEAVE);
		break;
	}
}

int main(void)
{
	struct dk_event e;
	int down = 0;

	if (dk_init("wifi"))
		return 1;
	dk_input(DK_BOTTOM);
	read_last();
	begin(STATUS);
	upper(1);
	for (;;) {
		int r = dk_wait_fd(&e, -1, from);

		if (r < 0 || (r == 1 && e.type == DK_EV_QUIT))
			return 0;
		if (r == 2) {
			if (collect())
				continue;
			next = NOTHING;
			answer();
			doing = NOTHING;
			if (next)
				begin(next);
		} else if (e.type == DK_EV_SHOW) {
			in_front = e.down;
			down = 0;
			if (in_front && !doing)
				begin(STATUS);	/* a terminal may have changed it */
		} else if (e.type == DK_EV_TOUCH) {
			if (e.down && down)
				continue;
			down = e.down;
			if (!down)
				continue;
			tap(e.x, e.y);
		} else if (e.type == DK_EV_KEY && e.down) {
			key(e.code);
		} else {
			continue;
		}
		paint();
		upper(0);
	}
}
