/* SPDX-License-Identifier: GPL-2.0
 * ARM7 placeholder for the Phase 0 first boot: park the CPU.
 * The real companion firmware (touch, sound, RTC, IPC FIFO) is Phase 2.
 */
	.arm
	.global	_start
_start:
	b	_start
