/* SPDX-License-Identifier: GPL-2.0
 * ARM9 boot stub for the Phase 0 first boot (emulator only).
 * Loaded at 0x02000000 with the kernel, DTB and ROMfs already in place
 * (boot/mknds.py). Sets up a VRAM framebuffer, turns off caches and the
 * MPU, and enters Linux with r0 = 0, r1 = ~0 (DT boot), r2 = DTB.
 * Not hardware-ready: the D-cache is invalidated, not cleaned.
 */
	.arm
	.global	_start
_start:
	mov	r0, #0x04000000
	mov	r1, #0
	str	r1, [r0, #0x208]	@ IME = 0: no interrupts until Linux has a driver
	str	r1, [r0, #0x210]	@ IE = 0
	mvn	r2, #0
	str	r2, [r0, #0x214]	@ acknowledge pending IF bits

	add	r3, r0, #0x300
	ldr	r1, =0x8003		@ POWCNT1: LCDs on, 2D engine A, A on top screen
	strh	r1, [r3, #4]

	mov	r1, #0x80		@ VRAMCNT_A: bank A enabled, LCDC at 0x06800000
	strb	r1, [r0, #0x240]

	ldr	r1, =0x00020000		@ DISPCNT: display mode 2 (VRAM), bank A
	str	r1, [r0]

	ldr	r3, =ROMFS_ADDR		@ bring-up check: ROMfs magic "-rom1fs-" in place?
	ldr	r1, [r3]
	ldr	r2, =0x6d6f722d
	cmp	r1, r2
	ldreq	r1, =0x03e003e0		@ green: found
	ldrne	r1, =0x001f001f		@ red: missing (BGR555, red = bits 0-4)
	ldr	r3, =0x06800000		@ fill the top screen with that colour
	ldr	r2, =(256 * 192 * 2 / 4)
1:	str	r1, [r3], #4
	subs	r2, r2, #1
	bne	1b

	/*
	 * Write back whatever the loader left dirty in the D-cache (the kernel,
	 * DTB and ROMfs images may still be partly in it), then turn caches and
	 * the MPU off. The kernel's __arm946_setup sets up MPU regions and turns
	 * both caches back on. D-cache: 4 KB, 4 segments x 32 lines x 32 bytes;
	 * index format segment[31:30] | line[9:5] (as libnds DC_FlushAll).
	 */
	mov	r1, #0			@ segment
2:	mov	r2, #0			@ line offset
3:	orr	r3, r1, r2
	mcr	p15, 0, r3, c7, c14, 2	@ clean + invalidate D line by index
	add	r2, r2, #32
	cmp	r2, #1024
	bne	3b
	adds	r1, r1, #0x40000000
	bne	2b
	mov	r1, #0
	mcr	p15, 0, r1, c7, c10, 4	@ drain write buffer

	mrc	p15, 0, r1, c1, c0, 0	@ caches and MPU off, TCMs left on
	bic	r1, r1, #0x1000		@ I-cache
	bic	r1, r1, #0x0005		@ MPU, D-cache
	bic	r1, r1, #0x2000		@ low vectors (0 = ITCM): firmware leaves V set, which
				@ sends exceptions to the BIOS at 0xFFFF0000
	mcr	p15, 0, r1, c1, c0, 0
	mov	r1, #0
	mcr	p15, 0, r1, c7, c5, 0	@ invalidate I-cache
	mcr	p15, 0, r1, c7, c6, 0	@ invalidate D-cache (already clean)

	mov	r0, #0
	mvn	r1, #0
	ldr	r2, =DTB_ADDR
	ldr	r3, =KERNEL_ADDR
	bx	r3
	.ltorg
