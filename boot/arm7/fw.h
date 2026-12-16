/* SPDX-License-Identifier: GPL-2.0
 * ARM7 firmware: what main.c and wifi.c share (not part of the protocol).
 */
#ifndef NDS_ARM7_FW_H
#define NDS_ARM7_FW_H

#include <stdint.h>

/* main.c */
int fifo_send(uint32_t w);
void fifo_reply(uint32_t w);

/* wifi.c */
void wifi_request(uint32_t w);
void wifi_frame(void);
void wifi_poll(void);

#endif
