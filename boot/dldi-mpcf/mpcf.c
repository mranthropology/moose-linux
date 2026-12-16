// SPDX-License-Identifier: GPL-2.0
/*
 * A DLDI driver for DeSmuME's emulated GBA-slot CompactFlash
 * (desmume-cli --cflash-image IMG; desmume src/addons/slot2_mpcf.cpp), for
 * the boot test only: it lets the emulator exercise the kernel's DLDI
 * path (stub, patching, calls, block device, FAT) with code we wrote. On
 * hardware the flashcart's own driver takes the stub's place.
 *
 * Registers are 16-bit, in the GBA slot. Per sector: the LBA in four byte
 * registers (the last one with 0xE0, written last), then the command
 * (0x20 read, 0x30 write), then 256 halfwords through the data register.
 * DeSmuME reports status 0x58 (ready, data request) at once; the waits
 * are there for a real adapter.
 */
typedef unsigned int u32;
typedef unsigned short u16;
typedef unsigned char u8;

#define REG(a)		(*(volatile u16 *)(a))
#define CF_DATA		REG(0x09000000)
#define CF_SECCNT	REG(0x09040000)
#define CF_LBA1		REG(0x09060000)
#define CF_LBA2		REG(0x09080000)
#define CF_LBA3		REG(0x090a0000)
#define CF_LBA4		REG(0x090c0000)
#define CF_CMD		REG(0x090e0000)
#define CF_STS		REG(0x098c0000)

#define STS_BUSY	0x80
#define STS_READY	0x40
#define STS_DRQ		0x08

static int wait(u16 want)
{
	int i;

	for (i = 0; i < 1000000; i++) {
		u16 s = CF_STS;

		if (!(s & STS_BUSY) && (s & want) == want)
			return 1;
	}
	return 0;
}

static int start(u32 sector, u16 cmd)
{
	if (!wait(STS_READY))
		return 0;
	CF_SECCNT = 1;
	CF_LBA1 = sector & 0xff;
	CF_LBA2 = (sector >> 8) & 0xff;
	CF_LBA3 = (sector >> 16) & 0xff;
	CF_LBA4 = 0xe0 | ((sector >> 24) & 0x0f);
	CF_CMD = cmd;
	return wait(STS_DRQ);
}

int mpcf_ok(void)
{
	return wait(STS_READY);
}

int mpcf_read(u32 sector, u32 count, void *buf)
{
	u8 *p = buf;
	int i;

	for (; count; count--, sector++) {
		if (!start(sector, 0x20))
			return 0;
		for (i = 0; i < 256; i++, p += 2) {
			u16 v = CF_DATA;

			p[0] = v;
			p[1] = v >> 8;
		}
	}
	return 1;
}

int mpcf_write(u32 sector, u32 count, void *buf)
{
	const u8 *p = buf;
	int i;

	for (; count; count--, sector++) {
		if (!start(sector, 0x30))
			return 0;
		for (i = 0; i < 256; i++, p += 2)
			CF_DATA = p[0] | p[1] << 8;
	}
	return 1;
}
