/* SPDX-License-Identifier: GPL-2.0
 * lwIP's platform header for Moose Linux (uClibc-ng, ARMv5 little-endian).
 * No printf in the library: diagnostics and assertions compile away.
 */
#ifndef MOOSE_LWIP_CC_H
#define MOOSE_LWIP_CC_H

#include <stdlib.h>
#include <sys/time.h>

#define LWIP_TIMEVAL_PRIVATE	0
#define LWIP_PLATFORM_DIAG(x)	do { } while (0)
#define LWIP_PLATFORM_ASSERT(x)	do { } while (0)
#define LWIP_ERRNO_STDINCLUDE	1

#endif
