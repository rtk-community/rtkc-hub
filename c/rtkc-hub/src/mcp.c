/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Serveur MCP « rtkc » : voir mcp.h. Partie sans entrée ni sortie (le programme est dans
 * mcp_main.c), pour les essais et le fuzzing.
 */
#include "mcp.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include <openssl/err.h>
#include <openssl/pem.h>
#include <openssl/x509.h>

#include "http.h"
#include "mcp_http.h"
#include "mcp_url.h"
#include "text.h"

#include "mcp_tools.h"

#include "c_port/rtkc_noms.h"

#define PROTOCOL "2025-06-18"
#define NTOOLS (sizeof MCP_TOOLS / sizeof MCP_TOOLS[0])

/* ------------------------------------------------------------------ configuration */

/* std::env::var : absente ou pas en UTF-8 → erreur. */
static const char *env_utf8(const char *k)
{
	const char *v = getenv(k);
	return v && mh_utf8_valid(v, strlen(v)) ? v : nullptr;
}

static char *dup_trim(const char *s, size_t n)
{
	size_t st, len;
	mh_trim_unicode(s, n, &st, &len);
	char *r = malloc(len + 1);
	if (!r)
		return nullptr;
	memcpy(r, s + st, len);
	r[len] = 0;
	return r;
}

/* std::fs::read : 0 et le contenu, ou -1 et « texte (os error N) » dans `err`. */
static int read_file(const char *path, mh_buf *data, mh_buf *err)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		mh_buf_putf(err, "%s (os error %d)", strerror(errno), errno);
		return -1;
	}
	char tmp[65536];
	for (;;) {
		size_t k = fread(tmp, 1, sizeof tmp, f);
		if (k)
			mh_buf_put(data, tmp, k);
		if (k < sizeof tmp) {
			if (ferror(f)) {
				int e = errno ? errno : EIO;
				mh_buf_putf(err, "%s (os error %d)", strerror(e), e);
				fclose(f);
				return -1;
			}
			break;
		}
	}
	if (fclose(f) != 0 || mh_buf_failed(data)) {
		mh_buf_puts(err, "memory allocation failed");
		return -1;
	}
	return 0;
}

/* rustls_pemfile::certs puis RootCertStore::add : 0, ou -1 (builder error). */
static int add_pem_roots(X509_STORE *st, const char *pem, size_t n)
{
	const char *p = pem, *end = pem + n;
	static const char B[] = "-----BEGIN CERTIFICATE-----", E[] = "-----END CERTIFICATE-----";
	for (;;) {
		const char *b = nullptr;
		for (const char *q = p; q + sizeof B - 1 <= end; q++)
			if (!memcmp(q, B, sizeof B - 1) && (q == pem || q[-1] == '\n')) {
				b = q;
				break;
			}
		if (!b)
			return 0;
		const char *e = nullptr;
		for (const char *q = b; q + sizeof E - 1 <= end; q++)
			if (!memcmp(q, E, sizeof E - 1)) {
				e = q + sizeof E - 1;
				break;
			}
		if (!e)
			return -1;
		BIO *bio = BIO_new_mem_buf(b, (int)(e - b));
		X509 *x = bio ? PEM_read_bio_X509(bio, nullptr, nullptr, nullptr) : nullptr;
		BIO_free(bio);
		if (!x) {
			ERR_clear_error();
			return -1;
		}
		int ok = X509_STORE_add_cert(st, x);
		X509_free(x);
		if (ok != 1) {
			unsigned long c = ERR_peek_last_error();
			ERR_clear_error();
			if (ERR_GET_REASON(c) != X509_R_CERT_ALREADY_IN_HASH_TABLE)
				return -1;
		}
		p = e;
	}
}

static SSL_CTX *new_ctx(void)
{
	SSL_CTX *c = SSL_CTX_new(TLS_client_method());
	if (!c)
		return nullptr;
	if (SSL_CTX_set_min_proto_version(c, TLS1_2_VERSION) != 1 ||
	    SSL_CTX_set_ciphersuites(c, "TLS_AES_256_GCM_SHA384:TLS_AES_128_GCM_SHA256:TLS_CHACHA20_POLY1305_SHA256") != 1 ||
	    SSL_CTX_set_cipher_list(c, "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-AES128-GCM-SHA256:"
				       "ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-AES256-GCM-SHA384:"
				       "ECDHE-RSA-AES128-GCM-SHA256:ECDHE-RSA-CHACHA20-POLY1305") != 1 ||
	    SSL_CTX_set1_groups_list(c, "X25519:P-256:P-384") != 1 || SSL_CTX_set_default_verify_paths(c) != 1) {
		SSL_CTX_free(c);
		ERR_clear_error();
		return nullptr;
	}
	SSL_CTX_set_verify(c, SSL_VERIFY_PEER, nullptr);
	return c;
}

void mcp_hub_free(mcp_hub *h)
{
	SSL_CTX_free(h->ctx);
	free(h->url);
	if (h->token) {
		OPENSSL_cleanse(h->token, strlen(h->token));
		free(h->token);
	}
	memset(h, 0, sizeof *h);
}

/* HUB_URL en http:// vers un autre hôte que ce poste ? L'adresse est lue seule, puis comme `call` la
 * lit (suivie d'un chemin : « http: » y prend le chemin pour hôte). Une adresse illisible n'est pas
 * jugée ici : aucune requête ne part avec elle (« builder error »). 1 à refuser, 0 non, -1 mémoire. */
static int url_en_clair(const char *url, size_t n)
{
	static const char *const suite[] = {"", "/api/v1"};
	for (size_t i = 0; i < sizeof suite / sizeof *suite; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_buf_put(&b, url, n);
		mh_buf_puts(&b, suite[i]);
		mh_buf_putc(&b, 0);
		if (mh_buf_failed(&b)) {
			mh_buf_free(&b);
			return -1;
		}
		mu_url u;
		bool refus = false;
		if (mu_parse(b.data, nullptr, &u) == 0) {
			refus = mcp_http_clair_refuse(&u);
			mu_free(&u);
		}
		mh_buf_free(&b);
		if (refus)
			return 1;
	}
	return 0;
}

int mcp_hub_from_env(mcp_hub *h, mh_buf *err)
{
	memset(h, 0, sizeof *h);
	const char *url = env_utf8("HUB_URL");
	if (!url) {
		mh_buf_puts(err, "HUB_URL manquant (ex. https://192.168.1.7:8443)");
		return -1;
	}
	/* trim_end_matches('/') */
	size_t ul = strlen(url);
	while (ul && url[ul - 1] == '/')
		ul--;
	/* avant toute lecture du jeton */
	int clair = url_en_clair(url, ul);
	if (clair < 0)
		goto oom;
	if (clair) {
		mh_buf_puts(err, "HUB_URL en http:// refusée : le jeton passerait en clair sur le réseau. Mettre l'adresse "
				 "https:// du hub (HUB_CA_FILE : son autorité, si elle est privée) ; http:// n'est admis que "
				 "vers ce poste (127.0.0.1, ::1 ou localhost)");
		return -1;
	}
	/* Noms RTKC_* d'abord, RTKC_* acceptés avec un avertissement (docs/renommage-rtkc.md). */
	static bool av_tok, av_fic, av_max;
	const char *t = rtkc_env_choisir("RTKC_TOKEN", env_utf8("RTKC_TOKEN"), "RTKC_TOKEN",
					 env_utf8("RTKC_TOKEN"), &av_tok);
	char *tok = t ? dup_trim(t, strlen(t)) : nullptr;
	if (t && !tok)
		goto oom;
	if (!tok || !*tok) {
		free(tok);
		tok = nullptr;
		const char *f = rtkc_env_choisir("RTKC_TOKEN_FILE", env_utf8("RTKC_TOKEN_FILE"), "RTKC_TOKEN_FILE",
						 env_utf8("RTKC_TOKEN_FILE"), &av_fic);
		if (!f) {
			mh_buf_puts(err, "RTKC_TOKEN ou RTKC_TOKEN_FILE manquant");
			return -1;
		}
		mh_buf d, e;
		mh_buf_init(&d, 0);
		mh_buf_init(&e, 0);
		if (read_file(f, &d, &e) != 0 || !mh_utf8_valid(d.data ? d.data : "", d.len)) {
			mh_buf_putf(err, "lecture de %s : %s", f, e.len ? e.data : "stream did not contain valid UTF-8");
			mh_buf_free(&d);
			mh_buf_free(&e);
			return -1;
		}
		tok = dup_trim(d.data ? d.data : "", d.len);
		if (d.data)
			OPENSSL_cleanse(d.data, d.len);
		mh_buf_free(&d);
		mh_buf_free(&e);
		if (!tok)
			goto oom;
	}
	if (strncmp(tok, "ai1.", 4) != 0) {
		OPENSSL_cleanse(tok, strlen(tok));
		free(tok);
		mh_buf_puts(err, "le jeton doit être un jeton d'agent (ai1.…)");
		return -1;
	}
	h->token = tok;
	mh_buf pem;
	mh_buf_init(&pem, 0);
	bool has_ca = false;
	const char *ca = env_utf8("HUB_CA_FILE");
	if (ca) {
		mh_buf e;
		mh_buf_init(&e, 0);
		if (read_file(ca, &pem, &e) != 0) {
			mh_buf_putf(err, "lecture de %s : %s", ca, e.data ? e.data : "");
			mh_buf_free(&e);
			mh_buf_free(&pem);
			mcp_hub_free(h);
			return -1;
		}
		mh_buf_free(&e);
		has_ca = true;
	}
	h->max_chars = 60000;
	const char *mc = rtkc_env_choisir("RTKC_MCP_MAX_CHARS", env_utf8("RTKC_MCP_MAX_CHARS"), "RTKC_MCP_MAX_CHARS",
					  env_utf8("RTKC_MCP_MAX_CHARS"), &av_max);
	if (mc) {
		/* usize::from_str : « + » de tête admis, chiffres seulement, sans dépassement */
		const char *q = *mc == '+' ? mc + 1 : mc;
		size_t v = 0;
		bool ok = *q != 0;
		for (; *q && ok; q++) {
			if (*q < '0' || *q > '9' || v > (SIZE_MAX - (size_t)(*q - '0')) / 10)
				ok = false;
			else
				v = v * 10 + (size_t)(*q - '0');
		}
		if (ok)
			h->max_chars = v;
	}
	h->ctx = new_ctx();
	if (!h->ctx || (has_ca && add_pem_roots(SSL_CTX_get_cert_store(h->ctx), pem.data ? pem.data : "", pem.len) != 0)) {
		mh_buf_free(&pem);
		mcp_hub_free(h);
		mh_buf_puts(err, "builder error");
		return -1;
	}
	mh_buf_free(&pem);
	h->url = malloc(ul + 1);
	if (!h->url) {
		mcp_hub_free(h);
		goto oom;
	}
	memcpy(h->url, url, ul);
	h->url[ul] = 0;
	return 0;
oom:
	mh_buf_puts(err, "memory allocation failed");
	return -1;
}

/* ------------------------------------------------------------------ appel d'un outil */

void mcp_truncate(const char *s, size_t len, size_t n, mh_buf *out)
{
	if (mh_utf8_chars(s, len) <= n) {
		mh_buf_put(out, s, len);
		return;
	}
	size_t i = 0, k = 0;
	while (i < len && k < n) {
		unsigned char c = (unsigned char)s[i];
		i += c < 0x80 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
		k++;
	}
	mh_buf_put(out, s, i > len ? len : i);
	mh_buf_putf(out, "\n… [tronqué à %zu caractères]", n);
}

static bool mp_ok(const char *mp, size_t n)
{
	if (!n)
		return false;
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)mp[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.'))
			return false;
	}
	return true;
}

/* Hub::call : 0 et le texte, -1 et l'erreur (texte de l'outil en erreur) dans `out`. */
static int call(const mcp_hub *h, size_t ti, const mj *args, mh_buf *out)
{
	const char *path = MCP_TOOLS[ti].path;
	bool post = !strncmp(path, "POST ", 5);
	if (post)
		path += 5;
	size_t ml = 0;
	const char *mp = mj_as_str(mj_get(args, "mountpoint"), &ml);
	if (!mp) {
		mp = "";
		ml = 0;
	}
	const char *brace = strstr(path, "{mp}");
	if (brace && !mp_ok(mp, ml)) {
		mh_buf_puts(out, "mountpoint absent ou invalide");
		return -1;
	}
	mh_buf us;
	mh_buf_init(&us, 0);
	mh_buf_puts(&us, h->url);
	/* path.replace("{mp}", mp) */
	for (const char *p = path; *p;) {
		const char *b = strstr(p, "{mp}");
		if (!b) {
			mh_buf_puts(&us, p);
			break;
		}
		mh_buf_put(&us, p, (size_t)(b - p));
		mh_buf_put(&us, mp, ml);
		p = b + 4;
	}
	if (mh_buf_failed(&us)) {
		mh_buf_free(&us);
		mh_buf_puts(out, "hub injoignable : builder error");
		return -1;
	}
	mu_url u;
	if (mu_parse(us.data, nullptr, &u) != 0) {
		mh_buf_free(&us);
		mh_buf_puts(out, "hub injoignable : builder error");
		return -1;
	}
	mh_buf_free(&us);
	if (!u.has_host) {
		/* IntoUrl : adresse sans hôte, refusée avant la requête */
		mh_buf_puts(out, "hub injoignable : builder error for url (");
		mu_write(&u, out);
		mh_buf_putc(out, ')');
		mu_free(&u);
		return -1;
	}
	mh_buf body;
	mh_buf_init(&body, 0);
	int rc = 0;
	if (post) {
		/* Écart voulu avec mcp.rs (CORRIGES de tools/mcp_tools.py) : le corps reprend, tels quels,
		 * les arguments nommés par la table (`body`, pour propose les champs de NewProposal du
		 * hub : kind, mountpoint, params, title, rationale, evidence), ceux qui sont présents ;
		 * le hub juge seul des champs manquants ou invalides. mcp.rs envoie {kind, reason,
		 * mountpoint, payload}, que le hub refuse toujours (400 « missing field `title` »). */
		mj *o = mj_obj();
		if (!o)
			rc = -1;
		for (size_t q = 0; rc == 0 && MCP_TOOLS[ti].body[q]; q++) {
			const mj *v = mj_get(args, MCP_TOOLS[ti].body[q]);
			if (v && !mj_set(o, MCP_TOOLS[ti].body[q], mj_clone(v)))
				rc = -1;
		}
		if (rc == 0)
			mj_write(o, &body);
		mj_free(o);
	} else {
		const char *keys[4];
		const char *vals[4];
		size_t vlen[4];
		mh_buf tmp[4];
		size_t nq = 0;
		for (size_t q = 0; MCP_TOOLS[ti].query[q]; q++) {
			const mj *v = mj_get(args, MCP_TOOLS[ti].query[q]);
			if (!v)
				continue;
			mh_buf_init(&tmp[nq], 0);
			if (v->k == MJ_STR)
				mh_buf_put(&tmp[nq], v->s, v->sl);
			else
				mj_write(v, &tmp[nq]);
			if (mh_buf_failed(&tmp[nq]))
				rc = -1;
			keys[nq] = MCP_TOOLS[ti].query[q];
			vals[nq] = tmp[nq].data ? tmp[nq].data : "";
			vlen[nq] = tmp[nq].len;
			nq++;
		}
		if (rc == 0 && mu_append_query(&u, keys, vals, vlen, nq) != 0)
			rc = -1;
		for (size_t q = 0; q < nq; q++)
			mh_buf_free(&tmp[q]);
	}
	if (rc != 0 || mh_buf_failed(&body)) {
		mh_buf_free(&body);
		mu_free(&u);
		mh_buf_puts(out, "hub injoignable : builder error");
		return -1;
	}
	mcp_resp r;
	mh_buf err;
	mh_buf_init(&err, 0);
	int s = mcp_http_send(h->ctx, post ? "POST" : "GET", &u, h->token, post ? body.data : nullptr, body.len,
			      "RtkcMcp/" MH_VERSION, 30000, &r, &err);
	mh_buf_free(&body);
	mu_free(&u);
	if (s != 0) {
		mh_buf_putf(out, "hub injoignable : %s", err.data ? err.data : "");
		mh_buf_free(&err);
		mcp_resp_free(&r);
		return -1;
	}
	mh_buf_free(&err);
	/* Response::text : UTF-8 « lossy » ; corps illisible → texte vide */
	mh_buf text;
	mh_buf_init(&text, 0);
	if (r.body_ok)
		mh_utf8_lossy(r.body.data ? r.body.data : "", r.body.len, &text);
	int st = r.status;
	mcp_resp_free(&r);
	if (st < 200 || st > 299) {
		const char *reason = mcp_status_reason(st);
		mh_buf_putf(out, "hub : HTTP %d %s ", st, reason ? reason : "<unknown status code>");
		mcp_truncate(text.data ? text.data : "", text.len, 500, out);
		mh_buf_free(&text);
		return -1;
	}
	mh_buf e2;
	mh_buf_init(&e2, 0);
	mj *v = mj_parse(text.data ? text.data : "", text.len, &e2);
	mh_buf_free(&e2);
	if (v) {
		mh_buf pretty;
		mh_buf_init(&pretty, 0);
		mj_write_pretty(v, &pretty);
		mj_free(v);
		mcp_truncate(pretty.data ? pretty.data : "", pretty.len, h->max_chars, out);
		mh_buf_free(&pretty);
	} else
		mcp_truncate(text.data ? text.data : "", text.len, h->max_chars, out);
	mh_buf_free(&text);
	return 0;
}

/* ------------------------------------------------------------------ JSON-RPC */

static mj *reply(const mj *id, mj *result)
{
	mj *o = mj_obj();
	if (!o || !mj_set(o, "jsonrpc", mj_str("2.0")) || !mj_set(o, "id", mj_clone(id)) || !mj_set(o, "result", result)) {
		mj_free(o);
		return nullptr;
	}
	return o;
}

static mj *error(const mj *id, int64_t code, const char *msg, size_t ml)
{
	mj *o = mj_obj(), *e = mj_obj();
	if (!o || !e || !mj_set(e, "code", mj_int(code)) || !mj_set(e, "message", mj_strn(msg, ml)) ||
	    !mj_set(o, "jsonrpc", mj_str("2.0")) || !mj_set(o, "id", mj_clone(id))) {
		mj_free(o);
		mj_free(e);
		return nullptr;
	}
	if (!mj_set(o, "error", e)) {
		mj_free(o);
		return nullptr;
	}
	return o;
}

static mj *text_result(const char *text, size_t n, bool is_error)
{
	mj *r = mj_obj(), *c = mj_arr(), *t = mj_obj();
	if (!r || !c || !t || !mj_set(t, "type", mj_str("text")) || !mj_set(t, "text", mj_strn(text, n)) ||
	    (is_error && !mj_set(r, "isError", mj_bool(true)))) {
		mj_free(r);
		mj_free(c);
		mj_free(t);
		return nullptr;
	}
	if (!mj_push(c, t)) {
		mj_free(r);
		mj_free(c);
		return nullptr;
	}
	if (!mj_set(r, "content", c)) {
		mj_free(r);
		return nullptr;
	}
	return r;
}

static mj *parse_lit(const char *s)
{
	mh_buf e;
	mh_buf_init(&e, 0);
	mj *v = mj_parse(s, strlen(s), &e);
	mh_buf_free(&e);
	return v;
}

mj *mcp_handle(const mcp_hub *hub, const char *hub_err, const mj *msg)
{
	size_t ml = 0;
	const char *method = mj_as_str(mj_get(msg, "method"), &ml);
	if (!method) {
		method = "";
		ml = 0;
	}
	const mj *id = mj_get(msg, "id");
	if (!id)
		return nullptr; /* notification */
	bool is = false;
#define METHOD(m) (ml == strlen(m) && !memcmp(method, m, ml))
	if (METHOD("initialize")) {
		static const char INIT[] =
			"{\"protocolVersion\":\"" PROTOCOL "\",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
			"\"serverInfo\":{\"name\":\"rtkc\",\"version\":\"" MH_VERSION "\"},"
			"\"instructions\":\"Hub RTK Community (réseau de bases GNSS, caster NTRIP, moteur PPP/RTK). Commencer "
			"par `brief`. Les outils lisent ; `propose` dépose une proposition qu'un opérateur humain approuve "
			": aucune action n'est appliquée par l'agent. Ne pas chercher à obtenir des traces de rovers ni des "
			"identifiants.\"}";
		return reply(id, parse_lit(INIT));
	}
	if (METHOD("ping"))
		return reply(id, mj_obj());
	if (METHOD("tools/list")) {
		mj *arr = mj_arr();
		for (size_t i = 0; arr && i < NTOOLS; i++) {
			mj *t = mj_obj();
			if (!t || !mj_set(t, "name", mj_str(MCP_TOOLS[i].name)) ||
			    !mj_set(t, "description", mj_str(MCP_TOOLS[i].description)) ||
			    !mj_set(t, "inputSchema", parse_lit(MCP_TOOLS[i].schema)) || !mj_push(arr, t)) {
				mj_free(arr);
				arr = nullptr;
			}
		}
		mj *r = mj_obj();
		if (!arr || !r || !mj_set(r, "tools", arr)) {
			mj_free(r);
			return nullptr;
		}
		return reply(id, r);
	}
	if (METHOD("tools/call")) {
		const mj *params = mj_get(msg, "params");
		size_t nl = 0;
		const char *name = mj_as_str(mj_get(params, "name"), &nl);
		if (!name) {
			name = "";
			nl = 0;
		}
		const mj *args = mj_get(params, "arguments");
		mj *empty = nullptr;
		if (!args) {
			empty = mj_obj();
			args = empty;
		}
		size_t ti = NTOOLS;
		for (size_t i = 0; i < NTOOLS; i++)
			if (strlen(MCP_TOOLS[i].name) == nl && !memcmp(MCP_TOOLS[i].name, name, nl))
				ti = i;
		mj *res;
		if (ti == NTOOLS) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "outil inconnu : ");
			mh_buf_put(&m, name, nl);
			res = mh_buf_failed(&m) ? nullptr : error(id, -32602, m.data, m.len);
			mh_buf_free(&m);
		} else if (!hub) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_putf(&m, "configuration : %s", hub_err ? hub_err : "");
			res = mh_buf_failed(&m) ? nullptr : reply(id, text_result(m.data, m.len, true));
			mh_buf_free(&m);
		} else {
			mh_buf t;
			mh_buf_init(&t, 0);
			int c = call(hub, ti, args ? args : empty, &t);
			res = mh_buf_failed(&t) ? nullptr : reply(id, text_result(t.data ? t.data : "", t.len, c != 0));
			mh_buf_free(&t);
		}
		mj_free(empty);
		return res;
	}
	(void)is;
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_puts(&m, "méthode inconnue : ");
	mh_buf_put(&m, method, ml);
	mj *res = mh_buf_failed(&m) ? nullptr : error(id, -32601, m.data, m.len);
	mh_buf_free(&m);
	return res;
#undef METHOD
}

void mcp_line(const mcp_hub *hub, const char *hub_err, const char *line, size_t n, mh_buf *out)
{
	size_t st, len;
	mh_trim_unicode(line, n, &st, &len);
	if (!len)
		return;
	mh_buf e;
	mh_buf_init(&e, 0);
	mj *msg = mj_parse(line, n, &e);
	if (!msg) {
		mh_buf m;
		mh_buf_init(&m, 0);
		mh_buf_puts(&m, "JSON invalide : ");
		mh_buf_put(&m, e.data, e.len);
		mj *nul = mj_null();
		mj *r = nul && !mh_buf_failed(&m) ? error(nul, -32700, m.data, m.len) : nullptr;
		if (r) {
			mj_write(r, out);
			mh_buf_putc(out, '\n');
		}
		mj_free(r);
		mj_free(nul);
		mh_buf_free(&m);
		mh_buf_free(&e);
		return;
	}
	mh_buf_free(&e);
	mj *r = mcp_handle(hub, hub_err, msg);
	mj_free(msg);
	if (r) {
		mj_write(r, out);
		mh_buf_putc(out, '\n');
		mj_free(r);
	}
}

void mcp_list_tools(mh_buf *out)
{
	for (size_t i = 0; i < NTOOLS; i++) {
		/* {:<14} : largeur en caractères */
		size_t w = mh_utf8_chars(MCP_TOOLS[i].name, strlen(MCP_TOOLS[i].name));
		mh_buf_puts(out, MCP_TOOLS[i].name);
		for (; w < 14; w++)
			mh_buf_putc(out, ' ');
		mh_buf_putc(out, ' ');
		mh_buf_puts(out, MCP_TOOLS[i].description);
		mh_buf_putc(out, '\n');
	}
}
