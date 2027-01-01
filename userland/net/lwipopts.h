/* SPDX-License-Identifier: GPL-2.0
 * lwIP settings for Moose Linux: one program at a time owns the network
 * (/dev/wifinet), single-threaded (NO_SYS), IPv4 only, small buffers.
 */
#ifndef MOOSE_LWIPOPTS_H
#define MOOSE_LWIPOPTS_H

#define NO_SYS				1
#define SYS_LIGHTWEIGHT_PROT		0
#define LWIP_SOCKET			0
#define LWIP_NETCONN			0
#define LWIP_SINGLE_NETIF		1
#define LWIP_NOASSERT			1

#define MEM_ALIGNMENT			__SIZEOF_POINTER__	/* 4 on the DS */
#define MEM_SIZE			(16 * 1024)
/*
 * The heap is malloc'd by nl_start, not a static array: on the DS (no MMU)
 * a program's data and bss must fit one unbroken block of free RAM, so the
 * fewer and smaller the static arrays, the likelier it starts.
 */
extern unsigned char *nl_heap;
#define LWIP_RAM_HEAP_POINTER		nl_heap
#define NL_HEAP_SIZE			(MEM_SIZE + 256)
#define MEMP_NUM_PBUF			16
#define MEMP_NUM_TCP_PCB		4
#define MEMP_NUM_TCP_SEG		16
#define PBUF_POOL_SIZE			8

#define LWIP_IPV4			1
#define LWIP_IPV6			0
#define LWIP_ARP			1
#define ARP_QUEUEING			1
#define LWIP_ETHERNET			1
#define LWIP_ICMP			1
#define LWIP_RAW			1
#define LWIP_UDP			1
#define LWIP_TCP			1
#define TCP_MSS				1460
#define TCP_WND				(4 * TCP_MSS)
#define TCP_SND_BUF			(2 * TCP_MSS)
#define LWIP_DHCP			1
#define LWIP_DHCP_DOES_ACD_CHECK	0
#define LWIP_DNS			1
#define DNS_MAX_SERVERS			2
#define IP_REASSEMBLY			1
#define IP_FRAG				0
#define LWIP_NETIF_HOSTNAME		1
#define LWIP_STATS			0
#define LWIP_RAND()			((u32_t)rand())

#endif
