/* SPDX-License-Identifier: GPL-2.0 */
/*
 * DLDI header for the test driver (mpcf.c): DeSmuME's emulated GBA-slot
 * CompactFlash. Linked at the usual DLDI base, 0xBF800000; a patcher moves
 * it to the stub and fixes every word that points into it (FIX_ALL).
 */
	.section .header, "ax"
	.global	_dldi_start
_dldi_start:
	.word	0xbf8da5ed
	.ascii	" Chishm\0"
	.byte	1			@ version
	.byte	__size_log2		@ driver size, log2 (from the link script)
	.byte	0x01			@ FIX_ALL
	.byte	0			@ space: the app's stub says
	.ascii	"Moose test: DeSmuME CompactFlash"
	.org	_dldi_start + 0x40
	.word	_dldi_start, _dldi_end	@ text start, data end
	.word	_dldi_end, _dldi_end	@ glue
	.word	_dldi_end, _dldi_end	@ GOT
	.word	_dldi_end, _dldi_end	@ BSS
	.ascii	"MPCF"
	.word	0x13			@ can read, can write, GBA slot
	.word	mpcf_ok, mpcf_ok, mpcf_read, mpcf_write, mpcf_ok, mpcf_ok
	.org	_dldi_start + 0x80
