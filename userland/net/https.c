// SPDX-License-Identifier: GPL-2.0
/*
 * https: netlib's HTTP client over TLS (tls.c). netlib does DNS, the TCP
 * connection and the HTTP itself; this sits between, pumping BearSSL.
 * http_poll() calls it each time round the program's loop.
 */
#include <stdlib.h>
#include <string.h>

#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"

#include "netlib.h"
#include "https.h"
#include "tls.h"

struct https_info https_info;

static const char *req;			/* the request, still to be sent */
static int req_left;
static u16_t in_off;			/* how far into h->in's first piece */
static unsigned int asked;
static int asked_at;

/*
 * Not enough random numbers yet (no seed on the card): time answers from
 * the router, by asking it for its address again and again. 1 when ready.
 */
int https_gather(void)
{
	if (tls_random_ready())
		return 1;
	if (tls_random_count() != asked_at || nl_now() - asked > 20) {
		asked_at = tls_random_count();
		asked = nl_now();
		etharp_request(netif_default, netif_ip4_gw(netif_default));
	}
	return 0;
}

static int start(struct http *h)
{
	struct tls *t;
	const char *why = NULL;

	if (!https_gather())
		return 0;
	https_info.events = tls_random_count();
	t = tls_new(h->host, &why);
	if (!t) {
		h->why = why;
		return -1;
	}
	h->tls = t;
	https_info.start = nl_now();
	https_info.ms = 0;
	return 1;
}

/* one trip round the engine: 1 if anything moved */
static int pump(struct http *h, struct tls *t)
{
	br_ssl_engine_context *e = &t->cc.eng;
	unsigned int st = br_ssl_engine_current_state(e);
	struct tcp_pcb *pcb = h->pcb;
	unsigned char *b;
	size_t n;
	int moved = 0;

	if (st & BR_SSL_SENDREC && pcb) {
		b = br_ssl_engine_sendrec_buf(e, &n);
		if (n > tcp_sndbuf(pcb))
			n = tcp_sndbuf(pcb);
		if (n && tcp_write(pcb, b, n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
			tcp_output(pcb);
			br_ssl_engine_sendrec_ack(e, n);
			moved = 1;
		}
	}
	if (st & BR_SSL_RECVAPP) {
		b = br_ssl_engine_recvapp_buf(e, &n);
		http_feed(h, (char *)b, n);
		br_ssl_engine_recvapp_ack(e, n);
		return 1;		/* it may be finished now */
	}
	if (st & BR_SSL_SENDAPP && h->state == HTTP_TLS) {
		https_info.ms = nl_now() - https_info.start;
		https_info.suite = tls_suite(t);
		h->state = HTTP_HEADERS;
	}
	if (st & BR_SSL_SENDAPP && req_left) {
		b = br_ssl_engine_sendapp_buf(e, &n);
		if ((int)n > req_left)
			n = req_left;
		memcpy(b, req, n);
		br_ssl_engine_sendapp_ack(e, n);
		req += n;
		req_left -= n;
		if (!req_left)
			br_ssl_engine_flush(e, 0);
		return 1;
	}
	if (st & BR_SSL_RECVREC && h->in) {
		struct pbuf *p = h->in;

		b = br_ssl_engine_recvrec_buf(e, &n);
		if (n > (size_t)(p->len - in_off))
			n = p->len - in_off;
		memcpy(b, (char *)p->payload + in_off, n);
		br_ssl_engine_recvrec_ack(e, n);
		in_off += n;
		if (pcb)
			tcp_recved(pcb, n);
		if (in_off == p->len) {		/* on to the next piece */
			h->in = p->next;
			if (h->in)
				pbuf_ref(h->in);
			pbuf_free(p);
			in_off = 0;
		}
		moved = 1;
	}
	return moved;
}

static void poll(struct http *h)
{
	struct tls *t = h->tls;
	int err, moved = 0;

	if (!t) {
		int r = start(h);

		if (r < 0)
			http_fail(h, h->why);
		if (r <= 0)
			return;
		t = h->tls;
		req = http_request(h, &req_left);
		if (!req)
			return;
	}
	while ((h->state == HTTP_TLS || h->state == HTTP_HEADERS ||
		h->state == HTTP_BODY) && pump(h, t))
		moved = 1;
	if (moved)
		h->last = nl_now();
	if (h->state == HTTP_DONE || h->state == HTTP_FAILED)
		return;
	if (br_ssl_engine_current_state(&t->cc.eng) == BR_SSL_CLOSED) {
		err = br_ssl_engine_last_error(&t->cc.eng);
		https_info.err = err;
		if (err)
			http_fail(h, tls_error(err));
		else if (h->state == HTTP_BODY && h->length < 0)
			h->state = HTTP_DONE;	/* the server said it was all */
		else
			http_fail(h, "the connection closed early");
	} else if (h->eof && !h->in) {
		/* TCP closed without TLS's goodbye: perhaps somebody cut it */
		http_fail(h, h->state == HTTP_TLS ?
			  "the site closed the connection while securing it" :
			  "the page was cut short");
	}
}

static void stop(struct http *h)
{
	if (h->in)
		pbuf_free(h->in);
	h->in = NULL;
	in_off = 0;
	free(h->tls);
	h->tls = NULL;
}

static const struct http_tls ops = { poll, stop };

void https_enable(void)
{
	http_tls = &ops;
	nl_on_frame = tls_random_event;
}
