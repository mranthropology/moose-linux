// SPDX-License-Identifier: GPL-2.0
/*
 * ARM7 companion firmware for Moose Linux (mainline), v4.
 *
 * The ARM9 runs Linux. Some hardware is wired only to the ARM7: the
 * touchscreen controller (on the SPI bus), the X and Y buttons, the lid
 * switch, the real-time clock. This program polls the inputs once a frame
 * and reports changes to the ARM9 over the IPC FIFO, and answers the
 * ARM9's clock requests (protocol in arm7.h). The WiFi chip is driven
 * from wifi.c. No IRQs, no libraries.
 *
 * Register details: GBATEK (problemkaputt.de/gbatek.htm).
 */
#include <stdint.h>
#include "arm7.h"
#include "fw.h"

#define REG16(a)	(*(volatile uint16_t *)(a))
#define REG32(a)	(*(volatile uint32_t *)(a))

#define VCOUNT		REG16(0x04000006)
#define KEYXY		REG16(0x04000136)	/* ARM7 only; bits active low */
#define IPCFIFOCNT	REG16(0x04000184)
#define IPCFIFOSEND	REG32(0x04000188)
#define IPCFIFORECV	REG32(0x04100000)
#define RTC		(*(volatile uint8_t *)0x04000138)
#define SPICNT		REG16(0x040001c0)
#define SPIDATA		REG16(0x040001c2)

#define FIFO_SEND_FULL	(1 << 1)
#define FIFO_RECV_EMPTY	(1 << 8)
#define FIFO_SEND_CLEAR	(1 << 3)
#define FIFO_ERROR	(1 << 14)
#define FIFO_ENABLE	(1 << 15)

#define SPI_BAUD_1MHZ	2
#define SPI_BAUD_2MHZ	1
#define SPI_BUSY	(1 << 7)
#define SPI_DEV_POWER	(0 << 8)
#define SPI_DEV_TOUCH	(2 << 8)
#define SPI_HOLD	(1 << 11)	/* keep chip select for the next byte */
#define SPI_ENABLE	(1 << 15)

/* TSC2046-style commands: start, channel, 12-bit, single-ended, PD 00 */
#define TSC_MEASURE_Y	0x94
#define TSC_MEASURE_X	0xd4

#define KEYXY_X		(1 << 0)
#define KEYXY_Y		(1 << 1)
#define KEYXY_PEN	(1 << 6)	/* 0 = touched */
#define KEYXY_HINGE	(1 << 7)	/* 1 = lid closed */

/* no$gba-style debug message (DeSmuME prints it to stdout) */
/*
 * The real-time clock (Seiko S-35180): a 3-wire serial line, bit-banged
 * through the RTC register. Low bits are the lines (data, clock, select),
 * bits 4-6 make each an output. A command byte goes out high bit first,
 * then data bytes low bit first. Commands: 0110 + register (3 bits) +
 * read flag. Registers: 0 status 1, 2 date and time (7 BCD bytes: year,
 * month, day, weekday, hour, minute, second).
 */
#define RTC_SIO		(1 << 0)
#define RTC_SCK		(1 << 1)
#define RTC_CS		(1 << 2)
#define RTC_SIO_OUT	(1 << 4)
#define RTC_SCK_OUT	(1 << 5)
#define RTC_CS_OUT	(1 << 6)
#define RTC_CMD(reg, rd)	(0x60 | (reg) << 1 | (rd))
#define RTC_STATUS1	0
#define RTC_DATETIME	2
#define RTC_24H		(1 << 1)	/* status 1: 24-hour mode */

#define NOCASH(s) asm volatile("mov r12, r12\n\tb 1f\n\t.hword 0x6464, 0\n\t" \
			       ".asciz \"" s "\"\n\t.balign 4\n1:" ::: "r12")

static void spi_wait(void)
{
	while (SPICNT & SPI_BUSY)
		;
}

/* One 12-bit conversion: command byte, then 16 clocks of result. */
static uint32_t tsc_read(uint8_t cmd)
{
	uint32_t v;

	spi_wait();
	SPICNT = SPI_ENABLE | SPI_BAUD_2MHZ | SPI_DEV_TOUCH | SPI_HOLD;
	SPIDATA = cmd;
	spi_wait();
	SPIDATA = 0;
	spi_wait();
	v = (SPIDATA & 0x7f) << 5;
	SPICNT = SPI_ENABLE | SPI_BAUD_2MHZ | SPI_DEV_TOUCH;	/* last byte */
	SPIDATA = 0;
	spi_wait();
	v |= (SPIDATA & 0xff) >> 3;
	return v & 0xfff;
}

static void rtc_delay(void)
{
	volatile int i;

	for (i = 0; i < 24; i++)	/* a few microseconds per half-clock */
		;
}

static void rtc_bit_out(int b)
{
	RTC = RTC_CS_OUT | RTC_CS | RTC_SCK_OUT | RTC_SIO_OUT | b;
	rtc_delay();
	RTC = RTC_CS_OUT | RTC_CS | RTC_SCK_OUT | RTC_SCK | RTC_SIO_OUT | b;
	rtc_delay();
}

/* one transfer: command, n bytes out (write) or in (read) */
static void rtc_xfer(uint8_t cmd, uint8_t *data, int n)
{
	int i, b;

	RTC = RTC_CS_OUT | RTC_SCK_OUT | RTC_SCK | RTC_SIO_OUT | RTC_SIO;
	rtc_delay();
	RTC = RTC_CS_OUT | RTC_CS | RTC_SCK_OUT | RTC_SCK | RTC_SIO_OUT | RTC_SIO;
	rtc_delay();
	for (b = 7; b >= 0; b--)
		rtc_bit_out(cmd >> b & 1);
	for (i = 0; i < n; i++) {
		if (cmd & 1) {
			data[i] = 0;
			for (b = 0; b < 8; b++) {
				RTC = RTC_CS_OUT | RTC_CS | RTC_SCK_OUT;
				rtc_delay();
				RTC = RTC_CS_OUT | RTC_CS | RTC_SCK_OUT | RTC_SCK;
				rtc_delay();
				if (RTC & RTC_SIO)
					data[i] |= 1 << b;
			}
		} else {
			for (b = 0; b < 8; b++)
				rtc_bit_out(data[i] >> b & 1);
		}
	}
	RTC = RTC_CS_OUT | RTC_SCK_OUT | RTC_SCK;
	rtc_delay();
}

/* 1 if sent; 0 if the FIFO is full (the ARM9 hasn't drained it) */
int fifo_send(uint32_t w)
{
	if (IPCFIFOCNT & FIFO_SEND_FULL)
		return 0;
	IPCFIFOSEND = w;
	return 1;
}

/* for replies the ARM9 is waiting for: wait a little for room */
void fifo_reply(uint32_t w)
{
	int i;

	for (i = 0; i < 100000 && !fifo_send(w); i++)
		;
}

static void wait_vblank(void)
{
	while (VCOUNT >= 192)
		wifi_poll();
	while (VCOUNT < 192)
		wifi_poll();
}

#define TSC_AGREE	32	/* two conversions this close (ADC units, ~2 px) */
#define TSC_MIN		64	/* readings at the rails are a lifting pen */
#define TSC_MAX		4032

static int tsc_close(uint32_t a, uint32_t b)
{
	return (a > b ? a - b : b - a) <= TSC_AGREE;
}

/* One sample, or 0 if it can't be trusted. */
static uint32_t tsc_sample(void)
{
	uint32_t x1, x2, y1, y2;

	tsc_read(TSC_MEASURE_X);	/* first conversion is noisy: discard */
	x1 = tsc_read(TSC_MEASURE_X);
	x2 = tsc_read(TSC_MEASURE_X);
	tsc_read(TSC_MEASURE_Y);
	y1 = tsc_read(TSC_MEASURE_Y);
	y2 = tsc_read(TSC_MEASURE_Y);
	if (KEYXY & KEYXY_PEN)		/* lifted during the reads */
		return 0;
	if (!tsc_close(x1, x2) || !tsc_close(y1, y2) ||
	    x2 < TSC_MIN || x2 > TSC_MAX || y2 < TSC_MIN || y2 > TSC_MAX)
		return 0;
	return NDS_IN_PEN | (y2 << 12) | x2;
}

/* Read the clock and send DATE and TIME. The hour's bit 6 is a PM flag
 * (set from 12:00 in 24-hour mode too): masked off. */
static void rtc_report(void)
{
	uint8_t t[7];

	rtc_xfer(RTC_CMD(RTC_DATETIME, 1), t, 7);
	fifo_reply(NDS_MSG(NDS_MSG_DATE) | (t[3] & 7) << 24 | t[0] << 16 |
		  (t[1] & 0x1f) << 8 | (t[2] & 0x3f));
	fifo_reply(NDS_MSG(NDS_MSG_TIME) | (t[4] & 0x3f) << 16 |
		  (t[5] & 0x7f) << 8 | (t[6] & 0x7f));
}

/* Power management chip: register 0, bit 6 switches the system off. */
#define PM_CONTROL	0
#define PM_SYSTEM_OFF	(1 << 6)

static void pm_write(uint8_t reg, uint8_t val)
{
	spi_wait();
	SPICNT = SPI_ENABLE | SPI_BAUD_1MHZ | SPI_DEV_POWER | SPI_HOLD;
	SPIDATA = reg & 0x7f;			/* bit 7 clear: write */
	spi_wait();
	SPICNT = SPI_ENABLE | SPI_BAUD_1MHZ | SPI_DEV_POWER;
	SPIDATA = val;
	spi_wait();
}

static void arm9_request(uint32_t w)
{
	static uint32_t date;
	uint8_t t[7];
	int hour;

	switch (NDS_MSG_TYPE(w)) {
	case NDS_REQ_RTC_GET:
		rtc_report();
		break;
	case NDS_REQ_WIFI_BUF:		/* every WiFi request goes to wifi.c */
	case NDS_REQ_WIFI_SCAN:
	case NDS_REQ_WIFI_JOIN:
	case NDS_REQ_WIFI_LEAVE:
		wifi_request(w);
		break;
	case NDS_REQ_POWEROFF:
		pm_write(PM_CONTROL, PM_SYSTEM_OFF);
		for (;;)			/* until the power goes */
			;
	case NDS_REQ_RTC_DATE:
		date = w;
		break;
	case NDS_REQ_RTC_TIME:
		hour = w >> 16 & 0x3f;
		t[0] = date >> 16;
		t[1] = date >> 8;
		t[2] = date;
		t[3] = date >> 24 & 7;
		t[4] = hour | (hour >= 0x12 ? 0x40 : 0);	/* BCD 12+: PM */
		t[5] = w >> 8;
		t[6] = w;
		rtc_xfer(RTC_CMD(RTC_DATETIME, 0), t, 7);
		rtc_report();
		break;
	}
}

int main(void)
{
	uint32_t last = 0, held = 0, sent = 0;
	uint8_t status;
	int up = 0;

	IPCFIFOCNT = FIFO_ENABLE | FIFO_SEND_CLEAR | FIFO_ERROR;
	rtc_xfer(RTC_CMD(RTC_STATUS1, 1), &status, 1);
	if (!(status & RTC_24H)) {		/* hours 0-23, please */
		status = (status & 0x0c) | RTC_24H;
		rtc_xfer(RTC_CMD(RTC_STATUS1, 0), &status, 1);
	}
	fifo_send(NDS_MSG(NDS_MSG_HELLO) | NDS_ARM7_PROTO_VERSION);
	NOCASH("arm7: firmware v4 running\n");

	for (;;) {
		uint16_t k;
		uint32_t w = NDS_MSG(NDS_MSG_INPUT);

		wait_vblank();
		wifi_frame();
		while (!(IPCFIFOCNT & FIFO_RECV_EMPTY))
			arm9_request(IPCFIFORECV);
		k = KEYXY;
		if (!(k & KEYXY_X))
			w |= NDS_IN_X;
		if (!(k & KEYXY_Y))
			w |= NDS_IN_Y;
		if (k & KEYXY_HINGE)
			w |= NDS_IN_LID;
		/*
		 * As the stylus lifts, the controller still reads "pressed"
		 * for a moment while the positions are garbage (on hardware,
		 * a jump to a corner). So each good sample is held for one
		 * frame and sent only if the pen is still down in the next;
		 * a bad sample while the pen is down repeats the held one.
		 * A release counts after two frames up, so a one-frame
		 * flicker doesn't split a tap in two.
		 */
		if (!(k & KEYXY_PEN)) {
			uint32_t s = tsc_sample();

			if (KEYXY & KEYXY_PEN) {
				held = 0;		/* lifted: drop it */
			} else if (s) {
				w |= held;		/* last frame's, now trusted */
				held = s;
			} else {
				w |= held;		/* bad reading: repeat */
			}
		} else {
			held = 0;
		}
		if (w & NDS_IN_PEN) {
			sent = w & ~(NDS_IN_X | NDS_IN_Y | NDS_IN_LID);
			up = 0;
		} else if (sent && (KEYXY & KEYXY_PEN) && ++up < 2) {
			w |= sent;			/* wait one more frame */
		} else if (sent && !(KEYXY & KEYXY_PEN)) {
			w |= sent;			/* down, no new sample yet */
		} else {
			sent = 0;
		}
		/* a dropped word would lose a state change (a pen release, and
		 * the key under it repeats): only count it once it's sent */
		if (w != last && fifo_send(w))
			last = w;
	}
}
