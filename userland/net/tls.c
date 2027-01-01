// SPDX-License-Identifier: GPL-2.0
/*
 * tls: BearSSL set up for the DS, the trusted roots, and random numbers.
 * See tls.h.
 */
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "tls.h"

const char *tls_certs_path = TLS_CERTS;
const char *tls_seed_path = TLS_SEED;

/* ---- random numbers ---- */

static br_sha256_context pool;
static int pool_on, events, seeded = -1;

static void pool_start(void)
{
	if (!pool_on) {
		br_sha256_init(&pool);
		pool_on = 1;
	}
}

void tls_random_event(void)
{
	struct timespec t;

	pool_start();
	clock_gettime(CLOCK_MONOTONIC, &t);
	br_sha256_update(&pool, &t, sizeof(t));
	events++;
}

int tls_random_count(void)
{
	return events;
}

static int read_all(const char *path, void *buf, int n)
{
	int fd = open(path, O_RDONLY), r;

	if (fd < 0)
		return -1;
	r = read(fd, buf, n);
	close(fd);
	return r == n ? 0 : -1;
}

int tls_random_ready(void)
{
	unsigned char s[32];

	if (seeded < 0) {
		pool_start();
		/* one that can't be replaced would serve twice: not a seed */
		seeded = !access(tls_seed_path, W_OK) &&
			 !read_all(tls_seed_path, s, sizeof(s));
		if (seeded)
			br_sha256_update(&pool, s, sizeof(s));
	}
	return seeded || events >= TLS_EVENTS;
}

/*
 * 32 bytes for a new connection. The seed for the next run is written
 * first, so the same seed never serves twice; the key for this one and the
 * next seed are separate hashes of the pool, so neither gives the other.
 */
static int random_key(unsigned char *key)
{
	unsigned char s[32];
	br_sha256_context c;
	struct timespec t;
	int fd;

	if (!tls_random_ready() || read_all("/dev/urandom", s, sizeof(s)))
		return -1;
	clock_gettime(CLOCK_REALTIME, &t);
	br_sha256_update(&pool, s, sizeof(s));
	br_sha256_update(&pool, &t, sizeof(t));
	br_sha256_out(&pool, s);

	br_sha256_init(&c);
	br_sha256_update(&c, "moose next seed", 15);
	br_sha256_update(&c, s, sizeof(s));
	br_sha256_out(&c, key);
	fd = open(tls_seed_path, O_WRONLY | O_CREAT, 0600);
	if (fd >= 0) {			/* no card: gathered again next time */
		write(fd, key, 32);
		fsync(fd);
		close(fd);
	}
	br_sha256_init(&c);
	br_sha256_update(&c, "moose tls key", 13);
	br_sha256_update(&c, s, sizeof(s));
	br_sha256_out(&c, key);
	memset(s, 0, sizeof(s));
	return 0;
}

/* ---- the trusted roots ---- */

/*
 * certs.bin: "MCA1", a count, then that many of these, then what they point
 * to (the name, then the key: RSA's n and e, or a curve's point). All
 * little-endian, as the DS is.
 */
struct root {
	unsigned int hash;		/* SHA-256 of the name: its first 4 bytes */
	unsigned int off;
	unsigned short dn, curve;	/* curve 0: RSA */
	unsigned short a, b;
};

static unsigned int name_hash(const unsigned char *dn, int n)
{
	unsigned char h[32];
	br_sha256_context c;
	unsigned int v;

	br_sha256_init(&c);
	br_sha256_update(&c, dn, n);
	br_sha256_out(&c, h);
	memcpy(&v, h, 4);
	return v;
}

/* the root of this name into ta (ta->dn.data is malloc'd): 1, or 0 */
static int find_root(const unsigned char *dn, int n, br_x509_trust_anchor *ta)
{
	struct root r[16];
	char magic[4];
	unsigned int count, want = name_hash(dn, n), i, k;
	int fd = open(tls_certs_path, O_RDONLY), got = 0;
	long at = 8;

	if (fd < 0)
		return 0;
	if (read(fd, magic, 4) != 4 || memcmp(magic, "MCA1", 4) ||
	    read(fd, &count, 4) != 4 || count > 1000)
		count = 0;
	for (i = 0; i < count && !got; i += k) {
		unsigned int j;

		k = count - i < 16 ? count - i : 16;
		if (lseek(fd, at, SEEK_SET) < 0 ||
		    read(fd, r, k * sizeof(r[0])) != (int)(k * sizeof(r[0])))
			break;
		at += k * sizeof(r[0]);
		for (j = 0; j < k && !got; j++) {
			int size = r[j].dn + r[j].a + r[j].b;
			unsigned char *p;

			if (r[j].hash != want || r[j].dn != n || !(p = malloc(size)))
				continue;
			if (lseek(fd, r[j].off, SEEK_SET) < 0 ||
			    read(fd, p, size) != size || memcmp(p, dn, n)) {
				free(p);
				continue;
			}
			ta->dn.data = p;
			ta->dn.len = n;
			ta->flags = BR_X509_TA_CA;
			if (r[j].curve) {
				ta->pkey.key_type = BR_KEYTYPE_EC;
				ta->pkey.key.ec.curve = r[j].curve;
				ta->pkey.key.ec.q = p + n;
				ta->pkey.key.ec.qlen = r[j].a;
			} else {
				ta->pkey.key_type = BR_KEYTYPE_RSA;
				ta->pkey.key.rsa.n = p + n;
				ta->pkey.key.rsa.nlen = r[j].a;
				ta->pkey.key.rsa.e = p + n + r[j].a;
				ta->pkey.key.rsa.elen = r[j].b;
			}
			got = 1;
		}
	}
	close(fd);
	return got;
}

/* ---- the server's certificates ---- */

/* one DER item at p: its contents' start, *next past it; NULL if it's bad */
static const unsigned char *der(const unsigned char *p, const unsigned char *end,
				const unsigned char **next)
{
	unsigned int len, n;

	if (end - p < 2)
		return NULL;
	p++;
	len = *p++;
	if (len & 0x80) {
		n = len & 0x7f;
		if (n < 1 || n > 3 || end - p < (int)n)
			return NULL;
		for (len = 0; n; n--)
			len = len << 8 | *p++;
	}
	if (len > (unsigned int)(end - p))
		return NULL;
	*next = p + len;
	return p;
}

/* who signed it: the issuer's name inside a certificate, whole */
static const unsigned char *issuer(const unsigned char *p, int n, int *len)
{
	const unsigned char *end = p + n, *next;
	int i;

	p = der(p, end, &next);			/* Certificate */
	if (p)
		p = der(p, next, &end);		/* TBSCertificate */
	if (!p)
		return NULL;
	if (p < end && *p == 0xa0) {		/* the version, if there */
		if (!der(p, end, &next))
			return NULL;
		p = next;
	}
	for (i = 0; i < 2; i++) {		/* serial number, algorithm */
		if (!der(p, end, &next))
			return NULL;
		p = next;
	}
	if (!der(p, end, &next) || *p != 0x30)
		return NULL;
	*len = next - p;
	return p;
}

static void x_start_chain(const br_x509_class **c, const char *name)
{
	struct tls_x509 *x = (struct tls_x509 *)c;

	(void)name;		/* x->host is checked, whatever was sent */
	x->len = 0;
	x->count = 0;
	x->err = 0;
}

static void x_start_cert(const br_x509_class **c, uint32_t n)
{
	struct tls_x509 *x = (struct tls_x509 *)c;
	unsigned char *p;

	if (x->err)
		return;
	if (x->count == TLS_MAX_CERTS || n > TLS_MAX_CHAIN - x->len) {
		x->err = BR_ERR_X509_LIMIT_EXCEEDED;
		return;
	}
	p = realloc(x->chain, x->len + n);
	if (!p) {
		x->err = BR_ERR_X509_LIMIT_EXCEEDED;
		return;
	}
	x->chain = p;
	x->size = x->len + n;
	x->lens[x->count++] = n;
}

static void x_append(const br_x509_class **c, const unsigned char *b, size_t n)
{
	struct tls_x509 *x = (struct tls_x509 *)c;

	if (x->err)
		return;
	if (n > x->size - x->len) {
		x->err = BR_ERR_X509_TRUNCATED;
		return;
	}
	memcpy(x->chain + x->len, b, n);
	x->len += n;
}

static void x_end_cert(const br_x509_class **c)
{
	struct tls_x509 *x = (struct tls_x509 *)c;

	if (!x->err && x->len != x->size)
		x->err = BR_ERR_X509_TRUNCATED;
}

static unsigned x_end_chain(const br_x509_class **c)
{
	struct tls_x509 *x = (struct tls_x509 *)c;
	br_x509_trust_anchor ta[TLS_MAX_CERTS];
	const br_x509_class **m = &x->mini.vtable;
	unsigned int at = 0;
	int i, n = 0;
	time_t now = time(NULL);

	if (!x->err && !x->count)
		x->err = BR_ERR_X509_EMPTY_CHAIN;
	for (i = 0; i < x->count && !x->err; at += x->lens[i++]) {
		int len;
		const unsigned char *dn = issuer(x->chain + at, x->lens[i], &len);

		if (dn && find_root(dn, len, &ta[n]))
			n++;
	}
	if (!x->err) {
		br_x509_minimal_init(&x->mini, &br_sha256_vtable, ta, n);
		br_x509_minimal_set_rsa(&x->mini, br_rsa_i31_pkcs1_vrfy);
		br_x509_minimal_set_ecdsa(&x->mini, &br_ec_all_m31,
					  br_ecdsa_i31_vrfy_asn1);
		/* no MD5 or SHA-1: a signature that uses them is refused */
		br_x509_minimal_set_hash(&x->mini, br_sha256_ID, &br_sha256_vtable);
		br_x509_minimal_set_hash(&x->mini, br_sha384_ID, &br_sha384_vtable);
		br_x509_minimal_set_hash(&x->mini, br_sha512_ID, &br_sha512_vtable);
		br_x509_minimal_set_time(&x->mini, now / 86400 + 719528, now % 86400);
		(*m)->start_chain(m, x->host);
		for (i = 0, at = 0; i < x->count; at += x->lens[i++]) {
			(*m)->start_cert(m, x->lens[i]);
			(*m)->append(m, x->chain + at, x->lens[i]);
			(*m)->end_cert(m);
		}
		x->err = (*m)->end_chain(m);
	}
	while (n--)
		free(ta[n].dn.data);
	free(x->chain);		/* mini keeps its own copy of the server's key */
	x->chain = NULL;
	x->len = x->size = 0;
	return x->err;
}

static const br_x509_pkey *x_get_pkey(const br_x509_class *const *c,
				      unsigned *usages)
{
	const struct tls_x509 *x = (const struct tls_x509 *)c;

	if (x->err)
		return NULL;
	return x->mini.vtable->get_pkey(&x->mini.vtable, usages);
}

static const br_x509_class x_class = {
	sizeof(struct tls_x509), x_start_chain, x_start_cert, x_append,
	x_end_cert, x_end_chain, x_get_pkey
};

/* ---- the client ---- */

struct tls *tls_new(const char *host, const char **why)
{
	static const uint16_t suites[] = {
		BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
		BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
		BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
		BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
		BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
		BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384,
	};
	br_ssl_engine_context *e;
	unsigned char key[32];
	struct tls *t;

	if (time(NULL) < 1796083200) {		/* 2026-12-01 */
		*why = "the clock is wrong, so certificates can't be checked: set it in Setup";
		return NULL;
	}
	if (access(tls_certs_path, R_OK)) {
		*why = "no certificates: copy certs.bin to moose/opt/share on the card";
		return NULL;
	}
	if (!host[0] || strlen(host) >= sizeof(t->x.host)) {
		*why = "that address is too long";
		return NULL;
	}
	t = calloc(1, sizeof(*t));
	if (!t) {
		*why = "not enough free memory: close an app and try again";
		return NULL;
	}
	if (random_key(key)) {
		free(t);
		*why = "no random numbers yet";
		return NULL;
	}
	e = &t->cc.eng;
	br_ssl_client_zero(&t->cc);
	br_ssl_engine_set_versions(e, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(e, suites, sizeof(suites) / sizeof(suites[0]));
	br_ssl_engine_set_rsavrfy(e, br_rsa_i31_pkcs1_vrfy);
	br_ssl_engine_set_ec(e, &br_ec_all_m31);
	br_ssl_engine_set_ecdsa(e, br_ecdsa_i31_vrfy_asn1);
	br_ssl_engine_set_hash(e, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_hash(e, br_sha384_ID, &br_sha384_vtable);
	br_ssl_engine_set_hash(e, br_sha512_ID, &br_sha512_vtable);
	br_ssl_engine_set_prf_sha256(e, br_tls12_sha256_prf);
	br_ssl_engine_set_prf_sha384(e, br_tls12_sha384_prf);
	br_ssl_engine_set_chapol(e, &br_sslrec_in_chapol_vtable,
				 &br_sslrec_out_chapol_vtable);
	br_ssl_engine_set_chacha20(e, br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(e, br_poly1305_ctmul_run);
	br_ssl_engine_set_gcm(e, &br_sslrec_in_gcm_vtable,
			      &br_sslrec_out_gcm_vtable);
	br_ssl_engine_set_aes_ctr(e, &br_aes_ct_ctr_vtable);
	br_ssl_engine_set_ghash(e, br_ghash_ctmul);

	t->x.vtable = &x_class;
	strcpy(t->x.host, host);
	br_ssl_engine_set_x509(e, &t->x.vtable);
	br_ssl_engine_set_buffers_bidi(e, t->in, sizeof(t->in),
				       t->out, sizeof(t->out));
	br_ssl_engine_inject_entropy(e, key, sizeof(key));
	memset(key, 0, sizeof(key));
	if (!br_ssl_client_reset(&t->cc, host, 0)) {
		*why = tls_error(br_ssl_engine_last_error(e));
		free(t);
		return NULL;
	}
	return t;
}

const char *tls_error(int err)
{
	switch (err) {
	case BR_ERR_X509_EXPIRED:
		return "its certificate has expired, or the DS's clock is wrong";
	case BR_ERR_X509_BAD_SERVER_NAME:
		return "its certificate is for another site";
	case BR_ERR_X509_NOT_TRUSTED:
		return "its certificate isn't from a trusted authority";
	case BR_ERR_X509_BAD_SIGNATURE:
	case BR_ERR_BAD_SIGNATURE:
		return "a signature is wrong: not the real site";
	case BR_ERR_X509_UNSUPPORTED:
	case BR_ERR_X509_WEAK_PUBLIC_KEY:
		return "its certificate uses something the DS can't check";
	case BR_ERR_X509_LIMIT_EXCEEDED:
		return "its certificates are too big";
	case BR_ERR_BAD_MAC:
		return "the data was damaged or changed on the way";
	case BR_ERR_UNSUPPORTED_VERSION:
	case BR_ERR_RECV_FATAL_ALERT + 40:
	case BR_ERR_RECV_FATAL_ALERT + 70:
		return "the site refused TLS 1.2, the newest the DS has";
	}
	return "the secure connection failed";
}

const char *tls_suite(const struct tls *t)
{
	switch (t->cc.eng.session.cipher_suite) {
	case BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256:
		return "ECDSA, ChaCha20";
	case BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256:
		return "RSA, ChaCha20";
	case BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256:
		return "ECDSA, AES-128";
	case BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256:
		return "RSA, AES-128";
	case BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384:
		return "ECDSA, AES-256";
	case BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384:
		return "RSA, AES-256";
	}
	return "?";
}
