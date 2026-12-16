// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS / DSi buttons readable from the ARM9.
 *
 * KEYINPUT (0x04000130, 16-bit, active low):
 *   bit 0 A, 1 B, 2 Select, 3 Start, 4 Right, 5 Left, 6 Up, 7 Down, 8 R, 9 L
 * X, Y, the touchscreen and the lid switch are on the ARM7 and come later
 * over the IPC FIFO.
 *
 * Polled (the keypad interrupt only fires on press, not release). Start and
 * B are Enter and Backspace for the console; A and the D-pad are game codes
 * the console ignores: the on-screen keyboard (osk.c) and desk use them to
 * move a highlight over the keys and type the highlighted one. Change the
 * map at run time with EVIOCSKEYCODE.
 */
#include <linux/input.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#define NDS_KEYS	10
#define NDS_POLL_MS	20

static const unsigned short nds_default_keymap[NDS_KEYS] = {
	BTN_A,		/* type the highlighted key */
	KEY_BACKSPACE,	/* B */
	KEY_TAB,	/* Select */
	KEY_ENTER,	/* Start */
	BTN_DPAD_RIGHT,	/* move the highlight */
	BTN_DPAD_LEFT,
	BTN_DPAD_UP,
	BTN_DPAD_DOWN,
	KEY_LEFTCTRL,	/* R */
	KEY_LEFTSHIFT,	/* L */
};

struct nds_keypad {
	void __iomem *reg;
	unsigned short keymap[NDS_KEYS];
	u16 state;
};

static void nds_keypad_poll(struct input_dev *input)
{
	struct nds_keypad *kp = input_get_drvdata(input);
	u16 state = ~readw_relaxed(kp->reg) & (BIT(NDS_KEYS) - 1);
	u16 changed = state ^ kp->state;
	int i;

	if (!changed)
		return;
	for (i = 0; i < NDS_KEYS; i++)
		if (changed & BIT(i))
			input_report_key(input, kp->keymap[i], state & BIT(i));
	input_sync(input);
	kp->state = state;
}

static int nds_keypad_probe(struct platform_device *pdev)
{
	struct nds_keypad *kp;
	struct input_dev *input;
	int i, ret;

	kp = devm_kzalloc(&pdev->dev, sizeof(*kp), GFP_KERNEL);
	if (!kp)
		return -ENOMEM;
	kp->reg = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(kp->reg))
		return PTR_ERR(kp->reg);
	memcpy(kp->keymap, nds_default_keymap, sizeof(kp->keymap));

	input = devm_input_allocate_device(&pdev->dev);
	if (!input)
		return -ENOMEM;
	input->name = "nds-keypad";
	input->phys = "nds-keypad/input0";
	input->id.bustype = BUS_HOST;
	input->keycode = kp->keymap;
	input->keycodesize = sizeof(kp->keymap[0]);
	input->keycodemax = NDS_KEYS;
	__set_bit(EV_KEY, input->evbit);
	__set_bit(EV_REP, input->evbit);
	for (i = 0; i < NDS_KEYS; i++)
		__set_bit(kp->keymap[i], input->keybit);
	input_set_drvdata(input, kp);

	ret = input_setup_polling(input, nds_keypad_poll);
	if (ret)
		return ret;
	input_set_poll_interval(input, NDS_POLL_MS);
	return input_register_device(input);
}

static const struct of_device_id nds_keypad_of_match[] = {
	{ .compatible = "nintendo,nds-keypad" },
	{ }
};
MODULE_DEVICE_TABLE(of, nds_keypad_of_match);

static struct platform_driver nds_keypad_driver = {
	.probe	= nds_keypad_probe,
	.driver	= {
		.name		= "nds-keypad",
		.of_match_table	= nds_keypad_of_match,
	},
};
module_platform_driver(nds_keypad_driver);

MODULE_DESCRIPTION("Nintendo DS ARM9 buttons");
MODULE_LICENSE("GPL");
