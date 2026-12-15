// SPDX-License-Identifier: GPL-2.0
/*
 * ARM7 companion firmware for Moose Linux (mainline), v1.
 *
 * The ARM9 runs Linux. Some hardware is wired only to the ARM7: the
 * touchscreen controller (on the SPI bus), the X and Y buttons, the lid
 * switch. This program polls them once a frame and reports changes to
 * the ARM9 over the IPC FIFO (protocol in arm7.h). No IRQs, no libraries.
 *
 * Register details: GBATEK (problemkaputt.de/gbatek.htm).
 */
#include <stdint.h>
#include "arm7.h"

#define REG16(a)	(*(volatile uint16_t *)(a))
#define REG32(a)	(*(volatile uint32_t *)(a))

#define VCOUNT		REG16(0x04000006)
#define KEYXY		REG16(0x04000136)	/* ARM7 only; bits active low */
#define IPCFIFOCNT	REG16(0x04000184)
#define IPCFIFOSEND	REG32(0x04000188)
#define SPICNT		REG16(0x040001c0)
#define SPIDATA		REG16(0x040001c2)

#define FIFO_SEND_FULL	(1 << 1)
#define FIFO_SEND_CLEAR	(1 << 3)
#define FIFO_ERROR	(1 << 14)
#define FIFO_ENABLE	(1 << 15)

#define SPI_BAUD_2MHZ	1
#define SPI_BUSY	(1 << 7)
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

static void fifo_send(uint32_t w)
{
	if (!(IPCFIFOCNT & FIFO_SEND_FULL))
		IPCFIFOSEND = w;
}

static void wait_vblank(void)
{
	while (VCOUNT >= 192)
		;
	while (VCOUNT < 192)
		;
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

int main(void)
{
	uint32_t last = 0, held = 0, sent = 0;
	int up = 0;

	IPCFIFOCNT = FIFO_ENABLE | FIFO_SEND_CLEAR | FIFO_ERROR;
	fifo_send(NDS_MSG(NDS_MSG_HELLO) | NDS_ARM7_PROTO_VERSION);
	NOCASH("arm7: firmware v1 running\n");

	for (;;) {
		uint16_t k;
		uint32_t w = NDS_MSG(NDS_MSG_INPUT);

		wait_vblank();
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
		if (w != last) {
			fifo_send(w);
			last = w;
		}
	}
}
