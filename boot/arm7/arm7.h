/* SPDX-License-Identifier: GPL-2.0
 * ARM7 <-> ARM9 IPC FIFO protocol, version 5. Shared with the kernel's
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
 *
 * WiFi (v4)
 *   ARM9 -> ARM7  WIFI_BUF  0x7  [27:0] main-RAM address of a struct
 *                                nds_wifi_shared (below) the ARM7 writes
 *                 WIFI_SCAN 0x8  power the radio up if it's off, then scan
 *                                every channel into the shared area
 *   ARM7 -> ARM9  WIFI      0x5  [27:24] event:
 *                 1 UP    the first power-up: [7:0] RF type, 0 if it
 *                         failed, [15:8] error (1 unknown radio, 2 bad
 *                         calibration data, 3 baseband or 4 RF chip
 *                         not answering)
 *                 2 SCAN  done: [7:0] networks in the shared area
 *
 * WiFi joining and data (v5)
 *   ARM9 -> ARM7  WIFI_JOIN  0x9  join the network in the shared area's
 *                                 join_* fields (open networks), using its
 *                                 rx_ring/tx_ring slots for data
 *                 WIFI_LEAVE 0xa  stop (no reply needed; sends JOIN LEFT)
 *   ARM7 -> ARM9  WIFI 0x5 event
 *                 3 JOIN  [7:0] NDS_JOIN_* result, [23:8] 802.11 status or
 *                         reason code; also sent if the network drops us
 *                 4 RING  a slot changed hands (an RX slot filled, a TX
 *                         slot freed). Only a hint: it's dropped if the
 *                         FIFO is full, so the ARM9 also checks on a timer.
 *
 * Looking for one network (v6)
 *   WIFI_SCAN with "want" set in the shared area: only networks named
 *   join_ssid are recorded, and the channels are gone through again, up to
 *   NDS_WIFI_PASSES times, until there is one. A WIFI_SCAN during a scan
 *   starts it over: one SCAN event answers both.
 */
#ifndef NDS_ARM7_PROTO_H
#define NDS_ARM7_PROTO_H

#define NDS_ARM7_PROTO_VERSION	6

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
#define NDS_MSG_WIFI		0x5
#define NDS_REQ_WIFI_BUF	0x7
#define NDS_REQ_WIFI_SCAN	0x8
#define NDS_WIFI_EV_UP		1
#define NDS_WIFI_EV_SCAN	2
#define NDS_WIFI_EV_JOIN	3
#define NDS_WIFI_EV_RING	4
#define NDS_REQ_WIFI_JOIN	0x9
#define NDS_REQ_WIFI_LEAVE	0xa
#define NDS_JOIN_OK		0
#define NDS_JOIN_NO_AUTH	1	/* no answer to authentication */
#define NDS_JOIN_AUTH_REFUSED	2
#define NDS_JOIN_NO_ASSOC	3	/* no answer to association */
#define NDS_JOIN_ASSOC_REFUSED	4
#define NDS_JOIN_LOST		5	/* the network dropped us */
#define NDS_JOIN_RADIO		6	/* the radio isn't working */
#define NDS_JOIN_BAD_REQUEST	7
#define NDS_JOIN_LEFT		8

#define NDS_IN_X		(1u << 24)
#define NDS_IN_Y		(1u << 25)
#define NDS_IN_PEN		(1u << 26)
#define NDS_IN_LID		(1u << 27)
#define NDS_IN_ADC_X(w)		((w) & 0xfff)
#define NDS_IN_ADC_Y(w)		(((w) >> 12) & 0xfff)

/* The WiFi shared area, in main RAM: the ARM7 writes, the ARM9 reads after
 * the SCAN event. Same layout as in mach-nds/wifi.c. */
#define NDS_WIFI_APS		16
#define NDS_WIFI_PASSES		4	/* ~10 s at most, with 13 channels */

struct nds_wifi_ap {
	unsigned char bssid[6];
	unsigned char channel;
	unsigned char rssi;		/* raw RX header byte: higher is stronger */
	unsigned short caps;		/* 802.11 capability: bit 4 privacy (WEP) */
	unsigned char ssid_len;
	unsigned char ssid[32];		/* unprintable bytes are '?' */
	unsigned char pad[5];
} __attribute__((packed));

struct nds_wifi_shared {
	unsigned char mac[6];
	unsigned char rf_type;
	unsigned char naps;
	struct nds_wifi_ap ap[NDS_WIFI_APS];
	/* v5: written by the ARM9 before WIFI_JOIN */
	unsigned char join_bssid[6];
	unsigned char join_channel;
	unsigned char join_ssid_len;
	unsigned char join_ssid[32];
	unsigned int rx_ring, tx_ring;	/* main-RAM addresses, 32-aligned */
	unsigned char rx_slots, tx_slots;
	unsigned char want;		/* v6: scan for join_ssid only */
	unsigned char pad[5];
} __attribute__((packed));

/*
 * A ring slot holds one Ethernet frame (destination, source, EtherType,
 * payload: no FCS). The producer writes data, then len; the consumer
 * reads, then sets len to 0. len has a cache line to itself.
 */
#define NDS_WIFI_SLOT		1536

struct nds_wifi_slot {
	volatile unsigned short len;
	unsigned char pad[30];
	volatile unsigned char data[NDS_WIFI_SLOT];
} __attribute__((aligned(32)));

#endif
