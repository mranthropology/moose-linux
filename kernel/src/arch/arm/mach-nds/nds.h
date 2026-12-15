/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __MACH_NDS_H
#define __MACH_NDS_H

struct platform_device;
struct nds_osk;

/* osk.c: on-screen keyboard on the bottom screen, fed by arm7.c */
struct nds_osk *nds_osk_probe(struct platform_device *pdev);
void nds_osk_touch(struct nds_osk *o, bool pen, int x, int y);

#endif
