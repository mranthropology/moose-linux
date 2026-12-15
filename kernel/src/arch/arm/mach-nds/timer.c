// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS / DSi ARM9 timers.
 *
 * Four 16-bit up-counters at 0x04000100, 4 bytes apart:
 *   +0 CNT_L  read: current count; write: reload value (loaded on start)
 *   +2 CNT_H  bits 0-1 prescaler (F/1, F/64, F/256, F/1024), bit 2 count-up
 *             (cascade from the previous timer), bit 6 IRQ on overflow,
 *             bit 7 start
 * F is the 33.513982 MHz bus clock.
 *
 * Timers 0+1 cascade into a free-running 32-bit clocksource and sched_clock
 * at F (wraps every 128 s). Timer 2 at F/64 (2 us resolution, 125 ms max)
 * is the clockevent, periodic or oneshot. Timer 3 is left free.
 */
#include <linux/clockchips.h>
#include <linux/clocksource.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>
#include <linux/sched_clock.h>

#define TM_CNT_L(n)	((n) * 4)
#define TM_CNT_H(n)	((n) * 4 + 2)
#define TM_DIV_1	0
#define TM_DIV_64	1
#define TM_CASCADE	BIT(2)
#define TM_IRQ		BIT(6)
#define TM_START	BIT(7)

#define NDS_BUS_HZ	33513982

static void __iomem *tm_base;
static u32 cev_reload_periodic;

static u32 nds_counter_read(void)
{
	u16 hi, lo, hi2;

	/* Read high, low, high: if the low half wrapped in between, re-read */
	hi = readw_relaxed(tm_base + TM_CNT_L(1));
	lo = readw_relaxed(tm_base + TM_CNT_L(0));
	hi2 = readw_relaxed(tm_base + TM_CNT_L(1));
	if (hi != hi2)
		lo = readw_relaxed(tm_base + TM_CNT_L(0));
	return (u32)hi2 << 16 | lo;
}

static u64 nds_clocksource_read(struct clocksource *cs)
{
	return nds_counter_read();
}

static u64 notrace nds_sched_clock_read(void)
{
	return nds_counter_read();
}

static struct clocksource nds_clocksource = {
	.name	= "nds-timer01",
	.rating	= 200,
	.read	= nds_clocksource_read,
	.mask	= CLOCKSOURCE_MASK(32),
	.flags	= CLOCK_SOURCE_IS_CONTINUOUS,
};

/* Timer 2: stop, load the reload value, start (the reload is taken on start) */
static void nds_cev_start(u16 ticks)
{
	writew_relaxed(0, tm_base + TM_CNT_H(2));
	writew_relaxed(0x10000 - ticks, tm_base + TM_CNT_L(2));
	writew_relaxed(TM_START | TM_IRQ | TM_DIV_64, tm_base + TM_CNT_H(2));
}

static int nds_cev_shutdown(struct clock_event_device *evt)
{
	writew_relaxed(0, tm_base + TM_CNT_H(2));
	return 0;
}

static int nds_cev_set_periodic(struct clock_event_device *evt)
{
	nds_cev_start(cev_reload_periodic);
	return 0;
}

static int nds_cev_set_next_event(unsigned long delta,
				  struct clock_event_device *evt)
{
	nds_cev_start(delta);
	return 0;
}

static struct clock_event_device nds_clockevent = {
	.name			= "nds-timer2",
	.features		= CLOCK_EVT_FEAT_PERIODIC | CLOCK_EVT_FEAT_ONESHOT,
	.rating			= 200,
	.set_state_shutdown	= nds_cev_shutdown,
	.set_state_periodic	= nds_cev_set_periodic,
	.set_state_oneshot	= nds_cev_shutdown,
	.tick_resume		= nds_cev_shutdown,
	.set_next_event		= nds_cev_set_next_event,
};

static irqreturn_t nds_timer_interrupt(int irq, void *dev_id)
{
	struct clock_event_device *evt = dev_id;

	/* The hardware always reloads; a oneshot event must stop it */
	if (clockevent_state_oneshot(evt))
		writew_relaxed(0, tm_base + TM_CNT_H(2));
	evt->event_handler(evt);
	return IRQ_HANDLED;
}

static int __init nds_timer_of_init(struct device_node *node)
{
	u32 rate = NDS_BUS_HZ, cev_rate;
	int irq, ret;

	tm_base = of_iomap(node, 0);
	if (!tm_base)
		return -ENOMEM;
	of_property_read_u32(node, "clock-frequency", &rate);
	cev_rate = rate / 64;

	irq = irq_of_parse_and_map(node, 0);
	if (!irq)
		return -EINVAL;

	/* Free-running 32-bit counter: timer 1 counts timer 0's overflows */
	writew_relaxed(0, tm_base + TM_CNT_H(0));
	writew_relaxed(0, tm_base + TM_CNT_H(1));
	writew_relaxed(0, tm_base + TM_CNT_L(0));
	writew_relaxed(0, tm_base + TM_CNT_L(1));
	writew_relaxed(TM_START | TM_CASCADE, tm_base + TM_CNT_H(1));
	writew_relaxed(TM_START | TM_DIV_1, tm_base + TM_CNT_H(0));

	sched_clock_register(nds_sched_clock_read, 32, rate);
	ret = clocksource_register_hz(&nds_clocksource, rate);
	if (ret)
		return ret;

	cev_reload_periodic = DIV_ROUND_CLOSEST(cev_rate, HZ);
	writew_relaxed(0, tm_base + TM_CNT_H(2));
	ret = request_irq(irq, nds_timer_interrupt, IRQF_TIMER, "nds-timer2",
			  &nds_clockevent);
	if (ret)
		return ret;
	nds_clockevent.cpumask = cpu_possible_mask;
	nds_clockevent.irq = irq;
	clockevents_config_and_register(&nds_clockevent, cev_rate, 2, 0xffff);
	return 0;
}
TIMER_OF_DECLARE(nds_timer, "nintendo,nds-timer", nds_timer_of_init);
