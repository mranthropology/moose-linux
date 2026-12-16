// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: link to the ARM7 companion firmware over the IPC FIFO, the
 * input it reports (touchscreen, X/Y buttons, lid switch), and the
 * real-time clock it reads and sets for us (rtc0).
 *
 * The touchscreen controller, X/Y and the hinge switch are wired only to
 * the ARM7. Its firmware (boot/arm7 in the Moose Linux tree) polls them once a
 * frame and sends one 32-bit word per change. Protocol v4, bits 31:28 type:
 *   HELLO  0x1  [15:0] protocol version
 *   INPUT  0x2  [24] X  [25] Y  [26] pen down  [27] lid closed
 *               [11:0] touch ADC x, [23:12] touch ADC y
 *   DATE   0x3  [23:16] year 00-99 [15:8] month [7:0] day (BCD), [26:24] weekday
 *   TIME   0x4  [23:16] hour [15:8] minute [7:0] second (BCD)
 * and takes requests: RTC_GET 0x3; RTC_DATE 0x4 then RTC_TIME 0x5 to set
 * the clock (DATE's and TIME's layouts). Both answer with DATE and TIME.
 * POWEROFF 0x6 (v3) switches the DS off through its power management chip:
 * this is the machine's power-off handler. WiFi (v4): WIFI 0x5 events and
 * the WIFI_BUF 0x7 / WIFI_SCAN 0x8 requests, handled in wifi.c.
 * Keep in step with boot/arm7/arm7.h.
 *
 * The clock holds local time, as the DS's own settings set it; Linux
 * reads it as UTC, so with no time zone configured the two agree.
 *
 * Touch ADC values become pixels with the calibration the firmware user
 * settings hold; the boot loader leaves a copy in main RAM (0x027ffc80).
 */
#include <linux/bcd.h>
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/minmax.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/rtc.h>

#include "nds.h"

#define IPCFIFOCNT		0x04
#define  FIFO_SEND_FULL		BIT(1)
#define  FIFO_SEND_CLEAR	BIT(3)
#define  FIFO_RECV_EMPTY	BIT(8)
#define  FIFO_RECV_IRQ		BIT(10)
#define  FIFO_ERROR		BIT(14)
#define  FIFO_ENABLE		BIT(15)

#define MSG_TYPE(w)		((w) >> 28)
#define MSG_HELLO		0x1
#define MSG_INPUT		0x2
#define MSG_DATE		0x3
#define MSG_TIME		0x4
#define MSG_WIFI		0x5
#define REQ_RTC_GET		0x3
#define REQ_RTC_DATE		0x4
#define REQ_RTC_TIME		0x5
#define REQ_POWEROFF		0x6
#define IPCFIFOSEND		0x08
#define IN_X			BIT(24)
#define IN_Y			BIT(25)
#define IN_PEN			BIT(26)
#define IN_LID			BIT(27)
#define IN_ADC_X(w)		((w) & 0xfff)
#define IN_ADC_Y(w)		(((w) >> 12) & 0xfff)

/* Firmware user settings: touchscreen calibration points */
#define US_ADC_X1		0x58
#define US_ADC_Y1		0x5a
#define US_SCR_X1		0x5c
#define US_SCR_Y1		0x5d
#define US_ADC_X2		0x5e
#define US_ADC_Y2		0x60
#define US_SCR_X2		0x62
#define US_SCR_Y2		0x63

#define SCREEN_W		256
#define SCREEN_H		192

struct nds_cal {
	int adc_x1, adc_y1, scr_x1, scr_y1;
	int adc_x2, adc_y2, scr_x2, scr_y2;
};

struct nds_arm7 {
	struct device *dev;
	void __iomem *ipc;
	void __iomem *recv;
	struct input_dev *input;
	struct nds_cal cal;
	struct nds_osk *osk;
	struct nds_wifi *wifi;
	bool pen;
	struct completion rtc_done;
	u32 rtc_date, rtc_time;
};

/* The firmware stores the calibration points' screen positions 1-based. */
static int nds_cal_map(int adc, int a1, int a2, int s1, int s2, int max)
{
	s1--;
	s2--;
	return clamp(s1 + (adc - a1) * (s2 - s1) / (a2 - a1), 0, max - 1);
}

static void nds_arm7_input(struct nds_arm7 *a, u32 w)
{
	struct input_dev *in = a->input;
	bool pen = w & IN_PEN;
	int x = 0, y = 0;

	if (pen) {
		const struct nds_cal *c = &a->cal;

		x = nds_cal_map(IN_ADC_X(w), c->adc_x1, c->adc_x2,
				c->scr_x1, c->scr_x2, SCREEN_W);
		y = nds_cal_map(IN_ADC_Y(w), c->adc_y1, c->adc_y2,
				c->scr_y1, c->scr_y2, SCREEN_H);

		input_report_abs(in, ABS_X, x);
		input_report_abs(in, ABS_Y, y);
		if (!a->pen)
			dev_info(a->dev, "pen down at %d,%d (adc %u,%u)\n", x, y,
				 IN_ADC_X(w), IN_ADC_Y(w));
	}
	a->pen = pen;
	input_report_key(in, BTN_TOUCH, pen);
	input_report_key(in, KEY_SPACE, w & IN_X);
	input_report_key(in, KEY_SLASH, w & IN_Y);
	input_report_switch(in, SW_LID, w & IN_LID);
	input_sync(in);
	nds_osk_touch(a->osk, pen, x, y);
}

static irqreturn_t nds_arm7_irq(int irq, void *data)
{
	struct nds_arm7 *a = data;
	u16 cnt;

	while (!((cnt = readw(a->ipc + IPCFIFOCNT)) & FIFO_RECV_EMPTY)) {
		u32 w = readl(a->recv);

		switch (MSG_TYPE(w)) {
		case MSG_HELLO:
			dev_info(a->dev, "ARM7 firmware up, protocol v%u\n",
				 w & 0xffff);
			break;
		case MSG_INPUT:
			nds_arm7_input(a, w);
			break;
		case MSG_DATE:
			a->rtc_date = w;
			break;
		case MSG_TIME:
			a->rtc_time = w;
			complete(&a->rtc_done);
			break;
		case MSG_WIFI:
			nds_wifi_msg(a->wifi, w);
			break;
		default:
			dev_warn_ratelimited(a->dev, "unknown message %08x\n", w);
		}
	}
	if (cnt & FIFO_ERROR)
		writew(FIFO_ENABLE | FIFO_RECV_IRQ | FIFO_ERROR,
		       a->ipc + IPCFIFOCNT);
	return IRQ_HANDLED;
}

/* ---- real-time clock ---- */

int nds_arm7_send(struct nds_arm7 *a, u32 w)
{
	int i;

	for (i = 0; readw(a->ipc + IPCFIFOCNT) & FIFO_SEND_FULL; i++) {
		if (i > 1000)
			return -EIO;
		udelay(10);
	}
	writel(w, a->ipc + IPCFIFOSEND);
	return 0;
}

/* send the request words, wait for DATE and TIME back (rtc core serialises us) */
static int nds_rtc_ask(struct nds_arm7 *a, const u32 *w, int n,
		       struct rtc_time *tm)
{
	u32 d, t;
	int i, err;

	reinit_completion(&a->rtc_done);
	for (i = 0; i < n; i++) {
		err = nds_arm7_send(a, w[i]);
		if (err)
			return err;
	}
	if (!wait_for_completion_timeout(&a->rtc_done, HZ / 2))
		return -ETIMEDOUT;	/* an ARM7 firmware older than v2 */
	d = a->rtc_date;
	t = a->rtc_time;
	tm->tm_year = bcd2bin(d >> 16 & 0xff) + 100;	/* 2000-2099 */
	tm->tm_mon = bcd2bin(d >> 8 & 0x1f) - 1;
	tm->tm_mday = bcd2bin(d & 0x3f);
	tm->tm_wday = d >> 24 & 7;
	tm->tm_hour = bcd2bin(t >> 16 & 0x3f);
	tm->tm_min = bcd2bin(t >> 8 & 0x7f);
	tm->tm_sec = bcd2bin(t & 0x7f);
	return rtc_valid_tm(tm);
}

static int nds_rtc_read_time(struct device *dev, struct rtc_time *tm)
{
	u32 w = (u32)REQ_RTC_GET << 28;

	return nds_rtc_ask(dev_get_drvdata(dev), &w, 1, tm);
}

static int nds_rtc_set_time(struct device *dev, struct rtc_time *tm)
{
	struct rtc_time back;
	time64_t diff;
	u32 w[2];
	int err;

	if (tm->tm_year < 100 || tm->tm_year > 199)
		return -EINVAL;		/* the clock holds 2000-2099 */
	w[0] = (u32)REQ_RTC_DATE << 28 | (tm->tm_wday & 7) << 24 |
	       bin2bcd(tm->tm_year - 100) << 16 | bin2bcd(tm->tm_mon + 1) << 8 |
	       bin2bcd(tm->tm_mday);
	w[1] = (u32)REQ_RTC_TIME << 28 | bin2bcd(tm->tm_hour) << 16 |
	       bin2bcd(tm->tm_min) << 8 | bin2bcd(tm->tm_sec);
	err = nds_rtc_ask(dev_get_drvdata(dev), w, 2, &back);
	if (err)
		return err;
	/* the ARM7 read it back: it must hold what we wrote (DeSmuME doesn't) */
	diff = rtc_tm_to_time64(&back) - rtc_tm_to_time64(tm);
	if (diff < 0 || diff > 2) {
		dev_warn(dev, "clock didn't take the new time (reads %ptR)\n", &back);
		return -EIO;
	}
	return 0;
}

static const struct rtc_class_ops nds_rtc_ops = {
	.read_time = nds_rtc_read_time,
	.set_time = nds_rtc_set_time,
};

static void nds_rtc_register(struct nds_arm7 *a)
{
	struct rtc_device *rtc;
	int err;

	if (!IS_ENABLED(CONFIG_RTC_CLASS))
		return;
	rtc = devm_rtc_allocate_device(a->dev);
	if (IS_ERR(rtc))
		return;
	rtc->ops = &nds_rtc_ops;
	rtc->range_min = RTC_TIMESTAMP_BEGIN_2000;
	rtc->range_max = RTC_TIMESTAMP_END_2099;
	err = devm_rtc_register_device(rtc);
	if (err)
		dev_warn(a->dev, "no real-time clock: %d\n", err);
}

static void nds_arm7_read_cal(struct nds_arm7 *a, void __iomem *us)
{
	struct nds_cal *c = &a->cal;

	c->adc_x1 = readw(us + US_ADC_X1) & 0xfff;
	c->adc_y1 = readw(us + US_ADC_Y1) & 0xfff;
	c->scr_x1 = readb(us + US_SCR_X1);
	c->scr_y1 = readb(us + US_SCR_Y1);
	c->adc_x2 = readw(us + US_ADC_X2) & 0xfff;
	c->adc_y2 = readw(us + US_ADC_Y2) & 0xfff;
	c->scr_x2 = readb(us + US_SCR_X2);
	c->scr_y2 = readb(us + US_SCR_Y2);

	if (c->adc_x1 == c->adc_x2 || c->adc_y1 == c->adc_y2 ||
	    c->scr_x1 == c->scr_x2 || c->scr_y1 == c->scr_y2) {
		dev_warn(a->dev, "no touch calibration in user settings, using defaults\n");
		*c = (struct nds_cal){ 0x200, 0x200, 0x20, 0x20,
				       0xe00, 0x800, 0xe0, 0xa0 };
	}
	dev_info(a->dev, "touch calibration: adc %d,%d -> %d,%d; adc %d,%d -> %d,%d\n",
		 c->adc_x1, c->adc_y1, c->scr_x1, c->scr_y1,
		 c->adc_x2, c->adc_y2, c->scr_x2, c->scr_y2);
}

/* ---- power off ---- */

static int nds_arm7_power_off(struct sys_off_data *data)
{
	struct nds_arm7 *a = data->cb_data;

	nds_arm7_send(a, (u32)REQ_POWEROFF << 28);
	mdelay(1000);			/* the power goes in a few ms */
	dev_emerg(a->dev, "still running: ARM7 firmware older than v3?\n");
	return NOTIFY_DONE;
}

static int nds_arm7_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct input_dev *in;
	struct nds_arm7 *a;
	void __iomem *us;
	int irq, err;

	a = devm_kzalloc(dev, sizeof(*a), GFP_KERNEL);
	if (!a)
		return -ENOMEM;
	a->dev = dev;
	init_completion(&a->rtc_done);
	platform_set_drvdata(pdev, a);
	a->ipc = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(a->ipc))
		return PTR_ERR(a->ipc);
	a->recv = devm_platform_ioremap_resource(pdev, 1);
	if (IS_ERR(a->recv))
		return PTR_ERR(a->recv);
	us = devm_platform_ioremap_resource(pdev, 2);
	if (IS_ERR(us))
		return PTR_ERR(us);
	nds_arm7_read_cal(a, us);
	irq = platform_get_irq(pdev, 0);
	if (irq < 0)
		return irq;

	in = devm_input_allocate_device(dev);
	if (!in)
		return -ENOMEM;
	a->input = in;
	in->name = "nds-arm7";
	in->phys = "nds-arm7/input0";
	in->id.bustype = BUS_HOST;
	input_set_capability(in, EV_KEY, BTN_TOUCH);
	input_set_capability(in, EV_KEY, KEY_SPACE);	/* X */
	input_set_capability(in, EV_KEY, KEY_SLASH);	/* Y */
	input_set_capability(in, EV_SW, SW_LID);
	input_set_abs_params(in, ABS_X, 0, SCREEN_W - 1, 0, 0);
	input_set_abs_params(in, ABS_Y, 0, SCREEN_H - 1, 0, 0);
	err = input_register_device(in);
	if (err)
		return err;

	a->osk = nds_osk_probe(pdev);
	if (IS_ERR(a->osk)) {
		dev_warn(dev, "no on-screen keyboard: %pe\n", a->osk);
		a->osk = NULL;
	}

	err = devm_request_irq(dev, irq, nds_arm7_irq, 0, "nds-arm7", a);
	if (err)
		return err;
	/* Enable our end; the receive IRQ drains what the ARM7 queued. */
	writew(FIFO_ENABLE | FIFO_RECV_IRQ | FIFO_ERROR | FIFO_SEND_CLEAR,
	       a->ipc + IPCFIFOCNT);
	nds_rtc_register(a);
	a->wifi = nds_wifi_probe(dev, a);
	if (IS_ERR(a->wifi)) {
		dev_warn(dev, "no /dev/wifi: %pe\n", a->wifi);
		a->wifi = NULL;
	}
	err = devm_register_power_off_handler(dev, nds_arm7_power_off, a);
	if (err)
		dev_warn(dev, "no power-off handler: %pe\n", ERR_PTR(err));
	return 0;
}

static const struct of_device_id nds_arm7_of_match[] = {
	{ .compatible = "nintendo,nds-arm7" },
	{ }
};

static struct platform_driver nds_arm7_driver = {
	.probe = nds_arm7_probe,
	.driver = {
		.name = "nds-arm7",
		.of_match_table = nds_arm7_of_match,
	},
};
builtin_platform_driver(nds_arm7_driver);
