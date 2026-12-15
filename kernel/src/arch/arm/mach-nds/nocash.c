// SPDX-License-Identifier: GPL-2.0-only
/*
 * Emulator debug console for the Nintendo DS: no$gba "message" output.
 *
 * An emulator that supports it (no$gba, DeSmuME) prints the zero-terminated
 * string that follows this sequence to its debug log (DeSmuME: stdout):
 *
 *	mov	r12, r12
 *	b	1f
 *	.hword	0x6464, 0
 *	.asciz	"text"
 * 1:
 *
 * The text has to sit inline in the instruction stream, so the stub lives in
 * .data and is rewritten for each chunk, then the I-cache is made coherent.
 * On hardware the sequence is a no-op and a branch, so leaving this on costs
 * only time.
 *
 * The log is read straight from the printk ring buffer, so every message
 * arrives whatever the console loglevel is (the screen keeps its own):
 *  - a deferrable timer copies out new records every 50 ms;
 *  - a kmsg dumper flushes the rest on panic or oops, when timers stop.
 * The first pass, at console_initcall time, replays what the 4 KB buffer
 * still holds from the start of boot.
 *
 * DeSmuME expands "%r0%" style tokens (registers, %frame%, ...) in the text;
 * a lone '%' prints as is.
 */
#include <linux/init.h>
#include <linux/irqflags.h>
#include <linux/kmsg_dump.h>
#include <linux/minmax.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/stringify.h>
#include <linux/timer.h>
#include <asm/cacheflush.h>

#define NOCASH_CHUNK	120

extern char nds_nocash_text[];
void nds_nocash_emit(void);

asm(
"	.pushsection .data, \"aw\"\n"
"	.arm\n"
"	.balign	4\n"
"	.global	nds_nocash_emit\n"
"	.type	nds_nocash_emit, %function\n"
"nds_nocash_emit:\n"
"	mov	r12, r12\n"
"	b	1f\n"
"	.hword	0x6464, 0\n"
"	.global	nds_nocash_text\n"
"nds_nocash_text:\n"
"	.space	" __stringify(NOCASH_CHUNK) " + 1\n"
"	.balign	4\n"
"1:	bx	lr\n"
"	.size	nds_nocash_emit, . - nds_nocash_emit\n"
"	.popsection\n");

/* Caller holds nocash_lock. */
static void nocash_puts(const char *s, size_t n)
{
	unsigned long start = (unsigned long)nds_nocash_emit;
	unsigned long end = (unsigned long)nds_nocash_text + NOCASH_CHUNK + 8;

	while (n) {
		size_t len = min_t(size_t, n, NOCASH_CHUNK);
		size_t i;

		for (i = 0; i < len; i++)
			nds_nocash_text[i] = s[i] ? s[i] : ' ';
		nds_nocash_text[len] = '\0';
		flush_icache_range(start, end);
		nds_nocash_emit();
		s += len;
		n -= len;
	}
}

static struct kmsg_dump_iter nocash_iter;
static DEFINE_RAW_SPINLOCK(nocash_lock);

/*
 * Copy out every record logged since the last call. On panic or oops the
 * lock may be held by the code that died (one CPU): go on without it.
 */
static void nocash_drain(bool dying)
{
	static char line[256];
	unsigned long flags;
	bool locked = true;
	size_t len;

	if (dying) {
		local_irq_save(flags);
		locked = raw_spin_trylock(&nocash_lock);
	} else {
		raw_spin_lock_irqsave(&nocash_lock, flags);
	}
	while (kmsg_dump_get_line(&nocash_iter, false, line, sizeof(line), &len))
		nocash_puts(line, len);
	if (locked)
		raw_spin_unlock(&nocash_lock);
	local_irq_restore(flags);
}

static struct timer_list nocash_timer;

static void nocash_poll(struct timer_list *t)
{
	nocash_drain(false);
	mod_timer(&nocash_timer, jiffies + msecs_to_jiffies(50));
}

static void nocash_dump(struct kmsg_dumper *dumper,
			struct kmsg_dump_detail *detail)
{
	nocash_drain(true);
}

static struct kmsg_dumper nocash_dumper = {
	.dump		= nocash_dump,
	.max_reason	= KMSG_DUMP_OOPS,
};

static int __init nocash_init(void)
{
	kmsg_dump_rewind(&nocash_iter);
	nocash_drain(false);
	kmsg_dump_register(&nocash_dumper);
	timer_setup(&nocash_timer, nocash_poll, TIMER_DEFERRABLE);
	mod_timer(&nocash_timer, jiffies + msecs_to_jiffies(50));
	return 0;
}
console_initcall(nocash_init);
