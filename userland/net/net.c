// SPDX-License-Identifier: GPL-2.0
/*
 * net: the network for Moose Linux, through lwIP (WiFi milestone 2).
 *
 * The kernel has no TCP/IP stack (it wouldn't fit in the DS's 4 MB), so
 * this program carries one: lwIP, single-threaded, talking Ethernet frames
 * through /dev/wifinet once "wifi join" has connected. One program at a
 * time can use the network.
 *   net up          get an address by DHCP; saves it in /tmp/net.lease
 *   net ping HOST [COUNT]
 *                   ICMP echo, once a second (default 4); HOST is a name
 *                   or an address. Uses the saved lease, or DHCP first.
 *   net get URL [FILE]
 *                   download over http:// into FILE (default: the URL's
 *                   last part, or index.html); FILE "-" prints it
 * No stdio: it would add ~20 KB to every run (the binary is loaded from
 * the card into RAM).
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
#include "lwip/inet_chksum.h"
#include "lwip/netif.h"
#include "lwip/pbuf.h"
#include "lwip/raw.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include "lwip/prot/icmp.h"
#include "lwip/prot/ip4.h"
#include "netif/ethernet.h"

#define LEASE	"/tmp/net.lease"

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

static void put(const char *s)
{
	write(1, s, strlen(s));
}

static void putn(unsigned long n)
{
	char b[12];
	int i = sizeof(b) - 1;

	b[i] = 0;
	do
		b[--i] = '0' + n % 10;
	while (n /= 10);
	put(b + i);
}

static void putip(const ip_addr_t *a)
{
	put(ipaddr_ntoa(a));
}

static void die(const char *s)
{
	write(2, "net: ", 5);
	write(2, s, strlen(s));
	write(2, "\n", 1);
	exit(1);
}

/* the DS's MAC address, from the "status" text of /dev/wifi */
static void get_mac(void)
{
	char buf[256], *p;
	int f = open("/dev/wifi", O_RDWR), n, i;

	if (f < 0)
		die("no /dev/wifi");
	write(f, "status", 6);
	n = read(f, buf, sizeof(buf) - 1);
	close(f);
	buf[n > 0 ? n : 0] = 0;
	p = strstr(buf, "MAC ");
	if (!p)
		die("the radio is off: run \"wifi join NAME\" first");
	p += 4;
	for (i = 0; i < 6; i++, p += 3)
		mac[i] = strtoul(p, NULL, 16);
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

/* wait up to ms for frames, hand them to lwIP, run its timers */
static void step(u32_t ms)
{
	struct pollfd pf = { fd, POLLIN, 0 };
	u32_t t = sys_timeouts_sleeptime();
	int n;

	if (t < ms)
		ms = t;
	if (poll(&pf, 1, ms) > 0 && (pf.revents & (POLLERR | POLLHUP)))
		die("the WiFi connection dropped (wifi join to reconnect)");
	for (;;) {
		struct pbuf *q;

		n = read(fd, frame, sizeof(frame));
		if (n <= 0) {
			if (n < 0 && errno == ENETDOWN)
				die("the WiFi connection dropped (wifi join to reconnect)");
			break;
		}
		q = pbuf_alloc(PBUF_RAW, n, PBUF_POOL);
		if (!q)
			continue;
		pbuf_take(q, frame, n);
		if (nif.input(q, &nif) != ERR_OK)
			pbuf_free(q);
	}
	sys_check_timeouts();
}

static void start(void)
{
	get_mac();
	fd = open("/dev/wifinet", O_RDWR | O_NONBLOCK);
	if (fd < 0) {
		if (errno == EBUSY)
			die("another program is using the network");
		die("not connected: run \"wifi join NAME\" first");
	}
	srand(sys_now() ^ mac[5] << 8 ^ mac[4]);
	lwip_init();
	netif_add(&nif, IP4_ADDR_ANY4, IP4_ADDR_ANY4, IP4_ADDR_ANY4, NULL,
		  nif_init, ethernet_input);
	netif_set_default(&nif);
	netif_set_up(&nif);
	netif_set_link_up(&nif);
}

static void save_lease(void)
{
	int f = open(LEASE, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	const ip_addr_t *a[4] = { netif_ip_addr4(&nif), netif_ip_netmask4(&nif),
				  netif_ip_gw4(&nif), dns_getserver(0) };
	int i;

	if (f < 0)
		return;
	for (i = 0; i < 4; i++) {
		const char *s = ipaddr_ntoa(a[i]);

		write(f, s, strlen(s));
		write(f, i < 3 ? " " : "\n", 1);
	}
	close(f);
}

static int load_lease(void)
{
	char buf[80], *p, *tok[4];
	ip_addr_t a[4];
	int f = open(LEASE, O_RDONLY), n, i;

	if (f < 0)
		return -1;
	n = read(f, buf, sizeof(buf) - 1);
	close(f);
	if (n <= 0)
		return -1;
	buf[n] = 0;
	for (i = 0, p = buf; i < 4; i++) {
		tok[i] = strtok(i ? NULL : p, " \n");
		if (!tok[i] || !ipaddr_aton(tok[i], &a[i]))
			return -1;
	}
	netif_set_addr(&nif, &a[0], &a[1], &a[2]);
	dns_setserver(0, &a[3]);
	return 0;
}

static void dhcp_get(void)
{
	u32_t end = sys_now() + 15000;

	put("asking for an address (DHCP)...\n");
	dhcp_start(&nif);
	while (!dhcp_supplied_address(&nif)) {
		if ((s32_t)(sys_now() - end) > 0)
			die("no address from DHCP after 15 s");
		step(100);
	}
	save_lease();
	put("address ");
	putip(netif_ip_addr4(&nif));
	put(", gateway ");
	putip(netif_ip_gw4(&nif));
	put(", dns ");
	putip(dns_getserver(0));
	put("\n");
}

static int dns_done;
static ip_addr_t dns_addr;

static void dns_cb(const char *name, const ip_addr_t *a, void *arg)
{
	dns_done = a ? 1 : -1;
	if (a)
		dns_addr = *a;
}

static void resolve(const char *host, ip_addr_t *a)
{
	u32_t end = sys_now() + 6000;
	err_t e;

	if (ipaddr_aton(host, a))
		return;
	e = dns_gethostbyname(host, &dns_addr, dns_cb, NULL);
	if (e == ERR_OK) {
		*a = dns_addr;
		return;
	}
	if (e != ERR_INPROGRESS)
		die("can't look that name up");
	while (!dns_done && (s32_t)(sys_now() - end) < 0)
		step(50);
	if (dns_done != 1)
		die("no answer for that name (DNS)");
	*a = dns_addr;
}

#define PING_ID		0x4d4f	/* "MO" */
#define PING_DATA	32

static u16_t ping_seq;
static int ping_got;

static u8_t ping_recv(void *arg, struct raw_pcb *pcb, struct pbuf *p,
		      const ip_addr_t *addr)
{
	struct icmp_echo_hdr h;
	struct ip_hdr ip;
	u16_t hl;

	if (pbuf_copy_partial(p, &ip, sizeof(ip), 0) != sizeof(ip))
		return 0;
	hl = IPH_HL_BYTES(&ip);
	if (pbuf_copy_partial(p, &h, sizeof(h), hl) != sizeof(h) ||
	    h.type != ICMP_ER || h.id != lwip_htons(PING_ID) ||
	    h.seqno != lwip_htons(ping_seq))
		return 0;
	ping_got = 1;
	pbuf_free(p);
	return 1;
}

static void ping_send(struct raw_pcb *pcb, const ip_addr_t *to)
{
	struct pbuf *p = pbuf_alloc(PBUF_IP, sizeof(struct icmp_echo_hdr) +
				    PING_DATA, PBUF_RAM);
	struct icmp_echo_hdr *h;
	int i;

	if (!p)
		return;
	h = p->payload;
	h->type = ICMP_ECHO;
	h->code = 0;
	h->chksum = 0;
	h->id = lwip_htons(PING_ID);
	h->seqno = lwip_htons(ping_seq);
	for (i = 0; i < PING_DATA; i++)
		((u8_t *)(h + 1))[i] = 'a' + i % 26;
	h->chksum = inet_chksum(h, p->len);
	raw_sendto(pcb, p, to);
	pbuf_free(p);
}

static int ping(const char *host, int count)
{
	struct raw_pcb *pcb;
	ip_addr_t to;
	int i, got = 0;

	if (load_lease())
		dhcp_get();
	resolve(host, &to);
	pcb = raw_new(IP_PROTO_ICMP);
	if (!pcb)
		die("out of memory");
	raw_recv(pcb, ping_recv, NULL);
	raw_bind(pcb, IP_ADDR_ANY);
	put("ping ");
	putip(&to);
	put("\n");
	for (i = 1; i <= count; i++) {
		u32_t t0 = sys_now(), t;

		ping_seq = i;
		ping_got = 0;
		ping_send(pcb, &to);
		while (!ping_got && sys_now() - t0 < 2000)
			step(10);
		t = sys_now() - t0;
		put("seq ");
		putn(i);
		if (ping_got) {
			got++;
			put(": reply in ");
			putn(t);
			put(" ms\n");
		} else {
			put(": no reply\n");
		}
		while (i < count && sys_now() - t0 < 1000)
			step(1000 - (sys_now() - t0));
	}
	putn(count);
	put(" sent, ");
	putn(got);
	put(" replies\n");
	return got ? 0 : 1;
}

/*
 * net get: HTTP/1.0 downloads (plain http only: https needs TLS, which is
 * big and slow on the DS). Follows up to 5 redirects.
 */
struct get {
	struct tcp_pcb *pcb;
	int state;		/* 0 connecting, 1 headers, 2 body, 3 done, -1 failed */
	const char *why;	/* when failed */
	char hdr[2048];
	int hlen, status;
	long clen, got;		/* Content-Length (-1 unknown), body bytes */
	char location[256];
	int out;		/* -1 until the body starts */
	char buf[4096];
	int blen;
	u32_t last;		/* last time anything arrived */
};
static struct get g;
static const char *out_name;

static void get_fail(const char *why)
{
	if (g.state >= 0 && g.state < 3) {
		g.state = -1;
		g.why = why;
	}
}

static void get_flush(void)
{
	if (g.blen && g.out >= 0 && write(g.out, g.buf, g.blen) != g.blen)
		get_fail("couldn't write the file (card full?)");
	g.blen = 0;
}

static void get_body(const char *p, int n)
{
	if (g.out < 0) {
		g.out = strcmp(out_name, "-") ? open(out_name, O_WRONLY | O_CREAT | O_TRUNC, 0644) : 1;
		if (g.out < 0) {
			get_fail("couldn't create the file");
			return;
		}
	}
	while (n > 0) {
		int k = sizeof(g.buf) - g.blen;

		if (k > n)
			k = n;
		memcpy(g.buf + g.blen, p, k);
		g.blen += k;
		g.got += k;
		p += k;
		n -= k;
		if (g.blen == sizeof(g.buf))
			get_flush();
	}
	if (g.clen >= 0 && g.got >= g.clen)
		g.state = 3;
}

static int hdr_value(const char *name, char *val, int size)
{
	int n = strlen(name);
	char *p = g.hdr;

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

static void get_feed(const char *p, int n)
{
	char *end, v[32], c;
	int copied, extra;

	if (g.state == 2) {
		get_body(p, n);
		return;
	}
	if (g.state != 1)
		return;
	copied = (int)sizeof(g.hdr) - 1 - g.hlen;
	if (copied > n)
		copied = n;
	memcpy(g.hdr + g.hlen, p, copied);
	g.hlen += copied;
	g.hdr[g.hlen] = 0;
	end = strstr(g.hdr, "\r\n\r\n");
	if (!end) {
		if (g.hlen == sizeof(g.hdr) - 1)
			get_fail("the server's headers are too long");
		return;
	}
	end += 4;
	c = *end;		/* headers only, while they're read */
	*end = 0;
	if (strncmp(g.hdr, "HTTP/1.", 7) || end - g.hdr < 12) {
		get_fail("not an HTTP answer");
		return;
	}
	g.status = atoi(g.hdr + 9);
	g.clen = hdr_value("content-length", v, sizeof(v)) ? atol(v) : -1;
	if (g.status >= 300 && g.status < 400 &&
	    hdr_value("location", g.location, sizeof(g.location))) {
		g.state = 3;		/* redirect: the caller follows it */
		return;
	}
	*end = c;
	if (g.status != 200) {
		get_fail("the server said no");
		return;
	}
	g.state = 2;
	extra = g.hlen - (end - g.hdr);	/* body that came with the headers */
	if (extra > 0)
		get_body(end, extra);
	if (n > copied)
		get_body(p + copied, n - copied);
}

static err_t get_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t e)
{
	struct pbuf *q;

	if (!p) {			/* the server closed: done, or cut short */
		if (g.state == 2 && (g.clen < 0 || g.got >= g.clen))
			g.state = 3;
		else if (g.state != 3)
			get_fail("the connection closed early");
		return ERR_OK;
	}
	for (q = p; q; q = q->next)
		get_feed(q->payload, q->len);
	tcp_recved(pcb, p->tot_len);
	pbuf_free(p);
	g.last = sys_now();
	return ERR_OK;
}

static void get_err(void *arg, err_t e)
{
	g.pcb = NULL;		/* lwIP has freed it */
	if (g.state == 2 && g.clen < 0 && e == ERR_RST)
		g.state = 3;	/* some servers reset instead of closing */
	else
		get_fail(e == ERR_RST ? "the server reset the connection" :
			 "the connection failed");
}

static char req[512];

static err_t get_connected(void *arg, struct tcp_pcb *pcb, err_t e)
{
	g.state = 1;
	g.last = sys_now();
	if (tcp_write(pcb, req, strlen(req), TCP_WRITE_FLAG_COPY) != ERR_OK)
		get_fail("couldn't send the request");
	tcp_output(pcb);
	return ERR_OK;
}

/* "http://host[:port]/path" (http:// optional) */
static int parse_url(const char *url, char *host, int *port, char *path)
{
	const char *p = url, *slash, *colon;
	int n;

	if (!strncmp(p, "https://", 8))
		die("https isn't supported yet (only http://)");
	if (!strncmp(p, "http://", 7))
		p += 7;
	slash = strchr(p, '/');
	if (!slash)
		slash = p + strlen(p);
	colon = memchr(p, ':', slash - p);
	n = (colon ? colon : slash) - p;
	if (n <= 0 || n > 127)
		return -1;
	memcpy(host, p, n);
	host[n] = 0;
	*port = colon ? atoi(colon + 1) : 80;
	if (strlen(slash) > 300)
		return -1;
	strcpy(path, *slash ? slash : "/");
	return *port > 0 && *port < 65536 ? 0 : -1;
}

static void putkb(long n)
{
	putn((n + 512) / 1024);
	put(" KB");
}

static int get(const char *url0, const char *file)
{
	static char url[300], host[128], path[304], name[64];
	int port, hops;
	ip_addr_t to;

	if (strlen(url0) >= sizeof(url))
		die("that address is too long");
	strcpy(url, url0);
	if (load_lease())
		dhcp_get();
	for (hops = 0; ; hops++) {
		u32_t t0, shown;

		if (parse_url(url, host, &port, path))
			die("can't read that address (http://host/path)");
		if (!file) {			/* the last part of the path */
			const char *b = strrchr(path, '/') + 1;
			int n = strcspn(b, "?#");

			if (n > (int)sizeof(name) - 1)
				n = sizeof(name) - 1;
			memcpy(name, b, n);
			name[n] = 0;
			out_name = n ? name : "index.html";
		} else {
			out_name = file;
		}
		resolve(host, &to);
		memset(&g, 0, sizeof(g));
		g.out = -1;
		g.clen = -1;
		g.last = sys_now();
		strcpy(req, "GET ");
		strcat(req, path);
		strcat(req, " HTTP/1.0\r\nHost: ");
		strcat(req, host);
		strcat(req, "\r\nUser-Agent: moose-ds-net/1\r\nAccept: */*\r\nConnection: close\r\n\r\n");
		g.pcb = tcp_new();
		if (!g.pcb)
			die("out of memory");
		tcp_recv(g.pcb, get_recv);
		tcp_err(g.pcb, get_err);
		if (strcmp(out_name, "-")) {
			put("get http://");
			put(host);
			put(path);
			put("\n");
		}
		if (tcp_connect(g.pcb, &to, port, get_connected) != ERR_OK)
			die("couldn't start the connection");
		t0 = shown = sys_now();
		while (g.state >= 0 && g.state < 3) {
			step(50);
			if (sys_now() - g.last > (g.state ? 20000u : 10000u))
				get_fail(g.state ? "the server went quiet (20 s)" :
					 "no connection (10 s)");
			if (g.state == 2 && g.out != 1 && sys_now() - shown >= 1000) {
				shown = sys_now();
				put("\r");
				putkb(g.got);
				if (g.clen > 0) {
					put(" of ");
					putkb(g.clen);
				}
				put("   ");
			}
		}
		get_flush();
		if (g.out > 1)
			close(g.out);
		if (g.pcb) {
			tcp_arg(g.pcb, NULL);
			tcp_recv(g.pcb, NULL);
			tcp_err(g.pcb, NULL);
			if (tcp_close(g.pcb) != ERR_OK)
				tcp_abort(g.pcb);
		}
		if (g.state < 0) {
			if (g.out > 1)
				unlink(out_name);	/* don't leave half a file */
			write(2, "\nnet get: ", 10);
			write(2, g.why, strlen(g.why));
			if (g.status) {
				char *eol = strstr(g.hdr, "\r\n");

				write(2, " (", 2);
				write(2, g.hdr, eol ? eol - g.hdr : 12);
				write(2, ")", 1);
			}
			write(2, "\n", 1);
			return 1;
		}
		if (g.location[0]) {		/* a redirect */
			if (hops >= 5)
				die("too many redirects");
			if (g.location[0] == '/') {	/* same server */
				if (strlen(host) + strlen(g.location) + 20 > sizeof(url))
					die("redirect address too long");
				strcpy(url, "http://");
				strcat(url, host);
				if (port != 80) {
					char pb[8];
					int i = sizeof(pb) - 1, v = port;

					pb[i] = 0;
					do
						pb[--i] = '0' + v % 10;
					while (v /= 10);
					strcat(url, ":");
					strcat(url, pb + i);
				}
				strcat(url, g.location);
			} else {
				if (strlen(g.location) >= sizeof(url))
					die("redirect address too long");
				strcpy(url, g.location);
			}
			put("redirected to ");
			put(url);
			put("\n");
			continue;
		}
		if (g.out != 1) {
			u32_t ms = sys_now() - t0;

			put("\rsaved ");
			put(out_name);
			put(": ");
			putn(g.got);
			put(" bytes in ");
			putn(ms / 1000);
			put(".");
			putn(ms / 100 % 10);
			put(" s (");
			putn(ms ? g.got / ms : 0);	/* bytes/ms = KB/s, near enough */
			put(" KB/s)\n");
		}
		return 0;
	}
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "up")) {
		start();
		dhcp_get();
		return 0;
	}
	if (argc >= 3 && !strcmp(argv[1], "ping")) {
		int n = argc > 3 ? atoi(argv[3]) : 4;

		start();
		return ping(argv[2], n > 0 && n < 1000 ? n : 4);
	}
	if (argc >= 3 && !strcmp(argv[1], "get")) {
		start();
		return get(argv[2], argc > 3 ? argv[3] : NULL);
	}
	put("usage: net up | net ping HOST [COUNT] | net get URL [FILE]\n"
	    "  (connect first with: wifi join NAME)\n");
	return 2;
}
