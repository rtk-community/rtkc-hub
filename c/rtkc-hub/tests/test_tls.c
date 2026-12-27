/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de l'AC du hub (src/tls.c) : les quatre essais de crates/hub/src/tls.rs repris un à un
 * (ac_et_certificat_serveur, etat_partiel_refuse_sans_nouvelle_ac, certificat_serveur_lie_a_l_ac,
 * reprise_de_l_ancienne_disposition), plus les messages de pem et base64, public_info, les modes
 * des fichiers et l'absence de temporaire. La comparaison avec le Rust est faite par
 * tools/compare_tls.py (oracle-tls).
 */
#include <fcntl.h>
#include <jansson.h>
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "buf.h"
#include "log.h"
#include "pem.h"
#include "tls.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static char root[512];

static void path(char *out, size_t n, const char *dir, const char *f)
{
	snprintf(out, n, "%s/%s", dir, f);
}

static bool exists(const char *dir, const char *f)
{
	char p[1024];
	path(p, sizeof p, dir, f);
	struct stat st;
	return stat(p, &st) == 0;
}

static unsigned mode_of(const char *dir, const char *f)
{
	char p[1024];
	path(p, sizeof p, dir, f);
	struct stat st;
	return stat(p, &st) == 0 ? (unsigned)(st.st_mode & 0777) : 0;
}

static void put(const char *dir, const char *f, const char *s)
{
	char p[1024];
	path(p, sizeof p, dir, f);
	FILE *fp = fopen(p, "wb");
	if (fp) {
		fputs(s, fp);
		fclose(fp);
	}
}

static char *get(const char *dir, const char *f)
{
	char p[1024];
	path(p, sizeof p, dir, f);
	FILE *fp = fopen(p, "rb");
	if (!fp)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	char t[4096];
	size_t k;
	while ((k = fread(t, 1, sizeof t, fp)) > 0)
		mh_buf_put(&b, t, k);
	fclose(fp);
	size_t l;
	char *s = mh_buf_steal(&b, &l);
	return s ? s : strdup("");
}

static void rm(const char *dir, const char *f)
{
	char p[1024];
	path(p, sizeof p, dir, f);
	unlink(p);
}

static void rmtree(const char *dir)
{
	static const char *const fs[] = {"ca-bundle.json", "server-bundle.json", "ca.pem", "ca.key", "server.pem",
					 "server.key", "server.json", "ca-bundle.tmp", "server-bundle.tmp", "ca.tmp"};
	for (size_t i = 0; i < sizeof fs / sizeof *fs; i++)
		rm(dir, fs[i]);
	rmdir(dir);
}

static void tmp(char *out, size_t n, const char *tag)
{
	snprintf(out, n, "%s/hub-tls-%s", root, tag);
	rmtree(out);
}

static int ensure(const char *dir, char *const *sans, size_t n, mh_tls_material *m, mh_buf *err)
{
	mh_buf_reset(err);
	return mh_tls_ensure(dir, sans, n, m, err, nullptr);
}

static bool contains(const mh_buf *b, const char *s)
{
	return b->data && strstr(b->data, s);
}

/* Champ texte d'un lot JSON. */
static char *field(const char *dir, const char *f, const char *k)
{
	char *s = get(dir, f);
	json_t *j = s ? json_loads(s, 0, nullptr) : nullptr;
	char *v = j && json_is_string(json_object_get(j, k)) ? strdup(json_string_value(json_object_get(j, k))) : nullptr;
	json_decref(j);
	free(s);
	return v;
}

static void set_field(const char *dir, const char *f, const char *k, json_t *v)
{
	char *s = get(dir, f);
	json_t *j = s ? json_loads(s, 0, nullptr) : nullptr;
	if (j) {
		json_object_set_new(j, k, v);
		char *o = json_dumps(j, JSON_COMPACT | JSON_PRESERVE_ORDER);
		put(dir, f, o ? o : "");
		free(o);
	} else {
		json_decref(v);
	}
	json_decref(j);
	free(s);
}

static void ac_et_certificat_serveur(void)
{
	char dir[600];
	tmp(dir, sizeof dir, "base");
	char *sans[] = {"127.0.0.1", "10.88.0.1"};
	mh_tls_material a, b, c;
	mh_buf err, logs;
	mh_buf_init(&err, 0);
	mh_buf_init(&logs, 0);
	CHECK(mh_tls_ensure(dir, sans, 2, &a, &err, &logs) == 0);
	CHECK(a.renewed);
	CHECK(strstr(a.ca_pem, "BEGIN CERTIFICATE") != nullptr);
	CHECK(strlen(a.fp) == 32 * 3 - 1);
	CHECK(contains(&logs, "autorité de certification du hub créée dans "));
	CHECK(contains(&logs, "certificat serveur émis pour 127.0.0.1, 10.88.0.1 (valable 90 jours)"));
	CHECK(a.meta.profile == 2 && a.meta.nsans == 2 && a.meta.not_after - a.meta.issued_at == 90 * 86400);
	/* Relancé : rien n'est réémis. */
	CHECK(ensure(dir, sans, 2, &b, &err) == 0);
	CHECK(!b.renewed);
	CHECK(!strcmp(a.cert_pem, b.cert_pem));
	/* Autres adresses : nouveau certificat, même AC. */
	CHECK(ensure(dir, sans, 1, &c, &err) == 0);
	CHECK(c.renewed && strcmp(c.cert_pem, a.cert_pem) != 0);
	CHECK(!strcmp(c.fp, a.fp));
	CHECK(mode_of(dir, "ca-bundle.json") == 0600);
	CHECK(mode_of(dir, "server-bundle.json") == 0600);
	CHECK(mode_of(dir, "ca.pem") == 0644);
	CHECK(mode_of(dir, ".") == 0755);
	CHECK(!exists(dir, "ca-bundle.tmp") && !exists(dir, "server-bundle.tmp") && !exists(dir, "ca.tmp"));
	/* public_info : copie publique, empreinte, méta du certificat serveur. */
	char *ca;
	size_t cal;
	char fp[100];
	bool has;
	mh_tls_meta m;
	CHECK(mh_tls_public(dir, &ca, &cal, fp, &has, &m));
	CHECK(!strcmp(ca, a.ca_pem) && !strcmp(fp, a.fp) && has && m.nsans == 1 && !strcmp(m.sans[0], "127.0.0.1"));
	free(ca);
	mh_tls_meta_free(&m);
	char *bad[] = {"hub..local"};
	mh_tls_material d;
	CHECK(ensure(dir, bad, 1, &d, &err) != 0);
	CHECK(contains(&err, "HUB_TLS_SANS : adresse IP ou nom complet attendu (exemple hub.exemple.fr, sans port), reçu « hub..local »"));
	mh_tls_material_free(&a);
	mh_tls_material_free(&b);
	mh_tls_material_free(&c);
	mh_buf_free(&err);
	mh_buf_free(&logs);
	rmtree(dir);
}

static void etat_partiel_refuse_sans_nouvelle_ac(void)
{
	char dir[600], other[600];
	tmp(dir, sizeof dir, "partiel");
	tmp(other, sizeof other, "partiel-autre");
	char *sans[] = {"127.0.0.1"};
	mh_tls_material a, x;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(ensure(dir, sans, 1, &a, &err) == 0);
	/* Lot de l'AC perdu, copie publique restée : refus, pas d'AC neuve. */
	char *bundle = get(dir, "ca-bundle.json");
	rm(dir, "ca-bundle.json");
	CHECK(ensure(dir, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "état partiel (ca.pem, server-bundle.json présent(s) sans ca-bundle.json)"));
	CHECK(contains(&err, "HTTPS des stations refusé : "));
	CHECK(!exists(dir, "ca-bundle.json"));
	/* Lot corrompu : refus. */
	put(dir, "ca-bundle.json", "{ pas du json");
	CHECK(ensure(dir, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "invalide"));
	CHECK(contains(&err, "ca-bundle.json invalide (key must be a string at line 1 column 3)"));
	/* Clé qui ne correspond pas au certificat : refus. */
	mh_tls_material o;
	CHECK(ensure(other, sans, 1, &o, &err) == 0);
	char *ok = field(other, "ca-bundle.json", "ca_key_pem");
	json_t *b = json_pack("{s:i, s:s, s:s, s:i}", "version", 1, "ca_cert_pem", a.ca_pem, "ca_key_pem", ok ? ok : "",
			      "created_at", 0);
	char *bs = json_dumps(b, JSON_COMPACT | JSON_PRESERVE_ORDER);
	put(dir, "ca-bundle.json", bs ? bs : "");
	CHECK(ensure(dir, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "ne correspond pas"));
	/* Version inconnue. */
	put(dir, "ca-bundle.json", bundle ? bundle : "");
	set_field(dir, "ca-bundle.json", "version", json_integer(2));
	CHECK(ensure(dir, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "ca-bundle.json : version 2 inconnue"));
	free(bs);
	json_decref(b);
	free(ok);
	free(bundle);
	mh_tls_material_free(&a);
	mh_tls_material_free(&o);
	mh_buf_free(&err);
	rmtree(dir);
	rmtree(other);
}

static void certificat_serveur_lie_a_l_ac(void)
{
	char dir[600], other[600];
	tmp(dir, sizeof dir, "lien");
	tmp(other, sizeof other, "autre");
	char *sans[] = {"127.0.0.1"};
	mh_tls_material a, o, b, x;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(ensure(dir, sans, 1, &a, &err) == 0);
	/* Certificat serveur d'une autre AC, avec l'empreinte courante recopiée : réémis. */
	CHECK(ensure(other, sans, 1, &o, &err) == 0);
	char *s = get(other, "server-bundle.json");
	put(dir, "server-bundle.json", s ? s : "");
	free(s);
	set_field(dir, "server-bundle.json", "ca_fingerprint_sha256", json_string(a.fp));
	CHECK(ensure(dir, sans, 1, &b, &err) == 0);
	CHECK(b.renewed && strcmp(b.cert_pem, o.cert_pem) != 0);
	/* Clé serveur échangée : réémis. */
	char *k = field(other, "server-bundle.json", "key_pem");
	set_field(dir, "server-bundle.json", "key_pem", json_string(k ? k : ""));
	free(k);
	CHECK(ensure(dir, sans, 1, &x, &err) == 0 && x.renewed);
	mh_tls_material_free(&x);
	/* Ancien profil : réémis. */
	set_field(dir, "server-bundle.json", "profile", json_integer(1));
	CHECK(ensure(dir, sans, 1, &x, &err) == 0 && x.renewed);
	mh_tls_material_free(&x);
	/* Échéance à moins de 30 jours : réémis (la méta seule ne suffit pas non plus). */
	set_field(dir, "server-bundle.json", "not_after", json_integer(1));
	CHECK(ensure(dir, sans, 1, &x, &err) == 0 && x.renewed);
	mh_tls_material_free(&x);
	CHECK(ensure(dir, sans, 1, &x, &err) == 0 && !x.renewed);
	CHECK(!strcmp(x.fp, a.fp));
	mh_tls_material_free(&x);
	mh_tls_material_free(&a);
	mh_tls_material_free(&o);
	mh_tls_material_free(&b);
	mh_buf_free(&err);
	rmtree(dir);
	rmtree(other);
}

static void reprise_de_l_ancienne_disposition(void)
{
	char dir[600], src[600], dir2[600];
	tmp(dir, sizeof dir, "ancienne");
	tmp(src, sizeof src, "ancienne-src");
	tmp(dir2, sizeof dir2, "ancienne-fausse");
	char *sans[] = {"127.0.0.1"};
	mh_tls_material s, m, x;
	mh_buf err, logs;
	mh_buf_init(&err, 0);
	mh_buf_init(&logs, 0);
	/* Une AC (cert et clé) prise d'un autre dossier. */
	CHECK(ensure(src, sans, 1, &s, &err) == 0);
	char *cert = field(src, "ca-bundle.json", "ca_cert_pem"), *key = field(src, "ca-bundle.json", "ca_key_pem");
	CHECK(mkdir(dir, 0755) == 0);
	put(dir, "ca.pem", cert ? cert : "");
	put(dir, "ca.key", key ? key : "");
	put(dir, "server.json", "{}");
	CHECK(mh_tls_ensure(dir, sans, 1, &m, &err, &logs) == 0);
	CHECK(cert && !strcmp(m.ca_pem, cert));
	CHECK(exists(dir, "ca-bundle.json") && !exists(dir, "ca.key") && !exists(dir, "server.json"));
	CHECK(contains(&logs, "AC du hub reprise de l'ancienne disposition (ca.pem, ca.key) dans ca-bundle.json"));
	/* Ancienne disposition dont la clé ne correspond pas : refus. */
	char *other = field(dir, "server-bundle.json", "key_pem");
	CHECK(mkdir(dir2, 0755) == 0);
	put(dir2, "ca.pem", cert ? cert : "");
	put(dir2, "ca.key", other ? other : "");
	CHECK(ensure(dir2, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "la clé de l'AC ne correspond pas à son certificat"));
	/* ca.key sans ca.pem : refus. */
	rm(dir2, "ca.pem");
	CHECK(ensure(dir2, sans, 1, &x, &err) != 0);
	CHECK(contains(&err, "ca.key sans ca.pem lisible (No such file or directory (os error 2))"));
	free(cert);
	free(key);
	free(other);
	mh_tls_material_free(&s);
	mh_tls_material_free(&m);
	mh_buf_free(&err);
	mh_buf_free(&logs);
	rmtree(dir);
	rmtree(src);
	rmtree(dir2);
}

static void pem_et_base64(void)
{
	static const struct {
		const char *in, *err;
	} cas[] = {
		{"x", "malformedframing"},
		{"-----BEGIN -----\nQUJD\n-----END -----", "missing BEGIN tag"},
		{"-----BEGIN A-----\nQUJD\n-----END -----", "missing END tag"},
		{"-----BEGIN A-----\nQUJD\n-----END B-----", "mismatching BEGIN (\"A\") and END (\"B\") tags"},
		{"-----BEGIN A-----\nQUJ=\n-----END A-----", "invalid data: Invalid last symbol 0x4a ('J') at offset 2, decoded as 0b00001001."},
		{"-----BEGIN A-----\nQUI\n-----END A-----", "invalid data: Invalid padding"},
		{"-----BEGIN A-----\nQ\n-----END A-----", "invalid data: Invalid input length: 1"},
		{"-----BEGIN A-----\nQU*D\n-----END A-----", "invalid data: Invalid symbol 42, offset 2."},
		{"-----BEGIN A-----\n=QUJ\n-----END A-----", "invalid data: Invalid symbol 61, offset 0."},
		{"-----BEGIN A-----\nQQ=A\n-----END A-----", "invalid data: Invalid symbol 61, offset 2."},
		{"-----BEGIN A-----\nK v\n\nQUJD\n-----END A-----", "invalid header: K v"},
		{"-----BEGIN A-----\nQUJD\n-----END A-----", nullptr},
		{"-----BEGIN A-----\nK: v\r\n\r\nQU JD \n-----END A-----", nullptr},
		/* read_until naïf : « ------BEGIN » ne trouve pas le marqueur décalé d'un caractère */
		{"------BEGIN A-----\nQUJD\n-----END A-----", "malformedframing"},
	};
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++) {
		mh_pem p;
		mh_buf e;
		mh_buf_init(&e, 0);
		int rc = mh_pem_parse(cas[i].in, strlen(cas[i].in), &p, &e);
		if (cas[i].err) {
			CHECK(rc != 0 && e.data && !strcmp(e.data, cas[i].err));
		} else {
			CHECK(rc == 0 && p.len == 3 && !memcmp(p.der, "ABC", 3) && !strcmp(p.tag, "A"));
			mh_pem_free(&p);
		}
		mh_buf_free(&e);
	}
	/* encodage : bourrage et lignes de 64 */
	mh_buf o;
	mh_buf_init(&o, 0);
	unsigned char d[49];
	memset(d, 0xAB, sizeof d);
	mh_pem_encode("CERTIFICATE", d, sizeof d, &o);
	CHECK(o.data && strstr(o.data, "-----BEGIN CERTIFICATE-----\n") == o.data && strstr(o.data, "\nqw==\n-----END CERTIFICATE-----\n"));
	mh_pem p;
	mh_buf e;
	mh_buf_init(&e, 0);
	CHECK(mh_pem_parse(o.data, o.len, &p, &e) == 0 && p.len == sizeof d && !memcmp(p.der, d, sizeof d));
	mh_pem_free(&p);
	mh_buf_free(&e);
	mh_buf_free(&o);
	/* clés : rcgen refuse ce qui n'est pas PKCS#8 */
	mh_buf raw, ke;
	mh_buf_init(&raw, 0);
	mh_buf_init(&ke, 0);
	CHECK(mh_tls_key_check("x", 1, &raw, &ke) != 0 && !strcmp(ke.data, "PEM error: malformedframing"));
	mh_buf_reset(&ke);
	const char *sec1 = "-----BEGIN EC PRIVATE KEY-----\nMAMCAQE=\n-----END EC PRIVATE KEY-----\n";
	CHECK(mh_tls_key_check(sec1, strlen(sec1), &raw, &ke) != 0 && !strcmp(ke.data, "Could not parse key pair"));
	mh_buf_free(&raw);
	mh_buf_free(&ke);
}

static void erreurs_de_fichiers(void)
{
	char dir[600];
	tmp(dir, sizeof dir, "fichier");
	put(root, "hub-tls-fichier", "x");
	char *sans[] = {"127.0.0.1"};
	mh_tls_material x;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(ensure(dir, sans, 1, &x, &err) != 0 && err.data && !strcmp(err.data, "File exists (os error 17)"));
	unlink(dir);
	/* dossier imbriqué créé */
	char nested[700];
	snprintf(nested, sizeof nested, "%s/a/b", dir);
	CHECK(ensure(nested, sans, 1, &x, &err) == 0 && x.renewed);
	mh_tls_material_free(&x);
	/* public_info : dossier absent, ca.pem qui n'est pas un PEM */
	char *ca;
	size_t cal;
	char fp[100];
	bool has;
	mh_tls_meta m;
	char missing[700];
	snprintf(missing, sizeof missing, "%s/absent", dir);
	CHECK(!mh_tls_public(missing, &ca, &cal, fp, &has, &m) && !ca);
	put(nested, "ca.pem", "x");
	CHECK(!mh_tls_public(nested, &ca, &cal, fp, &has, &m));
	mh_buf_free(&err);
	rmtree(nested);
	char ab[700];
	snprintf(ab, sizeof ab, "%s/a", dir);
	rmdir(ab);
	rmdir(dir);
}

/* Poignée de main TLS en mémoire (paire de sockets) : le client fait confiance à `ca_pem` seule,
 * vérifie l'adresse 127.0.0.1 en mode X.509 strict (comme Python 3.13 et OpenSSL 3) ; rend le
 * certificat présenté (PEM, alloué) ou nullptr. */
static char *handshake(SSL_CTX *srv, const char *ca_pem, const char *ip)
{
	int sv[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) != 0)
		return nullptr;
	SSL_CTX *cc = SSL_CTX_new(TLS_client_method());
	BIO *b = BIO_new_mem_buf(ca_pem, -1);
	X509 *ca = b ? PEM_read_bio_X509(b, nullptr, nullptr, nullptr) : nullptr;
	SSL *s = SSL_new(srv), *c = cc ? SSL_new(cc) : nullptr;
	X509_VERIFY_PARAM *vp = c ? SSL_get0_param(c) : nullptr;
	/* chaque réglage vérifié : un client sans l'adresse attendue accepterait n'importe quel
	 * certificat de l'AC */
	bool setup = fcntl(sv[0], F_SETFL, O_NONBLOCK) == 0 && fcntl(sv[1], F_SETFL, O_NONBLOCK) == 0 && ca && s &&
		     c && X509_STORE_add_cert(SSL_CTX_get_cert_store(cc), ca) == 1 &&
		     X509_VERIFY_PARAM_set_flags(vp, X509_V_FLAG_X509_STRICT) == 1 &&
		     (strstr(ip, ".example") ? X509_VERIFY_PARAM_set1_host(vp, ip, 0) :
					       X509_VERIFY_PARAM_set1_ip_asc(vp, ip)) == 1 &&
		     SSL_set_fd(s, sv[0]) == 1 &&
		     SSL_set_fd(c, sv[1]) == 1;
	CHECK(setup);
	if (!setup) {
		SSL_free(s);
		SSL_free(c);
		X509_free(ca);
		BIO_free(b);
		SSL_CTX_free(cc);
		close(sv[0]);
		close(sv[1]);
		return nullptr;
	}
	SSL_set_verify(c, SSL_VERIFY_PEER, nullptr);
	SSL_set_accept_state(s);
	SSL_set_connect_state(c);
	int rs = 0, rc = 0;
	for (int i = 0; i < 200 && (rs != 1 || rc != 1); i++) {
		if (rs != 1)
			rs = SSL_do_handshake(s);
		if (rc != 1)
			rc = SSL_do_handshake(c);
		if ((rs != 1 && SSL_get_error(s, rs) != SSL_ERROR_WANT_READ && SSL_get_error(s, rs) != SSL_ERROR_WANT_WRITE) ||
		    (rc != 1 && SSL_get_error(c, rc) != SSL_ERROR_WANT_READ && SSL_get_error(c, rc) != SSL_ERROR_WANT_WRITE))
			break;
	}
	char *out = nullptr;
	if (rs == 1 && rc == 1 && SSL_get_verify_result(c) == X509_V_OK) {
		X509 *peer = SSL_get1_peer_certificate(c);
		BIO *o = BIO_new(BIO_s_mem());
		if (peer && o && PEM_write_bio_X509(o, peer) == 1) {
			char *d;
			long n = BIO_get_mem_data(o, &d);
			out = strndup(d, (size_t)n);
		}
		BIO_free(o);
		X509_free(peer);
	}
	SSL_free(s);
	SSL_free(c);
	X509_free(ca);
	BIO_free(b);
	SSL_CTX_free(cc);
	close(sv[0]);
	close(sv[1]);
	return out;
}

/* Contexte du serveur (RustlsConfig::from_pem) et rechargement après renouvellement : le
 * certificat présenté est celui du matériel, vérifié par l'AC en mode strict ; une fois réémis,
 * le nouveau contexte présente le nouveau certificat. */
static void contexte_et_rechargement(void)
{
	char dir[600];
	tmp(dir, sizeof dir, "contexte");
	char *sans[] = {"127.0.0.1", "::1"};
	mh_tls_material a, b;
	mh_buf err;
	mh_buf_init(&err, 0);
	CHECK(ensure(dir, sans, 2, &a, &err) == 0);
	SSL_CTX *ctx = mh_tls_server_ctx(&a, &err);
	CHECK(ctx != nullptr);
	char *got = ctx ? handshake(ctx, a.ca_pem, "127.0.0.1") : nullptr;
	CHECK(got && !strcmp(got, a.cert_pem));
	free(got);
	/* adresse absente du certificat (ou AC d'un autre dossier) : refusé par le client */
	got = ctx ? handshake(ctx, a.ca_pem, "127.0.0.2") : nullptr;
	CHECK(got == nullptr);
	got = ctx ? handshake(ctx, a.ca_pem, "::1") : nullptr;
	CHECK(got && !strcmp(got, a.cert_pem));
	free(got);
	/* échéance proche : réémis, nouveau contexte, nouveau certificat présenté */
	set_field(dir, "server-bundle.json", "not_after", json_integer(1));
	CHECK(ensure(dir, sans, 2, &b, &err) == 0 && b.renewed);
	SSL_CTX *ctx2 = mh_tls_server_ctx(&b, &err);
	CHECK(ctx2 != nullptr);
	got = ctx2 ? handshake(ctx2, b.ca_pem, "127.0.0.1") : nullptr;
	CHECK(got && !strcmp(got, b.cert_pem) && strcmp(got, a.cert_pem) != 0);
	free(got);
	char *mixte[] = {"127.0.0.1", "::1", "hub.example"};
	mh_tls_material dns, encore;
	CHECK(ensure(dir, mixte, 3, &dns, &err) == 0 && dns.renewed && !strcmp(a.fp, dns.fp));
	CHECK(ensure(dir, mixte, 3, &encore, &err) == 0 && !encore.renewed);
	SSL_CTX *serveur = mh_tls_server_ctx(&encore, &err);
	CHECK(serveur != nullptr);
	if (serveur) {
		got = handshake(serveur, a.ca_pem, "hub.example");
		CHECK(got && !strcmp(got, dns.cert_pem));
		free(got);
		got = handshake(serveur, a.ca_pem, "127.0.0.1");
		CHECK(got != nullptr);
		free(got);
		CHECK(handshake(serveur, a.ca_pem, "autre.example") == nullptr);
		SSL_CTX_free(serveur);
	}
	mh_tls_material_free(&encore);
	mh_tls_material_free(&dns);
	char *invalides[] = {"*.example", "a-.example", "-b.example", "a.b:8443", "192.0.2.999", "a b.example"};
	for (size_t i = 0; i < sizeof invalides / sizeof *invalides; i++)
		CHECK(ensure(dir, invalides+i, 1, &dns, &err) != 0);
	/* matériel illisible : refusé avec un message */
	mh_tls_material z = b;
	z.key_pem = (char *)"x";
	z.key_len = 1;
	mh_buf_reset(&err);
	CHECK(mh_tls_server_ctx(&z, &err) == nullptr && contains(&err, "illisible"));
	SSL_CTX_free(ctx);
	SSL_CTX_free(ctx2);
	mh_tls_material_free(&a);
	mh_tls_material_free(&b);
	mh_buf_free(&err);
	rmtree(dir);
}

int main(void)
{
	const char *t = getenv("TMPDIR");
	snprintf(root, sizeof root, "%s/test-tls-%ld", t && *t ? t : "/tmp", (long)getpid());
	mkdir(root, 0700);
	mh_log_off();
	ac_et_certificat_serveur();
	etat_partiel_refuse_sans_nouvelle_ac();
	certificat_serveur_lie_a_l_ac();
	reprise_de_l_ancienne_disposition();
	pem_et_base64();
	erreurs_de_fichiers();
	contexte_et_rechargement();
	rmdir(root);
	printf("test_tls : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
