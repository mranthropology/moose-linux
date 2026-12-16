/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __MACH_NDS_H
#define __MACH_NDS_H

struct device;
struct platform_device;
struct nds_arm7;
struct nds_osk;
struct nds_wifi;

/* arm7.c: one word to the ARM7 over the IPC FIFO */
int nds_arm7_send(struct nds_arm7 *a, u32 w);

/* osk.c: on-screen keyboard on the bottom screen, fed by arm7.c */
struct nds_osk *nds_osk_probe(struct platform_device *pdev);
void nds_osk_touch(struct nds_osk *o, bool pen, int x, int y);

/* wifi.c: /dev/wifi, the radio through the ARM7 */
struct nds_wifi *nds_wifi_probe(struct device *dev, struct nds_arm7 *a);
void nds_wifi_msg(struct nds_wifi *w, u32 msg);

#endif
