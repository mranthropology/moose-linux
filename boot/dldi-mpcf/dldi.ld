/* SPDX-License-Identifier: GPL-2.0 */
/* The test DLDI driver: one block from the DLDI base, header first. */
ENTRY(_dldi_start)
SECTIONS
{
	. = 0xBF800000;
	.text : {
		*(.header)
		*(.text*)
		*(.rodata*)
		*(.data*)
		*(.bss*) *(COMMON)
		. = ALIGN(4);
		_dldi_end = .;
	}
	/DISCARD/ : { *(.comment) *(.ARM.*) *(.note*) }
	__size_log2 = 10;	/* 1 KB: checked by build-boot.sh */
}
