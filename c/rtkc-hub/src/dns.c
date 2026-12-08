/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Coffre des accès DNS et vérification en lecture seule (dns_vault.rs, dns_probe.rs). Voir dns.h.
 */
#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <event2/http.h>
#include <inttypes.h>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "b64.h"
#include "dns.h"
#include "http.h"
#include "json.h"

#include "mh_common.h"

/* ------------------------------------------------------------------ coffre */

/* HKDF-SHA256 (ring::hkdf : extract puis expand) → clé ChaCha20-Poly1305 de 32 octets. */
static int vault_key(const char *root, unsigned char key[32])
{
	static const char salt[] = "rtkc-dns-vault-v1", info[] = "credentials";
	EVP_KDF *kdf = EVP_KDF_fetch(nullptr, "HKDF", nullptr);
	EVP_KDF_CTX *kc = kdf ? EVP_KDF_CTX_new(kdf) : nullptr;
	EVP_KDF_free(kdf);
	if (!kc)
		return -1;
	OSSL_PARAM p[5];
	p[0] = OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, (char *)"SHA256", 0);
	p[1] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, (void *)salt, sizeof salt - 1);
	p[2] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, (void *)root, strlen(root));
	p[3] = OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, (void *)info, sizeof info - 1);
	p[4] = OSSL_PARAM_construct_end();
	int rc = EVP_KDF_derive(kc, key, 32, p) == 1 ? 0 : -1;
	EVP_KDF_CTX_free(kc);
	return rc;
}

/* ChaCha20-Poly1305 : `enc` chiffre `in` (n octets) vers `out` puis l'étiquette (tag) ; sinon
 * déchiffre et vérifie `tag`. 0, ou -1. */
static int aead(bool enc, const unsigned char key[32], const unsigned char nonce[12], const char *aad,
		const unsigned char *in, size_t n, unsigned char *out, unsigned char tag[16])
{
	if (n > (size_t)INT32_MAX || strlen(aad) > (size_t)INT32_MAX)
		return -1;
	EVP_CIPHER_CTX *x = EVP_CIPHER_CTX_new();
	int l = 0, rc = -1;
	if (!x)
		return -1;
	if (EVP_CipherInit_ex(x, EVP_chacha20_poly1305(), nullptr, nullptr, nullptr, enc ? 1 : 0) != 1 ||
	    EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_AEAD_SET_IVLEN, 12, nullptr) != 1 ||
	    EVP_CipherInit_ex(x, nullptr, nullptr, key, nonce, enc ? 1 : 0) != 1)
		goto out;
	if (!enc && EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_AEAD_SET_TAG, 16, tag) != 1)
		goto out;
	if (EVP_CipherUpdate(x, nullptr, &l, (const unsigned char *)aad, (int)strlen(aad)) != 1)
		goto out;
	if (n && EVP_CipherUpdate(x, out, &l, in, (int)n) != 1)
		goto out;
	if (EVP_CipherFinal_ex(x, out + (n ? (size_t)l : 0), &l) != 1)
		goto out;
	if (enc && EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_AEAD_GET_TAG, 16, tag) != 1)
		goto out;
	rc = 0;
out:
	EVP_CIPHER_CTX_free(x);
	return rc;
}

int mh_dns_seal(const char *root, const char *identity, const unsigned char *secret, size_t n, mh_buf *out)
{
	unsigned char key[32];
	size_t total;
	if (ckd_add(&total, n, (size_t)28))
		return -1;
	unsigned char *raw = malloc(total);
	char *txt = raw ? malloc(mh_b64_encoded_len(total) + 4) : nullptr;
	int rc = -1;
	if (!txt || vault_key(root, key) != 0 || RAND_bytes(raw, 12) != 1 ||
	    aead(true, key, raw, identity, secret, n, raw + 12, raw + 12 + n) != 0)
		goto out;
	size_t tl = mh_b64_encode(MH_B64_STD, raw, total, txt);
	while (tl % 4) /* base64::engine::general_purpose::STANDARD : bourrage « = » */
		txt[tl++] = '=';
	mh_buf_puts(out, "v1:");
	mh_buf_put(out, txt, tl);
	rc = mh_buf_failed(out) ? -1 : 0;
out:
	mh_wipe(key, sizeof key);
	if (raw) {
		mh_wipe(raw, total);
		free(raw);
	}
	free(txt);
	return rc;
}

/* base64 STANDARD (crate base64 0.22) : bourrage exigé, canonique, bits de fin nuls. */
static int b64_std_padded(const char *s, size_t n, unsigned char *dst, size_t cap, size_t *len)
{
	if (n % 4)
		return -1;
	size_t pad = 0;
	while (pad < 2 && n > pad && s[n - 1 - pad] == '=')
		pad++;
	return mh_b64_decode(MH_B64_STD, s, n - pad, dst, cap, len);
}

int mh_dns_open(const char *root, const char *identity, const char *sealed, size_t sn, mh_buf *out)
{
	if (sn < 3 || memcmp(sealed, "v1:", 3) != 0)
		return -1;
	size_t cap = (sn - 3) / 4 * 3 + 3, rl = 0;
	unsigned char *raw = malloc(cap), key[32];
	unsigned char *pt = raw ? malloc(cap) : nullptr;
	int rc = -1;
	if (!pt || b64_std_padded(sealed + 3, sn - 3, raw, cap, &rl) != 0 || rl < 28 || vault_key(root, key) != 0)
		goto out;
	size_t n = rl - 28;
	if (aead(false, key, raw, identity, raw + 12, n, pt, raw + 12 + n) != 0)
		goto out;
	mh_buf_put(out, pt, n);
	rc = mh_buf_failed(out) ? -1 : 0;
out:
	mh_wipe(key, sizeof key);
	if (raw) {
		mh_wipe(raw, cap);
		free(raw);
	}
	if (pt) {
		mh_wipe(pt, cap);
		free(pt);
	}
	return rc;
}

/* ------------------------------------------------------------------ fonctions pures */

bool mh_dns_valid_zone(const char *z, size_t n)
{
	if (n > 253 || !memchr(z, '.', n))
		return false;
	size_t a = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && z[i] != '.')
			continue;
		size_t l = i - a;
		if (l == 0 || l > 63 || z[a] == '-' || z[i - 1] == '-')
			return false;
		for (size_t k = a; k < i; k++) {
			unsigned char b = (unsigned char)z[k];
			if (!((b >= 'a' && b <= 'z') || (b >= '0' && b <= '9') || b == '-'))
				return false;
		}
		a = i + 1;
	}
	return true;
}

const char *mh_dns_field(const json_t *v, const char *name)
{
	const json_t *s = json_is_object(v) ? json_object_get(v, name) : nullptr;
	if (!json_is_string(s))
		return nullptr;
	size_t n = json_string_length(s);
	const char *t = json_string_value(s);
	if (n == 0 || n > 4096)
		return nullptr;
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)t[i] < 0x21 || (unsigned char)t[i] > 0x7e)
			return nullptr;
	return t;
}

/* v[k] == "texte" (Value == &str) */
static bool str_is(const json_t *v, const char *s, size_t n)
{
	return json_is_string(v) && json_string_length(v) == n && !memcmp(json_string_value(v), s, n);
}

const char *mh_dns_cloudflare_result(const json_t *v, const char *zone)
{
	const json_t *rows = json_is_object(v) ? json_object_get(v, "result") : nullptr;
	if (!json_is_array(rows))
		return "invalid_response";
	const json_t *ri = json_object_get(v, "result_info");
	const json_t *tc = json_is_object(ri) ? json_object_get(ri, "total_count") : nullptr;
	const json_t *r0 = json_array_get(rows, 0);
	const json_t *nm = json_is_object(r0) ? json_object_get(r0, "name") : nullptr;
	const json_t *stt = json_is_object(r0) ? json_object_get(r0, "status") : nullptr;
	if (!json_is_true(json_object_get(v, "success")) || json_array_size(rows) != 1 || !json_is_integer(tc) ||
	    json_integer_value(tc) != 1 || !str_is(nm, zone, strlen(zone)) || !str_is(stt, "active", 6))
		return "zone_not_verified";
	const json_t *id = json_is_object(r0) ? json_object_get(r0, "id") : nullptr;
	if (!json_is_string(id))
		return "invalid_response";
	const char *s = json_string_value(id);
	if (json_string_length(id) != 32)
		return "invalid_response";
	for (size_t i = 0; i < 32; i++) {
		char c = s[i];
		if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
			return "invalid_response";
	}
	return nullptr;
}

/* ------------------------------------------------------------------ client HTTP (GET) */

enum { REQ_TIMEOUT_S = 7, TOTAL_TIMEOUT_S = 15, MAX_BODY = 65536 };

typedef struct {
	struct event_base *base;
	bool deadline; /* 15 s écoulées */
} probe;

typedef struct {
	probe *p;
	bool done, headers, too_long, failed, timeout;
	int status;
	mh_buf body;
} exch;

static void on_deadline(evutil_socket_t fd, short ev, void *arg)
{
	(void)fd;
	(void)ev;
	probe *p = arg;
	p->deadline = true;
	event_base_loopbreak(p->base);
}

static void on_req_timeout(evutil_socket_t fd, short ev, void *arg)
{
	(void)fd;
	(void)ev;
	exch *x = arg;
	x->timeout = true;
	event_base_loopbreak(x->p->base);
}

static int on_headers(struct evhttp_request *req, void *arg)
{
	exch *x = arg;
	x->headers = true;
	x->status = evhttp_request_get_response_code(req);
	return 0;
}

static void on_error(enum evhttp_request_error e, void *arg)
{
	exch *x = arg;
	x->failed = true;
	if (e == EVREQ_HTTP_DATA_TOO_LONG)
		x->too_long = true;
}

static void on_done(struct evhttp_request *req, void *arg)
{
	exch *x = arg;
	x->done = true;
	/* statut 0 : aucune réponse (connexion refusée, coupée…) */
	if (req && !x->failed && evhttp_request_get_response_code(req) > 0) {
		x->status = evhttp_request_get_response_code(req);
		x->headers = true;
		struct evbuffer *b = evhttp_request_get_input_buffer(req);
		size_t n = evbuffer_get_length(b);
		if (n > MAX_BODY) {
			x->too_long = true;
		} else if (n) {
			if (mh_buf_reserve(&x->body, n) == 0) {
				if (evbuffer_remove(b, x->body.data + x->body.len, n) == (int)n) {
					x->body.len += n;
					x->body.data[x->body.len] = '\0';
				} else {
					x->failed = true;
				}
			} else {
				x->failed = true;
			}
		}
	} else {
		x->failed = true;
	}
	event_base_loopbreak(x->p->base);
}

static bool is_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

/* GET `url` avec les en-têtes `hdr` (paires nom, valeur ; nullptr final) : nullptr et le JSON lu
 * (à libérer), ou le code d'échec. */
static const char *get(probe *p, const char *url, const char *const *hdr, json_t **out)
{
	*out = nullptr;
	const char *err = "transport_failed";
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	struct evhttp_connection *cn = nullptr;
	SSL_CTX *ctx = nullptr;
	struct event *t = nullptr;
	exch x = {.p = p};
	mh_buf_init(&x.body, MAX_BODY + 1);
	if (!u)
		goto out;
	const char *scheme = evhttp_uri_get_scheme(u), *host = evhttp_uri_get_host(u);
	bool tls = scheme && !strcmp(scheme, "https");
	if (!scheme || (!tls && strcmp(scheme, "http") != 0) || !host || !*host)
		goto out;
	int port = evhttp_uri_get_port(u);
	if (port < 0)
		port = tls ? 443 : 80;
	if (port == 0 || port > 65535)
		goto out;
	if (tls) {
		ctx = SSL_CTX_new(TLS_client_method());
		if (!ctx || SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
		    SSL_CTX_set_default_verify_paths(ctx) != 1)
			goto out;
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
		SSL *ssl = SSL_new(ctx);
		if (!ssl)
			goto out;
		bool ok = is_ip(host) ? X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host) == 1
				      : SSL_set_tlsext_host_name(ssl, host) == 1 && SSL_set1_host(ssl, host) == 1;
		if (!ok) {
			SSL_free(ssl);
			goto out;
		}
		struct bufferevent *bev = bufferevent_openssl_socket_new(p->base, -1, ssl, BUFFEREVENT_SSL_CONNECTING,
									 BEV_OPT_CLOSE_ON_FREE | BEV_OPT_DEFER_CALLBACKS);
		if (!bev) {
			SSL_free(ssl);
			goto out;
		}
		bufferevent_openssl_set_allow_dirty_shutdown(bev, 1);
		cn = evhttp_connection_base_bufferevent_new(p->base, nullptr, bev, host, (uint16_t)port);
	} else {
		cn = evhttp_connection_base_new(p->base, nullptr, host, (uint16_t)port);
	}
	if (!cn)
		goto out;
	evhttp_connection_set_timeout(cn, REQ_TIMEOUT_S);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, MAX_BODY);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	struct evhttp_request *req = evhttp_request_new(on_done, &x);
	if (!req)
		goto out;
	evhttp_request_set_header_cb(req, on_headers);
	evhttp_request_set_error_cb(req, on_error);
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	char hostport[300];
	bool v6 = strchr(host, ':') != nullptr;
	if (port == (tls ? 443 : 80))
		snprintf(hostport, sizeof hostport, v6 ? "[%s]" : "%s", host);
	else
		snprintf(hostport, sizeof hostport, v6 ? "[%s]:%d" : "%s:%d", host, port);
	bool bad = evhttp_add_header(h, "Host", hostport) != 0 || evhttp_add_header(h, "Accept", "*/*") != 0;
	for (size_t k = 0; hdr && hdr[k] && !bad; k += 2)
		bad = evhttp_add_header(h, hdr[k], hdr[k + 1]) != 0;
	mh_buf uri;
	mh_buf_init(&uri, 64 * 1024);
	const char *path = evhttp_uri_get_path(u), *q = evhttp_uri_get_query(u);
	mh_buf_puts(&uri, path && *path ? path : "/");
	if (q) {
		mh_buf_putc(&uri, '?');
		mh_buf_puts(&uri, q);
	}
	if (bad || mh_buf_failed(&uri)) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	/* délai d'une requête (reqwest : timeout de 7 s) */
	t = evtimer_new(p->base, on_req_timeout, &x);
	struct timeval tv = {REQ_TIMEOUT_S, 0};
	if (!t || evtimer_add(t, &tv) != 0) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, EVHTTP_REQ_GET, uri.data);
	mh_buf_free(&uri);
	if (mk != 0)
		goto out; /* req libérée par libevent */
	while (!x.done && !x.timeout && !p->deadline)
		if (event_base_dispatch(p->base) < 0)
			break;
	if (p->deadline && !x.done) {
		err = "deadline_exceeded";
		goto out;
	}
	if (!x.done)
		goto out;
	if (x.headers && (x.status < 200 || x.status > 299)) {
		err = "provider_refused";
		goto out;
	}
	if (x.too_long) {
		err = "response_too_large";
		goto out;
	}
	if (x.failed || !x.headers || mh_buf_failed(&x.body))
		goto out;
	*out = mh_json_parse_serde(x.body.data ? x.body.data : "", x.body.len);
	err = *out ? nullptr : "invalid_response";
out:
	if (t)
		event_free(t);
	if (cn)
		evhttp_connection_free(cn);
	SSL_CTX_free(ctx);
	/* evhttp_uri_free ne tolère pas un pointeur nul (adresse illisible) : P-05. */
	if (u)
		evhttp_uri_free(u);
	mh_buf_free(&x.body);
	return err;
}

static const char *check_cloudflare(probe *p, const char *zone, const json_t *cred, const char *base)
{
	const char *tok = mh_dns_field(cred, "api_token");
	if (!tok)
		return "invalid_credentials";
	char url[512], auth[4200];
	snprintf(url, sizeof url, "%s/zones?name=%s&page=1&per_page=5", base, zone);
	snprintf(auth, sizeof auth, "Bearer %s", tok);
	const char *hdr[] = {"Authorization", auth, nullptr};
	json_t *v;
	const char *e = get(p, url, hdr, &v);
	mh_wipe(auth, sizeof auth);
	if (e)
		return e;
	e = mh_dns_cloudflare_result(v, zone);
	json_decref(v);
	return e;
}

static const char *check_ovh(probe *p, const char *zone, const json_t *cred, const char *base)
{
	char url[512];
	snprintf(url, sizeof url, "%s/auth/time", base);
	json_t *v;
	const char *e = get(p, url, nullptr, &v);
	if (e)
		return e;
	/* as_u64().filter(n > 0) */
	bool ok = json_is_integer(v) && json_integer_value(v) > 0;
	json_int_t time = ok ? json_integer_value(v) : 0;
	json_decref(v);
	if (!ok)
		return "invalid_response";
	snprintf(url, sizeof url, "%s/domain/zone/%s", base, zone);
	const char *ak = mh_dns_field(cred, "application_key"), *secret = mh_dns_field(cred, "application_secret"),
		   *ck = mh_dns_field(cred, "consumer_key");
	if (!ak || !secret || !ck)
		return "invalid_credentials";
	mh_buf in;
	mh_buf_init(&in, 0);
	mh_buf_putf(&in, "%s+%s+GET+%s++%" PRId64, secret, ck, url, (int64_t)time);
	unsigned char d[SHA_DIGEST_LENGTH];
	char sig[3 + 2 * SHA_DIGEST_LENGTH + 1], ts[32];
	bool okh = !mh_buf_failed(&in) && SHA1((const unsigned char *)in.data, in.len, d) != nullptr;
	if (in.data)
		mh_wipe(in.data, in.len);
	mh_buf_free(&in);
	if (!okh)
		return "transport_failed";
	memcpy(sig, "$1$", 3);
	for (int k = 0; k < SHA_DIGEST_LENGTH; k++)
		snprintf(sig + 3 + 2 * k, 3, "%02x", d[k]);
	snprintf(ts, sizeof ts, "%" PRId64, (int64_t)time);
	const char *hdr[] = {"X-Ovh-Application", ak, "X-Ovh-Consumer", ck, "X-Ovh-Timestamp", ts,
			     "X-Ovh-Signature", sig, nullptr};
	e = get(p, url, hdr, &v);
	if (e)
		return e;
	const json_t *nm = json_is_object(v) ? json_object_get(v, "name") : nullptr;
	ok = str_is(nm, zone, strlen(zone));
	json_decref(v);
	return ok ? nullptr : "zone_not_verified";
}

const char *mh_dns_check_at(const char *provider, const char *zone, const json_t *cred, const char *base)
{
	if (!mh_dns_valid_zone(zone, strlen(zone)))
		return "invalid_zone";
	probe p = {event_base_new(), false};
	if (!p.base)
		return "transport_failed";
	struct event *all = evtimer_new(p.base, on_deadline, &p);
	struct timeval tv = {TOTAL_TIMEOUT_S, 0};
	const char *e = "transport_failed";
	if (all && evtimer_add(all, &tv) == 0) {
		if (!strcmp(provider, "cloudflare"))
			e = check_cloudflare(&p, zone, cred, base);
		else if (!strcmp(provider, "ovh"))
			e = check_ovh(&p, zone, cred, base);
		else
			e = "invalid_provider";
	}
	if (all)
		event_free(all);
	event_base_free(p.base);
	return e;
}

const char *mh_dns_check(const char *provider, const char *zone, const json_t *cred)
{
	const char *base;
	if (!strcmp(provider, "cloudflare"))
		base = "https://api.cloudflare.com/client/v4";
	else if (!strcmp(provider, "ovh"))
		base = "https://eu.api.ovh.com/1.0";
	else
		return "invalid_provider";
	return mh_dns_check_at(provider, zone, cred, base);
}
