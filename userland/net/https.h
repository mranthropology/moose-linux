/* SPDX-License-Identifier: GPL-2.0 */
/* https: call https_enable() once and http_start() takes https:// too. */
#ifndef MOOSE_HTTPS_H
#define MOOSE_HTTPS_H

void https_enable(void);		/* before nl_start() */
int https_gather(void);			/* time the radio; 1 when there's enough */

/* the last connection, for measuring */
extern struct https_info {
	unsigned int start, ms;		/* securing it: ms, once done */
	int events;			/* frames timed for random numbers */
	const char *suite;
	int err;			/* BearSSL's, if it failed */
} https_info;

#endif
