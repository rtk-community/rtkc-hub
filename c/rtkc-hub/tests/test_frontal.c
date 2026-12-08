/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de la surveillance du frontal public (src/frontal.c) : les deux essais de
 * crates/hub/src/frontal.rs repris (echeances, lecture_du_certificat_servi : un vrai serveur TLS
 * local, ici OpenSSL, certificat autosigné pour api.essai.test), plus le deframer de rustls, le
 * texte des noms distinctifs, la lecture de l'adresse et des variables. La comparaison avec le
 * Rust est faite par tools/compare_frontal.py (oracle-frontal) et compare_frontal_service.py.
 */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "frontal.h"
#include "log.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* ------------------------------------------------------------------ echeances */

static mh_frontal_cert cert(int64_t days_left, bool self_signed)
{
	mh_frontal_cert c = {.not_after_unix = 1000000 + days_left * 86400 + 60, .self_signed = self_signed};
	return c;
}

static const char *verdict(int64_t days, bool ss, bool late, mh_buf *m)
{
	mh_buf_reset(m);
	mh_frontal_cert c = cert(days, ss);
	return mh_frontal_verdict(&c, 1000000, late, m);
}

static void echeances(void)
{
	mh_buf m;
	mh_buf_init(&m, 0);
	CHECK(verdict(60, false, true, &m) == nullptr);
	const char *l = verdict(20, false, true, &m);
	CHECK(l && !strcmp(l, "warning"));
	l = verdict(6, false, true, &m);
	CHECK(l && !strcmp(l, "critical"));
	l = verdict(-1, false, true, &m);
	CHECK(l && !strcmp(l, "critical") && m.data && strstr(m.data, "expiré"));
	/* certificat provisoire : toléré pendant le délai de grâce, signalé ensuite */
	l = verdict(6, true, false, &m);
	CHECK(l && !strcmp(l, "critical"));
	CHECK(verdict(60, true, false, &m) == nullptr);
	l = verdict(60, true, true, &m);
	CHECK(l && m.data && strstr(m.data, "provisoire"));
	/* textes exacts aux seuils */
	l = verdict(20, false, false, &m);
	CHECK(l && !strcmp(m.data, "certificat public : échéance dans 20 jours, renouvellement pas encore fait (Let's "
				   "Encrypt renouvelle à 30 jours)"));
	l = verdict(0, false, false, &m);
	CHECK(l && !strcmp(m.data, "certificat public : échéance dans 0 jour(s), renouvellement en échec (journal du "
				   "service certbot)"));
	CHECK(verdict(21, false, false, &m) == nullptr);
	mh_buf_free(&m);
}

/* ------------------------------------------------------------------ serveur TLS local */

typedef struct {
	int lfd;
	SSL_CTX *ctx;
} serveur;

static void *servir(void *arg)
{
	serveur *s = arg;
	int c = accept(s->lfd, nullptr, nullptr);
	if (c < 0)
		return nullptr;
	SSL *ssl = SSL_new(s->ctx);
	if (ssl && SSL_set_fd(ssl, c) == 1 && SSL_accept(ssl) == 1) {
		char b[16];
		(void)SSL_read(ssl, b, sizeof b);
		(void)SSL_shutdown(ssl);
	}
	ERR_clear_error();
	SSL_free(ssl);
	close(c);
	return nullptr;
}

static SSL_CTX *ctx_autosigne(const char *cn, long days)
{
	EVP_PKEY *k = EVP_EC_gen("P-256");
	X509 *x = X509_new();
	SSL_CTX *ctx = SSL_CTX_new(TLS_server_method());
	bool ok = k && x && ctx && X509_set_version(x, 2) == 1 &&
		  ASN1_INTEGER_set(X509_get_serialNumber(x), 7) == 1 &&
		  X509_gmtime_adj(X509_getm_notBefore(x), -3600) && X509_gmtime_adj(X509_getm_notAfter(x), days * 86400) &&
		  X509_set_pubkey(x, k) == 1;
	X509_NAME *n = ok ? X509_get_subject_name(x) : nullptr;
	ok = ok && n && X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_UTF8, (const unsigned char *)cn, -1, -1, 0) == 1 &&
	     X509_set_issuer_name(x, n) == 1;
	X509_EXTENSION *e = ok ? X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "DNS:api.essai.test") : nullptr;
	ok = ok && e && X509_add_ext(x, e, -1) == 1 && X509_sign(x, k, EVP_sha256()) > 0 &&
	     SSL_CTX_use_certificate(ctx, x) == 1 && SSL_CTX_use_PrivateKey(ctx, k) == 1;
	X509_EXTENSION_free(e);
	X509_free(x);
	EVP_PKEY_free(k);
	if (!ok) {
		SSL_CTX_free(ctx);
		return nullptr;
	}
	return ctx;
}

static int ecoute(int *port)
{
	int fd = socket(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
	socklen_t l = sizeof a;
	if (fd < 0 || bind(fd, (struct sockaddr *)&a, sizeof a) != 0 || listen(fd, 4) != 0 ||
	    getsockname(fd, (struct sockaddr *)&a, &l) != 0) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	*port = ntohs(a.sin_port);
	return fd;
}

static void lecture_du_certificat_servi(void)
{
	serveur s = {.ctx = ctx_autosigne("api.essai.test", 365)};
	CHECK(s.ctx != nullptr);
	if (!s.ctx)
		return;
	int port = 0;
	s.lfd = ecoute(&port);
	CHECK(s.lfd >= 0);
	pthread_t th;
	CHECK(pthread_create(&th, nullptr, servir, &s) == 0);
	char addr[64];
	snprintf(addr, sizeof addr, "127.0.0.1:%d", port);
	mh_frontal_cert c;
	mh_buf err;
	mh_buf_init(&err, 0);
	int r = mh_frontal_peer_cert(addr, "api.essai.test", nullptr, &c, &err);
	CHECK(pthread_join(th, nullptr) == 0);
	CHECK(r == 0);
	if (r == 0) {
		CHECK(c.self_signed);
		CHECK(!strcmp(c.issuer, "CN=api.essai.test") && !strcmp(c.subject, "CN=api.essai.test"));
		int64_t days = (c.not_after_unix - (int64_t)time(nullptr)) / 86400;
		CHECK(days > 300);
		mh_frontal_cert_free(&c);
	} else
		fprintf(stderr, "erreur : %s\n", err.data ? err.data : "");
	close(s.lfd);
	SSL_CTX_free(s.ctx);
	mh_buf_reset(&err);
	CHECK(mh_frontal_peer_cert("127.0.0.1:1", "x.test", nullptr, &c, &err) == -1);
	CHECK(err.data && !strcmp(err.data, "Connection refused (os error 111)"));
	mh_buf_free(&err);
}

/* Arrêt demandé pendant une lecture : -2, sans attendre le délai de 10 s. */
static void arret_pendant_lecture(void)
{
	int port = 0, fd = ecoute(&port);
	CHECK(fd >= 0);
	char addr[64];
	snprintf(addr, sizeof addr, "127.0.0.1:%d", port);
	atomic_bool stop = true;
	mh_frontal_cert c;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(mh_frontal_peer_cert(addr, "api.essai.test", &stop, &c, &err) == -2);
	mh_buf_free(&err);
	close(fd);
}

/* ------------------------------------------------------------------ deframer */

static const char *deframe(const uint8_t *p, size_t n, size_t *passes)
{
	static mh_frontal_deframer d;
	memset(&d, 0, sizeof d);
	mh_buf out;
	mh_buf_init(&out, 0);
	mh_frontal_deframe(&d, p, n, &out);
	*passes = out.len;
	mh_buf_free(&out);
	return d.bad ? d.err : "";
}

static void deframer(void)
{
	size_t k;
	CHECK(!strcmp(deframe((const uint8_t *)"H", 1, &k), "received corrupt message of type InvalidContentType"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x18\x03\x03\x00\x01x", 6, &k),
		      "received corrupt message of type InvalidContentType"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x16\x01\x02", 3, &k),
		      "received corrupt message of type UnknownProtocolVersion"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x16\x03\x03\x00\x00", 5, &k),
		      "received corrupt message of type InvalidEmptyPayload"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x16\x03\x03\x48\x00", 5, &k),
		      "received corrupt message of type MessageTooLarge"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x17\x03\x03\x00\x01x", 6, &k),
		      "received unexpected message: got ApplicationData when expecting Handshake"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x15\x03\x03\x00\x02\x02\x28", 7, &k),
		      "received fatal alert: HandshakeFailure"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x15\x03\x03\x00\x02\x02\xfe", 7, &k),
		      "received fatal alert: AlertDescription(0xfe)"));
	CHECK(!strcmp(deframe((const uint8_t *)"\x15\x03\x03\x00\x03\x02\x28\x00", 8, &k),
		      "received corrupt message of type TrailingData(\"AlertMessagePayload\")"));
	/* alerte d'avertissement : ignorée, jamais remise à OpenSSL */
	CHECK(!strcmp(deframe((const uint8_t *)"\x15\x03\x03\x00\x02\x01\x00", 7, &k), "") && k == 0);
	/* version d'en-tête ramenée à 0x0303 pour OpenSSL */
	CHECK(!strcmp(deframe((const uint8_t *)"\x16\xfe\xff\x00\x01\x02", 6, &k), "") && k == 6);
}

/* ------------------------------------------------------------------ noms */

static void noms(void)
{
	/* SEQUENCE { SET { SEQ { 2.5.4.6, PrintableString "FR" } }, SET { SEQ { CN, UTF8 "a" } SEQ { O, BMP "é" } } } */
	static const unsigned char n1[] = {0x30, 0x24, 0x31, 0x0b, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x06, 0x13, 0x02,
					   0x46, 0x52, 0x31, 0x15, 0x30, 0x08, 0x06, 0x03, 0x55, 0x04, 0x03, 0x0c, 0x01,
					   0x61, 0x30, 0x09, 0x06, 0x03, 0x55, 0x04, 0x0a, 0x1e, 0x02, 0x00, 0xe9};
	mh_buf b;
	mh_buf_init(&b, 0);
	CHECK(mh_frontal_name_string(n1, sizeof n1, &b) == 0 && b.data && !strcmp(b.data, "C=FR, CN=a + O=é"));
	/* UTF8String invalide : tout le nom est refusé */
	static const unsigned char n2[] = {0x30, 0x0c, 0x31, 0x0a, 0x30, 0x08, 0x06, 0x03,
					   0x55, 0x04, 0x03, 0x0c, 0x01, 0xff};
	mh_buf_reset(&b);
	CHECK(mh_frontal_name_string(n2, sizeof n2, &b) == 0 && b.data &&
	      !strcmp(b.data, "<X509Error: Invalid X.509 name>"));
	/* OID inconnu et valeur non textuelle (BIT STRING) */
	static const unsigned char n3[] = {0x30, 0x0f, 0x31, 0x0d, 0x30, 0x0b, 0x06, 0x04, 0x2a,
					   0x03, 0x04, 0x05, 0x03, 0x03, 0x00, 0x01, 0xfe};
	mh_buf_reset(&b);
	CHECK(mh_frontal_name_string(n3, sizeof n3, &b) == 0 && b.data && !strcmp(b.data, "OID(1.2.3.4.5)=0001FE"));
	/* nom vide */
	static const unsigned char n4[] = {0x30, 0x00};
	mh_buf_reset(&b);
	CHECK(mh_frontal_name_string(n4, sizeof n4, &b) == 0 && b.len == 0);
	mh_buf_free(&b);
}

/* ------------------------------------------------------------------ adresses et variables */

static void adresses(void)
{
	char out[80];
	mh_buf e;
	mh_buf_init(&e, 0);
	CHECK(mh_frontal_parse_addr("127.0.0.1:443", out, sizeof out, &e) == 0 && !strcmp(out, "127.0.0.1:443"));
	CHECK(mh_frontal_parse_addr("[::1]:8443", out, sizeof out, &e) == 0 && !strcmp(out, "[::1]:8443"));
	CHECK(mh_frontal_parse_addr("x", out, sizeof out, &e) == -1 && !strcmp(e.data, "invalid socket address"));
	mh_buf_reset(&e);
	CHECK(mh_frontal_parse_addr("h:99999", out, sizeof out, &e) == -1 && !strcmp(e.data, "invalid port value"));
	mh_buf_free(&e);

	char *a, *names[2];
	size_t n;
	CHECK(unsetenv("HUB_FRONTAL_CHECK") == 0);
	CHECK(!mh_frontal_targets(&a, names, &n));
	CHECK(setenv("HUB_FRONTAL_CHECK", " 172.31.254.2:443 ", 1) == 0);
	CHECK(setenv("PUBLIC_API_NAME", "\xe3\x80\x80" "api.essai.test", 1) == 0);
	CHECK(setenv("PUBLIC_NTRIP_NAME", " ", 1) == 0);
	CHECK(mh_frontal_targets(&a, names, &n));
	if (n == 1) {
		CHECK(!strcmp(a, "172.31.254.2:443") && !strcmp(names[0], "api.essai.test"));
		free(a);
		free(names[0]);
	} else
		CHECK(n == 1);
	CHECK(setenv("PUBLIC_API_NAME", "\xff", 1) == 0);
	CHECK(!mh_frontal_targets(&a, names, &n));
	CHECK(unsetenv("PUBLIC_API_NAME") == 0 && unsetenv("PUBLIC_NTRIP_NAME") == 0 && unsetenv("HUB_FRONTAL_CHECK") == 0);
}

int main(void)
{
	mh_log_off();
	/* le serveur d'essai (OpenSSL sur la socket) écrit après la fermeture du client */
	struct sigaction sa = {.sa_handler = SIG_IGN};
	if (sigemptyset(&sa.sa_mask) != 0 || sigaction(SIGPIPE, &sa, nullptr) != 0)
		return 1;
	echeances();
	lecture_du_certificat_servi();
	arret_pendant_lecture();
	deframer();
	noms();
	adresses();
	printf("test-frontal : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
