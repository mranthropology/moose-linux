/* SPDX-License-Identifier: GPL-2.0 */
/*
 * netlib: the network for Moose Linux programs (net, web), over lwIP.
 *
 * The kernel has no TCP/IP stack (it wouldn't fit in the DS's 4 MB), so
 * each network program carries lwIP, single-threaded, talking Ethernet
 * frames through /dev/wifinet once "wifi join" has connected. One program
 * at a time can use the network.
 *
 * Nothing here blocks or prints: a program runs its own loop, waiting on
 * nl_fd() (with poll) as long as nl_wait_ms() allows, then calls
 * nl_input(), and polls the address, DNS and HTTP state machines.
 */
#ifndef MOOSE_NETLIB_H
#define MOOSE_NETLIB_H

#include "lwip/ip_addr.h"

/* errors */
#define NL_ERR_RADIO	-1	/* no /dev/wifi, or the radio is off */
#define NL_ERR_DOWN	-2	/* not joined to a network */
#define NL_ERR_BUSY	-3	/* another program has the network */
#define NL_ERR_MEM	-4	/* not enough free memory for lwIP's heap */

int nl_start(void);		/* 0 or NL_ERR_*: open the link, start lwIP */
int nl_fd(void);		/* /dev/wifinet, for poll() */
unsigned int nl_wait_ms(unsigned int ms);	/* min(ms, lwIP's next timer) */
int nl_input(void);		/* frames in, timers run; -1 if the link dropped */
const char *nl_error(int err);	/* a sentence for an NL_ERR_* */

/* an address: the saved lease (/tmp/net.lease) if there is one, else DHCP */
int nl_address_start(void);	/* 1 have one now, 0 asking DHCP */
int nl_address_poll(void);	/* 1 have one, 0 still asking */
const ip_addr_t *nl_addr(int which);	/* 0 address, 1 gateway, 2 dns */

/* DNS: dotted addresses need no lookup */
int nl_resolve_start(const char *host, ip_addr_t *out);	/* 1 done, 0 asking, -1 */
int nl_resolve_poll(ip_addr_t *out);			/* 1, 0, -1 */

/*
 * HTTP/1.0 GET (http://, and https:// in a program that calls
 * https_enable(): see https.h), following up to 5 redirects. Body bytes go
 * to the sink as they arrive. Poll it until state is HTTP_DONE or
 * HTTP_FAILED (then why says what went wrong).
 */
enum { HTTP_IDLE, HTTP_DNS, HTTP_CONNECT, HTTP_TLS, HTTP_HEADERS, HTTP_BODY,
       HTTP_DONE, HTTP_FAILED };

struct http {
	int state;
	const char *why;		/* when HTTP_FAILED */
	int status;			/* the final reply's status code */
	long length, got;		/* Content-Length (-1 unknown), body bytes */
	char url[640];			/* where we are (after redirects) */
	char host[128], path[640];
	int port, hops, redirected;
	/* the sink returns 0, or -1 to stop (then why is its message) */
	int (*sink)(struct http *h, const char *data, int n);
	const char *sink_why;
	/* private */
	void *pcb;
	ip_addr_t to;
	char hdr[2048];
	int hlen, hline, hskip, hseen;
	char location[640];
	unsigned int last;
	int secure, eof;		/* https://; the server has closed */
	struct pbuf *in;		/* received, not yet decrypted */
	void *tls;
};

int http_start(struct http *h, const char *url);	/* 0, or -1 (h->why) */
void http_poll(struct http *h);	/* timeouts and redirects; call each loop */
void http_stop(struct http *h);	/* abandon a transfer */
void http_feed(struct http *h, const char *p, int n);	/* the reply's bytes (tests) */
/* 0 http, 1 https, -1 can't be read */
int http_parse_url(const char *url, char *host, int *port, char *path);
/*
 * a header of the reply (after HTTP_HEADERS): 1 if it's there. Only
 * Content-*, Location and Transfer-Encoding are kept: some sites send many KB.
 */
int http_header(struct http *h, const char *name, char *val, int size);

unsigned int nl_now(void);	/* monotonic milliseconds */

/* for https.c */
struct http_tls {
	void (*poll)(struct http *h);	/* from HTTP_TLS on */
	void (*stop)(struct http *h);
};
extern const struct http_tls *http_tls;	/* NULL: no https */
extern void (*nl_on_frame)(void);	/* each frame, as it arrives */
void http_fail(struct http *h, const char *why);
const char *http_request(struct http *h, int *len);	/* NULL: failed */

#endif
