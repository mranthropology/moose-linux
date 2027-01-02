// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * moose.c: GBADoom's platform layer for Moose Linux (feasibility test).
 *
 * The GBA reads the WAD in place, from the cartridge. Here it is a file on
 * the card, so this file replaces w_wad.c, doom_iwad.c, i_main.c,
 * i_system*.cpp and i_audio.c:
 *   - W_CacheLumpNum reads small and per-level lumps into the zone once
 *   - W_TempLumpNum and W_TexColumn go through caches ("rings"): sprites,
 *     flats and pictures in main RAM, wall texture columns in the video
 *     memory below the two screen pages
 * Sound is stubbed out. Built without __arm__ it is a test program for a PC
 * that writes frames as .ppm files.
 */
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "doomdef.h"
#include "doomstat.h"
#include "d_main.h"
#include "d_event.h"
#include "g_game.h"
#include "i_sound.h"
#include "i_system.h"
#include "i_system_e32.h"
#include "i_video.h"
#include "lprintf.h"
#include "w_wad.h"
#include "z_zone.h"
#include "global_data.h"

#include <sys/mman.h>
#ifdef __linux__
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <sys/ioctl.h>
#endif

extern int z_used, z_peak, z_trace;

int moose_warp, moose_bench;
static int monkey;	/* -bench with random buttons, from this seed */
static const char *press;	/* buttons to press, for the tests */
static int tour;	/* see Moose_Frame */
static int check;	/* print a checksum of every this many frames */
static const char *shots;	/* PC: write frames here */
static int lev_kb = 128, frag_kb;
static int ram_kb = 96, vram_kb = 160, keep_kb = 96;

static unsigned int now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (unsigned int)t.tv_sec * 1000000u + t.tv_nsec / 1000;
}

char *strupr(char *s)
{
	char *p;

	for (p = s; *p; p++)
		if (*p >= 'a' && *p <= 'z')
			*p -= 32;
	return s;
}

/* demo names only, which have no path */
void ExtractFileBase(const char *path, char *dest)
{
	int i;

	memset(dest, 0, 8);
	for (i = 0; i < 8 && path[i] && path[i] != '.'; i++)
		dest[i] = path[i] >= 'a' && path[i] <= 'z' ? path[i] - 32 : path[i];
}

char *itoa(int v, char *s, int base)
{
	(void)base;
	sprintf(s, "%d", v);
	return s;
}

/* ---- the WAD ---- */

static int wad = -1;
static wadinfo_t hdr;
static filelump_t *dir;
static void **pin;		/* lump number -> zone block */
static short (*info)[3];	/* sprites: width, left and top offset */
int w_pintag = PU_STATIC;

static struct { unsigned int n, bytes, us, hits; } st_ram, st_col, st_pin;

static void wad_read(unsigned int ofs, void *dest, int len, unsigned int *us)
{
	unsigned int t = now_us();
	char *d = dest;

	while (len > 0) {
		int n = pread(wad, d, len, ofs);

		if (n <= 0)
			I_Error("WAD read failed at %d", (int)ofs);
		d += n, ofs += n, len -= n;
	}
	if (us)
		*us += now_us() - t;
}

static void wad_open(const char *path)
{
	wad = open(path, O_RDONLY);
	if (wad < 0) {
		fprintf(stderr, "doom: can't open %s\n", path);
		exit(1);
	}
#ifdef POSIX_FADV_RANDOM
	posix_fadvise(wad, 0, 0, POSIX_FADV_RANDOM);	/* no readahead */
#endif
	wad_read(0, &hdr, sizeof(hdr), NULL);
	if (memcmp(hdr.identification, "IWAD", 4) || hdr.numlumps > 4096) {
		fprintf(stderr, "doom: %s isn't a GbaWadUtil WAD\n", path);
		exit(1);
	}
	dir = malloc(hdr.numlumps * sizeof(*dir));
	pin = calloc(hdr.numlumps, sizeof(*pin));
	if (!dir || !pin) {
		fprintf(stderr, "doom: out of memory\n");
		exit(1);
	}
	wad_read(hdr.infotableofs, dir, hdr.numlumps * sizeof(*dir), NULL);
}

const void *W_Header(void) { return &hdr; }
const filelump_t *W_Directory(void) { return dir; }
void W_Init(void) { }

int W_CheckNumForName(const char *name)
{
	char want[8];
	int i;

	strncpy(want, name, 8);
	for (i = hdr.numlumps - 1; i >= 0; i--)
		if (dir[i].name[0] == want[0] && !memcmp(dir[i].name, want, 8))
			break;
	return i;
}

int W_GetNumForName(const char *name)
{
	int i = W_CheckNumForName(name);

	if (i < 0)
		I_Error("W_GetNumForName: %.8s not found", name);
	return i;
}

const char *W_GetNameForNum(int lump) { return dir[lump].name; }

int W_LumpLength(int lump)
{
	if ((unsigned int)lump >= (unsigned int)hdr.numlumps)
		I_Error("W_LumpLength: no lump %d", lump);
	return dir[lump].size;
}

void W_ReadLump(int lump, int ofs, void *dest, int len)
{
	st_pin.n++, st_pin.bytes += len;
	wad_read(dir[lump].filepos + ofs, dest, len, &st_pin.us);
}

/*
 * A level's fixed data (lines, walls, its tree) can be over 130 KB. It goes
 * in video memory no screen uses, bank D, where the kernel has that on, and
 * in the zone otherwise. Video memory takes no byte writes: everything here
 * is in whole words, and lumps start on words in the file too.
 */
static struct { char *base; unsigned int size, used, n; short lump[16]; } lev;

void W_FreeLevel(void)
{
	while (lev.n)
		pin[lev.lump[--lev.n]] = NULL;
	lev.used = 0;
}

const void *W_CacheLumpNum(int lump)
{
	int len = W_LumpLength(lump);

	if (!pin[lump] && w_pintag == PU_LEVEL && len && lev.n < 16 &&
	    !(dir[lump].filepos & 3) && lev.used + ((len + 3) & ~3) <= lev.size) {
		pin[lump] = lev.base + lev.used;
		lev.lump[lev.n++] = lump;
		lev.used += (len + 3) & ~3;
		W_ReadLump(lump, 0, pin[lump], (len + 3) & ~3);
	}
	if (!pin[lump]) {
		if (z_trace)
			printf("lump %.8s %d tag %d\n", dir[lump].name, len, w_pintag);
		Z_Malloc(len ? len : 4, w_pintag, &pin[lump]);
		W_ReadLump(lump, 0, pin[lump], len);
	}
	return pin[lump];
}

/*
 * A ring: blocks are added one after another and, once the ring is full,
 * each new one replaces the oldest. The blocks start with the slot that
 * points to them, which is cleared when they go.
 */
struct ring {
	char *base;
	unsigned int size, head, vict, top;
};
struct blk {
	const void **slot;
	unsigned int len;	/* with this header */
};

static struct ring ram, col;
static const void **lump_at;	/* lump -> ring block */
const byte **w_colblock;
static int colpool, colpool_len;

static void evict(struct ring *r)
{
	struct blk *b = (struct blk *)(r->base + r->vict);

	*b->slot = NULL;
	r->vict += b->len;
}

static void *ring_add(struct ring *r, const void **slot, unsigned int len)
{
	unsigned int need = (len + sizeof(struct blk) + 7) & ~7u;
	struct blk *b;

	if (need > r->size)
		I_Error("cache: %d bytes don't fit", (int)len);
	if (r->head + need > r->size) {
		while (r->vict < r->top)
			evict(r);
		r->top = r->head;
		r->head = r->vict = 0;
	}
	while (r->vict < r->top && r->vict < r->head + need)
		evict(r);
	b = (struct blk *)(r->base + r->head);
	b->slot = slot;
	b->len = need;
	r->head += need;
	*slot = b + 1;
	return b + 1;
}

const void *W_TempLumpNum(int lump)
{
	char *p;
	int len;

	if (pin[lump])
		return pin[lump];
	if (lump_at[lump]) {
		st_ram.hits++;
		return lump_at[lump];
	}
	len = (W_LumpLength(lump) + 3) & ~3;
	st_ram.n++, st_ram.bytes += len;
	/*
	 * Rounding can make R_DrawColumn read up to 127 bytes past the end of
	 * a sprite: zeros, rather than whatever is next in the cache.
	 */
	p = ring_add(&ram, &lump_at[lump], len + 128);
	memset(p + len, 0, 128);
	wad_read(dir[lump].filepos, p, W_LumpLength(lump), &st_ram.us);
	return p;
}

const byte *W_LoadColBlock(int block)
{
	int ofs = block << (COLBLOCK_SHIFT + 7);
	int len = 1 << (COLBLOCK_SHIFT + 7);

	if (len > colpool_len - ofs)
		len = colpool_len - ofs;
	st_col.n++, st_col.bytes += len;
	wad_read(dir[colpool].filepos + ofs,
		 ring_add(&col, (const void **)&w_colblock[block], len),
		 len, &st_col.us);
	return w_colblock[block];
}

const short *W_SpriteInfo(int lump)
{
	short *p = info[lump - _g->firstspritelump];

	if (!p[0]) {
		const patch_t *q = W_TempLumpNum(lump);

		p[0] = q->width, p[1] = q->leftoffset, p[2] = q->topoffset;
	}
	return p;
}

static int meminfo(const char *what)
{
	char buf[1536], *p;
	int fd = open("/proc/meminfo", O_RDONLY), n;

	if (fd < 0)
		return 1 << 20;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, what);
	if (!p && !strcmp(what, "FreeRun:"))	/* not our kernel */
		return meminfo("MemFree:");
	return p ? atoi(p + strlen(what)) : 0;
}

/* vmem: video memory nothing draws on (or NULL) */
static void caches(char *vmem)
{
	int s = W_GetNumForName("S_START"), e = W_GetNumForName("S_END");

	colpool = W_GetNumForName("COLPOOL");
	colpool_len = W_LumpLength(colpool);
	w_colblock = calloc((colpool_len >> (COLBLOCK_SHIFT + 7)) + 1,
			    sizeof(*w_colblock));
	lump_at = calloc(hdr.numlumps, sizeof(*lump_at));
	info = calloc(e - s, sizeof(*info));
	col.size = vram_kb << 10;
	col.base = vmem ? vmem : malloc(col.size);
	if (!col.base || !info || !lump_at || !w_colblock) {
		fprintf(stderr, "doom: out of memory for the caches\n");
		exit(1);
	}
}

/*
 * Main memory comes in runs of free pages (FreeRun, from the kernel, is the
 * longest). The sprite cache takes one; the zone is made of several.
 */
static char *grab(unsigned int *kb, int least)
{
	int run = meminfo("FreeRun:"), spare = meminfo("MemFree:") - keep_kb;
	void *p;

	if (run > spare)
		run = spare;
	if (*kb > (unsigned int)(run > 0 ? run : 0))
		*kb = run > 0 ? run & ~3 : 0;
	if ((int)*kb < least)
		return NULL;
	p = mmap(NULL, *kb << 10, PROT_READ | PROT_WRITE,
		 MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return p == MAP_FAILED ? NULL : p;
}

static int zone_kb = 260, zone_got, zone_areas;

/* The next piece for the zone. Smallest first: see edit.py's Z_Malloc. */
void *Z_Area(unsigned int *size)
{
	static struct { char *p; unsigned int kb; } a[32];
	static int next = -1;

	if (next < 0) {
		for (next = 0; next < 32; next++) {
			a[next].kb = zone_kb - zone_got;
			a[next].p = a[next].kb ? grab(&a[next].kb, 8) : NULL;
			if (!a[next].p)
				break;
			zone_got += a[next].kb;
		}
		zone_areas = next;
		if (!next) {
			fprintf(stderr, "doom: out of memory\n");
			exit(1);
		}
	}
	if (!next)
		return NULL;
	*size = a[--next].kb << 10;
	return a[next].p;
}

/* tests: no run of free memory longer than kb, as after some hours of use */
static int by_address(const void *a, const void *b)
{
	char *x = *(char **)a, *y = *(char **)b;

	return x < y ? -1 : x > y;
}

static void fragment(int kb)
{
	static char *page[256];
	int n, i, run = 0;

	if (!kb)
		return;
	for (n = 0; n < 256 && meminfo("MemFree:") > 48; n++) {
		page[n] = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (page[n] == MAP_FAILED)
			break;
	}
	qsort(page, n, sizeof(*page), by_address);
	for (i = 0; i < n; i++) {
		if (i && page[i] != page[i - 1] + 4096)
			run = 0;
		if (run >= kb) {	/* this one stays */
			run = 0;
			continue;
		}
		munmap(page[i], 4096);
		run += 4;
	}
}

/* ---- screen and buttons ---- */

static unsigned short backbuffer[SCREENWIDTH * SCREENHEIGHT];
static const unsigned short *pal;

unsigned short *I_GetBackBuffer(void) { return backbuffer; }
unsigned short *I_GetFrontBuffer(void) { return backbuffer; }
int I_GetVideoWidth_e32(void) { return SCREENWIDTH; }
int I_GetVideoHeight_e32(void) { return SCREENHEIGHT; }
void I_InitScreen_e32(void) { }
void I_CreateBackBuffer_e32(void) { }

static void post(int down, int key)
{
	event_t ev = { 0 };

	ev.type = down ? ev_keydown : ev_keyup;
	ev.data1 = key;
	D_PostEvent(&ev);
}

/* -bench: walk from the start of E1M1 into the building, looking around */
static const struct { short tic, down, key; } walk[] = {
	{ 10, 1, KEYD_UP }, { 52, 0, KEYD_UP },
	{ 52, 1, KEYD_RIGHT }, { 74, 0, KEYD_RIGHT },
	{ 74, 1, KEYD_UP }, { 130, 0, KEYD_UP },
	{ 130, 1, KEYD_LEFT }, { 200, 0, KEYD_LEFT },
	{ 200, 1, KEYD_B }, { 230, 0, KEYD_B },
	{ 230, 1, KEYD_UP }, { 290, 0, KEYD_UP },
	{ 290, 1, KEYD_RIGHT }, { 400, 0, KEYD_RIGHT },
};

static void bench_keys(void)
{
	static unsigned int i, r = 1;
	static const char k[] = { KEYD_UP, KEYD_UP, KEYD_UP, KEYD_LEFT, KEYD_RIGHT, KEYD_B, KEYD_A, KEYD_DOWN };
	static int held, tic;

	if (monkey && tic == _g->gametic)	/* called by the clock too */
		return;
	tic = _g->gametic;
	if (monkey && tic % 12 == 5) {		/* wander */
		r = r * 1103515245u + monkey;
		if (held)
			post(0, held);
		post(1, held = k[r >> 16 & 7]);
	}
	if (monkey)
		return;
	for (; i < sizeof(walk) / sizeof(*walk) && walk[i].tic <= _g->gametic; i++)
		post(walk[i].down, walk[i].key);
}

#ifdef __linux__

static int fb0 = -1, keys = -1, tty = -1;
static unsigned short *vram;
static size_t vram_len;

static char *screen_open(void)
{
	struct fb_fix_screeninfo fix;
	char path[24], name[32];
	int i;

	fb0 = open("/dev/fb0", O_RDWR);
	if (fb0 < 0 || ioctl(fb0, FBIOGET_FSCREENINFO, &fix))
		return NULL;
	vram_len = fix.smem_len;
	vram = mmap(NULL, vram_len, PROT_READ | PROT_WRITE, MAP_SHARED, fb0, 0);
	if (vram == MAP_FAILED) {
		vram = NULL;
		return NULL;
	}
	for (i = 0; i < 8 && keys < 0; i++) {
		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		keys = open(path, O_RDONLY | O_NONBLOCK);
		if (keys >= 0 && (ioctl(keys, EVIOCGNAME(sizeof(name)), name) <= 0 ||
				  strcmp(name, "nds-keypad")))
			close(keys), keys = -1;
	}
	if (vram_len >= 0x60000 && lev_kb) {
		lev.base = (char *)vram + 0x40000;
		lev.size = lev_kb << 10;
	}
	return (char *)vram + 192 * 512;
}

static void pan(int x)
{
	struct fb_var_screeninfo var;

	if (ioctl(fb0, FBIOGET_VSCREENINFO, &var))
		return;
	var.xoffset = x;
	var.yoffset = 0;
	ioctl(fb0, FBIOPAN_DISPLAY, &var);
}

static void screen_start(void)
{
	unsigned int i, *p = (unsigned int *)vram;

	if (!vram)
		return;
	tty = open("/dev/tty0", O_RDWR);
	ioctl(tty, KDSETMODE, KD_GRAPHICS);
	if (keys >= 0)
		ioctl(keys, EVIOCGRAB, 1);	/* not to the console too */
	for (i = 0; i < 192 * 512 / 4; i++)
		p[i] = 0;
	pan(0);		/* the console scrolls by panning */
}

static void screen_end(void)
{
	static unsigned short r[16], g[16], b[16];
	static const unsigned char vga[16][3] = {
		{ 0, 0, 0 }, { 170, 0, 0 }, { 0, 170, 0 }, { 170, 85, 0 },
		{ 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 }, { 170, 170, 170 },
		{ 85, 85, 85 }, { 255, 85, 85 }, { 85, 255, 85 }, { 255, 255, 85 },
		{ 85, 85, 255 }, { 255, 85, 255 }, { 85, 255, 255 }, { 255, 255, 255 },
	};
	struct fb_cmap c = { 0, 16, r, g, b, NULL };
	int i;

	if (tty < 0)
		return;
	for (i = 0; i < 16; i++)
		r[i] = vga[i][0] * 257, g[i] = vga[i][1] * 257, b[i] = vga[i][2] * 257;
	ioctl(fb0, FBIOPUTCMAP, &c);
	pan(0);
	ioctl(tty, KDSETMODE, KD_TEXT);
	tty = -1;
}

void I_SetPallete_e32(const unsigned short *p)
{
	static unsigned short r[256], g[256], b[256];
	struct fb_cmap c = { 0, 256, r, g, b, NULL };
	int i;

	pal = p;
	for (i = 0; i < 256; i++) {
		r[i] = (p[i] & 31) * 2114;
		g[i] = (p[i] >> 5 & 31) * 2114;
		b[i] = (p[i] >> 10 & 31) * 2114;
	}
	if (fb0 >= 0)
		ioctl(fb0, FBIOPUTCMAP, &c);
}

/*
 * 240x160 in the middle of 256x192, copied onto the page being shown. Two
 * pages and a pan tear far worse: the scroll registers take effect at once,
 * so a pan partway down the screen starts the picture again from its top.
 * That needs a pan that waits for the vertical blank, in the kernel.
 */
static void screen_show(void)
{
	char *d;
	int y;

	if (!vram)
		return;
	d = (char *)vram + 16 * 512 + 8;
	for (y = 0; y < SCREENHEIGHT; y++, d += 512)
		memcpy(d, backbuffer + y * SCREENWIDTH, 240);
}

static void button(int code, int down)
{
	static const struct { short code, key; } map[] = {
		{ BTN_A, KEYD_A }, { KEY_BACKSPACE, KEYD_B },
		{ KEY_TAB, KEYD_SELECT }, { KEY_ENTER, KEYD_START },
		{ KEY_LEFTCTRL, KEYD_R }, { KEY_LEFTSHIFT, KEYD_L },
		{ BTN_DPAD_UP, KEYD_UP }, { BTN_DPAD_DOWN, KEYD_DOWN },
		{ BTN_DPAD_LEFT, KEYD_LEFT }, { BTN_DPAD_RIGHT, KEYD_RIGHT },
	};
	static int held;
	unsigned int k;

	for (k = 0; k < sizeof(map) / sizeof(*map); k++)
		if (map[k].code == code)
			break;
	if (k == sizeof(map) / sizeof(*map))
		return;
	if (down)
		held |= 1 << map[k].key;
	else
		held &= ~(1 << map[k].key);
	/* Start + Select: leave */
	if ((held >> KEYD_START & 1) && (held >> KEYD_SELECT & 1))
		I_Quit_e32();
	post(down, map[k].key);
}

static void keys_read(void)
{
	static unsigned int t0;
	struct input_event ev[8];
	int n, i;

	while (keys >= 0 && (n = read(keys, ev, sizeof(ev))) > 0)
		for (i = 0; i < n / (int)sizeof(*ev); i++)
			if (ev[i].type == EV_KEY && ev[i].value <= 1)
				button(ev[i].code, ev[i].value);

	/* -press "304 28+15": hold each for a second, for the tests */
	if (press && now_us() - t0 > 1000000) {
		static int down[2];

		for (i = 0; i < 2; i++)
			if (down[i])
				button(down[i], 0);
		down[0] = down[1] = 0;
		for (i = 0; i < 2 && *press && *press != ' '; i++) {
			down[i] = strtol(press, (char **)&press, 10);
			if (*press == '+')
				press++;
		}
		if (*press == ' ')
			press++;
		for (i = 0; i < 2; i++)
			if (down[i])
				button(down[i], 1);
		t0 = now_us();
	}
}

#else
static char *screen_open(void) { return NULL; }
static void screen_start(void) { }
static void screen_end(void) { }
static void screen_show(void) { }
static void keys_read(void) { }
void I_SetPallete_e32(const unsigned short *p) { pal = p; }
#endif

void I_ProcessKeyEvents(void)
{
	if (moose_bench)
		bench_keys();
	else
		keys_read();
}

static void shot(int n)
{
	char path[256];
	FILE *f;
	int i;

	snprintf(path, sizeof(path), "%s/f%04d.ppm", shots, n);
	f = fopen(path, "wb");
	if (!f || !pal)
		return;
	fprintf(f, "P6 %d %d 255\n", SCREENWIDTH * 2, SCREENHEIGHT);
	for (i = 0; i < SCREENWIDTH * 2 * SCREENHEIGHT; i++) {
		int c = pal[((byte *)backbuffer)[i]];

		fputc((c & 31) * 8, f), fputc((c >> 5 & 31) * 8, f), fputc((c >> 10 & 31) * 8, f);
	}
	fclose(f);
}

void I_FinishUpdate_e32(const byte *src, const unsigned short *p,
			const unsigned int w, const unsigned int h)
{
	(void)src, (void)p, (void)w, (void)h;
	screen_show();
}

/* ---- time, errors, sound ---- */

int I_GetTime(void)
{
	static unsigned int t0;
	struct timespec t;
	unsigned int ms;

	clock_gettime(CLOCK_MONOTONIC, &t);
	ms = (unsigned int)t.tv_sec * 1000 + t.tv_nsec / 1000000;
	if (!t0)
		t0 = ms - 1000;		/* never 0 */
	return (ms - t0) * 7 / 200;	/* 35 a second */
}

static void stats(void);

void I_Error(const char *error, ...)
{
	va_list v;

	screen_end();
	va_start(v, error);
	lvprintf(error, v);
	va_end(v);
	printf("\n");
	stats();
	fflush(stdout);
	exit(1);
}

static void stats(void)
{
	printf("zone: %d KB used, %d KB most, of %d\n", z_used >> 10, z_peak >> 10, zone_got);
	printf("pinned: %u reads, %u KB, %u ms\n", st_pin.n, st_pin.bytes >> 10, st_pin.us / 1000);
	printf("sprites+flats (%u KB RAM): %u reads, %u KB, %u ms\n",
	       ram.size >> 10, st_ram.n, st_ram.bytes >> 10, st_ram.us / 1000);
	printf("wall textures (%u KB %s): %u reads, %u KB, %u ms\n", col.size >> 10,
#ifdef __linux__
	       vram ? "video" :
#endif
	       "RAM", st_col.n, st_col.bytes >> 10, st_col.us / 1000);
	printf("free: %d KB\n", meminfo("MemFree:"));
}

void I_Quit_e32(void)
{
	screen_end();
	stats();
	exit(0);
}

/* once a frame; the benchmark's numbers, leaving out level loading */
void Moose_Frame(void)
{
	static unsigned int first, last, worst, reads, n, io;
	unsigned int t = now_us(), r = st_ram.n + st_col.n, u = st_ram.us + st_col.us;
	static unsigned int r0, u0;

	/* -tour N: on to the next level, by the normal way out, every N tics */
	if (tour) {
		static int map;

		if (_g->gamestate == GS_LEVEL && _g->gamemap != map) {
			map = _g->gamemap;
			printf("tour: E1M%d, zone %d KB used, biggest free %d KB, level memory %d of %d KB, %d things in the pool\n",
			       map, z_used >> 10, Z_Largest() >> 10, lev.used >> 10, lev.size >> 10, _g->thingPoolSize);
			fflush(stdout);
		}
		if (_g->gamestate == GS_LEVEL && _g->leveltime >= tour)
			G_ExitLevel();
		if (_g->gamestate == GS_FINALE) {
			printf("tour: the end\n");
			n = moose_bench;
		}
	}
	if (n < moose_bench || !moose_bench)
	if (!moose_bench || _g->gamestate != GS_LEVEL || _g->gametic < 3)
		return;
	if (!first) {
		first = last = t;
		r0 = r, u0 = u;
		printf("level loaded, %d KB free\n", meminfo("MemFree:"));
		return;
	}
	if (t - last > worst)
		worst = t - last;
	if (r - reads > io && n)
		io = r - reads;
	reads = r;
	last = t;
	n++;
	if (shots && n % 10 == 0)
		shot(n);
	if (check && n % check == 0) {		/* the same on a PC and here? */
		unsigned int h = 5381;
		int i;

		for (i = 0; i < SCREENWIDTH * SCREENHEIGHT; i++)
			h = h * 33 + backbuffer[i];
		printf("frame %u: %x\n", n, h);
	}
	if ((int)n < moose_bench)
		return;
	t -= first;
	screen_end();
	printf("%u frames in %u ms: %u.%u a second; longest %u ms\n", n, t / 1000,
	       n * 1000 / (t / 1000), n * 10000 / (t / 1000) % 10, worst / 1000);
	printf("card during play: %u reads (at most %u a frame), %u ms\n", r - r0, io, (u - u0) / 1000);
	stats();
	printf("doom-bench done\n");
	exit(0);
}

void I_InitSound(void) { }
int I_StartSound(int id, int channel, int vol, int sep)
{
	(void)id, (void)channel, (void)vol, (void)sep;
	return -1;
}
int I_SoundIsPlaying(int channel) { (void)channel; return 0; }
void I_SetMusicVolume(int v) { (void)v; }
void I_PauseSong(int h) { (void)h; }
void I_ResumeSong(int h) { (void)h; }
void I_PlaySong(int h, int l) { (void)h, (void)l; }
void I_StopSong(int h) { (void)h; }

static void on_signal(int sig)
{
	static const char m[] = "doom: killed by a signal\n";

	screen_end();
	write(2, m, sizeof(m) - 1);
	_exit(128 + sig);
}

int main(int argc, const char *const *argv)
{
	const char *path = "/opt/share/doom.wad";
	char *vmem;
	unsigned int kb;
	int i;

	for (i = 1; i + 1 < argc; i += 2) {
		const char *a = argv[i], *v = argv[i + 1];

		if (!strcmp(a, "-iwad"))
			path = v;
		else if (!strcmp(a, "-warp"))
			moose_warp = atoi(v);
		else if (!strcmp(a, "-bench"))
			moose_bench = atoi(v), moose_warp = moose_warp ? moose_warp : 1;
		else if (!strcmp(a, "-zone"))
			zone_kb = atoi(v);
		else if (!strcmp(a, "-ram"))
			ram_kb = atoi(v);
		else if (!strcmp(a, "-vram"))
			vram_kb = atoi(v);
		else if (!strcmp(a, "-lev"))
			lev_kb = atoi(v);
		else if (!strcmp(a, "-frag"))
			frag_kb = atoi(v);
		else if (!strcmp(a, "-ztrace"))
			z_trace = atoi(v);
		else if (!strcmp(a, "-monkey"))
			monkey = atoi(v);
		else if (!strcmp(a, "-press"))
			press = v;
		else if (!strcmp(a, "-tour"))
			tour = atoi(v);
		else if (!strcmp(a, "-check"))
			check = atoi(v);
		else if (!strcmp(a, "-shots"))
			shots = v;
	}
	/* loading this program left its file in the page cache */
	i = open("/proc/sys/vm/drop_caches", O_WRONLY);
	if (i >= 0) {
		write(i, "1", 1);
		close(i);
	}
	fragment(frag_kb);
	printf("doom: %d KB free, %d KB in one piece\n", meminfo("MemFree:"), meminfo("FreeRun:"));
	signal(SIGSEGV, on_signal);
	signal(SIGBUS, on_signal);
	signal(SIGILL, on_signal);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	wad_open(path);
	vmem = screen_open();
	caches(vmem);
	if (!vmem && lev_kb)		/* PC */
		lev.base = malloc(lev_kb << 10), lev.size = lev_kb << 10;
	kb = ram_kb;
	ram.base = grab(&kb, 32);
	ram.size = kb << 10;
	if (!ram.base) {
		fprintf(stderr, "doom: out of memory for the sprite cache\n");
		exit(1);
	}
	Z_Init();
	printf("doom: %d KB free, zone %d KB in %d pieces, cache %u KB\n",
	       meminfo("MemFree:"), zone_got, zone_areas, ram.size >> 10);
	fflush(stdout);
	screen_start();
	InitGlobals();
	D_DoomMain();
	return 0;
}
