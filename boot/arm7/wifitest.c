// SPDX-License-Identifier: GPL-2.0
/*
 * wifitest: the ARM7 firmware's network scan, on the build machine, with
 * made-up networks: the emulator has no radio to hear any with.
 * build-boot.sh builds and runs it. The registers are plain memory.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "wifi.c"

static int events, last_event, frames;

void fifo_reply(uint32_t w) { events++; last_event = w; }
int fifo_send(uint32_t w) { return 0; }
void fw_read(uint32_t addr, void *buf, uint32_t n) { memset(buf, 0, n); }

static struct net { const char *name; int ch, rssi, from; } nets[64];
static int nnets;		/* from: the first pass it's heard in */

static void add(const char *name, int ch, int rssi, int from)
{
	nets[nnets++] = (struct net){ name, ch, rssi, from };
}

static void beacon(int id)
{
	struct net *n = &nets[id];
	int l = strlen(n->name);

	memset(frame, 0, sizeof(frame));
	frame[0] = 0x80;
	frame[21] = id + 1;
	frame[37] = l;
	memcpy(frame + 38, n->name, l);
	frame[38 + l] = 3;
	frame[39 + l] = 1;
	frame[40 + l] = n->ch;
	note_network(41 + l, n->rssi);
}

static void request(const char *want)
{
	sh->want = want != 0;
	if (want) {
		sh->join_ssid_len = strlen(want);
		memcpy(sh->join_ssid, want, strlen(want));
	}
	wifi_request((uint32_t)NDS_REQ_WIFI_SCAN << 28);
}

static void run(int limit)
{
	int i;

	for (; scanning && limit--; frames++) {
		for (i = 0; i < nnets; i++)
			if (scan_frames == 5 && nets[i].ch == scan_ch &&
			    scan_pass >= nets[i].from)
				beacon(i);
		wifi_frame();
	}
}

static void check(const char *what, int ok)
{
	if (!ok) {
		printf("wifitest: FAIL: %s (events %d, networks %d, frames %d)\n",
		       what, events, sh->naps, frames);
		exit(1);
	}
	events = frames = nnets = 0;
}

static void *map(uintptr_t a, size_t n)
{
	void *p = mmap((void *)a, n, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);

	if (p == MAP_FAILED) {
		perror("wifitest: mmap");
		exit(1);
	}
	return p;
}

int main(void)
{
	int i, pass = 11 * DWELL_FRAMES, strong = 1;

	map(0x04000000, 0x1000);
	map(0x04800000, 0x10000);
	map(0x02000000, 0x1000);
	wifi_request((uint32_t)NDS_REQ_WIFI_BUF << 28 | 0x02000000);
	state = 1;
	fw[FW_CHANNELS] = 0xfe;			/* 1 to 11 */
	fw[FW_CHANNELS + 1] = 0x0f;

	for (i = 0; i < 20; i++)		/* the strong ones come last */
		add("neighbour", 1 + i / 2, 10 + i, 0);
	request(0);
	run(9999);
	for (i = 0; i < sh->naps; i++)
		strong &= sh->ap[i].rssi >= 14;
	check("a full list keeps the 16 strongest",
	      events == 1 && sh->naps == 16 && strong && frames == pass);

	for (i = 0; i < 40; i++)
		add(i & 1 ? "neighbour" : "DS-Moosf", 1 + i % 8, 200, 0);
	add("Test-Net", 9, 138, 0);
	request("Test-Net");
	run(9999);
	check("the wanted one is found after 40 others", events == 1 &&
	      (last_event & 0xff) == 1 && sh->naps == 1 && frames == pass &&
	      sh->ap[0].channel == 9 && !memcmp(sh->ap[0].ssid, "Test-Net", 8));

	add("Test-Net", 9, 138, 2);
	request("Test-Net");
	run(9999);
	check("missed twice, found the third time",
	      events == 1 && sh->naps == 1 && frames == 3 * pass);

	add("Test-Net", 1, 50, 0);
	add("Test-Net", 11, 90, 0);
	request("Test-Net");
	run(9999);
	check("both of two access points", events == 1 && sh->naps == 2);

	add("Test-Net2", 3, 90, 0);
	request("Test-Net");
	run(9999);
	check("not there: one answer, after every pass", events == 1 &&
	      !(last_event & 0xff) && frames == NDS_WIFI_PASSES * pass);

	add("Test-Net", 2, 90, 0);
	request("elsewhere");
	run(pass + 30);
	request("Test-Net");
	run(9999);
	check("asked again half way: starts over, one answer",
	      events == 1 && sh->naps == 1 && frames == 2 * pass + 30);

	puts("wifitest: 6 checks, all passing");
	return 0;
}
