// SPDX-License-Identifier: GPL-2.0-only
/*
 * Nintendo DS: top-screen framebuffer with hardware vertical panning.
 *
 * The 2D engine A shows background 2 as an 8-bit paletted 512x512 bitmap
 * (BG mode 5, rotation/scaling background) held in VRAM banks A and B,
 * mapped together as engine A's BG memory at 0x06000000 (256 KiB). The
 * visible 256x192 window is moved through it by the background's
 * reference point (BG2Y), so fbcon's console scrolls by panning (it
 * copies back to the top only when the pan reaches the bottom: every
 * 53 lines with the 4x6 font) instead of redrawing the whole screen per
 * line, as it must on a fixed simple-framebuffer.
 *
 * Rows are 512 pixels (bytes) apart. The console uses the left 256;
 * the window can also pan right (BG2X), which desk uses to keep app
 * pictures in the right half and switch between them with one write.
 */
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>

#define XRES		256
#define YRES		192
#define VXRES		512		/* bitmap row length: line_length */
#define VYRES		512

/* engine A registers, from 0x04000000 */
#define DISPCNT		0x00
#define BG2CNT		0x0c
#define BG2PA		0x20
#define BG2PB		0x22
#define BG2PC		0x24
#define BG2PD		0x26
#define BG2X		0x28
#define BG2Y		0x2c

#define DISPCNT_MODE5	5
#define DISPCNT_BG2	BIT(10)
#define DISPCNT_NORMAL	BIT(16)		/* display mode 1: the 2D engine */
#define BG2CNT_512x512_8BPP	(BIT(7) | (3 << 14))	/* bitmap, 256 colours */

struct nds_fb {
	void __iomem *regs;
	void __iomem *pal;
	u32 pseudo_palette[16];
};

static int nds_fb_setcolreg(unsigned int regno, unsigned int red,
			    unsigned int green, unsigned int blue,
			    unsigned int transp, struct fb_info *info)
{
	struct nds_fb *f = info->par;

	if (regno >= 256)
		return -EINVAL;
	/* 16-bit colour components in, BGR555 out */
	writew((red >> 11) | ((green >> 11) << 5) | ((blue >> 11) << 10),
	       f->pal + 2 * regno);
	return 0;
}

static int nds_fb_pan_display(struct fb_var_screeninfo *var,
			      struct fb_info *info)
{
	struct nds_fb *f = info->par;

	if (var->xoffset + XRES > VXRES || var->yoffset + YRES > VYRES)
		return -EINVAL;
	writel(var->xoffset << 8, f->regs + BG2X);	/* 20.8 fixed point */
	writel(var->yoffset << 8, f->regs + BG2Y);
	return 0;
}

static const struct fb_ops nds_fb_ops = {
	.owner		= THIS_MODULE,
	FB_DEFAULT_IOMEM_OPS,
	.fb_setcolreg	= nds_fb_setcolreg,
	.fb_pan_display	= nds_fb_pan_display,
};

static int nds_fb_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *vramcnt, *vramcnt_d, *vram;
	struct resource *res;
	struct fb_info *info;
	struct nds_fb *f;
	size_t i;
	int err;

	info = framebuffer_alloc(sizeof(*f), dev);
	if (!info)
		return -ENOMEM;
	f = info->par;

	f->regs = devm_platform_ioremap_resource_byname(pdev, "engine");
	vramcnt = devm_platform_ioremap_resource_byname(pdev, "vramcnt");
	vramcnt_d = devm_platform_ioremap_resource_byname(pdev, "vramcnt-d");
	f->pal = devm_platform_ioremap_resource_byname(pdev, "palette");
	vram = devm_platform_get_and_ioremap_resource(pdev, 3, &res);
	if (IS_ERR(f->regs) || IS_ERR(vramcnt) || IS_ERR(vramcnt_d) ||
	    IS_ERR(f->pal) || IS_ERR(vram)) {
		err = -ENODEV;
		goto fail;
	}

	/* VRAM A and B: engine A BG memory, offsets 0 and 1 (0x06000000+) */
	writeb(0x81, vramcnt);
	writeb(0x89, vramcnt + 1);
	/*
	 * Bank D follows them, past the bitmap: never shown, it is 128 KB for
	 * programs to keep data in through mmap() (Doom does).
	 */
	writeb(0x91, vramcnt_d);
	for (i = 0; i < resource_size(res); i += 4)	/* VRAM: no byte writes */
		writel(0, vram + i);
	writew(BG2CNT_512x512_8BPP, f->regs + BG2CNT);
	writew(0x100, f->regs + BG2PA);
	writew(0, f->regs + BG2PB);
	writew(0, f->regs + BG2PC);
	writew(0x100, f->regs + BG2PD);
	writel(0, f->regs + BG2X);
	writel(0, f->regs + BG2Y);
	writel(DISPCNT_NORMAL | DISPCNT_BG2 | DISPCNT_MODE5, f->regs + DISPCNT);

	info->fbops = &nds_fb_ops;
	info->screen_base = vram;
	info->screen_size = VXRES * VYRES;
	info->pseudo_palette = f->pseudo_palette;
	info->flags = FBINFO_HWACCEL_YPAN | FBINFO_READS_FAST;

	strscpy(info->fix.id, "nds-fb", sizeof(info->fix.id));
	info->fix.smem_start = res->start;
	info->fix.smem_len = resource_size(res);
	info->fix.type = FB_TYPE_PACKED_PIXELS;
	info->fix.visual = FB_VISUAL_PSEUDOCOLOR;
	info->fix.line_length = VXRES;
	info->fix.xpanstep = 1;
	info->fix.ypanstep = 1;
	info->fix.accel = FB_ACCEL_NONE;

	info->var.xres = XRES;
	info->var.yres = YRES;
	info->var.xres_virtual = VXRES;
	info->var.yres_virtual = VYRES;
	info->var.bits_per_pixel = 8;
	info->var.red.length = 5;
	info->var.green.length = 5;
	info->var.blue.length = 5;
	info->var.activate = FB_ACTIVATE_NOW;
	info->var.height = -1;
	info->var.width = -1;
	info->var.vmode = FB_VMODE_NONINTERLACED;

	err = fb_alloc_cmap(&info->cmap, 256, 0);
	if (err)
		goto fail;
	err = register_framebuffer(info);
	if (err)
		goto fail_cmap;
	platform_set_drvdata(pdev, info);
	fb_info(info, "%dx%d, 8 bpp, %d lines to pan through\n",
		XRES, YRES, VYRES);
	return 0;

fail_cmap:
	fb_dealloc_cmap(&info->cmap);
fail:
	framebuffer_release(info);
	return err;
}

static const struct of_device_id nds_fb_of_match[] = {
	{ .compatible = "nintendo,nds-fb" },
	{ }
};

static struct platform_driver nds_fb_driver = {
	.probe = nds_fb_probe,
	.driver = {
		.name = "nds-fb",
		.of_match_table = nds_fb_of_match,
	},
};
builtin_platform_driver(nds_fb_driver);
