// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: on-screen keyboard on the bottom (touch) screen.
 *
 * The bottom screen is driven by the 2D engine B: a 256x192 16-bit bitmap
 * background (BG3, mode 5) in VRAM bank C. Touches arrive from the ARM7
 * input driver (arm7.c) already in pixels; a tap on a key sends that key on
 * the "nds-osk" input device, so the console keyboard handler types it.
 *
 * Shift and Ctrl latch for the next key (tap Shift, then a letter). Holding
 * a key repeats it (EV_REP).
 *
 * The buttons type too: the D-pad moves a highlight over the keys (the first
 * press shows it) and A presses the highlighted key, as a tap would. They
 * arrive from the keypad as BTN_A and BTN_DPAD_*, through an input handler
 * here; the console's keyboard handler ignores those codes. Taps leave the
 * highlight where it is.
 *
 * The same screen is /dev/fb1 (with CONFIG_FB_NDS): 16 bpp BGR555, bit 15
 * set for an opaque pixel, rows 512 bytes apart. While a program holds it
 * open the keyboard steps aside: it stops drawing and ignores touches (the
 * program reads them from /dev/input). When the last program closes it, the
 * keyboard redraws itself and takes touches again.
 */
#include <linux/fb.h>
#include <linux/font.h>
#include <linux/input.h>
#include <linux/io.h>
#include <linux/platform_device.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>

#include "nds.h"

#define W		256
#define H		192
#define UNIT		8			/* key widths are in 8 px units */
#define ROW_H		24
#define ROWS		5
#define KB_Y		(H - ROWS * ROW_H)	/* keyboard at the bottom */

/* Engine B registers (sub-engine block at 0x04001000) */
#define DISPCNT_SUB	0x00
#define BG3CNT_SUB	0x0e
#define BG3PA_SUB	0x30
#define BG3PB_SUB	0x32
#define BG3PC_SUB	0x34
#define BG3PD_SUB	0x36
#define BG3X_SUB	0x38
#define BG3Y_SUB	0x3c
/* VRAMCNT_C is at 0x04000242; POWCNT1 at 0x04000304 */
#define POW_2D_B	BIT(9)

#define RGB(r, g, b)	(0x8000 | ((b) << 10) | ((g) << 5) | (r))	/* 0-31 */
#define C_BG		RGB(3, 3, 4)
#define C_KEY		RGB(9, 9, 11)
#define C_EDGE		RGB(14, 14, 16)
#define C_DOWN		RGB(28, 18, 4)
#define C_LATCH		RGB(6, 12, 24)
#define C_TEXT		RGB(31, 31, 31)
#define C_DIM		RGB(18, 18, 20)
#define C_SEL		RGB(4, 18, 9)

struct osk_key {
	const char *lo, *hi;	/* label, label with Shift */
	u16 code;
	u8 w;			/* width in UNITs */
};

#define K(l, h, c)	{ l, h, c, 2 }
static const struct osk_key osk_rows[ROWS][15] = {
	{ K("`", "~", KEY_GRAVE), K("1", "!", KEY_1), K("2", "@", KEY_2),
	  K("3", "#", KEY_3), K("4", "$", KEY_4), K("5", "%", KEY_5),
	  K("6", "^", KEY_6), K("7", "&", KEY_7), K("8", "*", KEY_8),
	  K("9", "(", KEY_9), K("0", ")", KEY_0), K("-", "_", KEY_MINUS),
	  K("=", "+", KEY_EQUAL), { "DEL", "DEL", KEY_BACKSPACE, 6 } },
	{ { "TAB", "TAB", KEY_TAB, 4 }, K("q", "Q", KEY_Q), K("w", "W", KEY_W),
	  K("e", "E", KEY_E), K("r", "R", KEY_R), K("t", "T", KEY_T),
	  K("y", "Y", KEY_Y), K("u", "U", KEY_U), K("i", "I", KEY_I),
	  K("o", "O", KEY_O), K("p", "P", KEY_P), K("[", "{", KEY_LEFTBRACE),
	  K("]", "}", KEY_RIGHTBRACE), { "\\", "|", KEY_BACKSLASH, 4 } },
	{ { "CTRL", "CTRL", KEY_LEFTCTRL, 5 }, K("a", "A", KEY_A),
	  K("s", "S", KEY_S), K("d", "D", KEY_D), K("f", "F", KEY_F),
	  K("g", "G", KEY_G), K("h", "H", KEY_H), K("j", "J", KEY_J),
	  K("k", "K", KEY_K), K("l", "L", KEY_L), K(";", ":", KEY_SEMICOLON),
	  K("'", "\"", KEY_APOSTROPHE), { "RET", "RET", KEY_ENTER, 5 } },
	{ { "SHIFT", "SHIFT", KEY_LEFTSHIFT, 6 }, K("z", "Z", KEY_Z),
	  K("x", "X", KEY_X), K("c", "C", KEY_C), K("v", "V", KEY_V),
	  K("b", "B", KEY_B), K("n", "N", KEY_N), K("m", "M", KEY_M),
	  K(",", "<", KEY_COMMA), K(".", ">", KEY_DOT), K("/", "?", KEY_SLASH),
	  { "SHIFT", "SHIFT", KEY_RIGHTSHIFT, 6 } },
	{ { "ESC", "ESC", KEY_ESC, 4 }, { "SPACE", "SPACE", KEY_SPACE, 16 },
	  { "<", "<", KEY_LEFT, 3 }, { "v", "v", KEY_DOWN, 3 },
	  { "^", "^", KEY_UP, 3 }, { ">", ">", KEY_RIGHT, 3 } },
};

struct nds_osk {
	struct input_dev *input;
	void __iomem *fb;
	const struct font_desc *font;
	const struct osk_key *down;	/* key under the pen or A, if any */
	const struct osk_key *sel;	/* the highlight, for the D-pad */
	bool sel_shown, by_a;		/* by_a: down was pressed by A */
	struct input_handler pad;	/* A and the D-pad from the keypad */
	bool shift, ctrl;		/* latched for the next key */
	spinlock_t lock;		/* touches (IRQ) vs. hand-over */
	int users;			/* programs holding /dev/fb1 */
};

static bool osk_is_shift(const struct osk_key *k)
{
	return k->code == KEY_LEFTSHIFT || k->code == KEY_RIGHTSHIFT;
}

static void osk_fill(struct nds_osk *o, int x, int y, int w, int h, u16 c)
{
	int i, j;

	for (j = y; j < y + h; j++)
		for (i = x; i < x + w; i++)
			writew(c, o->fb + 2 * (j * W + i));
}

/* Text at 2x scale (the 4x6 console font, 8x12 on screen) */
static void osk_text(struct nds_osk *o, int x, int y, const char *s, u16 c)
{
	const struct font_desc *f = o->font;
	const u8 *data;

	if (!f)
		return;
	data = (const u8 *)f->data;
	for (; *s; s++, x += 2 * f->width) {
		const u8 *g = data + (u8)*s * f->height;
		int row, col;

		for (row = 0; row < f->height; row++)
			for (col = 0; col < f->width; col++)
				if (g[row] & (0x80 >> col))
					osk_fill(o, x + 2 * col, y + 2 * row, 2, 2, c);
	}
}

static void osk_key_rect(const struct osk_key *k, int *x, int *y, int *w)
{
	int r, i, u;

	for (r = 0; r < ROWS; r++)
		for (i = 0, u = 0; osk_rows[r][i].lo; u += osk_rows[r][i++].w)
			if (&osk_rows[r][i] == k) {
				*x = u * UNIT;
				*y = KB_Y + r * ROW_H;
				*w = k->w * UNIT;
				return;
			}
}

static void osk_draw_key(struct nds_osk *o, const struct osk_key *k)
{
	const char *label = o->shift ? k->hi : k->lo;
	bool latched = (osk_is_shift(k) && o->shift) ||
		       (k->code == KEY_LEFTCTRL && o->ctrl);
	u16 face = k == o->down ? C_DOWN :
		   o->sel_shown && k == o->sel ? C_SEL :
		   latched ? C_LATCH : C_KEY;
	int x, y, w, tw;

	osk_key_rect(k, &x, &y, &w);
	osk_fill(o, x, y, w, ROW_H, C_BG);
	osk_fill(o, x + 1, y + 1, w - 2, ROW_H - 2, C_EDGE);
	osk_fill(o, x + 2, y + 2, w - 4, ROW_H - 4, face);
	tw = o->font ? strlen(label) * 2 * o->font->width : 0;
	osk_text(o, x + (w - tw) / 2, y + 6, label, C_TEXT);
}

static void osk_draw_all(struct nds_osk *o)
{
	int r, i;

	for (r = 0; r < ROWS; r++)
		for (i = 0; osk_rows[r][i].lo; i++)
			osk_draw_key(o, &osk_rows[r][i]);
}

static void osk_draw_screen(struct nds_osk *o)
{
	osk_fill(o, 0, 0, W, H, C_BG);
	osk_text(o, 8, 8, "Moose Linux", C_TEXT);
	osk_text(o, 8, 26, "tap a key, or D-pad and A", C_DIM);
	osk_text(o, 8, 44, "START is RET; SHIFT/CTRL latch", C_DIM);
	osk_draw_all(o);
}

static const struct osk_key *osk_hit(int x, int y)
{
	int r = (y - KB_Y) / ROW_H, i, u;

	if (y < KB_Y || r >= ROWS)
		return NULL;
	for (i = 0, u = 0; osk_rows[r][i].lo; u += osk_rows[r][i++].w)
		if (x < (u + osk_rows[r][i].w) * UNIT)
			return &osk_rows[r][i];
	return NULL;
}

static void osk_send(struct nds_osk *o, const struct osk_key *k, bool press)
{
	if (press) {
		if (o->ctrl)
			input_report_key(o->input, KEY_LEFTCTRL, 1);
		if (o->shift)
			input_report_key(o->input, KEY_LEFTSHIFT, 1);
	}
	input_report_key(o->input, k->code, press);
	if (!press) {
		input_report_key(o->input, KEY_LEFTSHIFT, 0);
		input_report_key(o->input, KEY_LEFTCTRL, 0);
	}
	input_sync(o->input);
}

/* A key goes down (by the pen or A): latch Shift/Ctrl, or send it */
static void osk_press(struct nds_osk *o, const struct osk_key *k, bool by_a)
{
	o->down = k;
	o->by_a = by_a;
	if (osk_is_shift(k)) {
		o->shift = !o->shift;
		osk_draw_all(o);		/* labels change case */
	} else if (k->code == KEY_LEFTCTRL) {
		o->ctrl = !o->ctrl;
	} else {
		osk_send(o, k, true);
	}
	osk_draw_key(o, k);
}

static void osk_release(struct nds_osk *o)
{
	const struct osk_key *k = o->down;
	bool was_shift = o->shift;

	o->down = NULL;
	if (!osk_is_shift(k) && k->code != KEY_LEFTCTRL) {
		osk_send(o, k, false);
		o->shift = o->ctrl = false;
	}
	if (was_shift != o->shift)
		osk_draw_all(o);
	else
		osk_draw_key(o, k);
}

/* Called by arm7.c (IRQ context) for every touch report, in pixels. */
void nds_osk_touch(struct nds_osk *o, bool pen, int x, int y)
{
	const struct osk_key *k;
	unsigned long flags;

	if (!o)
		return;
	spin_lock_irqsave(&o->lock, flags);
	if (o->users)
		goto out;		/* a program has the screen */
	if (pen && !o->down) {
		k = osk_hit(x, y);
		if (k)
			osk_press(o, k, false);
	} else if (!pen && o->down && !o->by_a) {
		osk_release(o);
	}
out:
	spin_unlock_irqrestore(&o->lock, flags);
}

/* ---- the buttons: the D-pad moves the highlight, A presses it ---- */

/* the key dx to the side (wrapping in its row), or dy rows up or down
 * (wrapping), under the middle of k */
static const struct osk_key *osk_step(const struct osk_key *k, int dx, int dy)
{
	int r, i, n, x, y, w;

	osk_key_rect(k, &x, &y, &w);
	r = (y - KB_Y) / ROW_H;
	if (dy)
		return osk_hit(x + w / 2, KB_Y + ((r + dy + ROWS) % ROWS) * ROW_H);
	for (i = 0; &osk_rows[r][i] != k; i++)
		;
	for (n = 0; osk_rows[r][n].lo; n++)
		;
	return &osk_rows[r][(i + dx + n) % n];
}

/* the keypad's handler (its event lock held, interrupts off) */
static void osk_pad_event(struct input_handle *h, unsigned int type,
			  unsigned int code, int value)
{
	struct nds_osk *o = h->handler->private;
	const struct osk_key *old = o->sel, *k;
	unsigned long flags;
	int dx = 0, dy = 0;

	if (type != EV_KEY)
		return;
	spin_lock_irqsave(&o->lock, flags);
	if (o->users)
		goto out;		/* a program has the screen */
	switch (code) {
	case BTN_A:
		if (value == 1 && !o->down) {
			if (o->sel_shown) {
				osk_press(o, o->sel, true);
			} else {	/* the first press only shows it */
				o->sel_shown = true;
				osk_draw_key(o, o->sel);
			}
		} else if (!value && o->down && o->by_a) {
			osk_release(o);
		}
		goto out;
	case BTN_DPAD_LEFT:
		dx = -1;
		break;
	case BTN_DPAD_RIGHT:
		dx = 1;
		break;
	case BTN_DPAD_UP:
		dy = -1;
		break;
	case BTN_DPAD_DOWN:
		dy = 1;
		break;
	default:
		goto out;
	}
	if (!value)		/* moves on the press and on auto-repeat */
		goto out;
	if (!o->sel_shown) {	/* the first press only shows it */
		o->sel_shown = true;
	} else {
		k = osk_step(old, dx, dy);
		if (k)
			o->sel = k;
	}
	if (old != o->sel)
		osk_draw_key(o, old);
	osk_draw_key(o, o->sel);
out:
	spin_unlock_irqrestore(&o->lock, flags);
}

static int osk_pad_connect(struct input_handler *handler, struct input_dev *dev,
			   const struct input_device_id *id)
{
	struct input_handle *h;
	int err;

	h = kzalloc(sizeof(*h), GFP_KERNEL);
	if (!h)
		return -ENOMEM;
	h->dev = dev;
	h->handler = handler;
	h->name = "nds-osk-pad";
	err = input_register_handle(h);
	if (!err) {
		err = input_open_device(h);
		if (!err)
			return 0;
		input_unregister_handle(h);
	}
	kfree(h);
	return err;
}

static void osk_pad_disconnect(struct input_handle *h)
{
	input_close_device(h);
	input_unregister_handle(h);
	kfree(h);
}

/* the keypad: the one device with BTN_A */
static const struct input_device_id osk_pad_ids[] = {
	{ .flags = INPUT_DEVICE_ID_MATCH_EVBIT | INPUT_DEVICE_ID_MATCH_KEYBIT,
	  .evbit = { BIT_MASK(EV_KEY) },
	  .keybit = { [BIT_WORD(BTN_A)] = BIT_MASK(BTN_A) } },
	{ }
};

#if IS_ENABLED(CONFIG_FB_NDS)
/* fbcon opens with user == 0 and is not mapped to fb1; count programs only */
static int osk_fb_open(struct fb_info *info, int user)
{
	struct nds_osk *o = info->par;
	unsigned long flags;
	bool first;

	if (!user)
		return 0;
	spin_lock_irqsave(&o->lock, flags);
	first = !o->users++;
	if (first) {
		if (o->down && !osk_is_shift(o->down) &&
		    o->down->code != KEY_LEFTCTRL)
			osk_send(o, o->down, false);	/* don't leave it held */
		o->down = NULL;
		o->by_a = false;
		o->shift = o->ctrl = false;
	}
	spin_unlock_irqrestore(&o->lock, flags);
	if (first)
		fb_info(info, "bottom screen handed to %s\n", current->comm);
	return 0;
}

static int osk_fb_release(struct fb_info *info, int user)
{
	struct nds_osk *o = info->par;
	unsigned long flags;
	bool last;

	if (!user)
		return 0;
	spin_lock_irqsave(&o->lock, flags);
	last = !--o->users;
	if (last)
		osk_draw_screen(o);	/* a few ms with interrupts off */
	spin_unlock_irqrestore(&o->lock, flags);
	if (last)
		fb_info(info, "bottom screen back to the keyboard\n");
	return 0;
}

static const struct fb_ops osk_fb_ops = {
	.owner		= THIS_MODULE,
	FB_DEFAULT_IOMEM_OPS,
	.fb_open	= osk_fb_open,
	.fb_release	= osk_fb_release,
};

/*
 * fb1 because fb.o links (and so registers its driver and probes the top
 * screen) before arm7.o, whose probe calls this.
 */
static int osk_fb_register(struct platform_device *pdev, struct nds_osk *o)
{
	struct resource *res;
	struct fb_info *info;
	int err;

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "sub-bg");
	info = framebuffer_alloc(0, &pdev->dev);
	if (!res || !info)
		return -ENOMEM;
	info->par = o;
	info->fbops = &osk_fb_ops;
	info->screen_base = o->fb;
	info->screen_size = resource_size(res);

	strscpy(info->fix.id, "nds-fb-bottom", sizeof(info->fix.id));
	info->fix.smem_start = res->start;
	info->fix.smem_len = resource_size(res);
	info->fix.type = FB_TYPE_PACKED_PIXELS;
	info->fix.visual = FB_VISUAL_TRUECOLOR;
	info->fix.line_length = 2 * W;
	info->fix.accel = FB_ACCEL_NONE;

	info->var.xres = info->var.xres_virtual = W;
	info->var.yres = info->var.yres_virtual = H;
	info->var.bits_per_pixel = 16;
	info->var.red = (struct fb_bitfield){ 0, 5, 0 };
	info->var.green = (struct fb_bitfield){ 5, 5, 0 };
	info->var.blue = (struct fb_bitfield){ 10, 5, 0 };
	info->var.transp = (struct fb_bitfield){ 15, 1, 0 };
	info->var.activate = FB_ACTIVATE_NOW;
	info->var.height = info->var.width = -1;
	info->var.vmode = FB_VMODE_NONINTERLACED;

	err = register_framebuffer(info);
	if (err) {
		framebuffer_release(info);
		return err;
	}
	fb_info(info, "%dx%d, 16 bpp (bottom screen, shared with the keyboard)\n",
		W, H);
	return 0;
}
#else
static int osk_fb_register(struct platform_device *pdev, struct nds_osk *o)
{
	return 0;
}
#endif

struct nds_osk *nds_osk_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *sub, *vramcnt, *powcnt;
	struct nds_osk *o;
	int r, i, err;

	o = devm_kzalloc(dev, sizeof(*o), GFP_KERNEL);
	if (!o)
		return ERR_PTR(-ENOMEM);
	sub = devm_platform_ioremap_resource_byname(pdev, "sub-engine");
	vramcnt = devm_platform_ioremap_resource_byname(pdev, "vramcnt-c");
	powcnt = devm_platform_ioremap_resource_byname(pdev, "powcnt");
	o->fb = devm_platform_ioremap_resource_byname(pdev, "sub-bg");
	if (IS_ERR(sub) || IS_ERR(vramcnt) || IS_ERR(powcnt) || IS_ERR(o->fb))
		return ERR_PTR(-ENODEV);
	o->font = find_font("MINI4x6");
	o->sel = &osk_rows[2][5];		/* "g", mid-keyboard */
	spin_lock_init(&o->lock);

	/* Engine B on, VRAM C as its BG memory, BG3 a 16-bit 256x256 bitmap */
	writew(readw(powcnt) | POW_2D_B, powcnt);
	writeb(0x84, vramcnt);			/* enable, MST 4: sub BG */
	writel(0x00010805, sub + DISPCNT_SUB);	/* display on, mode 5, BG3 */
	writew(0x4084, sub + BG3CNT_SUB);	/* 256x256 bitmap, direct color */
	writew(0x100, sub + BG3PA_SUB);
	writew(0, sub + BG3PB_SUB);
	writew(0, sub + BG3PC_SUB);
	writew(0x100, sub + BG3PD_SUB);
	writel(0, sub + BG3X_SUB);
	writel(0, sub + BG3Y_SUB);

	osk_draw_screen(o);

	o->input = devm_input_allocate_device(dev);
	if (!o->input)
		return ERR_PTR(-ENOMEM);
	o->input->name = "nds-osk";
	o->input->phys = "nds-osk/input0";
	o->input->id.bustype = BUS_HOST;
	__set_bit(EV_REP, o->input->evbit);
	for (r = 0; r < ROWS; r++)
		for (i = 0; osk_rows[r][i].lo; i++)
			input_set_capability(o->input, EV_KEY, osk_rows[r][i].code);
	err = input_register_device(o->input);
	if (err)
		return ERR_PTR(err);
	/* a stylus tap lasts longer than a key press: 400 ms before a held
	 * key repeats, not the input core's 250 (taps came out doubled) */
	o->input->rep[REP_DELAY] = 400;
	o->pad.event = osk_pad_event;
	o->pad.connect = osk_pad_connect;
	o->pad.disconnect = osk_pad_disconnect;
	o->pad.name = "nds-osk-pad";
	o->pad.id_table = osk_pad_ids;
	o->pad.private = o;
	err = input_register_handler(&o->pad);
	if (err)
		dev_warn(dev, "no D-pad typing: %pe\n", ERR_PTR(err));
	dev_info(dev, "on-screen keyboard on the bottom screen\n");
	err = osk_fb_register(pdev, o);
	if (err)
		dev_warn(dev, "no /dev/fb1 for the bottom screen: %d\n", err);
	return o;
}
