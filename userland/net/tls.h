/* SPDX-License-Identifier: GPL-2.0 */
/*
 * tls: a TLS 1.2 client for Moose Linux on BearSSL: which algorithms,
 * which certificates to trust, and where random numbers come from.
 * It moves no bytes itself: https.c pumps the engine over lwIP, and the
 * boot test's tlsbench over memory.
 */
#ifndef MOOSE_TLS_H
#define MOOSE_TLS_H

#include "bearssl.h"

#define TLS_CERTS	"/opt/share/certs.bin"	/* docker/mkcerts.py makes it */
#define TLS_SEED	"/sd/moose/seed"

#define TLS_OUT		(1024 + 85)	/* we send little: small records */
#define TLS_MAX_CERTS	8
#define TLS_MAX_CHAIN	16384

/* checks the server's chain, loading only the roots it names */
struct tls_x509 {
	const br_x509_class *vtable;		/* first: BearSSL's "object" */
	br_x509_minimal_context mini;
	char host[128];
	unsigned char *chain;			/* the certificates, as sent */
	unsigned int len, size, lens[TLS_MAX_CERTS];
	int count, err;
};

struct tls {
	br_ssl_client_context cc;
	struct tls_x509 x;
	unsigned char out[TLS_OUT];
	unsigned char in[BR_SSL_BUFSIZE_INPUT];
};

/*
 * A client ready to talk to host, or NULL with *why set. Needs
 * tls_random_ready(). Free with free().
 */
struct tls *tls_new(const char *host, const char **why);
const char *tls_error(int err);		/* a sentence for a BearSSL error */
const char *tls_suite(const struct tls *t);

/*
 * Random numbers. The kernel says its pool is ready soon after boot, but on
 * the DS most of what it counts is a timer driven by the CPU's own crystal.
 * So: the kernel's, hashed with the moments frames arrive from the radio
 * (the other side's clock, and the air's), and with a seed kept on the card
 * that carries all of it from one run to the next. Until there is a seed,
 * nothing secure starts before TLS_EVENTS frames have been timed.
 */
#define TLS_EVENTS	128
void tls_random_event(void);		/* call as each frame arrives */
int tls_random_ready(void);
int tls_random_count(void);

extern const char *tls_certs_path;	/* TLS_CERTS, but for tests */
extern const char *tls_seed_path;

#endif
