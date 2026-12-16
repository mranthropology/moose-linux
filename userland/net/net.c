// SPDX-License-Identifier: GPL-2.0
/*
 * net: the network from the shell (netlib.c does the work).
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
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "lwip/inet_chksum.h"
#include "lwip/pbuf.h"
#include "lwip/raw.h"
#include "lwip/prot/icmp.h"
#include "lwip/prot/ip4.h"
#include "netlib.h"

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
	write(2, "\nnet: ", 6);
	write(2, s, strlen(s));
	write(2, "\n", 1);
	exit(1);
}

/* wait up to ms for frames, then hand them to lwIP and run its timers */
static void step(unsigned int ms)
{
	struct pollfd pf = { nl_fd(), POLLIN, 0 };

	if (poll(&pf, 1, nl_wait_ms(ms)) > 0 && (pf.revents & (POLLERR | POLLHUP)))
		die("the WiFi connection dropped (wifi join to reconnect)");
	if (nl_input())
		die("the WiFi connection dropped (wifi join to reconnect)");
}

static void start(void)
{
	int err = nl_start();

	if (err)
		die(nl_error(err));
}

static void address(int verbose)
{
	unsigned int end = nl_now() + 15000;

	if (nl_address_start()) {
		if (!verbose)
			return;
	} else {
		put("asking for an address (DHCP)...\n");
		while (!nl_address_poll()) {
			if ((int)(nl_now() - end) > 0)
				die("no address from DHCP after 15 s");
			step(100);
		}
	}
	if (!verbose)
		return;
	put("address ");
	putip(nl_addr(0));
	put(", gateway ");
	putip(nl_addr(1));
	put(", dns ");
	putip(nl_addr(2));
	put("\n");
}

static void resolve(const char *host, ip_addr_t *a)
{
	unsigned int end = nl_now() + 6000;
	int r = nl_resolve_start(host, a);

	while (!r && (int)(nl_now() - end) < 0) {
		step(50);
		r = nl_resolve_poll(a);
	}
	if (r != 1)
		die("no answer for that name (DNS)");
}

/* ---- ping ---- */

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

	address(0);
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
		unsigned int t0 = nl_now(), t;

		ping_seq = i;
		ping_got = 0;
		ping_send(pcb, &to);
		while (!ping_got && nl_now() - t0 < 2000)
			step(10);
		t = nl_now() - t0;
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
		while (i < count && nl_now() - t0 < 1000)
			step(1000 - (nl_now() - t0));
	}
	putn(count);
	put(" sent, ");
	putn(got);
	put(" replies\n");
	return got ? 0 : 1;
}

/* ---- get ---- */

static int out = -1;
static const char *out_name;
static char buf[4096];
static int blen;

static int flush_out(void)
{
	int ok = !blen || write(out, buf, blen) == blen;

	blen = 0;
	return ok ? 0 : -1;
}

static int get_sink(struct http *h, const char *p, int n)
{
	if (out < 0) {
		out = strcmp(out_name, "-") ?
		      open(out_name, O_WRONLY | O_CREAT | O_TRUNC, 0644) : 1;
		if (out < 0) {
			h->sink_why = "couldn't create the file";
			return -1;
		}
	}
	while (n > 0) {
		int k = sizeof(buf) - blen;

		if (k > n)
			k = n;
		memcpy(buf + blen, p, k);
		blen += k;
		p += k;
		n -= k;
		if (blen == sizeof(buf) && flush_out()) {
			h->sink_why = "couldn't write the file (card full?)";
			return -1;
		}
	}
	return 0;
}

static void putkb(long n)
{
	putn((n + 512) / 1024);
	put(" KB");
}

static int get(const char *url, const char *file)
{
	static struct http h;
	static char name[64];
	unsigned int t0, shown, ms;
	const char *seen = "";

	address(0);
	h.sink = get_sink;
	if (http_start(&h, url))
		die(h.why);
	t0 = shown = nl_now();
	while (h.state != HTTP_DONE && h.state != HTTP_FAILED) {
		step(50);
		http_poll(&h);
		if (h.redirected && strcmp(seen, h.url)) {
			put("redirected to ");
			put(h.url);
			put("\n");
			seen = h.url;
			h.redirected = 0;
		}
		if (h.state == HTTP_BODY && out != 1 && nl_now() - shown >= 1000) {
			shown = nl_now();
			put("\r");
			putkb(h.got);
			if (h.length > 0) {
				put(" of ");
				putkb(h.length);
			}
			put("   ");
		}
		if (!out_name) {		/* named after the final URL */
			if (file) {
				out_name = file;
			} else if (h.state == HTTP_BODY || h.state == HTTP_DONE) {
				const char *b = strrchr(h.path, '/') + 1;
				int n = strcspn(b, "?#");

				if (n > (int)sizeof(name) - 1)
					n = sizeof(name) - 1;
				memcpy(name, b, n);
				name[n] = 0;
				out_name = n ? name : "index.html";
			}
		}
	}
	if (out >= 0 && flush_out() && h.state == HTTP_DONE) {
		h.state = HTTP_FAILED;
		h.why = "couldn't write the file (card full?)";
	}
	if (out > 1)
		close(out);
	if (h.state == HTTP_FAILED) {
		if (out > 1)
			unlink(out_name);		/* don't leave half a file */
		write(2, "\nnet get: ", 10);
		write(2, h.why, strlen(h.why));
		if (h.status) {
			char *eol = strstr(h.hdr, "\r\n");

			write(2, " (", 2);
			write(2, h.hdr, eol ? eol - h.hdr : 12);
			write(2, ")", 1);
		}
		write(2, "\n", 1);
		return 1;
	}
	if (out != 1) {
		ms = nl_now() - t0;
		put("\rsaved ");
		put(out ? out_name : "nothing");
		put(": ");
		putn(h.got);
		put(" bytes in ");
		putn(ms / 1000);
		put(".");
		putn(ms / 100 % 10);
		put(" s (");
		putn(ms ? h.got / ms : 0);	/* bytes/ms = KB/s, near enough */
		put(" KB/s)\n");
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "up")) {
		start();
		address(1);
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
