// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS / DSi (ARM9 side) machine description.
 *
 * Everything is probed from the device tree: the interrupt controller
 * (irq.c, via irqchip_init) and the timers (timer.c, via timer_probe).
 */
#include <asm/mach/arch.h>

static const char *const nds_dt_compat[] __initconst = {
	"nintendo,nds",
	"nintendo,dsi",
	NULL,
};

DT_MACHINE_START(NDS_DT, "Nintendo DS/DSi")
	.dt_compat	= nds_dt_compat,
MACHINE_END
