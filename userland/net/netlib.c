// SPDX-License-Identifier: GPL-2.0
/*
 * netlib: lwIP on /dev/wifinet, address (lease or DHCP), DNS and an HTTP
 * client, for Moose Linux network programs. See netlib.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "lwip/init.h"
#include "lwip/dhcp.h"
#include "lwip/dns.h"
#include "lwip/etharp.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include "netif/ethernet.h"

#include "netlib.h"

#define LEASE	"/tmp/net.lease"
#ifndef NL_AGENT
#define NL_AGENT "moose-ds/1"
#endif

const struct http_tls *http_tls;
void (*nl_on_frame)(void);

static int fd = -1;
static struct netif nif;
static u8_t mac[6];
static u8_t frame[1536];

u32_t sys_now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return (u32_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

unsigned int nl_now(void)
{
	return sys_now();
}

const char *nl_error(int err)
{
	switch (err) {
	case NL_ERR_RADIO:
		return "the WiFi radio is off: run \"wifi join NAME\" first";
	case NL_ERR_DOWN:
		return "not connected: run \"wifi join NAME\" first";
	case NL_ERR_BUSY:
		return "another program is using the network";
	case NL_ERR_MEM:
		return "not enough free memory: close an app and try again";
	}
	return "network error";
}

/* the DS's MAC address, from the "status" text of /dev/wifi */
static int get_mac(void)
{
	char buf[256], *p;
	int f = open("/dev/wifi", O_RDWR), n, i;

	if (f < 0)
		return -1;
	write(f, "status", 6);
	n = read(f, buf, sizeof(buf) - 1);
	close(f);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, "MAC ");
	if (!p)
		return -1;
	p += 4;
	for (i = 0; i < 6; i++, p += 3)
		mac[i] = strtoul(p, NULL, 16);
	return 0;
}

static err_t link_out(struct netif *n, struct pbuf *p)
{
	u16_t len = pbuf_copy_partial(p, frame, sizeof(frame), 0);
	struct pollfd pf = { fd, POLLOUT, 0 };

	if (write(fd, frame, len) < 0 && errno == EAGAIN &&
	    poll(&pf, 1, 500) > 0)
		write(fd, frame, len);
	return ERR_OK;
}

static err_t nif_init(struct netif *n)
{
	n->name[0] = 'w';
	n->name[1] = 'l';
	n->output = etharp_output;
	n->linkoutput = link_out;
	n->mtu = 1500;
	n->hwaddr_len = 6;
	memcpy(n->hwaddr, mac, 6);
	n->flags = NETIF_FLAG_BROADCAST | NETIF_FLAG_ETHARP | NETIF_FLAG_ETHERNET;
	netif_set_hostname(n, "moose-ds");
	return ERR_OK;
}

unsigned char *nl_heap;			/* lwIP's heap: see lwipopts.h */

int nl_start(void)
{
	if (!nl_heap && !(nl_heap = malloc(NL_HEAP_SIZE)))
		return NL_ERR_MEM;
	if (get_mac())
		return NL_ERR_RADIO;
	fd = open("/dev/wifinet", O_RDWR | O_NONBLOCK);
	if (fd < 0)
		return errno == EBUSY ? NL_ERR_BUSY : NL_ERR_DOWN;
	srand(sys_now() ^ mac[5] << 8 ^ mac[4]);
	lwip_init();
	netif_add(&nif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL,
		  nif_init, ethernet_input);
	netif_set_default(&nif);
	netif_set_up(&nif);
	netif_set_link_up(&nif);
	return 0;
}

int nl_fd(void)
{
	return fd;
}

unsigned int nl_wait_ms(unsigned int ms)
{
	u32_t t = sys_timeouts_sleeptime();

	return t < ms ? t : ms;
}

int nl_input(void)
{
	int n;

	for (;;) {
		struct pbuf *q;

		n = read(fd, frame, sizeof(frame));
		if (n <= 0) {
			if (n < 0 && errno != EAGAIN && errno != EINTR)
				return -1;	/* ENETDOWN: the link dropped */
			break;
		}
		if (nl_on_frame)
			nl_on_frame();
		q = pbuf_alloc(PBUF_RAW, n, PBUF_POOL);
		if (!q)
			continue;
		pbuf_take(q, frame, n);
		if (nif.input(q, &nif) != ERR_OK)
			pbuf_free(q);
	}
	sys_check_timeouts();
	return 0;
}

/* ---- address ---- */

static void save_lease(void)
{
	int f = open(LEASE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	int i;

	if (f < 0)
		return;
	for (i = 0; i < 4; i++) {
		const ip_addr_t *a = i == 0 ? netif_ip_addr4(&nif) :
				     i == 1 ? netif_ip_netmask4(&nif) :
				     i == 2 ? netif_ip_gw4(&nif) : dns_getserver(0);
		const char *s = ipaddr_ntoa(a);

		write(f, s, strlen(s));
		write(f, i < 3 ? " " : "\n", 1);
	}
	close(f);
}

static int load_lease(void)
{
	char buf[80], *tok;
	ip_addr_t a[4];
	int f = open(LEASE, O_RDONLY), n, i;

	if (f < 0)
		return -1;
	n = read(f, buf, sizeof(buf) - 1);
	close(f);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	for (i = 0; i < 4; i++) {
		tok = strtok(i ? NULL : buf, " \n");
		if (!tok || !ipaddr_aton(tok, &a[i]))
			return -1;
	}
	netif_set_addr(&nif, &a[0], &a[1], &a[2]);
	dns_setserver(0, &a[3]);
	return 0;
}

static int asking;

int nl_address_start(void)
{
	if (!load_lease())
		return 1;
	dhcp_start(&nif);
	asking = 1;
	return 0;
}

int nl_address_poll(void)
{
	if (!asking)
		return 1;
	if (!dhcp_supplied_address(&nif))
		return 0;
	asking = 0;
	save_lease();
	return 1;
}

const ip_addr_t *nl_addr(int which)
{
	return which == 0 ? netif_ip_addr4(&nif) :
	       which == 1 ? netif_ip_gw4(&nif) : dns_getserver(0);
}

/* ---- DNS ---- */

static int dns_state;		/* 0 asking, 1 done, -1 failed */
static ip_addr_t dns_addr;

static void dns_cb(const char *name, const ip_addr_t *a, void *arg)
{
	dns_state = a ? 1 : -1;
	if (a)
		dns_addr = *a;
}

int nl_resolve_start(const char *host, ip_addr_t *out)
{
	err_t e;

	if (ipaddr_aton(host, out))
		return 1;
	dns_state = 0;
	e = dns_gethostbyname(host, &dns_addr, dns_cb, NULL);
	if (e == ERR_OK) {
		*out = dns_addr;
		return 1;
	}
	return e == ERR_INPROGRESS ? 0 : -1;
}

int nl_resolve_poll(ip_addr_t *out)
{
	if (dns_state == 1)
		*out = dns_addr;
	return dns_state;
}

/* ---- HTTP ---- */

void http_fail(struct http *h, const char *why)
{
	if (h->state != HTTP_DONE && h->state != HTTP_FAILED) {
		h->state = HTTP_FAILED;
		h->why = why;
	}
}

static void http_body(struct http *h, const char *p, int n)
{
	if (n <= 0)
		return;
	h->got += n;
	if (h->sink && h->sink(h, p, n)) {
		http_fail(h, h->sink_why ? h->sink_why : "stopped");
		return;
	}
	if (h->length >= 0 && h->got >= h->length)
		h->state = HTTP_DONE;
}

static int hdr_value(struct http *h, const char *name, char *val, int size)
{
	int n = strlen(name);
	char *p = h->hdr;

	while ((p = strchr(p, '\n')) != NULL) {
		p++;
		if (!strncasecmp(p, name, n) && p[n] == ':') {
			int i = 0;

			p += n + 1;
			while (*p == ' ')
				p++;
			while (*p && *p != '\r' && *p != '\n' && i < size - 1)
				val[i++] = *p++;
			val[i] = 0;
			return 1;
		}
	}
	return 0;
}

int http_header(struct http *h, const char *name, char *val, int size)
{
	return hdr_value(h, name, val, size);
}

/*
 * One byte of the headers: 1 once they're over (at the empty line). The
 * status line and the few headers used here are kept in hdr, each line
 * whole; the rest go by, however long.
 */
static int hdr_byte(struct http *h, char c)
{
	const char *l = h->hdr + h->hline;
	int n = h->hlen - h->hline;

	if (c == '\r')
		return 0;
	if (c != '\n') {
		if (n >= 700 || h->hlen > (int)sizeof(h->hdr) - 4)
			h->hskip = 1;
		if (!h->hskip)
			h->hdr[h->hlen++] = c;
		return 0;
	}
	if (!n && !h->hskip && h->hline)
		return 1;
	if (h->hskip || (h->hline && strncasecmp(l, "location:", 9) &&
			 strncasecmp(l, "transfer-encoding:", 18) &&
			 (strncasecmp(l, "content-", 8) ||
			  !strncasecmp(l, "content-security", 16)))) {
		h->hlen = h->hline;
	} else {
		h->hdr[h->hlen++] = '\r';
		h->hdr[h->hlen++] = '\n';
		h->hline = h->hlen;
	}
	h->hskip = 0;
	return 0;
}

void http_feed(struct http *h, const char *p, int n)
{
	char v[32];
	int over = 0;

	if (h->state == HTTP_BODY) {
		http_body(h, p, n);
		return;
	}
	if (h->state != HTTP_HEADERS)
		return;
	while (n > 0 && !over) {
		n--;
		h->hseen++;
		over = hdr_byte(h, *p++);
	}
	h->hdr[h->hlen] = 0;
	if (!over) {
		if (h->hseen > 65536)
			http_fail(h, "the server's headers are too long");
		return;
	}
	if (strncmp(h->hdr, "HTTP/1.", 7) || h->hlen < 12) {
		http_fail(h, "not an HTTP answer");
		return;
	}
	h->status = atoi(h->hdr + 9);
	h->length = hdr_value(h, "content-length", v, sizeof(v)) ? atol(v) : -1;
	if (h->status >= 300 && h->status < 400 &&
	    hdr_value(h, "location", h->location, sizeof(h->location))) {
		h->state = HTTP_DONE;	/* http_poll follows it */
		return;
	}
	if (h->status != 200) {
		http_fail(h, "the server said no");
		return;
	}
	h->state = HTTP_BODY;
	http_body(h, p, n);		/* body that came with them */
}

static err_t http_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t e)
{
	struct http *h = arg;
	struct pbuf *q;

	if (h->secure && !p) {		/* https.c decides what it means */
		h->eof = 1;
		return ERR_OK;
	}
	if (h->secure) {
		if (h->in)
			pbuf_cat(h->in, p);
		else
			h->in = p;
		h->last = sys_now();
		return ERR_OK;		/* tcp_recved as it's decrypted */
	}
	if (!p) {			/* the server closed: done, or cut short */
		if (h->state == HTTP_BODY && (h->length < 0 || h->got >= h->length))
			h->state = HTTP_DONE;
		else if (h->state != HTTP_DONE)
			http_fail(h, "the connection closed early");
		return ERR_OK;
	}
	for (q = p; q; q = q->next)
		http_feed(h, q->payload, q->len);
	tcp_recved(pcb, p->tot_len);
	pbuf_free(p);
	h->last = sys_now();
	return ERR_OK;
}

static void http_err(void *arg, err_t e)
{
	struct http *h = arg;

	h->pcb = NULL;		/* lwIP has freed it */
	if (h->secure && h->state > HTTP_CONNECT)
		h->eof = 1;	/* what came before may still be good */
	else if (h->state == HTTP_BODY && h->length < 0 && e == ERR_RST)
		h->state = HTTP_DONE;	/* some servers reset instead of closing */
	else
		http_fail(h, e == ERR_RST ? "the server reset the connection" :
			  "the connection failed");
}

const char *http_request(struct http *h, int *len)
{
	static char req[800];
	int n;

	n = strlen(h->path) + strlen(h->host) + 100;
	if (n > (int)sizeof(req)) {
		http_fail(h, "that address is too long");
		return NULL;
	}
	strcpy(req, "GET ");
	strcat(req, h->path);
	strcat(req, " HTTP/1.0\r\nHost: ");
	strcat(req, h->host);
	strcat(req, "\r\nUser-Agent: " NL_AGENT "\r\nAccept: */*\r\nConnection: close\r\n\r\n");
	*len = strlen(req);
	return req;
}

static err_t http_connected(void *arg, struct tcp_pcb *pcb, err_t e)
{
	struct http *h = arg;
	const char *req;
	int n;

	h->last = sys_now();
	if (h->secure) {
		h->state = HTTP_TLS;
		return ERR_OK;
	}
	h->state = HTTP_HEADERS;
	req = http_request(h, &n);
	if (!req)
		return ERR_OK;
	if (tcp_write(pcb, req, n, TCP_WRITE_FLAG_COPY) != ERR_OK)
		http_fail(h, "couldn't send the request");
	tcp_output(pcb);
	return ERR_OK;
}

/* "http://host[:port]/path" (http:// optional), or https:// */
int http_parse_url(const char *url, char *host, int *port, char *path)
{
	const char *p = url, *slash, *colon;
	int n, secure = !strncasecmp(p, "https://", 8);

	if (secure)
		p += 8;
	else if (!strncasecmp(p, "http://", 7))
		p += 7;
	slash = p + strcspn(p, "/?#");
	colon = memchr(p, ':', slash - p);
	n = (colon ? colon : slash) - p;
	if (n <= 0 || n > 127)
		return -1;
	memcpy(host, p, n);
	host[n] = 0;
	*port = colon ? atoi(colon + 1) : secure ? 443 : 80;
	if (strlen(slash) > 600)
		return -1;
	path[0] = 0;
	if (*slash != '/')
		strcpy(path, "/");
	strcat(path, slash);
	n = strcspn(path, "#");			/* fragments stay here */
	path[n] = 0;
	return *port > 0 && *port < 65536 ? secure : -1;
}

static void http_close(struct http *h)
{
	struct tcp_pcb *pcb = h->pcb;

	if (h->secure && http_tls)
		http_tls->stop(h);
	if (!pcb)
		return;
	tcp_arg(pcb, NULL);
	tcp_recv(pcb, NULL);
	tcp_err(pcb, NULL);
	if (tcp_close(pcb) != ERR_OK)
		tcp_abort(pcb);
	h->pcb = NULL;
}

static void http_connect(struct http *h)
{
	struct tcp_pcb *pcb = tcp_new();

	if (!pcb) {
		http_fail(h, "out of memory");
		return;
	}
	h->pcb = pcb;
	tcp_arg(pcb, h);
	tcp_recv(pcb, http_recv);
	tcp_err(pcb, http_err);
	h->state = HTTP_CONNECT;
	h->last = sys_now();
	if (tcp_connect(pcb, &h->to, h->port, http_connected) != ERR_OK)
		http_fail(h, "couldn't start the connection");
}

static int http_begin(struct http *h)
{
	int r = http_parse_url(h->url, h->host, &h->port, h->path);

	h->state = HTTP_DNS;
	h->status = 0;
	h->length = -1;
	h->got = 0;
	h->hlen = h->hline = h->hskip = h->hseen = 0;
	h->hdr[0] = 0;
	h->location[0] = 0;
	h->last = sys_now();
	h->secure = r == 1;
	h->eof = 0;
	if (r == 1 && !http_tls) {
		http_fail(h, "https isn't supported (only http://)");
		return -1;
	}
	if (r < 0) {
		http_fail(h, "can't read that address");
		return -1;
	}
	r = nl_resolve_start(h->host, &h->to);
	if (r < 0) {
		http_fail(h, "can't look that name up");
		return -1;
	}
	if (r == 1)
		http_connect(h);
	return 0;
}

int http_start(struct http *h, const char *url)
{
	if (strlen(url) >= sizeof(h->url)) {
		h->state = HTTP_FAILED;
		h->why = "that address is too long";
		return -1;
	}
	strcpy(h->url, url);
	h->hops = 0;
	h->redirected = 0;
	h->why = NULL;
	h->pcb = NULL;
	h->in = NULL;
	h->tls = NULL;
	return http_begin(h);
}

void http_stop(struct http *h)
{
	http_close(h);
	http_fail(h, "stopped");
}

/* a redirect's target, made absolute */
static int http_redirect(struct http *h)
{
	char *loc = h->location;

	if (++h->hops > 5) {
		http_fail(h, "too many redirects");
		return -1;
	}
	if (loc[0] == '/' && loc[1] != '/') {	/* same server */
		char pb[8];
		int i = sizeof(pb) - 1, v = h->port;

		pb[i] = 0;
		do
			pb[--i] = '0' + v % 10;
		while (v /= 10);
		if (strlen(h->host) + strlen(loc) + 20 > sizeof(h->url)) {
			http_fail(h, "redirect address too long");
			return -1;
		}
		strcpy(h->url, h->secure ? "https://" : "http://");
		strcat(h->url, h->host);
		if (h->port != (h->secure ? 443 : 80)) {
			strcat(h->url, ":");
			strcat(h->url, pb + i);
		}
		strcat(h->url, loc);
	} else {
		if (loc[0] == '/' && strlen(loc) + 7 < sizeof(h->url)) {
			strcpy(h->url, h->secure ? "https:" : "http:");
			strcat(h->url, loc);		/* //host/path */
		} else if (strlen(loc) < sizeof(h->url)) {
			strcpy(h->url, loc);
		} else {
			http_fail(h, "redirect address too long");
			return -1;
		}
	}
	h->redirected = 1;
	return 0;
}

void http_poll(struct http *h)
{
	if (h->state == HTTP_DNS) {
		int r = nl_resolve_poll(&h->to);

		if (r == 1)
			http_connect(h);
		else if (r < 0 || sys_now() - h->last > 6000)
			http_fail(h, "no answer for that name (DNS)");
		return;
	}
	if (h->secure && h->state > HTTP_CONNECT && h->state < HTTP_DONE)
		http_tls->poll(h);
	if (h->state == HTTP_DONE && h->location[0]) {
		http_close(h);
		if (!http_redirect(h))
			http_begin(h);
		return;
	}
	if (h->state == HTTP_DONE || h->state == HTTP_FAILED) {
		http_close(h);
		return;
	}
	if (h->state == HTTP_CONNECT && sys_now() - h->last > 10000)
		http_fail(h, "no connection (10 s)");
	else if (h->state > HTTP_CONNECT && sys_now() - h->last > 20000)
		http_fail(h, "the server went quiet (20 s)");
	if (h->state == HTTP_FAILED)
		http_close(h);
}
