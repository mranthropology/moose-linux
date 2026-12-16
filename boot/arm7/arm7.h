/* SPDX-License-Identifier: GPL-2.0
 * ARM7 <-> ARM9 IPC FIFO protocol, version 3. Shared with the kernel's
 * arch/arm/mach-nds/arm7.c (keep the two in step).
 *
 * Every message is one 32-bit word; bits 31:28 are the type.
 *
 * ARM7 -> ARM9
 *   HELLO  0x1  [15:0] protocol version. Sent once at start.
 *   INPUT  0x2  [24] X held  [25] Y held  [26] pen down  [27] lid closed
 *               [11:0] touch ADC x, [23:12] touch ADC y (0 if pen up).
 *               Sent when anything changes, checked once a frame.
 *   DATE   0x3  the real-time clock, in reply to RTC_GET or RTC_TIME:
 *               [23:16] year 00-99, [15:8] month, [7:0] day (all BCD),
 *               [26:24] weekday 0-6
 *   TIME   0x4  then [23:16] hour 0-23, [15:8] minute, [7:0] second (BCD)
 *
 * ARM9 -> ARM7 (v2)
 *   RTC_GET   0x3  read the clock: the reply is DATE, then TIME
 *   RTC_DATE  0x4  set the clock, first half: DATE's layout
 *   RTC_TIME  0x5  second half: TIME's layout. The ARM7 writes both to
 *                  the clock, then replies with DATE and TIME read back.
 *
 * ARM9 -> ARM7 (v3)
 *   POWEROFF  0x6  switch the DS off (power management chip, system power
 *                  bit). No reply: the power goes.
 */
#ifndef NDS_ARM7_PROTO_H
#define NDS_ARM7_PROTO_H

#define NDS_ARM7_PROTO_VERSION	3

#define NDS_MSG_TYPE(w)		((w) >> 28)
#define NDS_MSG(t)		((unsigned int)(t) << 28)
#define NDS_MSG_HELLO		0x1
#define NDS_MSG_INPUT		0x2
#define NDS_MSG_DATE		0x3
#define NDS_MSG_TIME		0x4
#define NDS_REQ_RTC_GET		0x3
#define NDS_REQ_RTC_DATE	0x4
#define NDS_REQ_RTC_TIME	0x5
#define NDS_REQ_POWEROFF	0x6

#define NDS_IN_X		(1u << 24)
#define NDS_IN_Y		(1u << 25)
#define NDS_IN_PEN		(1u << 26)
#define NDS_IN_LID		(1u << 27)
#define NDS_IN_ADC_X(w)		((w) & 0xfff)
#define NDS_IN_ADC_Y(w)		(((w) >> 12) & 0xfff)

#endif
