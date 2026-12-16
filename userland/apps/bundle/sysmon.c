// SPDX-License-Identifier: GPL-2.0-only
/*
 * sysmon: CPU and memory over time, and the running processes. Redraws
 * once a second, as one batch, from /proc.
 */
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "../../sdk/desk.h"

#define SAMPLES		120		/* 2 px each */
#define GX		8
#define CPU_Y		32		/* text sits on the 4x6 grid */
#define MEM_Y		80
#define GH		32
#define LIST_Y		120

#define BG		DK_BLACK
#define FRAME		DK_GREY(6)
#define LABEL		DK_GREY(20)
#define CPU_C		DK_RGB(1, 5, 2)
#define MEM_C		DK_RGB(1, 3, 5)

static unsigned char cpu[SAMPLES], mem[SAMPLES];	/* percent */
static char buf[1024];
static long last_busy, last_total, mem_total, mem_free;

static void sample(void)
{
	const char *p;
	long v[8], busy, total = 0;
	int i, pct;

	dk_read("/proc/stat", buf, sizeof(buf));
	p = buf;
	for (i = 0; i < 8; i++)
		total += v[i] = dk_num(&p);	/* user nice system idle iowait ... */
	busy = total - v[3] - v[4];
	pct = total > last_total ?
		100 * (busy - last_busy) / (total - last_total) : 0;
	last_busy = busy;
	last_total = total;

	dk_read("/proc/meminfo", buf, sizeof(buf));
	p = buf;
	mem_total = dk_num(&p);			/* MemTotal: */
	mem_free = dk_num(&p);			/* MemFree: */

	for (i = 0; i < SAMPLES - 1; i++) {
		cpu[i] = cpu[i + 1];
		mem[i] = mem[i + 1];
	}
	cpu[SAMPLES - 1] = pct < 0 ? 0 : pct > 100 ? 100 : pct;
	mem[SAMPLES - 1] = mem_total ?
		100 * (mem_total - mem_free) / mem_total : 0;
}

static void graph(int y, const unsigned char *v, int colour)
{
	int i;

	dk_fill(GX - 1, y - 1, 2 * SAMPLES + 2, GH + 2, FRAME);
	dk_fill(GX, y, 2 * SAMPLES, GH, BG);
	for (i = 0; i < SAMPLES; i++) {
		int h = (v[i] * GH + 50) / 100;

		if (h)
			dk_fill(GX + 2 * i, y + GH - h, 2, h, colour);
	}
}

/*
 * One line per user process: pid, name, state and RAM. statm's sixth
 * field ("data") is, for a FLAT program, its one block of data + bss +
 * stack: its whole RAM, since the code runs in place from ROM. Kernel
 * threads have all zeros there and are left out.
 */
static int process(int row, const char *pid)
{
	char path[32], line[64], *o;
	const char *p, *name;
	long ram;
	int n;

	dk_cat(dk_cat(dk_cat(path, "/proc/"), pid), "/statm");
	if (dk_read(path, buf, sizeof(buf)) <= 0)
		return 0;
	p = buf;
	for (n = 0; n < 6; n++)
		ram = dk_num(&p);
	if (!ram)
		return 0;
	dk_cat(dk_cat(dk_cat(path, "/proc/"), pid), "/stat");
	if (dk_read(path, buf, sizeof(buf)) <= 0)
		return 0;
	name = buf;
	while (*name && *name != '(')
		name++;
	p = buf;
	o = dk_fmt(line, dk_num(&p), 5);
	o = dk_cat(o, "  ");
	n = 0;
	if (*name)
		for (name++; *name && *name != ')' && n < 15; n++)
			*o++ = *name++;
	while (n++ < 17)
		*o++ = ' ';
	while (*name && *name != ' ')
		name++;
	*o++ = name[0] ? name[1] : '?';		/* state letter */
	o = dk_fmt(o, ram * 4, 6);		/* pages to KB */
	dk_cat(o, " KB");
	dk_text(GX, LIST_Y + 6 + 6 * row, line, LABEL, BG);
	return 1;
}

struct dirent64 {
	unsigned long long d_ino;
	long long d_off;
	unsigned short d_reclen;
	unsigned char d_type;
	char d_name[];
};

static void processes(void)
{
	static char dents[512];
	int fd = open("/proc", O_RDONLY | O_DIRECTORY), n, row = 0;

	dk_fill(0, LIST_Y, DK_W, DK_H - LIST_Y, BG);
	dk_text(GX, LIST_Y, "  PID  NAME             S     RAM", DK_YELLOW, BG);
	if (fd < 0)
		return;
	while (row < 11 && (n = syscall(SYS_getdents64, fd, dents, sizeof(dents))) > 0) {
		int off = 0;

		while (off < n && row < 11) {
			struct dirent64 *d = (struct dirent64 *)(dents + off);

			if (d->d_name[0] >= '1' && d->d_name[0] <= '9')
				row += process(row, d->d_name);
			off += d->d_reclen;
		}
	}
	close(fd);
}

static void draw(void)
{
	char line[64], *o;
	long up;
	const char *p;

	dk_read("/proc/uptime", buf, sizeof(buf));
	p = buf;
	up = dk_num(&p);
	o = dk_cat(line, "up ");
	o = dk_fmt(o, up / 3600, 0);
	*o++ = ':';
	*o++ = '0' + up / 600 % 6;
	*o++ = '0' + up / 60 % 10;
	*o++ = ':';
	*o++ = '0' + up % 60 / 10;
	*o++ = '0' + up % 10;
	*o = 0;
	dk_fill(0, 0, DK_W, 18, DK_GREY(3));
	dk_text(4, 6, "System monitor", DK_WHITE, DK_GREY(3));
	dk_text(DK_W - 4 - 4 * dk_len(line), 6, line, LABEL, DK_GREY(3));

	o = dk_cat(line, "CPU ");
	o = dk_fmt(o, cpu[SAMPLES - 1], 3);
	dk_cat(o, "%   last 2 minutes");
	dk_fill(0, 18, DK_W, CPU_Y - 19, BG);
	dk_text(GX, CPU_Y - 8, line, LABEL, BG);
	graph(CPU_Y, cpu, CPU_C);

	o = dk_cat(line, "memory ");
	o = dk_fmt(o, mem_free, 0);
	o = dk_cat(o, " KB free of ");
	o = dk_fmt(o, mem_total, 0);
	dk_cat(o, " KB");
	dk_fill(0, MEM_Y - 15, DK_W, 14, BG);
	dk_text(GX, MEM_Y - 8, line, LABEL, BG);
	graph(MEM_Y, mem, MEM_C);

	processes();
}

int sysmon_main(void)
{
	struct dk_event e;
	unsigned int next;
	int shown = 1;

	if (dk_init("sysmon"))
		return 1;
	dk_fill(0, 0, DK_W, DK_H, BG);
	sample();
	draw();
	next = dk_ms() + 1000;
	for (;;) {
		int left = (int)(next - dk_ms()), r;

		r = dk_wait(&e, left > 0 ? left : 0);
		if (r < 0 || (r && e.type == DK_EV_QUIT))
			return 0;
		if (r && e.type == DK_EV_SHOW && (shown = e.down))
			draw();
		if (r == 0) {
			sample();		/* keep the history while hidden */
			if (shown)
				draw();
			next += 1000;
		}
	}
}
