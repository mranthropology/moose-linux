// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: link to the ARM7 companion firmware over the IPC FIFO, and
 * the input it reports (touchscreen, X/Y buttons, lid switch).
 *
 * The touchscreen controller, X/Y and the hinge switch are wired only to
 * the ARM7. Its firmware (boot/arm7 in the Moose Linux tree) polls them once a
 * frame and sends one 32-bit word per change. Protocol v1, bits 31:28 type:
 *   HELLO  0x1  [15:0] protocol version
 *   INPUT  0x2  [24] X  [25] Y  [26] pen down  [27] lid closed
 *               [11:0] touch ADC x, [23:12] touch ADC y
 * Keep in step with boot/arm7/arm7.h.
 *
 * Touch ADC values become pixels with the calibration the firmware user
 * settings hold; the boot loader leaves a copy in main RAM (0x027ffc80).
 */
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/minmax.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

#include "nds.h"

#define IPCFIFOCNT		0x04
#define  FIFO_SEND_CLEAR	BIT(3)
#define  FIFO_RECV_EMPTY	BIT(8)
#define  FIFO_RECV_IRQ		BIT(10)
#define  FIFO_ERROR		BIT(14)
#define  FIFO_ENABLE		BIT(15)

#define MSG_TYPE(w)		((w) >> 28)
#define MSG_HELLO		0x1
#define MSG_INPUT		0x2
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
	bool pen;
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
		default:
			dev_warn_ratelimited(a->dev, "unknown message %08x\n", w);
		}
	}
	if (cnt & FIFO_ERROR)
		writew(FIFO_ENABLE | FIFO_RECV_IRQ | FIFO_ERROR,
		       a->ipc + IPCFIFOCNT);
	return IRQ_HANDLED;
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
