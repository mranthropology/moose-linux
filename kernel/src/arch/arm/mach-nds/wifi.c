// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: WiFi through the ARM7 firmware: /dev/wifi and /dev/wifinet.
 *
 * The WiFi chip is wired only to the ARM7. Its firmware (boot/arm7) powers
 * the radio up on the first request, scans, joins open networks, and turns
 * 802.11 data frames into Ethernet frames and back. Messages over the IPC
 * FIFO (protocol v6, see boot/arm7/arm7.h, which this file mirrors):
 *   ARM9 -> ARM7  WIFI_BUF   0x7  [27:0] address of the shared area below
 *                 WIFI_SCAN  0x8  scan every channel, results in the area
 *                 WIFI_JOIN  0x9  join the network in the area's join_*
 *                 WIFI_LEAVE 0xa  stop
 *   ARM7 -> ARM9  WIFI       0x5  [27:24] event: 1 up, 2 scan done, 3 join
 *                                 result (or lost), 4 a ring slot moved
 * The area and the rings are ordinary (cached) RAM shared with the ARM7:
 * each side hands a slot over by writing its length last, and the ARM9
 * writes back and invalidates the lines it touches around every handover.
 *
 * /dev/wifi takes text commands and answers in text, so a shell can use it
 * (echo scan > /dev/wifi; cat /dev/wifi):
 *   scan          networks in range (a few seconds)
 *   status        radio and connection
 *   join NAME     join the open network NAME (scans first)
 *   leave         disconnect
 * /dev/wifinet: once joined, each read() returns one received Ethernet
 * frame and each write() sends one; poll() works. One opener at a time:
 * the TCP/IP stack is a user program (lwIP), not the kernel's.
 */
#include <linux/completion.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/poll.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/wait.h>
#include <asm/cacheflush.h>

#include "nds.h"

#define REQ_WIFI_BUF	0x7
#define REQ_WIFI_SCAN	0x8
#define REQ_WIFI_JOIN	0x9
#define REQ_WIFI_LEAVE	0xa
#define WIFI_EV(w)	(((w) >> 24) & 0xf)
#define WIFI_EV_UP	1
#define WIFI_EV_SCAN	2
#define WIFI_EV_JOIN	3
#define WIFI_EV_RING	4

/* join results ([7:0] of a JOIN event) */
#define JOIN_OK		0
#define JOIN_LOST	5
#define JOIN_LEFT	8

#define NDS_WIFI_APS	16
#define NDS_WIFI_SLOT	1536
#define NDS_WIFI_RX	5	/* slots: 5 x 1568 fits an 8 KB allocation */
#define NDS_WIFI_TX	2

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
	u8 join_bssid[6];
	u8 join_channel;
	u8 join_ssid_len;
	u8 join_ssid[32];
	u32 rx_ring, tx_ring;
	u8 rx_slots, tx_slots;
	u8 want;		/* scan for join_ssid only, a few times over */
	u8 pad[5];
} __packed;

struct nds_wifi_slot {
	u16 len;
	u8 pad[30];
	u8 data[NDS_WIFI_SLOT];
} __aligned(32);

static const char * const nds_join_why[] = {
	"joined", "no answer from the network", "the network refused us",
	"no answer to association", "the network refused association",
	"the network dropped us", "the radio isn't working", "bad request",
	"left",
};

struct nds_wifi {
	struct nds_arm7 *a;
	struct device *dev;
	struct miscdevice misc, net;
	struct mutex lock;		/* one command at a time */
	struct completion done;
	wait_queue_head_t netq;		/* /dev/wifinet readers and writers */
	u32 event, up;			/* last event; the "up" event, 0 if none */
	u32 join_ev;			/* last JOIN event */
	bool joined;
	unsigned long net_busy;		/* bit 0: /dev/wifinet is open */
	struct nds_wifi_shared *sh;	/* allocated on the first command */
	struct nds_wifi_slot *rx, *tx;	/* allocated on the first join */
	int rx_tail, tx_head;
	char *out;			/* NDS_WIFI_OUT bytes, with sh */
	size_t out_len;
};

#define NDS_WIFI_OUT	2048

static void nds_wifi_sync(struct nds_wifi *w)
{
	__cpuc_flush_dcache_area(w->sh, sizeof(*w->sh));
}

static void nds_slot_sync(void *p, size_t n)
{
	__cpuc_flush_dcache_area(p, n);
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
		long r = wait_for_completion_interruptible_timeout(&w->done, left);

		if (r < 0)
			return r;
		if (!r)
			return -ETIMEDOUT;
		left = r;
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
	switch (WIFI_EV(msg)) {
	case WIFI_EV_RING:
		wake_up_interruptible(&w->netq);
		return;
	case WIFI_EV_UP:
		w->up = msg;
		break;
	case WIFI_EV_JOIN:
		w->join_ev = msg;
		w->joined = (msg & 0xff) == JOIN_OK;
		wake_up_interruptible(&w->netq);
		break;
	}
	w->event = msg;
	complete(&w->done);
}

static __printf(2, 3) void nds_wifi_print(struct nds_wifi *w, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	w->out_len += vscnprintf(w->out + w->out_len,
				 NDS_WIFI_OUT - w->out_len, fmt, ap);
	va_end(ap);
}

static void nds_wifi_join_result(struct nds_wifi *w)
{
	u32 code = w->join_ev & 0xff, st = (w->join_ev >> 8) & 0xffff;

	nds_wifi_print(w, "%s", code < ARRAY_SIZE(nds_join_why) ?
		       nds_join_why[code] : "failed");
	if (st)
		nds_wifi_print(w, " (802.11 code %u)", st);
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
	if (w->joined)
		nds_wifi_print(w, "joined: %.*s (%pM), channel %u\n",
			       w->sh->join_ssid_len, w->sh->join_ssid,
			       w->sh->join_bssid, w->sh->join_channel);
	else if (w->join_ev) {
		nds_wifi_print(w, "not joined: last ");
		nds_wifi_join_result(w);
		nds_wifi_print(w, "\n");
	} else {
		nds_wifi_print(w, "not joined\n");
	}
}

/* want: look for the network in join_ssid, up to 4 times over (~10 s) */
static int nds_wifi_do_scan(struct nds_wifi *w, bool want)
{
	int err;

	w->sh->want = want;
	err = nds_wifi_ask(w, REQ_WIFI_SCAN, WIFI_EV_SCAN, want ? 16000 : 5000);

	if (err) {
		nds_wifi_print(w, "scan: no answer from the ARM7 (%d)\n", err);
		return err;
	}
	if (w->up && !(w->up & 0xff)) {
		nds_wifi_status(w);
		return -ENODEV;
	}
	return 0;
}

static int nds_wifi_scan(struct nds_wifi *w)
{
	int i, n, err;

	if (w->joined) {
		nds_wifi_print(w, "scan: joined to a network; \"leave\" first\n");
		return -EBUSY;
	}
	err = nds_wifi_do_scan(w, false);
	if (err)
		return err;
	n = min_t(int, w->event & 0xff, NDS_WIFI_APS);
	nds_wifi_print(w, "%-17s %2s %4s %4s %s\n", "bssid", "ch", "sig",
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

static int nds_wifi_leave(struct nds_wifi *w)
{
	int err = nds_wifi_ask(w, REQ_WIFI_LEAVE, WIFI_EV_JOIN, 1000);

	w->joined = false;
	wake_up_interruptible(&w->netq);
	return err;
}

static int nds_wifi_join(struct nds_wifi *w, const char *name)
{
	struct nds_wifi_shared *sh = w->sh;
	struct nds_wifi_ap *best = NULL;
	size_t len = strlen(name);
	int i, n, err;

	if (!len || len > 32) {
		nds_wifi_print(w, "join: a network name is 1 to 32 characters\n");
		return -EINVAL;
	}
	if (!w->rx) {
		w->rx = kzalloc(NDS_WIFI_RX * sizeof(*w->rx), GFP_KERNEL);
		w->tx = kzalloc(NDS_WIFI_TX * sizeof(*w->tx), GFP_KERNEL);
		if (!w->rx || !w->tx) {
			kfree(w->rx);
			kfree(w->tx);
			w->rx = w->tx = NULL;
			return -ENOMEM;
		}
	}
	if (w->joined)
		nds_wifi_leave(w);
	sh->join_ssid_len = len;
	memcpy(sh->join_ssid, name, len);
	err = nds_wifi_do_scan(w, true);
	if (err)
		return err;
	n = min_t(int, w->event & 0xff, NDS_WIFI_APS);
	for (i = 0; i < n; i++) {
		struct nds_wifi_ap *ap = &sh->ap[i];

		if (ap->ssid_len == len && !memcmp(ap->ssid, name, len) &&
		    (!best || ap->rssi > best->rssi))
			best = ap;
	}
	if (!best) {
		nds_wifi_print(w, "join: no network named %s in range\n", name);
		return -ENOENT;
	}
	if (best->caps & BIT(4)) {
		nds_wifi_print(w, "join: %s is encrypted; only open networks work so far\n",
			       name);
		return -EPROTONOSUPPORT;
	}
	memcpy(sh->join_bssid, best->bssid, 6);
	sh->join_channel = best->channel;
	memset(w->rx, 0, NDS_WIFI_RX * sizeof(*w->rx));
	memset(w->tx, 0, NDS_WIFI_TX * sizeof(*w->tx));
	nds_slot_sync(w->rx, NDS_WIFI_RX * sizeof(*w->rx));
	nds_slot_sync(w->tx, NDS_WIFI_TX * sizeof(*w->tx));
	sh->rx_ring = virt_to_phys(w->rx);
	sh->tx_ring = virt_to_phys(w->tx);
	sh->rx_slots = NDS_WIFI_RX;
	sh->tx_slots = NDS_WIFI_TX;
	w->rx_tail = 0;
	w->tx_head = 0;
	err = nds_wifi_ask(w, REQ_WIFI_JOIN, WIFI_EV_JOIN, 6000);
	if (err) {
		nds_wifi_print(w, "join: no answer from the ARM7 (%d)\n", err);
		return err;
	}
	nds_wifi_print(w, "%s: ", name);
	nds_wifi_join_result(w);
	if (w->joined)
		nds_wifi_print(w, ", channel %u, access point %pM",
			       sh->join_channel, sh->join_bssid);
	nds_wifi_print(w, "\n");
	return w->joined ? 0 : -ECONNREFUSED;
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
	char cmd[48];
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
	else if (!strncmp(cmd, "join ", 5))
		err = nds_wifi_join(w, skip_spaces(cmd + 5));
	else if (!strcmp(cmd, "leave")) {
		err = nds_wifi_leave(w);
		nds_wifi_print(w, err ? "leave: no answer (%d)\n" : "left\n", err);
	} else
		err = -EINVAL;
	mutex_unlock(&w->lock);
	return err == -EINVAL ? err : len;	/* other errors are in the text */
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

/* /dev/wifinet: Ethernet frames through the rings */

static struct nds_wifi_slot *nds_rx_ready(struct nds_wifi *w)
{
	struct nds_wifi_slot *s = &w->rx[w->rx_tail];

	nds_slot_sync(s, 32);
	return READ_ONCE(s->len) ? s : NULL;
}

static struct nds_wifi_slot *nds_tx_free(struct nds_wifi *w)
{
	struct nds_wifi_slot *s = &w->tx[w->tx_head];

	nds_slot_sync(s, 32);
	return READ_ONCE(s->len) ? NULL : s;
}

/* wait for cond; the ARM7's hints can be dropped, so look again often */
#define nds_net_wait(w, f, cond) ({					\
	long __r = 0;							\
	while (!(cond)) {						\
		if (!(w)->joined) { __r = -ENETDOWN; break; }		\
		if ((f)->f_flags & O_NONBLOCK) { __r = -EAGAIN; break; }\
		__r = wait_event_interruptible_timeout((w)->netq,	\
				(cond) || !(w)->joined, HZ / 50);	\
		if (__r < 0) break;					\
		__r = 0;						\
	}								\
	__r; })

static ssize_t nds_net_read(struct file *f, char __user *buf, size_t len,
			    loff_t *pos)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, net);
	struct nds_wifi_slot *s;
	long err;
	size_t n;

	err = nds_net_wait(w, f, (s = nds_rx_ready(w)) != NULL);
	if (err)
		return err;
	n = min_t(size_t, READ_ONCE(s->len), NDS_WIFI_SLOT);
	nds_slot_sync(s->data, n);
	n = min(n, len);
	if (copy_to_user(buf, s->data, n))
		return -EFAULT;
	WRITE_ONCE(s->len, 0);
	nds_slot_sync(s, 32);
	if (++w->rx_tail == NDS_WIFI_RX)
		w->rx_tail = 0;
	return n;
}

static ssize_t nds_net_write(struct file *f, const char __user *buf,
			     size_t len, loff_t *pos)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, net);
	struct nds_wifi_slot *s;
	long err;

	if (len < 14 || len > 1514)
		return -EINVAL;
	err = nds_net_wait(w, f, (s = nds_tx_free(w)) != NULL);
	if (err)
		return err;
	if (copy_from_user(s->data, buf, len))
		return -EFAULT;
	nds_slot_sync(s->data, len);
	WRITE_ONCE(s->len, len);
	nds_slot_sync(s, 32);
	if (++w->tx_head == NDS_WIFI_TX)
		w->tx_head = 0;
	return len;
}

static __poll_t nds_net_poll(struct file *f, poll_table *pt)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, net);
	__poll_t m = 0;

	poll_wait(f, &w->netq, pt);
	if (!w->joined)
		return EPOLLERR | EPOLLHUP;
	if (nds_rx_ready(w))
		m |= EPOLLIN | EPOLLRDNORM;
	if (nds_tx_free(w))
		m |= EPOLLOUT | EPOLLWRNORM;
	return m;
}

static int nds_net_open(struct inode *i, struct file *f)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, net);

	if (!w->joined)
		return -ENETDOWN;
	if (test_and_set_bit(0, &w->net_busy))
		return -EBUSY;
	return 0;
}

static int nds_net_release(struct inode *i, struct file *f)
{
	struct nds_wifi *w = container_of(f->private_data, struct nds_wifi, net);

	clear_bit(0, &w->net_busy);
	return 0;
}

static const struct file_operations nds_net_fops = {
	.owner = THIS_MODULE,
	.open = nds_net_open,
	.release = nds_net_release,
	.read = nds_net_read,
	.write = nds_net_write,
	.poll = nds_net_poll,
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
	init_waitqueue_head(&w->netq);
	w->misc.minor = MISC_DYNAMIC_MINOR;
	w->misc.name = "wifi";
	w->misc.fops = &nds_wifi_fops;
	w->misc.mode = 0666;
	err = misc_register(&w->misc);
	if (err)
		return ERR_PTR(err);
	w->net.minor = MISC_DYNAMIC_MINOR;
	w->net.name = "wifinet";
	w->net.fops = &nds_net_fops;
	w->net.mode = 0666;
	err = misc_register(&w->net);
	if (err) {
		misc_deregister(&w->misc);
		return ERR_PTR(err);
	}
	dev_info(dev, "wifi: /dev/wifi, /dev/wifinet (radio off until used)\n");
	return w;
}
