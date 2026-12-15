// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS / DSi (ARM9 side) machine description.
 *
 * Everything is probed from the device tree: the interrupt controller
 * (irq.c, via irqchip_init) and the timers (timer.c, via timer_probe).
 */
#include <linux/init.h>
#include <linux/printk.h>

#include <asm/mach/arch.h>

/*
 * MPU region 3: the 2D engines' background VRAM, 0x06000000-0x063fffff,
 * read/write from user mode, uncached, never executable. Programs then
 * draw on the screens through mmap() of /dev/fb0 (top, engine A, VRAM A+B
 * at 0x06000000) and /dev/fb1 (bottom, engine B, VRAM C at 0x06200000).
 * proc-arm946.S leaves user mode only RAM (rw) and the ROMfs (r); I/O
 * registers, palettes and the rest of VRAM stay privileged.
 *
 * On a one-user handheld this is the DSLinux trade: any program can scribble
 * on the screens, but not on hardware registers or the kernel.
 */
#define VRAM_BG_BASE	0x06000000
#define REGION_4MB	(21 << 1)		/* size 2^(21+1) */
#define AP_SHIFT_R3	12
#define AP_USER_RW	3

static int __init nds_mpu_vram(void)
{
	u32 dap;

	asm volatile("mcr p15, 0, %0, c6, c3, 0"
		     : : "r" (VRAM_BG_BASE | REGION_4MB | 1));
	asm volatile("mrc p15, 0, %0, c5, c0, 2" : "=r" (dap));
	dap &= ~(0xf << AP_SHIFT_R3);
	dap |= AP_USER_RW << AP_SHIFT_R3;
	asm volatile("mcr p15, 0, %0, c5, c0, 2" : : "r" (dap));
	/* instruction permissions for region 3 stay 0: no execution */
	pr_info("nds: MPU region 3: BG VRAM %#x-%#x open to user mode\n",
		VRAM_BG_BASE, VRAM_BG_BASE + (4 << 20) - 1);
	return 0;
}
early_initcall(nds_mpu_vram);

static const char *const nds_dt_compat[] __initconst = {
	"nintendo,nds",
	"nintendo,dsi",
	NULL,
};

DT_MACHINE_START(NDS_DT, "Nintendo DS/DSi")
	.dt_compat	= nds_dt_compat,
MACHINE_END
