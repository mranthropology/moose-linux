// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: WiFi control through the ARM7 firmware, /dev/wifi.
 *
 * The WiFi chip is wired only to the ARM7. Its firmware (boot/arm7) powers
 * the radio up on the first request, scans and reports. Messages over the
 * IPC FIFO (protocol v4, see arm7.c and boot/arm7/arm7.h):
 *   ARM9 -> ARM7  WIFI_BUF  0x7  [27:0] address of the shared area below
 *                 WIFI_SCAN 0x8  scan every channel, results in the area
 *   ARM7 -> ARM9  WIFI      0x5  [27:24] event: 1 up ([7:0] RF type, 0 if
 *                                the radio didn't start; [15:8] error),
 *                                2 scan done ([7:0] networks found)
 * The area is ordinary (cached) RAM that the ARM7 writes: it is written
 * back and invalidated before a request and invalidated again after.
 *
 * /dev/wifi takes text commands and answers in text, so a shell can use it:
 *   echo scan > /dev/wifi; cat /dev/wifi
 * Commands: "scan" (waits up to 5 s), "status".
 */
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <asm/cacheflush.h>

#include "nds.h"

#define REQ_WIFI_BUF	0x7
#define REQ_WIFI_SCAN	0x8
#define WIFI_EV(w)	(((w) >> 24) & 0xf)
#define WIFI_EV_UP	1
#define WIFI_EV_SCAN	2

#define NDS_WIFI_APS	16

/* shared with boot/arm7/arm7.h: keep in step */
struct nds_wifi_ap {
	u8 bssid[6];
	u8 channel;
	u8 rssi;		/* raw: higher is stronger */
	u16 caps;		/* 802.11 capability: bit 4 privacy (WEP) */
	u8 ssid_len;
	u8 ssid[32];
	u8 pad[5];
} __packed;

struct nds_wifi_shared {
	u8 mac[6];
	u8 rf_type;
	u8 naps;
	struct nds_wifi_ap ap[NDS_WIFI_APS];
} __packed;

struct nds_wifi {
	struct nds_arm7 *a;
	struct device *dev;
	struct miscdevice misc;
	struct mutex lock;		/* one command at a time */
	struct completion done;
	u32 event, up;			/* last event; the "up" event, 0 if none */
	struct nds_wifi_shared *sh;	/* allocated on the first command */
	char *out;			/* NDS_WIFI_OUT bytes, likewise */
	size_t out_len;
};

#define NDS_WIFI_OUT	2048

static void nds_wifi_sync(struct nds_wifi *w)
{
	__cpuc_flush_dcache_area(w->sh, sizeof(*w->sh));
}

/* send a request and wait for the event that answers it */
static int nds_wifi_ask(struct nds_wifi *w, u32 req, int ev, int ms)
{
	unsigned long left = msecs_to_jiffies(ms);

	reinit_completion(&w->done);
	nds_wifi_sync(w);
	if (nds_arm7_send(w->a, req << 28))
		return -EIO;
	for (;;) {
		left = wait_for_completion_interruptible_timeout(&w->done, left);
		if ((long)left < 0)
			return left;
		if (!left)
			return -ETIMEDOUT;
		if (WIFI_EV(w->event) == ev)
			break;
		reinit_completion(&w->done);	/* an "up" first: keep waiting */
	}
	nds_wifi_sync(w);
	return 0;
}

/* called by arm7.c from its interrupt handler */
void nds_wifi_msg(struct nds_wifi *w, u32 msg)
{
	if (!w)
		return;
	if (WIFI_EV(msg) == WIFI_EV_UP)
		w->up = msg;
	w->event = msg;
	complete(&w->done);
}

static void nds_wifi_print(struct nds_wifi *w, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	w->out_len += vscnprintf(w->out + w->out_len,
				 NDS_WIFI_OUT - w->out_len, fmt, ap);
	va_end(ap);
}

static void nds_wifi_status(struct nds_wifi *w)
{
	if (!w->up) {
		nds_wifi_print(w, "radio: off (starts with the first scan)\n");
		return;
	}
	if (!(w->up & 0xff)) {
		nds_wifi_print(w, "radio: didn't start (error %u)\n",
			       (w->up >> 8) & 0xff);
		return;
	}
	nds_wifi_sync(w);
	nds_wifi_print(w, "radio: on, RF type %u, MAC %pM\n", w->up & 0xff,
		       w->sh->mac);
}

static int nds_wifi_scan(struct nds_wifi *w)
{
	int i, n, err;

	err = nds_wifi_ask(w, REQ_WIFI_SCAN, WIFI_EV_SCAN, 5000);
	if (err) {
		nds_wifi_print(w, "scan: no answer from the ARM7 (%d)\n", err);
		return err;
	}
	if (w->up && !(w->up & 0xff)) {
		nds_wifi_status(w);
		return -ENODEV;
	}
	n = min_t(int, w->event & 0xff, NDS_WIFI_APS);
	nds_wifi_print(w, "%-17s %2s %4s %4s %s\n", "bssid", "ch", "rssi",
		       "sec", "ssid");
	for (i = 0; i < n; i++) {
		struct nds_wifi_ap *ap = &w->sh->ap[i];

		nds_wifi_print(w, "%pM %2u %4u %4s %.*s\n", ap->bssid,
			       ap->channel, ap->rssi,
			       ap->caps & BIT(4) ? "wep" : "open",
			       min_t(int, ap->ssid_len, 32), ap->ssid);
	}
	nds_wifi_print(w, "%d network%s\n", n, n == 1 ? "" : "s");
	return 0;
}

/*
 * The shared area and the text buffer cost ~3 KB, so they're made on the
 * first command rather than at boot; then the ARM7 learns where the area is.
 */
static int nds_wifi_alloc(struct nds_wifi *w)
{
	if (w->sh)
		return 0;
	w->out = kmalloc(NDS_WIFI_OUT, GFP_KERNEL);
	/* whole cache lines of its own: the ARM7 writes it */
	w->sh = kzalloc(ALIGN(sizeof(*w->sh), 32), GFP_KERNEL);
	if (!w->out || !w->sh)
		goto fail;
	nds_wifi_sync(w);
	if (nds_arm7_send(w->a, REQ_WIFI_BUF << 28 |
			  (virt_to_phys(w->sh) & 0x0fffffff)))
		goto fail;	/* FIFO full: the next command tries again */
	return 0;
fail:
	kfree(w->out);
	kfree(w->sh);
	w->out = NULL;
	w->sh = NULL;
	return -ENOMEM;
}

static ssize_t nds_wifi_write(struct file *f, const char __user *buf,
			      size_t len, loff_t *pos)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, misc);
	char cmd[16];
	size_t n = min(len, sizeof(cmd) - 1);
	int err = 0;

	if (copy_from_user(cmd, buf, n))
		return -EFAULT;
	cmd[n] = 0;
	strim(cmd);
	if (mutex_lock_interruptible(&w->lock))
		return -EINTR;
	err = nds_wifi_alloc(w);
	if (err) {
		mutex_unlock(&w->lock);
		return err;
	}
	w->out_len = 0;
	if (!strcmp(cmd, "scan"))
		err = nds_wifi_scan(w);
	else if (!strcmp(cmd, "status"))
		nds_wifi_status(w);
	else
		err = -EINVAL;
	mutex_unlock(&w->lock);
	return err == -EINVAL ? err : len;
}

static ssize_t nds_wifi_read(struct file *f, char __user *buf, size_t len,
			     loff_t *pos)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, misc);
	ssize_t r;

	if (mutex_lock_interruptible(&w->lock))
		return -EINTR;
	if (!w->out) {
		mutex_unlock(&w->lock);
		return 0;
	}
	r = simple_read_from_buffer(buf, len, pos, w->out, w->out_len);
	mutex_unlock(&w->lock);
	return r;
}

static const struct file_operations nds_wifi_fops = {
	.owner = THIS_MODULE,
	.read = nds_wifi_read,
	.write = nds_wifi_write,
};

struct nds_wifi *nds_wifi_probe(struct device *dev, struct nds_arm7 *a)
{
	struct nds_wifi *w;
	int err;

	w = devm_kzalloc(dev, sizeof(*w), GFP_KERNEL);
	if (!w)
		return ERR_PTR(-ENOMEM);
	w->a = a;
	w->dev = dev;
	mutex_init(&w->lock);
	init_completion(&w->done);
	w->misc.minor = MISC_DYNAMIC_MINOR;
	w->misc.name = "wifi";
	w->misc.fops = &nds_wifi_fops;
	w->misc.mode = 0666;
	err = misc_register(&w->misc);
	if (err)
		return ERR_PTR(err);
	dev_info(dev, "wifi: /dev/wifi (radio off until the first scan)\n");
	return w;
}
