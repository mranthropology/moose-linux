// SPDX-License-Identifier: GPL-2.0
/*
 * tlsbench DIR: what https costs on the DS, without a network. The client
 * is tls.c, as nets runs it; the server is BearSSL's, in the same program,
 * and only the client's side is timed. DIR has mkchain.sh's certificates
 * and a certs.bin that trusts them.
 */
#include <stdio.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "../../net/tls.h"

#define BULK	(64 * 1024)

static char dir[64];
static br_ssl_server_context sc;
static unsigned char sbuf[BR_SSL_BUFSIZE_MONO];
static br_x509_certificate chain[2];
static br_skey_decoder_context sk;

static unsigned int now_us(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec * 1000000u + t.tv_nsec / 1000;
}

static unsigned char *load(const char *name, const char *ext, size_t *n)
{
	static char path[96];
	unsigned char *p = malloc(2048);
	int fd;

	snprintf(path, sizeof(path), "%s/%s%s", dir, name, ext);
	fd = open(path, O_RDONLY);
	*n = fd < 0 ? 0 : read(fd, p, 2048);
	close(fd);
	return p;
}

/* move bytes both ways until neither side has any: the client's us */
static unsigned int run(struct tls *t, unsigned int *app)
{
	br_ssl_engine_context *c = &t->cc.eng, *s = &sc.eng;
	unsigned int spent = 0, t0;
	unsigned char *a, *b;
	size_t n, m;
	int moved;

	do {
		moved = 0;
		t0 = now_us();
		if (br_ssl_engine_current_state(c) & BR_SSL_RECVAPP) {
			a = br_ssl_engine_recvapp_buf(c, &n);
			*app += n;
			br_ssl_engine_recvapp_ack(c, n);
			spent += now_us() - t0;
			moved = 1;
		}
		if (br_ssl_engine_current_state(c) & BR_SSL_SENDREC &&
		    br_ssl_engine_current_state(s) & BR_SSL_RECVREC) {
			a = br_ssl_engine_sendrec_buf(c, &n);
			b = br_ssl_engine_recvrec_buf(s, &m);
			n = n < m ? n : m;
			memcpy(b, a, n);
			t0 = now_us();
			br_ssl_engine_sendrec_ack(c, n);
			spent += now_us() - t0;
			br_ssl_engine_recvrec_ack(s, n);
			moved = 1;
		}
		if (br_ssl_engine_current_state(s) & BR_SSL_SENDREC &&
		    br_ssl_engine_current_state(c) & BR_SSL_RECVREC) {
			a = br_ssl_engine_sendrec_buf(s, &n);
			b = br_ssl_engine_recvrec_buf(c, &m);
			n = n < m ? n : m;
			memcpy(b, a, n);
			br_ssl_engine_sendrec_ack(s, n);
			t0 = now_us();
			br_ssl_engine_recvrec_ack(c, n);
			spent += now_us() - t0;
			moved = 1;
		}
	} while (moved);
	return spent;
}

static int bench(const char *name, uint16_t suite, const char *what)
{
	const char *why = "";
	unsigned char key[32] = "not secret: a test";
	char inter[8];
	unsigned int hs, got = 0, us = 0, sent = 0;
	size_t n;
	struct tls *t;
	unsigned char *pk, *b;

	chain[0].data = load(name, ".crt", &chain[0].data_len);
	strcpy(inter, name);
	strcat(inter, "i");
	chain[1].data = load(inter, ".crt", &chain[1].data_len);
	pk = load(name, ".pk8", &n);
	br_skey_decoder_init(&sk);
	br_skey_decoder_push(&sk, pk, n);
	if (br_skey_decoder_key_type(&sk) == BR_KEYTYPE_EC)
		br_ssl_server_init_full_ec(&sc, chain, 2, BR_KEYTYPE_EC,
					   br_skey_decoder_get_ec(&sk));
	else
		br_ssl_server_init_full_rsa(&sc, chain, 2,
					    br_skey_decoder_get_rsa(&sk));
	br_ssl_engine_set_suites(&sc.eng, &suite, 1);
	br_ssl_engine_set_buffer(&sc.eng, sbuf, sizeof(sbuf), 0);
	br_ssl_engine_inject_entropy(&sc.eng, key, sizeof(key));
	br_ssl_server_reset(&sc);
	us = now_us();
	t = tls_new("bench.test", &why);
	if (!t) {
		printf("tlsbench: %s\n", why);
		return 1;
	}
	hs = now_us() - us + run(t, &got);
	if (!(br_ssl_engine_current_state(&t->cc.eng) & BR_SSL_SENDAPP)) {
		printf("tlsbench: %s: failed, client %d, server %d\n", name,
		       br_ssl_engine_last_error(&t->cc.eng),
		       br_ssl_engine_last_error(&sc.eng));
		return 1;
	}
	for (us = 0; sent < BULK; ) {
		b = br_ssl_engine_sendapp_buf(&sc.eng, &n);
		if (n > BULK - sent)
			n = BULK - sent;
		memset(b, 'x', n);
		br_ssl_engine_sendapp_ack(&sc.eng, n);
		br_ssl_engine_flush(&sc.eng, 0);
		sent += n;
		us += run(t, &got);
	}
	printf("tlsbench %s: secured %u ms, then %u KB/s%s\n", what, hs / 1000,
	       (unsigned int)((unsigned long long)got * 1000000 / 1024 / (us ? us : 1)),
	       got == BULK ? "" : " BUT LOST SOME");
	fflush(stdout);
	free(t);
	free(chain[0].data);
	free(chain[1].data);
	free(pk);
	return 0;
}

#define PAINT	20000

static int __attribute__((noinline)) paint(int look)
{
	volatile unsigned char b[PAINT];	/* what earlier calls left */
	int i;

	if (!look) {
		for (i = 0; i < PAINT; i++)
			b[i] = 0xa5;
		return 0;
	}
	for (i = 0; i < PAINT && b[i] == 0xa5; i++)
		;
	return PAINT - i;
}

int main(int argc, char **argv)
{
	static char certs[80], seed[80];
	unsigned char s[32] = "a seed";
	int fd, bad = 0;

	if (argc < 2)
		return 2;
	strncpy(dir, argv[1], sizeof(dir) - 1);
	snprintf(certs, sizeof(certs), "%s/certs.bin", dir);
	snprintf(seed, sizeof(seed), "%s/seed", dir);
	tls_certs_path = certs;
	tls_seed_path = seed;
	fd = open(seed, O_WRONLY | O_CREAT, 0600);
	write(fd, s, 32);
	close(fd);
	paint(0);
	bad |= bench("ec", BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256, "EC, ChaCha20");
	bad |= bench("rsa", BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256, "RSA, AES-128");
	printf("tlsbench memory: %u bytes a connection, stack %d\n",
	       (unsigned int)sizeof(struct tls), paint(1));
	return bad;
}
