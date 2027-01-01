// SPDX-License-Identifier: GPL-2.0
/*
 * ARM7 firmware: the WiFi chip: power up, passive scan, joining an open
 * network, and Ethernet frames to and from the ARM9.
 *
 * The chip is reachable only from the ARM7. On the first scan request we
 * read the WiFi calibration data from the firmware flash, power the chip up
 * and set up its receive ring; then a scan listens on each channel for
 * about 200 ms and records the beacons it hears. Results go straight into
 * the ARM9's shared area (struct nds_wifi_shared in arm7.h), in main RAM.
 * It holds 16 networks: the strongest, where there are more. A join looks
 * for one name, which mustn't be lost among the neighbours' or to a beacon
 * missed: only that name is recorded, and the channels are gone through
 * again until it's heard.
 * Nothing blocks for long: the scan is stepped once a frame from the main
 * loop, and the receive ring is drained while the main loop waits for
 * vblank, so touch and buttons keep working.
 *
 * Register sequences follow GBATEK ("DS Wifi Initialization", "Flowcharts",
 * "Baseband/RF chip", "Firmware Wifi Calibration Data") and, as a
 * cross-check, the MIT-licensed BlocksDS dswifi ARM7 driver. Two radio
 * variants: RF type 2 (original DS, RF9008) and 3 (DS Lite, MM3218).
 * Every busy-wait has a limit: a chip that doesn't answer makes the
 * power-up fail with an error code, never a hang.
 */
#include <stdint.h>
#include "arm7.h"
#include "fw.h"

#define REG16(a)	(*(volatile uint16_t *)(a))
#define POWCNT2		REG16(0x04000304)
#define WIFIWAITCNT	REG16(0x04000206)
#define SPICNT		REG16(0x040001c0)
#define SPIDATA		REG16(0x040001c2)

#define W(x)		REG16(0x04808000 + (x))	/* W_xxx registers */
#define MACRAM(x)	REG16(0x04804000 + (x))	/* 8 KB MAC RAM */

#define W_MODE_RST	0x004
#define W_MODE_WEP	0x006
#define W_TXSTATCNT	0x008
#define W_X_00A		0x00a
#define W_IF		0x010
#define W_IE		0x012
#define W_MACADDR	0x018
#define W_BSSID		0x020
#define W_AID_LOW	0x028
#define W_AID_FULL	0x02a
#define W_TX_RETRYLIMIT	0x02c
#define W_RXCNT		0x030
#define W_WEP_CNT	0x032
#define W_POWER_US	0x036
#define W_POWER_TX	0x038
#define W_POWERSTATE	0x03c
#define W_POWER_048	0x048
#define W_RXBUF_BEGIN	0x050
#define W_RXBUF_END	0x052
#define W_RXBUF_WRCSR	0x054
#define W_RXBUF_WR_ADDR	0x056
#define W_RXBUF_READCSR	0x05a
#define W_RXBUF_GAP	0x062
#define W_RXBUF_GAPDISP	0x064
#define W_TXBUF_GAPDISP	0x076
#define W_TXBUF_BEACON	0x080
#define W_TXREQ_RESET	0x0ac
#define W_TXREQ_SET	0x0ae
#define W_TXBUF_RESET	0x0b4
#define W_PREAMBLE	0x0bc
#define W_RXFILTER	0x0d0
#define W_CONFIG_0D4	0x0d4
#define W_CONFIG_0D8	0x0d8
#define W_RX_LEN_CROP	0x0da
#define W_RXFILTER2	0x0e0
#define W_US_COUNTCNT	0x0e8
#define W_US_COMPARECNT	0x0ea
#define W_CONFIG_0EC	0x0ec
#define W_CMD_COUNTCNT	0x0ee
#define W_US_COMPARE0	0x0f0
#define W_US_COUNT0	0x0f8
#define W_PRE_BEACON	0x110
#define W_POST_BEACON	0x134
#define W_BB_CNT	0x158
#define W_BB_WRITE	0x15a
#define W_BB_READ	0x15c
#define W_BB_BUSY	0x15e
#define W_BB_MODE	0x160
#define W_BB_POWER	0x168
#define W_RF_DATA2	0x17c
#define W_RF_DATA1	0x17e
#define W_RF_BUSY	0x180
#define W_RF_CNT	0x184
#define W_RF_PINS	0x19c
#define W_X_1A0		0x1a0
#define W_X_1A2		0x1a2
#define W_RXSTAT_INC_IE	0x1aa
#define W_RXSTAT_OVF_IE	0x1ae
#define W_CONFIG_254	0x254

/* receive ring in MAC RAM (byte offsets), as BlocksDS sets it up */
#define RX_BEGIN	0x0c00
#define RX_END		0x1f60

#define DWELL_FRAMES	12	/* ~200 ms a channel: beacons come every ~100 */

/* the firmware flash's WiFi area (little-endian) */
static uint8_t fw[0x200];
#define FW16(o)		(fw[o] | fw[(o) + 1] << 8)
#define FW24(o)		(fw[o] | fw[(o) + 1] << 8 | (uint32_t)fw[(o) + 2] << 16)
#define FW_MAC		0x36
#define FW_CHANNELS	0x3c
#define FW_RF_TYPE	0x40
#define FW_RF_BITS	0x41
#define FW_RF_COUNT	0x42
#define FW_RF_PERCH	0x43
#define FW_BB_INIT	0x64
#define FW_RF_INIT	0xce

static struct nds_wifi_shared *sh;	/* the ARM9's area, 0 until told */
static int state;			/* 0 off, 1 up, -1 failed */
static int error;
static uint32_t rf9_save;		/* type 2: RF register 9 */
static int scanning, scan_ch, scan_frames, scan_pass;

static void delay(uint32_t n)	/* ~4 cycles a count, 33.5 MHz */
{
#ifndef WIFI_TEST		/* wifitest.c: on the build machine */
	asm volatile("1: subs %0, %0, #1\n\tbhi 1b" : "+r"(n) :: "cc");
#endif
}
#define MS(n)		((n) * 8378)

static int busy(int reg, int code)
{
	int i;

	for (i = 0; i < 100000; i++)
		if (!(W(reg) & 1))
			return 0;
	if (!error)
		error = code;
	return -1;
}

static void bb_write(int idx, int val)
{
	if (busy(W_BB_BUSY, 3))
		return;
	W(W_BB_WRITE) = val & 0xff;
	W(W_BB_CNT) = 0x5000 | (idx & 0xff);
	busy(W_BB_BUSY, 3);
}

static int bb_read(int idx)
{
	if (busy(W_BB_BUSY, 3))
		return 0;
	W(W_BB_CNT) = 0x6000 | (idx & 0xff);
	if (busy(W_BB_BUSY, 3))
		return 0;
	return W(W_BB_READ) & 0xff;
}

static void rf_write(uint32_t w)
{
	if (busy(W_RF_BUSY, 4))
		return;
	W(W_RF_DATA1) = w & 0xffff;
	W(W_RF_DATA2) = w >> 16;	/* starts the transfer */
	busy(W_RF_BUSY, 4);
}

static void rf3_write(int idx, int val)
{
	rf_write((val & 0xff) | (idx & 0xff) << 8 | 5u << 16);
}

/* firmware flash: READ command, 24-bit address, bytes out */
static uint8_t spi_byte(uint8_t v)
{
	SPIDATA = v;
	while (SPICNT & (1 << 7))
		;
	return SPIDATA & 0xff;
}

static void flash_read(uint32_t addr, uint8_t *buf, int n)
{
	int i;

	while (SPICNT & (1 << 7))
		;
	SPICNT = 0x8900;	/* enable, firmware flash, 4 MHz, hold */
	spi_byte(0x03);
	spi_byte(addr >> 16);
	spi_byte(addr >> 8);
	spi_byte(addr);
	for (i = 0; i < n; i++)
		buf[i] = spi_byte(0);
	SPICNT = 0;
}

static void set_channel(int ch)
{
	int i, a, nbb, nrf;

	if (fw[FW_RF_TYPE] == 3) {
		a = FW_RF_INIT + fw[FW_RF_COUNT];
		nbb = fw[a++];
		nrf = fw[FW_RF_PERCH];
		for (i = 0; i < nbb && a + 15 <= (int)sizeof(fw); i++, a += 15)
			bb_write(fw[a], fw[a + ch]);
		for (i = 0; i < nrf && a + 15 <= (int)sizeof(fw); i++, a += 15)
			rf3_write(fw[a], fw[a + ch]);
	} else {
		rf_write(FW24(0xf2 + (ch - 1) * 6));
		rf_write(FW24(0xf5 + (ch - 1) * 6));
	}
	delay(MS(2));
	if (fw[FW_RF_TYPE] != 3) {
		if (!(rf9_save & (1 << 16)))
			bb_write(0x1e, fw[0x146 + ch - 1]);
		else if (!(rf9_save & (1 << 15)))
			rf_write(rf9_save | (fw[0x154 + ch - 1] & 0x1f) << 10);
	}
}

static const uint16_t cfg_regs[16] = {
	0x146, 0x148, 0x14a, 0x14c, 0x120, 0x122, 0x154, 0x144,
	0x130, 0x132, 0x140, 0x142, 0x038, 0x124, 0x128, 0x150,
};

static void rf_init(void)
{
	int i, j, bits = fw[FW_RF_BITS], n = fw[FW_RF_COUNT];
	int bytes = ((bits & 0x3f) + 7) / 8;
	uint32_t w;

	for (i = 0; i < 16; i++)
		W(cfg_regs[i]) = FW16(0x44 + i * 2);
	W(W_RF_CNT) = (bits >> 7) << 8 | (bits & 0x7f);
	if (fw[FW_RF_TYPE] == 3) {
		for (i = 0; i < n; i++)
			rf3_write(i, fw[FW_RF_INIT + i]);
		return;
	}
	for (i = 0, j = FW_RF_INIT; i < n; i++, j += bytes) {
		w = fw[j];
		if (bytes > 1)
			w |= fw[j + 1] << 8;
		if (bytes > 2)
			w |= (uint32_t)fw[j + 2] << 16;
		rf_write(w);
		if (w >> 18 == 9)
			rf9_save = w & ~0x7c00u;
	}
}

static const uint16_t mac_init[][2] = {
	{ W_MODE_RST, 0 }, { W_TXSTATCNT, 0 }, { W_X_00A, 0 }, { W_IE, 0 },
	{ W_IF, 0xffff }, { W_CONFIG_254, 0 }, { W_TXBUF_RESET, 0xffff },
	{ W_TXBUF_BEACON, 0 }, { W_AID_FULL, 0 }, { W_AID_LOW, 0 },
	{ W_US_COUNTCNT, 0 }, { W_US_COMPARECNT, 0 }, { W_CMD_COUNTCNT, 1 },
	{ W_CONFIG_0EC, 0x3f03 }, { W_X_1A2, 1 }, { W_X_1A0, 0 },
	{ W_PRE_BEACON, 0x0800 }, { W_PREAMBLE, 1 }, { W_CONFIG_0D4, 3 },
	{ W_CONFIG_0D8, 4 }, { W_RX_LEN_CROP, 0x0602 }, { W_TXBUF_GAPDISP, 0 },
};

/* 0 if the radio came up; else an error code for the ARM9 */
static int wifi_up(void)
{
	int i, t, bits;

	POWCNT2 |= 2;
	WIFIWAITCNT = 0x30;
	flash_read(0, fw, sizeof(fw));
	bits = fw[FW_RF_BITS] & 0x3f;
	if (fw[FW_RF_TYPE] != 2 && fw[FW_RF_TYPE] != 3)
		return 1;			/* a radio we don't know */
	if (!bits || bits > 24 || fw[FW_RF_COUNT] > 0x40)
		return 2;			/* calibration data looks wrong */

	/* stop */
	W(W_IE) = 0;
	W(W_MODE_RST) = 0;
	W(W_US_COMPARECNT) = 0;
	W(W_US_COUNTCNT) = 0;
	W(W_TXSTATCNT) = 0;
	W(W_X_00A) = 0;
	W(W_TXBUF_BEACON) = 0;
	W(W_TXREQ_RESET) = 0xffff;
	W(W_TXBUF_RESET) = 0xffff;
	for (i = 0; i < 0x2000; i += 2)	/* halfwords: byte writes are ignored */
		MACRAM(i) = 0;

	/* wake the baseband, then the radio */
	W(W_POWER_US) = 0;
	delay(MS(8));
	W(W_BB_POWER) = 0;
	t = bb_read(1);
	bb_write(1, t & 0x7f);
	bb_write(1, t);
	delay(MS(40));
	rf_init();

	for (i = 0; i < (int)(sizeof(mac_init) / sizeof(mac_init[0])); i++)
		W(mac_init[i][0]) = mac_init[i][1];

	W(W_BB_MODE) = 0x0100;
	for (i = 0; i < 0x69; i++)
		bb_write(i, fw[FW_BB_INIT + i]);

	for (i = 0; i < 3; i++)
		W(W_MACADDR + i * 2) = FW16(FW_MAC + i * 2);
	W(W_TX_RETRYLIMIT) = 7;
	W(W_MODE_WEP) = (W(W_MODE_WEP) & ~0x3f) | 0x0a;	/* mode 2, no WEP */
	W(W_WEP_CNT) = 0;
	set_channel(1);
	bb_write(0x13, 0x00);
	bb_write(0x35, 0x1f);

	/* start: receive ring, filters, run */
	W(W_WEP_CNT) = 0x8000;
	W(W_POST_BEACON) = 0xffff;
	W(W_AID_FULL) = 0;
	W(W_AID_LOW) = 0;
	W(W_US_COUNTCNT) = 1;
	W(W_POWER_TX) = 0;
	for (i = 0; i < 3; i++)
		W(W_BSSID + i * 2) = 0;
	W(W_TXREQ_SET) = 0x000d;
	W(W_RXCNT) = 0x8000;
	W(W_RXBUF_BEGIN) = 0x4000 + RX_BEGIN;
	W(W_RXBUF_WR_ADDR) = RX_BEGIN >> 1;
	W(W_RXBUF_END) = 0x4000 + RX_END;
	W(W_RXBUF_READCSR) = RX_BEGIN >> 1;
	W(W_RXBUF_GAP) = 0;
	W(W_RXBUF_GAPDISP) = 0;
	W(W_RXCNT) = 0x8001;			/* latch WR_ADDR: ring empty */
	W(W_RXCNT) = 0x8000;
	W(W_IF) = 0xffff;
	W(W_IE) = 0;				/* polled, no interrupts */
	W(W_RXSTAT_OVF_IE) = 0x1fff;
	W(W_RXSTAT_INC_IE) = 0;
	W(W_RXFILTER) = 0x0181;			/* beacons from any network */
	W(W_RXFILTER2) = 0x000b;
	W(W_TXSTATCNT) = 0;
	W(W_X_00A) = 0;
	W(W_MODE_RST) = 1;
	for (i = 0; i < 4; i++)
		W(W_US_COUNT0 + i * 2) = 0;
	W(W_US_COMPARE0) = 0xfc00;
	for (i = 1; i < 4; i++)
		W(W_US_COMPARE0 + i * 2) = 0xffff;
	W(W_US_COUNTCNT) = 1;
	W(W_US_COMPARECNT) = 1;
	W(W_POWER_048) = 0;
	W(W_POWER_TX) &= ~2;
	W(W_POWER_048) = 0;
	W(W_POWERSTATE) |= 2;
	W(W_TXREQ_RESET) = 0xffff;
	for (i = 0; i < 4000 && !(W(W_RF_PINS) & 0x80); i++)
		delay(100);
	return error;
}

/* a halfword of the receive ring, wrapping at its end */
static uint16_t rx16(uint32_t a)
{
	if (a >= RX_END)
		a -= RX_END - RX_BEGIN;
	return MACRAM(a);
}

static uint8_t frame[320];

/* ssid as it's recorded: unprintable bytes are '?' */
static int ssid_char(int c)
{
	return c < 0x20 || c > 0x7e ? '?' : c;
}

static void note_network(int len, int rssi)
{
	struct nds_wifi_ap *ap;
	int i, n, weakest, pos, ch = scan_ch, ssid = -1, ssid_len = 0;

	if (len < 36 || (frame[0] & 0xfc) != 0x80)	/* beacons only */
		return;
	for (pos = 36; pos + 2 <= len; pos += 2 + frame[pos + 1]) {
		int tag = frame[pos], l = frame[pos + 1];

		if (pos + 2 + l > len)
			break;
		if (tag == 0 && l <= 32) {
			ssid = pos + 2;
			ssid_len = l;
		} else if (tag == 3 && l >= 1) {
			ch = frame[pos + 2];
		}
	}
	if (ch != scan_ch)	/* heard through from a neighbouring channel */
		return;
	if (sh->want) {
		if (ssid < 0 || ssid_len != sh->join_ssid_len)
			return;
		for (i = 0; i < ssid_len; i++)
			if (ssid_char(frame[ssid + i]) != sh->join_ssid[i])
				return;
	}
	n = sh->naps;
	for (i = 0; i < n; i++) {
		ap = &sh->ap[i];
		if (ap->bssid[0] == frame[16] && ap->bssid[1] == frame[17] &&
		    ap->bssid[2] == frame[18] && ap->bssid[3] == frame[19] &&
		    ap->bssid[4] == frame[20] && ap->bssid[5] == frame[21]) {
			if (rssi > ap->rssi)
				ap->rssi = rssi;
			return;
		}
	}
	if (n >= NDS_WIFI_APS) {	/* full: in place of the weakest */
		weakest = 0;
		for (i = 1; i < n; i++)
			if (sh->ap[i].rssi < sh->ap[weakest].rssi)
				weakest = i;
		if (rssi <= sh->ap[weakest].rssi)
			return;
		n = weakest;
	}
	ap = &sh->ap[n];
	for (i = 0; i < 6; i++)
		ap->bssid[i] = frame[16 + i];
	ap->channel = ch;
	ap->rssi = rssi;
	ap->caps = frame[34] | frame[35] << 8;
	ap->ssid_len = ssid < 0 ? 0 : ssid_len;
	for (i = 0; i < ap->ssid_len; i++)
		ap->ssid[i] = ssid_char(frame[ssid + i]);
	if (n == sh->naps)
		sh->naps = n + 1;
}

/*
 * Joining (milestone 2): open-system authentication, then association,
 * each sent up to JOIN_TRIES times, JOIN_WAIT frames apart. Once joined,
 * data frames go to and from the ARM9 as Ethernet frames through two
 * rings of slots in main RAM (struct nds_wifi_slot): the producer fills
 * a slot's data, then sets its length; the consumer empties it and sets
 * the length back to 0.
 */
#define W_TX_RETRY	0x02c
#define W_TXBUF_LOC3	0x0a8
#define W_TXBUSY	0x0b6
#define JOIN_TRIES	4
#define JOIN_WAIT	15	/* frames, ~250 ms */
#define RATE_1M		0x0a
#define RATE_2M		0x14

enum { J_IDLE, J_AUTH, J_ASSOC, J_UP };
static int join, join_tries, join_frames;
static struct nds_wifi_slot *rx_ring, *tx_ring;
static int rx_slots, tx_slots, rx_head, tx_tail;
static int tx_busy, tx_frames;	/* in the air: TX slot + 1, -1 management */
static uint16_t seq;

static void ev(int e, uint32_t data)
{
	fifo_reply(NDS_MSG(NDS_MSG_WIFI) | e << 24 | (data & 0xffffff));
}

static int same_mac(const uint8_t *a, const uint8_t *b)
{
	int i;

	for (i = 0; i < 6; i++)
		if (a[i] != b[i])
			return 0;
	return 1;
}

/* bytes into MAC RAM at an even offset, halfwords at a time */
static void mac_put(uint32_t off, const volatile uint8_t *p, int n)
{
	int i;

	for (i = 0; i + 1 < n; i += 2)
		MACRAM(off + i) = p[i] | p[i + 1] << 8;
	if (i < n)
		MACRAM(off + i) = p[i];
}

static void mac_put16(uint32_t off, uint16_t v)
{
	MACRAM(off) = v;
}

/* 802.11 header at MAC 12: fc, duration, addr1-3, sequence */
static void tx_header(uint16_t fc, const uint8_t *a1, const uint8_t *a3)
{
	mac_put16(12, fc);
	mac_put16(14, 0);
	mac_put(16, a1, 6);
	mac_put(22, sh->mac, 6);
	mac_put(28, a3, 6);
	mac_put16(34, seq++ << 4);
}

/* send what's at MAC 12 (n bytes, FCS not included) from TX slot LOC3 */
static void tx_go(int n, int rate, int slot)
{
	mac_put16(0, 0);		/* status: the chip writes 1 when sent */
	mac_put16(2, 0);
	mac_put16(4, 0);
	mac_put16(6, 0);
	mac_put16(8, rate);
	mac_put16(10, n + 4);
	W(W_TX_RETRY) = 0x0707;
	W(W_TXBUF_LOC3) = 0x8000;	/* MAC offset 0 */
	W(W_TXREQ_SET) = 0x000d;
	tx_busy = slot;
	tx_frames = 0;
}

static void send_auth(void)
{
	static const uint8_t body[6] = { 0, 0, 1, 0, 0, 0 };	/* open, seq 1 */

	tx_header(0x00b0, sh->join_bssid, sh->join_bssid);
	mac_put(36, body, 6);
	tx_go(30, RATE_1M, -1);
}

static void send_assoc(void)
{
	static const uint8_t rates[6] = { 1, 4, 0x82, 0x84, 0x8b, 0x96 };
	int n = sh->join_ssid_len > 32 ? 32 : sh->join_ssid_len;
	uint8_t b[4 + 2 + 32 + 6];
	int i, len = 0;

	b[len++] = 0x01;	/* capability: ESS */
	b[len++] = 0x00;
	b[len++] = 10;		/* listen interval */
	b[len++] = 0;
	b[len++] = 0;		/* SSID */
	b[len++] = n;
	for (i = 0; i < n; i++)
		b[len++] = sh->join_ssid[i];
	for (i = 0; i < 6; i++)
		b[len++] = rates[i];
	tx_header(0x0000, sh->join_bssid, sh->join_bssid);
	mac_put(36, b, len);
	tx_go(24 + len, RATE_1M, -1);
}

static void join_fail(int code, int status)
{
	if (join == J_UP)
		W(W_RXFILTER) = 0x0181;
	join = J_IDLE;
	W(W_AID_FULL) = 0;
	ev(NDS_WIFI_EV_JOIN, (status & 0xffff) << 8 | code);
}

/* management frames from the network we're joining (or joined) */
static void rx_mgmt(int len)
{
	int st = frame[0] & 0xf0, status;

	if (len < 24 || !same_mac(frame + 10, sh->join_bssid) ||
	    !same_mac(frame + 4, sh->mac))
		return;
	switch (st) {
	case 0xb0:		/* authentication: alg, seq 2, status */
		if (join != J_AUTH || len < 30 || frame[26] != 2)
			return;
		status = frame[28] | frame[29] << 8;
		if (status) {
			join_fail(NDS_JOIN_AUTH_REFUSED, status);
			return;
		}
		join = J_ASSOC;
		join_tries = 0;
		join_frames = JOIN_WAIT;	/* send at the next frame */
		break;
	case 0x10:		/* association response: caps, status, AID */
		if (join != J_ASSOC || len < 30)
			return;
		status = frame[26] | frame[27] << 8;
		if (status) {
			join_fail(NDS_JOIN_ASSOC_REFUSED, status);
			return;
		}
		W(W_AID_FULL) = (frame[28] | frame[29] << 8) & 0x3fff;
		W(W_RXFILTER) = 0x0581;
		join = J_UP;
		rx_head = 0;
		tx_tail = 0;
		ev(NDS_WIFI_EV_JOIN, NDS_JOIN_OK);
		break;
	case 0xa0:		/* disassociated */
	case 0xc0:		/* deauthenticated */
		if (join != J_IDLE)
			join_fail(NDS_JOIN_LOST, len >= 26 ?
				  frame[24] | frame[25] << 8 : 0);
		break;
	}
}

/* a data frame from the access point: to the ARM9 as Ethernet */
static void rx_data(uint32_t base, uint32_t len, uint16_t fc)
{
	struct nds_wifi_slot *s;
	uint32_t hdr = (fc & 0x80) ? 26 : 24, n, i;
	uint8_t h[34];

	if ((fc & 0x0300) != 0x0200 || (fc & 0x4070))
		return;		/* only From-DS, unencrypted, with data */
	if (len < hdr + 8 || !rx_ring)
		return;
	for (i = 0; i < hdr + 8; i += 2) {
		uint16_t v = rx16(base + 12 + i);

		h[i] = v;
		h[i + 1] = v >> 8;
	}
	if (!same_mac(h + 10, sh->join_bssid) || same_mac(h + 16, sh->mac))
		return;		/* not our network, or our own echoed back */
	if (h[hdr] != 0xaa || h[hdr + 1] != 0xaa || h[hdr + 2] != 0x03 ||
	    h[hdr + 3] || h[hdr + 4] || h[hdr + 5])
		return;		/* not LLC/SNAP-encapsulated Ethernet */
	n = len - hdr - 8;
	s = &rx_ring[rx_head];
	if (s->len || 15 + n > NDS_WIFI_SLOT)	/* +1: halfword copy */
		return;		/* ARM9 is behind: drop */
	for (i = 0; i < 6; i++) {
		s->data[i] = h[4 + i];		/* destination: addr1 */
		s->data[6 + i] = h[16 + i];	/* source: addr3 */
	}
	s->data[12] = h[hdr + 6];
	s->data[13] = h[hdr + 7];
	for (i = 0; i < n; i += 2) {
		uint16_t v = rx16(base + 12 + hdr + 8 + i);

		*(volatile uint16_t *)&s->data[14 + i] = v;
	}
	asm volatile("" ::: "memory");
	s->len = 14 + n;		/* last: hands the slot over */
	if (++rx_head == rx_slots)
		rx_head = 0;
	fifo_send(NDS_MSG(NDS_MSG_WIFI) | NDS_WIFI_EV_RING << 24);
}

/* an Ethernet frame from the ARM9: out as 802.11 data to the AP */
static void tx_data(int slot)
{
	static const uint8_t llc[6] = { 0xaa, 0xaa, 0x03, 0, 0, 0 };
	struct nds_wifi_slot *s = &tx_ring[slot];
	int n = s->len;

	if (n < 14 || n > NDS_WIFI_SLOT) {
		s->len = 0;
		return;
	}
	tx_header(0x0108, sh->join_bssid, (const uint8_t *)s->data);
	mac_put(36, llc, 6);
	mac_put(42, &s->data[12], 2);		/* EtherType */
	mac_put(44, &s->data[14], n - 14);
	tx_go(24 + 8 + n - 14, RATE_2M, slot + 1);
}

static void tx_poll(void)
{
	if (tx_busy) {
		if ((W(W_TXBUSY) & 0x08) && tx_frames < 30)
			return;
		if (tx_busy > 0) {
			tx_ring[tx_busy - 1].len = 0;	/* slot free again */
			fifo_send(NDS_MSG(NDS_MSG_WIFI) |
				  NDS_WIFI_EV_RING << 24);
		}
		tx_busy = 0;
	}
	if (join == J_UP && tx_ring && tx_ring[tx_tail].len) {
		int slot = tx_tail;

		if (++tx_tail == tx_slots)
			tx_tail = 0;
		tx_data(slot);
	}
}

static void rx_frame(uint32_t base, uint32_t len, int rssi)
{
	uint16_t fc = rx16(base + 12);
	uint32_t i, n;

	if ((fc & 0x0c) == 0x08) {			/* data */
		if (join == J_UP)
			rx_data(base, len, fc);
		return;
	}
	if ((fc & 0x0c) != 0 || (!scanning && join == J_IDLE))
		return;					/* control, or unwanted */
	n = len < sizeof(frame) ? len : sizeof(frame);
	for (i = 0; i < n; i += 2) {
		uint16_t h = rx16(base + 12 + i);

		frame[i] = h;
		frame[i + 1] = h >> 8;
	}
	if (scanning)
		note_network(n, rssi);
	if (join != J_IDLE)
		rx_mgmt(n);
}

/* Drain the receive ring. Called often (while the main loop waits). */
void wifi_poll(void)
{
	uint32_t base, len, full;

	if (state != 1)
		return;
	while (W(W_RXBUF_WRCSR) != W(W_RXBUF_READCSR)) {
		base = (uint32_t)W(W_RXBUF_READCSR) << 1;
		if (base < RX_BEGIN || base >= RX_END) {
			W(W_RXBUF_READCSR) = W(W_RXBUF_WRCSR);	/* lost: resync */
			break;
		}
		len = rx16(base + 8);
		full = 12 + ((len + 3) & ~3u);
		if (full > RX_END - RX_BEGIN) {
			W(W_RXBUF_READCSR) = W(W_RXBUF_WRCSR);
			break;
		}
		if (sh)
			rx_frame(base, len, rx16(base + 10) & 0xff);
		base += full;
		if (base >= RX_END)
			base -= RX_END - RX_BEGIN;
		W(W_RXBUF_READCSR) = base >> 1;
	}
	tx_poll();
}

static int channel_ok(int ch)
{
	return FW16(FW_CHANNELS) & (1 << ch);
}

static void scan_next(void)
{
	for (;;) {
		while (++scan_ch <= 13 && !channel_ok(scan_ch))
			;
		if (scan_ch <= 13)
			break;
		if (!sh->want || sh->naps || ++scan_pass >= NDS_WIFI_PASSES) {
			scanning = 0;
			ev(NDS_WIFI_EV_SCAN, sh->naps);
			return;
		}
		scan_ch = 0;		/* not heard yet: once more */
	}
	set_channel(scan_ch);
	scan_frames = 0;
}

/* once a frame from the main loop */
void wifi_frame(void)
{
	if (scanning && ++scan_frames >= DWELL_FRAMES)
		scan_next();
	if (tx_busy)
		tx_frames++;
	if ((join == J_AUTH || join == J_ASSOC) && ++join_frames >= JOIN_WAIT) {
		if (tx_busy)
			return;		/* try again next frame */
		if (join_tries++ >= JOIN_TRIES) {
			join_fail(join == J_AUTH ? NDS_JOIN_NO_AUTH :
				  NDS_JOIN_NO_ASSOC, 0);
			return;
		}
		join_frames = 0;
		if (join == J_AUTH)
			send_auth();
		else
			send_assoc();
	}
}

/* power up on first use; 0 if the radio is on */
static int radio_on(void)
{
	int i;

	if (!state) {
		int err = wifi_up();

		state = err ? -1 : 1;
		for (i = 0; i < 6; i++)
			sh->mac[i] = fw[FW_MAC + i];
		sh->rf_type = fw[FW_RF_TYPE];
		ev(NDS_WIFI_EV_UP, (err & 0xff) << 8 | (err ? 0 : fw[FW_RF_TYPE]));
	}
	return state == 1 ? 0 : -1;
}

static void *main_ram(uint32_t a, uint32_t size)
{
	if (a >= 0x02000000 && a + size <= 0x02400000 && !(a & 31))
		return (void *)a;
	return 0;
}

void wifi_request(uint32_t w)
{
	uint32_t addr = w & 0x0fffffff;
	int i;

	switch (NDS_MSG_TYPE(w)) {
	case NDS_REQ_WIFI_BUF:
		/* only main RAM, cache-line aligned */
		sh = main_ram(addr, sizeof(*sh));
		break;
	case NDS_REQ_WIFI_SCAN:
		if (!sh || join != J_IDLE || radio_on()) {
			if (sh)
				sh->naps = 0;
			ev(NDS_WIFI_EV_SCAN, 0);
			break;
		}
		sh->naps = 0;
		scanning = 1;
		scan_ch = 0;
		scan_pass = 0;
		scan_next();
		break;
	case NDS_REQ_WIFI_JOIN:
		if (!sh || radio_on()) {
			ev(NDS_WIFI_EV_JOIN, NDS_JOIN_RADIO);
			break;
		}
		rx_slots = sh->rx_slots;
		tx_slots = sh->tx_slots;
		rx_ring = main_ram(sh->rx_ring, rx_slots * sizeof(*rx_ring));
		tx_ring = main_ram(sh->tx_ring, tx_slots * sizeof(*tx_ring));
		if (!rx_ring || !tx_ring || !rx_slots || !tx_slots ||
		    sh->join_channel < 1 || sh->join_channel > 13) {
			rx_ring = tx_ring = 0;
			ev(NDS_WIFI_EV_JOIN, NDS_JOIN_BAD_REQUEST);
			break;
		}
		scanning = 0;
		set_channel(sh->join_channel);
		for (i = 0; i < 3; i++)
			W(W_BSSID + i * 2) = sh->join_bssid[i * 2] |
					     sh->join_bssid[i * 2 + 1] << 8;
		W(W_RXFILTER) = 0x0581;
		join = J_AUTH;
		join_tries = 0;
		join_frames = JOIN_WAIT;	/* first try at the next frame */
		break;
	case NDS_REQ_WIFI_LEAVE:
		if (join != J_IDLE) {
			join = J_IDLE;
			W(W_AID_FULL) = 0;
			for (i = 0; i < 3; i++)
				W(W_BSSID + i * 2) = 0;
			W(W_RXFILTER) = 0x0181;
		}
		rx_ring = tx_ring = 0;
		ev(NDS_WIFI_EV_JOIN, NDS_JOIN_LEFT);
		break;
	}
}
