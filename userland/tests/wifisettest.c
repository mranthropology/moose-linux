// SPDX-License-Identifier: GPL-2.0-only
/*
 * wifisettest: the WiFi panel, on the build machine, with made-up answers
 * from the wifi command (the emulator has no radio). Its replies are written
 * as the driver writes them (mach-nds/wifi.c).
 */
#include "fakedesk.h"
#define WIFISET_TEST
#define main app_main
#include "../touch/wifiset.c"
#undef main

static const char *reply = "";
static char asked[64];
static int running, runs;

static int run(const char *cmd, const char *arg)
{
	if (running)
		die("two commands at once");
	snprintf(asked, sizeof(asked), "%s%s%s", cmd, arg ? " " : "", arg ? arg : "");
	running = from = 5;
	runs++;
	return 1;
}

static int collect(void)		/* in small pieces, as a pipe may give it */
{
	int n = strlen(reply);

	if (!n) {
		running = 0;
		from = -1;
		return 0;
	}
	n = n > 37 ? 37 : n;
	if (n > (int)sizeof(out) - 1 - have)
		die("too long an answer");
	memcpy(out + have, reply, n);
	have += n;
	reply += n;
	return 1;
}

#define HEADER	"scanning...\nbssid             ch  sig  sec ssid\n"
#define NET(ch, sig, sec, name) "00:11:22:33:44:55 " ch " " sig " " sec " " name "\n"

static const char four[] = HEADER
	NET(" 1", "  60", " wep", "Neighbours")
	NET(" 9", " 150", "open", "Test-Net")
	NET(" 6", "  90", "open", "Cafe (free), channel 6")
	NET(" 9", " 170", "open", "Test-Net")
	NET("11", "  20", "open", "")
	NET("11", "  20", "open", "A name that is 32 characters long")
	"6 networks\n";

static const char *const asks[] = {	/* what to do, what it asks, the answer */
	NULL, "status", "radio: off (starts with the first scan)\n",
	"", "scan", four,
	"row 0", "join Test-Net", "looking for Test-Net...\nTest-Net: joined, channel 9, access point 00:11:22:33:44:55\n",
	"", "status", "radio: on, RF type 2, MAC 00:09:bf:00:00:01\njoined: Test-Net (00:11:22:33:44:55), channel 9\n",
	"leave", "leave", "left\n",
	"row 1", "join Cafe (free), channel 6", "looking for Cafe...\njoin: no network named Cafe (free), channel 6 in range\n",
	"row 1", "join Cafe (free), channel 6", "looking for Cafe...\nCafe (free), channel 6: joined, channel 6\n",
	"", "status", "radio: on, RF type 2, MAC 00:09:bf:00:00:01\njoined: Cafe (free), channel 6 (00:11:22:33:44:55), channel 6\n",
	"leave", "leave", "left\n",
	"scan", "scan", HEADER "0 networks\n",
	"scan", "scan", "scanning...\nscan: no answer from the ARM7 (-110)\n",
};
static const char *const notes[] = {	/* what the panel says after each */
	NULL, "Tap a network to join it", NULL, "Joined Test-Net", "Left the network",
	"Can't find Cafe (free), channel 6", NULL, "Joined Cafe (free), channel 6",
	"Left the network", "No networks found", "scan: no answer from the ARM7 (-110)",
};
#define N_ASKS	((int)(sizeof(asks) / sizeof(asks[0]) / 3))

int dk_wait_fd(struct dk_event *e, int ms, int fd)
{
	static int at, shown, idle;

	(void)ms;
	if (in_front)
		check_drawn(draw, DK_W);
	if (!shown) {
		shown = 1;
		*e = (struct dk_event){ DK_EV_SHOW, 1, 0, 0, 0 };
		return 1;
	}
	if (q_at < q_n) {
		*e = queue[q_at++];
		return 1;
	}
	if (fd >= 0) {
		if (runs > at) {		/* a new command */
			if (at == N_ASKS)
				die("one command too many");
			if (at && notes[at - 1] && strcmp(note, notes[at - 1]) && doing == STATUS)
				die("the panel says the wrong thing");
			if (strcmp(asked, asks[3 * at + 1])) {
				fprintf(stderr, "asked \"%s\", not \"%s\"\n", asked, asks[3 * at + 1]);
				die("the wrong command");
			}
			reply = asks[3 * at + 2];
			at++;
			/* taps while it's busy do nothing */
			put_tap(50, HEAD + 5);
			put_tap(10, BTN_Y + 5);
		}
		if (q_at < q_n) {
			*e = queue[q_at++];
			return 1;
		}
		return 2;
	}
	/* quiet: the last answer is in */
	steps = at;
	if (at == 4 && idle == 1 && strncmp(note, "Leave the network", 17))
		die("it doesn't say to leave first");
	if (at == 5 && idle == 3 && strncmp(note, "Only open", 9))
		die("it doesn't say why not");
	if (notes[at - 1] && !(at == 4 && idle == 1) && !(at == 5 && idle == 3) &&
	    strcmp(note, notes[at - 1])) {
		fprintf(stderr, "it says \"%s\", not \"%s\"\n", note, notes[at - 1]);
		die("the panel says the wrong thing");
	}
	if (at == 4) {
		picture("joined");
		if (strcmp(joined, "Test-Net") || nnets != 4 || strcmp(nets[0].name, "Test-Net") ||
		    nets[0].sig != 170 || strcmp(nets[2].name, "Neighbours") || !nets[2].locked)
			die("the list is wrong");
		if (!idle++) {			/* no search while joined */
			put_key(DK_K_X);
			*e = queue[q_at++];
			return 1;
		}
	}
	if (at == 8 && strcmp(joined, "Cafe (free), channel 6"))
		die("a name with brackets is read wrong");
	if (at == 4 && idle == 1)
		idle = 2;
	if (at == 5) {
		picture("list");
		if (idle < 3) {			/* a locked one: only says so */
			idle = 3;
			put_tap(50, HEAD + 2 * ROW + 5);
			*e = queue[q_at++];
			return 1;
		}
	}
	if (at == N_ASKS) {
		*e = (struct dk_event){ DK_EV_QUIT, 0, 0, 0, 0 };
		return 1;
	}
	if (!strncmp(asks[3 * at], "row ", 4))
		put_tap(50, HEAD + (asks[3 * at][4] - '0') * ROW + 5);
	else if (!strcmp(asks[3 * at], "leave") || !strcmp(asks[3 * at], "scan"))
		put_tap(10, BTN_Y + 5);
	else
		die("it should have gone on by itself");
	*e = queue[q_at++];
	return 1;
}
int dk_wait(struct dk_event *e, int ms) { return dk_wait_fd(e, ms, -1); }

int main(int argc, char **argv)
{
	prefix = argc > 1 ? argv[1] : NULL;
	app_main();
	printf("wifisettest: %d commands: all as it should be\n", runs);
	return 0;
}
