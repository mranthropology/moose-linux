/* SPDX-License-Identifier: GPL-2.0
 * ARM7 <-> ARM9 IPC FIFO protocol, version 1. Shared with the kernel's
 * arch/arm/mach-nds/arm7.c (keep the two in step).
 *
 * Every message is one 32-bit word; bits 31:28 are the type.
 *
 * ARM7 -> ARM9
 *   HELLO  0x1  [15:0] protocol version. Sent once at start.
 *   INPUT  0x2  [24] X held  [25] Y held  [26] pen down  [27] lid closed
 *               [11:0] touch ADC x, [23:12] touch ADC y (0 if pen up).
 *               Sent when anything changes, checked once a frame.
 */
#ifndef NDS_ARM7_PROTO_H
#define NDS_ARM7_PROTO_H

#define NDS_ARM7_PROTO_VERSION	1

#define NDS_MSG_TYPE(w)		((w) >> 28)
#define NDS_MSG(t)		((unsigned int)(t) << 28)
#define NDS_MSG_HELLO		0x1
#define NDS_MSG_INPUT		0x2

#define NDS_IN_X		(1u << 24)
#define NDS_IN_Y		(1u << 25)
#define NDS_IN_PEN		(1u << 26)
#define NDS_IN_LID		(1u << 27)
#define NDS_IN_ADC_X(w)		((w) & 0xfff)
#define NDS_IN_ADC_Y(w)		(((w) >> 12) & 0xfff)

#endif
