/* SPDX-License-Identifier: GPL-2.0 */
ENTRY(_start)
SECTIONS
{
	. = 0x037F8000;		/* 32 KiB shared WRAM, then ARM7 IWRAM */
	.text : {
		*(.text.start)
		*(.text*)
		*(.rodata*)
		*(.data*)
		. = ALIGN(4);
	}
	.bss (NOLOAD) : {
		__bss_start = .;
		*(.bss*)
		*(COMMON)
		. = ALIGN(4);
		__bss_end = .;
	}
	ASSERT(__bss_end <= 0x03800000, "ARM7 firmware outgrew shared WRAM")
	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.attributes) *(.comment) *(.note*) }
}
