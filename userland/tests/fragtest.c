// SPDX-License-Identifier: GPL-2.0-only
/*
 * fragtest: does a program still start when free memory is in pieces?
 *   fragtest PROGRAM [FILE]
 * Breaks up free memory until no aligned 128 KB block is left, by keeping
 * the first page of each and giving back the other 31, then starts PROGRAM
 * (from the card, so its code must be loaded into RAM in one piece). Then
 * it reads FILE, a big one, so the file cache fills what is left, and
 * starts PROGRAM again, asks for a block only dropping that cache can give,
 * asks for more than there is, and looks for lost pages. The boot test runs it with net, whose code is 75 KB.
 *
 * The idea is from Nugget Linux's userland/tools/fragtest.c. That one takes
 * every free page; this never uses memory up, so it is safe on a kernel
 * that would call in the out-of-memory killer.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#define PG	4096
#define BLOCK	(32 * PG)

/* KB in the biggest aligned free block, from /proc/buddyinfo */
static int biggest(void)
{
	char b[256], *p;
	int fd = open("/proc/buddyinfo", O_RDONLY), n, order, big = 0;

	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	p = strstr(b, "zone");
	if (!p)
		return 0;
	p += 4;
	while (*p == ' ')
		p++;
	while (*p && *p != ' ')		/* the zone's name */
		p++;
	for (order = 0; order < 11; order++)
		if (strtol(p, &p, 10))
			big = 4 << order;
	return big;
}

static int meminfo(const char *key)
{
	static char b[1400];
	char *p;
	int fd = open("/proc/meminfo", O_RDONLY), n;

	n = read(fd, b, sizeof(b) - 1);
	close(fd);
	b[n > 0 ? n : 0] = 0;
	p = strstr(b, key);
	return p ? atoi(p + strlen(key)) : -1;
}

static void state(const char *when)
{
	printf("%s: %d KB free, %d cached, block %d, run %d\n", when,
	       meminfo("MemFree:"), meminfo("\nCached:"), biggest(),
	       meminfo("FreeRun:"));
	fflush(stdout);
}

static void try(const char *prog, const char *when)
{
	int st = -1, pid = vfork();

	if (pid == 0) {
		int fd = open("/dev/null", O_WRONLY);

		dup2(fd, 1);
		dup2(fd, 2);
		execl(prog, prog, (char *)0);
		_exit(126);
	}
	if (pid > 0)
		waitpid(pid, &st, 0);
	printf("%s: %s\n", when, pid > 0 && WIFEXITED(st) &&
	       WEXITSTATUS(st) != 126 ? "started" : "did NOT start");
	fflush(stdout);
}

static char *get(int kb)
{
	char *p = mmap(0, kb * 1024, PROT_READ | PROT_WRITE,
		       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

	return p == MAP_FAILED ? NULL : p;
}

/* KB still free once even a single page is refused: the kernel's reserve */
static int left(const char *reserve)
{
	static struct { char *p; int kb; } got[200];
	int fd = open("/proc/sys/vm/min_free_kbytes", O_WRONLY), n = 0, kb, size;

	write(fd, reserve, strlen(reserve));
	close(fd);
	for (size = 32; size >= 4; size /= 2)
		while (n < 200 && (got[n].p = get(size)))
			got[n++].kb = size;
	kb = meminfo("MemFree:");
	while (n--)
		munmap(got[n].p, got[n].kb * 1024);
	return kb;
}

/*
 * Every page taken, 40 times, with a different number of mappings each time.
 * The kernel keeps a small record of each mapping, and every few dozen need a
 * page of their own: somewhere in here that page is wanted when there is none.
 * The answer must be a plain refusal, not the out-of-memory killer. Returns
 * the rounds done.
 */
static int edge(void)
{
	static char *got[200];
	int round, n, pairs;

	for (round = 0; round < 40; round++) {
		for (n = 0; n < round && (got[n] = get(8)); n++)
			;
		pairs = n;
		while (n < 200 && (got[n] = get(4)))
			n++;
		if (n == 200)
			break;		/* never refused: no test */
		while (n--)
			munmap(got[n], n < pairs ? 8192 : 4096);
	}
	return round;
}

static void blocks(const char *file)
{
	static char buf[PG];
	int fd = open(file, O_RDONLY), run, i, before, after;
	char *p;

	while (read(fd, buf, sizeof(buf)) > 0)
		;
	close(fd);
	/* longer than any run now, so the cache in the gaps must go */
	run = meminfo("FreeRun:");
	p = run < 124 ? get(run + 4) : NULL;
	printf("fragtest 3: run %d, %d KB block: %s\n", run, run + 4,
	       p ? "yes" : "NO");
	if (p)
		munmap(p, (run + 4) * 1024);
	/* no such block: an error, not a hang or a killed program */
	printf("fragtest 4: 2 MB block: %s\n", get(2048) ? "YES?" : "refused");
	/* the same pages back each time */
	before = meminfo("MemFree:");
	for (i = 0; i < 200; i++) {
		p = get(76);
		if (!p)
			break;
		munmap(p, 76 * 1024);
	}
	after = meminfo("MemFree:");
	printf("fragtest 5: %d times 76 KB: %d KB lost\n", i, before - after);
	fflush(stdout);
	/* all of memory taken, with Linux's own reserve and with inittab's */
	before = left("162");
	printf("fragtest 6: reserve 162: %d KB left; 64: %d KB left\n",
	       before, left("64"));
	fflush(stdout);
	printf("fragtest 7: %d times to the last page: refused\n", edge());
	fflush(stdout);
}

int main(int argc, char **argv)
{
	static char buf[PG];
	int n, fd;

	if (argc < 2)
		return 2;
	state("at first");
	for (n = 0; n < 32 && biggest() >= BLOCK / 1024; n++) {
		char *p = mmap(0, BLOCK, PROT_READ | PROT_WRITE,
			       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

		if (p == MAP_FAILED)
			break;
		munmap(p + PG, BLOCK - PG);
	}
	state("in pieces");
	try(argv[1], "fragtest 1");
	if (argc > 2) {
		fd = open(argv[2], O_RDONLY);
		while (read(fd, buf, sizeof(buf)) > 0)
			;
		close(fd);
		state("cache full");
		try(argv[1], "fragtest 2");
		blocks(argv[2]);
	}
	return 0;
}
