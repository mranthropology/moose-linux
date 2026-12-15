/* SPDX-License-Identifier: GPL-2.0
 * ARM7 companion firmware: entry. The loader starts us at 0x037F8000
 * (shared WRAM, mapped to the ARM7) with IRQs in an unknown state.
 */
	.arm
	.section .text.start, "ax"
	.global	_start
_start:
	msr	cpsr_c, #0xdf		@ System mode, IRQ and FIQ off
	mov	r0, #0x04000000
	str	r0, [r0, #0x208]	@ IME = 0 (bit 0 clear)
	ldr	sp, =0x0380fd80		@ top of ARM7 IWRAM, below the BIOS area
	ldr	r0, =__bss_start
	ldr	r1, =__bss_end
	mov	r2, #0
1:	cmp	r0, r1
	strlo	r2, [r0], #4
	blo	1b
	bl	main
2:	b	2b
