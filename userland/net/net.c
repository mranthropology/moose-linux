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
 * No stdio (it would add ~20 KB of RAM: the binary sits in the ROMfs).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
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
	put("usage: net up | net ping HOST [COUNT]\n"
	    "  (connect first with: wifi join NAME)\n");
	return 2;
}
