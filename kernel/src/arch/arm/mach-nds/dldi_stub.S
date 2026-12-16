/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Nintendo DS: the DLDI stub. A flashcart's loader finds this header in
 * the ARM9 binary (magic, then " Chishm", 4-byte aligned) and overwrites
 * the whole area with its own SD driver, relocated to run here (it reads
 * our run address from the "text start" field). mach-nds/dldi.c then calls
 * it. Until something patches it, every function fails and the name says
 * so. The stub is in .data, so the kernel Image holds it at its run
 * address.
 *
 * Layout (DLDI version 1): magic, " Chishm\0", version, driver size
 * (log2), fix flags, allocated space (log2), name (48 bytes), then from
 * 0x40 the section addresses, ioType, features and six function pointers,
 * and the code from 0x80.
 */
#define DLDI_SPACE_LOG2	14		/* 16 KB: room for most drivers */

	.data
	.balign	32
	.global	nds_dldi
nds_dldi:
	.word	0xbf8da5ed
	.ascii	" Chishm\0"
	.byte	1			@ version
	.byte	DLDI_SPACE_LOG2		@ driver size (this stub's, log2)
	.byte	0			@ fix flags: nothing to fix here
	.byte	DLDI_SPACE_LOG2		@ space allocated for a driver
	.ascii	"Moose Linux: no driver patched in"
	.org	nds_dldi + 0x40
	.word	nds_dldi		@ text start: where this runs
	.word	nds_dldi_end		@ data end
	.word	nds_dldi_end, nds_dldi_end	@ glue
	.word	nds_dldi_end, nds_dldi_end	@ GOT
	.word	nds_dldi_end, nds_dldi_end	@ BSS
	.ascii	"NONE"			@ ioType
	.word	0			@ features: can't read, can't write
	.word	1f, 1f, 1f, 1f, 1f, 1f	@ startup ... shutdown
	.org	nds_dldi + 0x80
	.arm
1:	mov	r0, #0			@ every function: false
	bx	lr
nds_dldi_end:
	.org	nds_dldi + (1 << DLDI_SPACE_LOG2)
