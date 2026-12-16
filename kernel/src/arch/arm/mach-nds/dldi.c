// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: the flashcart's SD card as a block device (/dev/dldi), by
 * calling the DLDI driver the flashcart's loader patched into our stub
 * (dldi_stub.S). The idea is DSLinux's drivers/block/dldi_c.c; this is a
 * new blk-mq driver.
 *
 * What a DLDI driver expects of its caller (DLDI has no spec for this;
 * from DSLinux and the drivers' sources):
 *  - ARM9, privileged, with the card's slot given to the ARM9 in EXMEMCNT
 *    (loaders such as Pico Loader hand both slots to the ARM7 at boot);
 *  - no interrupts in the middle: some drivers time card transfers by
 *    busy-waiting, so each call runs with IRQs off, a few sectors at a time;
 *  - drivers copy with the CPU, but some may use DMA: the buffer is written
 *    back and invalidated around each call;
 *  - no capacity call exists: the size comes from the card's partition
 *    table (or its FAT boot sector if it has none).
 * Sectors are 512 bytes. Functions return a C bool.
 */
#include <linux/blk-mq.h>
#include <linux/blkdev.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <linux/unaligned.h>
#include <asm/cacheflush.h>

struct dldi_header {
	u32 magic;
	char sig[8];
	u8 version, size_log2, fix, space_log2;
	char name[48];
	u32 text_start, data_end, glue_start, glue_end;
	u32 got_start, got_end, bss_start, bss_end;
	char io_type[4];
	u32 features;
	u32 startup, is_inserted, read_sectors, write_sectors;
	u32 clear_status, shutdown;
};

#define DLDI_MAGIC		0xbf8da5ed
#define FEATURE_CANREAD		BIT(0)
#define FEATURE_CANWRITE	BIT(1)
#define FEATURE_SLOT_GBA	BIT(4)
#define FEATURE_SLOT_NDS	BIT(5)

#define EXMEMCNT_SLOT2_ARM7	BIT(7)
#define EXMEMCNT_SLOT1_ARM7	BIT(11)

#define CHUNK			8	/* sectors per call: IRQs off ~1-2 ms */

extern struct dldi_header nds_dldi;

typedef int (*dldi_fn)(void);
typedef int (*dldi_io_fn)(u32 sector, u32 count, void *buf);

struct dldi {
	struct device *dev;
	struct blk_mq_tag_set tags;
	struct gendisk *disk;
	u32 features;
	u8 bounce[512] __aligned(4);
};

static int dldi_call(u32 fn)
{
	unsigned long flags;
	int r;

	local_irq_save(flags);
	r = ((dldi_fn)fn)() & 0xff;		/* bool in r0 */
	local_irq_restore(flags);
	return r;
}

/* count sectors (at most CHUNK) at buf, which is 4-byte aligned */
static int dldi_io(bool write, u32 sector, u32 count, void *buf)
{
	u32 fn = write ? nds_dldi.write_sectors : nds_dldi.read_sectors;
	unsigned long flags;
	int r;

	__cpuc_flush_dcache_area(buf, count * 512);
	local_irq_save(flags);
	r = ((dldi_io_fn)fn)(sector, count, buf) & 0xff;
	local_irq_restore(flags);
	if (!write)
		__cpuc_flush_dcache_area(buf, count * 512);	/* DMA'd in */
	return r ? 0 : -EIO;
}

static int dldi_xfer(struct dldi *d, bool write, u32 sector, u32 count, u8 *buf)
{
	while (count) {
		u32 n = min_t(u32, count, CHUNK);
		int err;

		if ((unsigned long)buf & 3) {	/* bounce, one sector at a time */
			n = 1;
			if (write)
				memcpy(d->bounce, buf, 512);
			err = dldi_io(write, sector, 1, d->bounce);
			if (!err && !write)
				memcpy(buf, d->bounce, 512);
		} else {
			err = dldi_io(write, sector, n, buf);
		}
		if (err)
			return err;
		sector += n;
		count -= n;
		buf += n * 512;
	}
	return 0;
}

static blk_status_t dldi_queue_rq(struct blk_mq_hw_ctx *hctx,
				  const struct blk_mq_queue_data *bd)
{
	struct dldi *d = hctx->queue->queuedata;
	struct request *rq = bd->rq;
	sector_t pos = blk_rq_pos(rq);
	struct req_iterator iter;
	blk_status_t st = BLK_STS_OK;
	struct bio_vec bv;
	bool write;

	blk_mq_start_request(rq);
	switch (req_op(rq)) {
	case REQ_OP_READ:
		write = false;
		break;
	case REQ_OP_WRITE:
		write = true;
		break;
	case REQ_OP_FLUSH:		/* the drivers write through */
		blk_mq_end_request(rq, BLK_STS_OK);
		return BLK_STS_OK;
	default:
		blk_mq_end_request(rq, BLK_STS_NOTSUPP);
		return BLK_STS_OK;
	}
	rq_for_each_segment(bv, rq, iter) {
		u32 n = bv.bv_len >> SECTOR_SHIFT;

		if (dldi_xfer(d, write, pos, n, bvec_virt(&bv))) {
			dev_err_ratelimited(d->dev, "%s failed at sector %llu\n",
					    write ? "write" : "read",
					    (unsigned long long)pos);
			st = BLK_STS_IOERR;
			break;
		}
		pos += n;
	}
	blk_mq_end_request(rq, st);
	return BLK_STS_OK;
}

static const struct blk_mq_ops dldi_mq_ops = {
	.queue_rq = dldi_queue_rq,
};

static const struct block_device_operations dldi_fops = {
	.owner = THIS_MODULE,
};

/*
 * The card's size in sectors: the end of the last partition in its MBR,
 * or the total in its FAT boot sector if it is one volume with no table.
 */
static sector_t dldi_capacity(struct dldi *d)
{
	u8 *s = d->bounce;
	sector_t end = 0;
	int i;

	if (dldi_io(false, 0, 1, s) || s[510] != 0x55 || s[511] != 0xaa)
		return 0;
	if (!memcmp(s + 0x36, "FAT", 3) || !memcmp(s + 0x52, "FAT32", 5)) {
		u32 n = get_unaligned_le16(s + 0x13);

		return n ? n : get_unaligned_le32(s + 0x20);
	}
	for (i = 0; i < 4; i++) {
		u8 *p = s + 0x1be + 16 * i;
		u32 start = get_unaligned_le32(p + 8);
		u32 len = get_unaligned_le32(p + 12);

		if (p[4] && len)
			end = max_t(sector_t, end, (sector_t)start + len);
	}
	return end;
}

static int dldi_probe(struct platform_device *pdev)
{
	struct queue_limits lim = {
		.logical_block_size = 512,
		.max_hw_sectors = 128,
		.max_segments = 32,
	};
	struct device *dev = &pdev->dev;
	struct dldi_header *h = &nds_dldi;
	void __iomem *exmemcnt;
	struct dldi *d;
	sector_t cap;
	int major, err;

	if (h->magic != DLDI_MAGIC || h->version != 1)
		return -ENODEV;
	if (!(h->features & (FEATURE_CANREAD | FEATURE_CANWRITE))) {
		dev_info(dev, "no SD driver: the loader didn't patch one in (%.48s)\n",
			 h->name);
		return -ENODEV;
	}
	dev_info(dev, "driver \"%.48s\" (%.4s), %u bytes, %s\n", h->name,
		 h->io_type, 1u << h->size_log2,
		 h->features & FEATURE_CANWRITE ? "read/write" : "read-only");

	d = devm_kzalloc(dev, sizeof(*d), GFP_KERNEL);
	if (!d)
		return -ENOMEM;
	d->dev = dev;
	d->features = h->features;

	/* give the card's slot to the ARM9 */
	exmemcnt = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(exmemcnt))
		return PTR_ERR(exmemcnt);
	writew(readw(exmemcnt) &
	       ~(h->features & FEATURE_SLOT_GBA ? EXMEMCNT_SLOT2_ARM7 : 0) &
	       ~(h->features & FEATURE_SLOT_NDS ? EXMEMCNT_SLOT1_ARM7 : 0),
	       exmemcnt);

	if (!dldi_call(h->startup)) {
		dev_err(dev, "the SD driver's startup failed\n");
		return -EIO;
	}
	if (!dldi_call(h->is_inserted)) {
		dev_err(dev, "no card inserted, says the SD driver\n");
		return -ENODEV;
	}
	cap = dldi_capacity(d);
	if (!cap) {
		dev_err(dev, "no partition table or FAT volume on the card\n");
		return -ENODEV;
	}

	major = register_blkdev(0, "dldi");
	if (major < 0)
		return major;
	d->tags.ops = &dldi_mq_ops;
	d->tags.nr_hw_queues = 1;
	d->tags.queue_depth = 1;
	d->tags.numa_node = NUMA_NO_NODE;
	err = blk_mq_alloc_tag_set(&d->tags);
	if (err)
		goto fail_major;
	d->disk = blk_mq_alloc_disk(&d->tags, &lim, d);
	if (IS_ERR(d->disk)) {
		err = PTR_ERR(d->disk);
		goto fail_tags;
	}
	d->disk->major = major;
	d->disk->first_minor = 0;
	d->disk->minors = 8;
	d->disk->fops = &dldi_fops;
	strscpy(d->disk->disk_name, "dldi", sizeof(d->disk->disk_name));
	set_capacity(d->disk, cap);
	if (!(h->features & FEATURE_CANWRITE))
		set_disk_ro(d->disk, true);
	err = device_add_disk(dev, d->disk, NULL);
	if (err)
		goto fail_disk;
	dev_info(dev, "dldi: %llu sectors (%llu MB)\n", (unsigned long long)cap,
		 (unsigned long long)cap >> 11);
	return 0;

fail_disk:
	put_disk(d->disk);
fail_tags:
	blk_mq_free_tag_set(&d->tags);
fail_major:
	unregister_blkdev(major, "dldi");
	return err;
}

static const struct of_device_id dldi_of_match[] = {
	{ .compatible = "nintendo,nds-dldi" },
	{ }
};

static struct platform_driver dldi_driver = {
	.probe = dldi_probe,
	.driver = {
		.name = "nds-dldi",
		.of_match_table = dldi_of_match,
	},
};
builtin_platform_driver(dldi_driver);
