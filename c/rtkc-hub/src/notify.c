/*
 * Notifications des alertes (alerts.rs : dispatch, notify_owners, Deliveries). Voir notify.h.
 */
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <inttypes.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "alertes_envois_db.h"
#include "comptes.h"
#include "http.h"
#include "json.h"
#include "log.h"
#include "mail.h"
#include "notify.h"
#include "sql_rust.h"
#include "text.h"

#include "mh_common.h"

#define HTTP_TIMEOUT_S 10

/* ------------------------------------------------------------------ client HTTP */

typedef struct {
	int status;
	struct event_base *base;
	mh_buf *resp;
} answer;

static void on_done(struct evhttp_request *req, void *arg)
{
	answer *a = arg;
	a->status = req ? evhttp_request_get_response_code(req) : 0;
	if (req && a->resp && a->status > 0) {
		struct evbuffer *in = evhttp_request_get_input_buffer(req);
		size_t n = evbuffer_get_length(in);
		unsigned char *p = n ? evbuffer_pullup(in, (ev_ssize_t)n) : nullptr;
		if (n && !p)
			a->resp->failed = true;
		else if (n)
			mh_buf_put(a->resp, p, n);
	}
	event_base_loopexit(a->base, nullptr);
}

/* En-têtes supplémentaires (paires nom, valeur) : 0, ou -1. */
static int add_headers(struct evkeyvalq *h, const char *const *hdrs, size_t nh)
{
	for (size_t i = 0; i < nh; i++)
		if (evhttp_add_header(h, hdrs[2 * i], hdrs[2 * i + 1]))
			return -1;
	return 0;
}

static bool is_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

bool mh_ip_publique(const unsigned char *a, size_t len)
{
	if (len == 4)
		return !mh_is_private_ip(a, 4) && a[0] != 0 && !(a[0] == 100 && (a[1] & 0xc0) == 64) && a[0] < 224;
	if (len != 16)
		return false;
	static const unsigned char Z[12] = {0};
	static const unsigned char NAT64[12] = {0, 0x64, 0xff, 0x9b, 0, 0, 0, 0, 0, 0, 0, 0};
	static const unsigned char MAPPED[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	/* formes qui cachent une IPv4 (::a.b.c.d, ::ffff:a.b.c.d, 64:ff9b::a.b.c.d), « :: » et « ::1 » */
	if (!memcmp(a, Z, 12))
		return (a[12] | a[13] | a[14]) != 0 && mh_ip_publique(a + 12, 4);
	if (!memcmp(a, MAPPED, 12) || !memcmp(a, NAT64, 12))
		return mh_ip_publique(a + 12, 4);
	return !mh_is_private_ip(a, 16) && a[0] != 0xff;
}

/* Résout `host` et rend dans `ip` la première adresse, à condition que TOUTES soient publiques :
 * la connexion se fait ensuite vers cette adresse contrôlée, pas vers une nouvelle résolution du
 * nom (un nom qui change de réponse entre le contrôle et la connexion ne passe pas). */
static bool resoudre_public(const char *host, int port, char *ip, size_t il)
{
	struct addrinfo hints = {0}, *res = nullptr;
	hints.ai_socktype = SOCK_STREAM;
	char ps[8];
	snprintf(ps, sizeof ps, "%d", port);
	if (getaddrinfo(host, ps, &hints, &res) != 0 || !res)
		return false;
	bool ok = true, pris = false;
	for (struct addrinfo *p = res; p && ok; p = p->ai_next) {
		const void *src;
		size_t len;
		if (p->ai_family == AF_INET) {
			src = &((const struct sockaddr_in *)(const void *)p->ai_addr)->sin_addr;
			len = 4;
		} else if (p->ai_family == AF_INET6) {
			src = &((const struct sockaddr_in6 *)(const void *)p->ai_addr)->sin6_addr;
			len = 16;
		} else {
			continue;
		}
		ok = mh_ip_publique(src, len);
		if (ok && !pris)
			pris = inet_ntop(p->ai_family, src, ip, (socklen_t)il) != nullptr;
	}
	freeaddrinfo(res);
	return ok && pris;
}

static int post_vers(const char *url, bool public_seul, const char *const *hdrs, size_t nh, const char *body, size_t n,
		     int timeout_s, size_t max_body, int *status, mh_buf *resp);

int mh_http_post_json(const char *url, const char *body, size_t n, int *status)
{
	return mh_http_post(url, nullptr, 0, body, n, HTTP_TIMEOUT_S, 1 << 20, status, nullptr);
}

int mh_http_post_json_public(const char *url, const char *body, size_t n, int *status)
{
	return post_vers(url, true, nullptr, 0, body, n, HTTP_TIMEOUT_S, 1 << 20, status, nullptr);
}

int mh_http_post(const char *url, const char *const *hdrs, size_t nh, const char *body, size_t n, int timeout_s,
		 size_t max_body, int *status, mh_buf *resp)
{
	return post_vers(url, false, hdrs, nh, body, n, timeout_s, max_body, status, resp);
}

static int post_vers(const char *url, bool public_seul, const char *const *hdrs, size_t nh, const char *body, size_t n,
		     int timeout_s, size_t max_body, int *status, mh_buf *resp)
{
	*status = 0;
	int rc = -1;
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	struct event_base *base = nullptr;
	struct evhttp_connection *cn = nullptr;
	SSL_CTX *ctx = nullptr;
	if (!u)
		return -1;
	const char *scheme = evhttp_uri_get_scheme(u), *host = evhttp_uri_get_host(u);
	bool tls = scheme && !strcmp(scheme, "https");
	if (!scheme || (!tls && strcmp(scheme, "http") != 0) || !host || !*host)
		goto out;
	int port = evhttp_uri_get_port(u);
	if (port < 0)
		port = tls ? 443 : 80;
	if (port == 0 || port > 65535)
		goto out;
	/* Adresse saisie par un utilisateur : jamais vers la machine, le réseau interne ou une
	 * adresse non routable. `cible` est l'adresse contrôlée ; le nom reste pour Host et TLS. */
	char ip[INET6_ADDRSTRLEN];
	const char *cible = host;
	if (public_seul) {
		if (!resoudre_public(host, port, ip, sizeof ip))
			goto out;
		cible = ip;
	}
	base = event_base_new();
	if (!base)
		goto out;
	/* hôte entre crochets (IPv6) : evhttp le rend sans */
	if (tls) {
		ctx = SSL_CTX_new(TLS_client_method());
		if (!ctx || SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) != 1 ||
		    SSL_CTX_set_default_verify_paths(ctx) != 1)
			goto out;
		SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, nullptr);
		SSL *ssl = SSL_new(ctx);
		if (!ssl)
			goto out;
		bool ok;
		if (is_ip(host))
			ok = X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(ssl), host) == 1;
		else
			ok = SSL_set_tlsext_host_name(ssl, host) == 1 && SSL_set1_host(ssl, host) == 1;
		if (!ok) {
			SSL_free(ssl);
			goto out;
		}
		struct bufferevent *bev = bufferevent_openssl_socket_new(base, -1, ssl, BUFFEREVENT_SSL_CONNECTING,
									 BEV_OPT_CLOSE_ON_FREE | BEV_OPT_DEFER_CALLBACKS);
		if (!bev) {
			SSL_free(ssl);
			goto out;
		}
		bufferevent_openssl_set_allow_dirty_shutdown(bev, 1);
		cn = evhttp_connection_base_bufferevent_new(base, nullptr, bev, cible, (uint16_t)port);
	} else {
		cn = evhttp_connection_base_new(base, nullptr, cible, (uint16_t)port);
	}
	if (!cn)
		goto out;
	evhttp_connection_set_timeout(cn, timeout_s);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, (ev_ssize_t)max_body);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	answer a = {0, base, resp};
	struct evhttp_request *req = evhttp_request_new(on_done, &a);
	if (!req)
		goto out;
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	char hostport[300];
	bool dflt = port == (tls ? 443 : 80);
	bool v6 = strchr(host, ':') != nullptr;
	if (dflt)
		snprintf(hostport, sizeof hostport, v6 ? "[%s]" : "%s", host);
	else
		snprintf(hostport, sizeof hostport, v6 ? "[%s]:%d" : "%s:%d", host, port);
	mh_buf uri;
	mh_buf_init(&uri, 64 * 1024);
	const char *path = evhttp_uri_get_path(u), *q = evhttp_uri_get_query(u);
	mh_buf_puts(&uri, path && *path ? path : "/");
	if (q) {
		mh_buf_putc(&uri, '?');
		mh_buf_puts(&uri, q);
	}
	mh_buf_putc(&uri, 0);
	if (mh_buf_failed(&uri) || evhttp_add_header(h, "Host", hostport) ||
	    evhttp_add_header(h, "Content-Type", "application/json") || evhttp_add_header(h, "Accept", "*/*") ||
	    add_headers(h, hdrs, nh) || evbuffer_add(evhttp_request_get_output_buffer(req), body, n)) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, EVHTTP_REQ_POST, uri.data);
	mh_buf_free(&uri);
	if (mk != 0)
		goto out; /* req libérée par libevent */
	/* Durée totale bornée : `timeout_s` ne compte que l'inactivité, et un serveur qui répond
	 * un octet de temps en temps retiendrait sinon l'appelant sans fin. */
	struct timeval total = {2 * (timeout_s > 0 ? timeout_s : HTTP_TIMEOUT_S), 0};
	event_base_loopexit(base, &total);
	event_base_dispatch(base);
	if (a.status <= 0)
		goto out;
	*status = a.status;
	rc = 0;
out:
	if (cn)
		evhttp_connection_free(cn);
	if (base)
		event_base_free(base);
	SSL_CTX_free(ctx);
	/* evhttp_uri_free ne tolère pas un pointeur nul (adresse illisible) : P-05. */
	if (u)
		evhttp_uri_free(u);
	return rc;
}

/* `compte` : l'adresse vient d'un compte (webhook personnel), pas du réglage du serveur. Elle ne
 * peut viser que l'extérieur, sauf si l'exploitant l'a permis (ALERT_WEBHOOK_PRIVE=1, pour un
 * service de son réseau local). */
static bool post_ok(const char *url, json_t *body, bool compte)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	bool ok = false;
	int st = 0;
	const char *prive = getenv("ALERT_WEBHOOK_PRIVE");
	bool filtre = compte && !(prive && !strcmp(prive, "1"));
	if (body && mh_json_dump(body, &b) == 0 && !mh_buf_failed(&b) &&
	    (filtre ? mh_http_post_json_public(url, b.data ? b.data : "", b.len, &st)
		    : mh_http_post_json(url, b.data ? b.data : "", b.len, &st)) == 0)
		ok = st >= 200 && st < 300;
	json_decref(body);
	mh_buf_free(&b);
	return ok;
}

/* ------------------------------------------------------------------ Deliveries */

typedef struct {
	bool owner, resolved;
	int64_t id;
	unsigned mask;
} done_e;

typedef struct {
	int64_t owner;
	uint32_t n;
	int64_t at_ms;
} backoff_e;

static pthread_mutex_t dmu = PTHREAD_MUTEX_INITIALIZER;
static done_e *dv;
static size_t dn, dcap;
static backoff_e *bv;
static size_t bn, bcap;

static done_e *done_find(bool owner, int64_t id, bool resolved)
{
	for (size_t i = 0; i < dn; i++)
		if (dv[i].owner == owner && dv[i].id == id && dv[i].resolved == resolved)
			return &dv[i];
	return nullptr;
}

bool mh_deliv_pending(bool owner, int64_t id, bool resolved, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	done_e *e = done_find(owner, id, resolved);
	bool p = !e || (e->mask & ch) == 0;
	pthread_mutex_unlock(&dmu);
	return p;
}

void mh_deliv_sent(bool owner, int64_t id, bool resolved, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	if (dn > 10000)
		dn = 0;
	done_e *e = done_find(owner, id, resolved);
	if (!e) {
		if (dn == dcap) {
			size_t cap = dcap ? dcap * 2 : 16;
			done_e *nv = realloc(dv, cap * sizeof *nv);
			if (!nv) {
				pthread_mutex_unlock(&dmu);
				return;
			}
			dv = nv;
			dcap = cap;
		}
		e = &dv[dn++];
		*e = (done_e){owner, resolved, id, 0};
	}
	e->mask |= ch;
	pthread_mutex_unlock(&dmu);
}

void mh_deliv_forget(bool owner, int64_t id, bool resolved)
{
	pthread_mutex_lock(&dmu);
	done_e *e = done_find(owner, id, resolved);
	if (e)
		*e = dv[--dn];
	pthread_mutex_unlock(&dmu);
}

static backoff_e *bo_find(int64_t owner)
{
	for (size_t i = 0; i < bn; i++)
		if (bv[i].owner == owner)
			return &bv[i];
	return nullptr;
}

void mh_deliv_failed(int64_t owner, int64_t now_ms)
{
	pthread_mutex_lock(&dmu);
	backoff_e *e = bo_find(owner);
	uint32_t n = e ? e->n : 0;
	uint64_t wait = 10u * (1u << (n < 6 ? n : 6));
	if (wait > 600)
		wait = 600;
	if (!e) {
		if (bn == bcap) {
			size_t cap = bcap ? bcap * 2 : 8;
			backoff_e *nv = realloc(bv, cap * sizeof *nv);
			if (!nv) {
				pthread_mutex_unlock(&dmu);
				return;
			}
			bv = nv;
			bcap = cap;
		}
		e = &bv[bn++];
		e->owner = owner;
	}
	e->n = n == UINT32_MAX ? n : n + 1;
	e->at_ms = now_ms + (int64_t)wait * 1000;
	pthread_mutex_unlock(&dmu);
}

void mh_deliv_delivered(int64_t owner)
{
	pthread_mutex_lock(&dmu);
	backoff_e *e = bo_find(owner);
	if (e)
		*e = bv[--bn];
	pthread_mutex_unlock(&dmu);
}

size_t mh_deliv_waiting(int64_t now_ms, int64_t *out, size_t max)
{
	size_t k = 0;
	pthread_mutex_lock(&dmu);
	for (size_t i = 0; i < bn && k < max; i++)
		if (bv[i].at_ms > now_ms)
			out[k++] = bv[i].owner;
	pthread_mutex_unlock(&dmu);
	return k;
}

void mh_deliv_reset(void)
{
	pthread_mutex_lock(&dmu);
	free(dv);
	free(bv);
	dv = nullptr;
	bv = nullptr;
	dn = dcap = bn = bcap = 0;
	pthread_mutex_unlock(&dmu);
}

/* ------------------------------------------------------------------ dispatch */

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int dberr(PGresult *r, char *err, size_t el)
{
	snprintf(err, el, "%s", r ? PQresultErrorMessage(r) : "base injoignable");
	PQclear(r);
	return -1;
}

/* !s.trim().is_empty() */
static bool not_blank(const char *s)
{
	size_t a, n;
	mh_trim_unicode(s, strlen(s), &a, &n);
	return n > 0;
}

static const char *icon(bool resolved, const char *level)
{
	return resolved ? "✅" : !strcmp(level, "critical") ? "🔴" : "🟠";
}

static json_t *opt_str(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? json_null() : json_string(PQgetvalue(r, i, c));
}

static int notify_owners(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	bool mail_ok = cfg->smtp_url && cfg->smtp_from;
	int64_t waiting[512];
	size_t nw = mh_deliv_waiting(mono_ms(), waiting, sizeof waiting / sizeof waiting[0]);
	mh_buf arr;
	mh_buf_init(&arr, 0);
	mh_pg_i64_array(waiting, nw, &arr);
	mh_buf_putc(&arr, 0);
	if (mh_buf_failed(&arr)) {
		mh_buf_free(&arr);
		snprintf(err, el, "mémoire");
		return -1;
	}
	const char *v[2] = {mail_ok ? "t" : "f", arr.data};
	static const unsigned T[2] = {16, MH_OID_INT8_ARRAY};
	PGresult *r = mh_qt(db,
			    "SELECT a.id, u.id AS owner_id, a.level, a.mountpoint, a.message, (a.resolved_at IS NOT NULL) AS resolved, u.telegram_chat_id, u.webhook_url, u.email\n"
			    "           FROM alerts a JOIN bases b ON b.mountpoint = a.mountpoint JOIN users u ON u.id = b.owner_id\n"
			    "          WHERE a.owner_notified_at IS NULL AND a.level <> 'info'\n"
			    "            AND a.source IN ('surveillance', 'base', 'ppp', 'qc')\n"
			    "            AND (u.telegram_chat_id IS NOT NULL OR u.webhook_url IS NOT NULL OR (u.email IS NOT NULL AND $1))\n"
			    "            AND (SELECT notify_owner FROM watch_config WHERE id = 1)\n"
			    "            AND NOT (u.id = ANY($2))\n"
			    "          ORDER BY a.id LIMIT 50",
			    2, v, nullptr, T);
	mh_buf_free(&arr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	int64_t failing[64];
	size_t nf = 0;
	int rc = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t id = mh_db_i64(r, i, 0), owner = mh_db_i64(r, i, 1);
		bool skip = false;
		for (size_t k = 0; k < nf; k++)
			skip |= failing[k] == owner;
		if (skip)
			continue;
		const char *level = PQgetvalue(r, i, 2), *message = PQgetvalue(r, i, 4);
		bool has_mp = !PQgetisnull(r, i, 3);
		const char *mp = has_mp ? PQgetvalue(r, i, 3) : "?";
		bool resolved = mh_db_bool(r, i, 5);
		const char *chat = PQgetisnull(r, i, 6) ? nullptr : PQgetvalue(r, i, 6);
		const char *hook = PQgetisnull(r, i, 7) ? nullptr : PQgetvalue(r, i, 7);
		const char *email = PQgetisnull(r, i, 8) ? nullptr : PQgetvalue(r, i, 8);
		mh_buf text;
		mh_buf_init(&text, 0);
		mh_buf_putf(&text, "%s Votre base %s — %s%s", icon(resolved, level), mp, resolved ? "résolu — " : "",
			    message);
		mh_buf_putc(&text, 0);
		if (mh_buf_failed(&text)) {
			mh_buf_free(&text);
			continue;
		}
		bool ok = true;
		if (hook && not_blank(hook) && mh_deliv_pending(true, id, resolved, MH_CH_WEBHOOK)) {
			json_t *b = json_pack("{s:s, s:s, s:o, s:b, s:s}", "text", text.data, "level", level, "mountpoint",
					      opt_str(r, i, 3), "resolved", resolved, "message", message);
			bool envoye = post_ok(hook, b, true);
			mh_db_envoi_noter(db, id, MH_ENVOI_WEBHOOK, true, resolved, envoye);
			if (envoye)
				mh_deliv_sent(true, id, resolved, MH_CH_WEBHOOK);
			else
				ok = false;
		}
		if (cfg->telegram_token && chat && not_blank(chat) && mh_deliv_pending(true, id, resolved, MH_CH_TELEGRAM)) {
			mh_buf url;
			mh_buf_init(&url, 0);
			mh_buf_putf(&url, "https://api.telegram.org/bot%s/sendMessage", cfg->telegram_token);
			mh_buf_putc(&url, 0);
			json_t *b = json_pack("{s:s, s:s}", "chat_id", chat, "text", text.data);
			bool envoye = !mh_buf_failed(&url) && post_ok(url.data, b, false);
			mh_db_envoi_noter(db, id, MH_ENVOI_TELEGRAM, true, resolved, envoye);
			if (envoye)
				mh_deliv_sent(true, id, resolved, MH_CH_TELEGRAM);
			else
				ok = false;
			if (url.data)
				mh_wipe(url.data, url.len);
			mh_buf_free(&url);
		}
		if (email && strchr(email, '@') && mail_ok && mh_deliv_pending(true, id, resolved, MH_CH_MAIL)) {
			mh_buf subj, body;
			mh_buf_init(&subj, 0);
			mh_buf_init(&body, 0);
			mh_buf_putf(&subj, "[Hub de RTK Community] base %s : %s", mp,
				    resolved ? "résolu" : !strcmp(level, "critical") ? "alerte critique" : "avertissement");
			mh_buf_putc(&subj, 0);
			mh_buf_putf(&body,
				    "%s\n\nCe message vous est envoyé parce que vous êtes propriétaire de cette base dans le Hub de RTK Community.\nDétail et historique : %s\n",
				    text.data, cfg->public_url ? cfg->public_url : "(adresse du hub)");
			mh_buf_putc(&body, 0);
			bool envoye = !mh_buf_failed(&subj) && !mh_buf_failed(&body) &&
				      mh_mail_send(cfg, email, subj.data, body.data) >= 0;
			mh_db_envoi_noter(db, id, MH_ENVOI_COURRIEL, true, resolved, envoye);
			if (envoye)
				mh_deliv_sent(true, id, resolved, MH_CH_MAIL);
			else {
				mh_warn("courriel au propriétaire de %s : échec de l'envoi", mp);
				ok = false;
			}
			mh_buf_free(&subj);
			mh_buf_free(&body);
		}
		mh_buf_free(&text);
		if (!ok) {
			mh_warn("notification au propriétaire de %s non délivrée (nouvel essai plus tard, les autres "
				"propriétaires ne sont pas retardés)",
				mp);
			if (nf < sizeof failing / sizeof failing[0])
				failing[nf++] = owner;
			mh_deliv_failed(owner, mono_ms());
			continue;
		}
		char ids[32];
		snprintf(ids, sizeof ids, "%" PRId64, id);
		const char *vi[1] = {ids};
		PGresult *u = mh_q(db, "UPDATE alerts SET owner_notified_at = now() WHERE id = $1", 1, vi, nullptr);
		if (!mh_db_ok(u)) {
			rc = dberr(u, err, el);
			break;
		}
		PQclear(u);
		mh_deliv_forget(true, id, resolved);
		mh_deliv_delivered(owner);
	}
	PQclear(r);
	return rc;
}

static int exec0(mh_db *db, PGresult *r, char *err, size_t el)
{
	(void)db;
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	PQclear(r);
	return 0;
}

int mh_alerts_dispatch(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	if (notify_owners(db, cfg, err, el) != 0)
		return -1;
	if (!cfg->webhook_url && !cfg->telegram_token) {
		if (exec0(db, mh_q(db, "UPDATE alerts SET notified_at = now() WHERE notified_at IS NULL", 0, nullptr, nullptr),
			  err, el) != 0)
			return -1;
		return exec0(db,
			     mh_q(db,
				  "UPDATE alerts SET resolve_notified_at = now() WHERE resolved_at IS NOT NULL AND resolve_notified_at IS NULL",
				  0, nullptr, nullptr),
			     err, el);
	}
	PGresult *r = mh_q(db,
			   "SELECT id, level, source, mountpoint, message, false AS resolved FROM alerts\n"
			   "           WHERE notified_at IS NULL AND level <> 'info'\n"
			   "         UNION ALL\n"
			   "         SELECT id, level, source, mountpoint, message, true AS resolved FROM alerts\n"
			   "           WHERE resolved_at IS NOT NULL AND notified_at IS NOT NULL AND resolve_notified_at IS NULL AND level <> 'info'\n"
			   "         ORDER BY id LIMIT 50",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t id = mh_db_i64(r, i, 0);
		const char *level = PQgetvalue(r, i, 1), *source = PQgetvalue(r, i, 2), *message = PQgetvalue(r, i, 4);
		bool resolved = mh_db_bool(r, i, 5);
		mh_buf text;
		mh_buf_init(&text, 0);
		mh_buf_putf(&text, "%s Hub de RTK Community — %s", icon(resolved, level), source);
		if (!PQgetisnull(r, i, 3))
			mh_buf_putf(&text, " [%s]", PQgetvalue(r, i, 3));
		mh_buf_putf(&text, " : %s%s", resolved ? "résolu — " : "", message);
		mh_buf_putc(&text, 0);
		if (mh_buf_failed(&text)) {
			mh_buf_free(&text);
			break;
		}
		bool ok = true;
		if (cfg->webhook_url && mh_deliv_pending(false, id, resolved, MH_CH_WEBHOOK)) {
			json_t *b = json_pack("{s:s, s:s, s:s, s:o, s:b, s:s}", "text", text.data, "level", level, "source",
					      source, "mountpoint", opt_str(r, i, 3), "resolved", resolved, "message",
					      message);
			bool envoye = post_ok(cfg->webhook_url, b, false);
			mh_db_envoi_noter(db, id, MH_ENVOI_WEBHOOK, false, resolved, envoye);
			if (envoye)
				mh_deliv_sent(false, id, resolved, MH_CH_WEBHOOK);
			else
				ok = false;
		}
		if (cfg->telegram_token && mh_deliv_pending(false, id, resolved, MH_CH_TELEGRAM) && cfg->telegram_chat_id) {
			mh_buf url;
			mh_buf_init(&url, 0);
			mh_buf_putf(&url, "https://api.telegram.org/bot%s/sendMessage", cfg->telegram_token);
			mh_buf_putc(&url, 0);
			json_t *b = json_pack("{s:s, s:s}", "chat_id", cfg->telegram_chat_id, "text", text.data);
			bool envoye = !mh_buf_failed(&url) && post_ok(url.data, b, false);
			mh_db_envoi_noter(db, id, MH_ENVOI_TELEGRAM, false, resolved, envoye);
			if (envoye)
				mh_deliv_sent(false, id, resolved, MH_CH_TELEGRAM);
			else
				ok = false;
			if (url.data)
				mh_wipe(url.data, url.len);
			mh_buf_free(&url);
		}
		mh_buf_free(&text);
		if (!ok) {
			mh_warn("notification d'alerte non délivrée (nouvel essai au prochain cycle)");
			break;
		}
		mh_deliv_forget(false, id, resolved);
		char ids[32];
		snprintf(ids, sizeof ids, "%" PRId64, id);
		const char *vi[1] = {ids};
		PGresult *u = resolved ? mh_q(db, SQL_ALERT_NOTIFIED_RESOLVE, 1, vi, nullptr)
				       : mh_q(db, SQL_ALERT_NOTIFIED, 1, vi, nullptr);
		if (!mh_db_ok(u)) {
			PQclear(r);
			return dberr(u, err, el);
		}
		PQclear(u);
	}
	PQclear(r);
	if (exec0(db,
		  mh_q(db, "UPDATE alerts SET notified_at = now() WHERE notified_at IS NULL AND level = 'info'", 0, nullptr,
		       nullptr),
		  err, el) != 0)
		return -1;
	return exec0(db,
		     mh_q(db,
			  "UPDATE alerts SET resolve_notified_at = now() WHERE resolved_at IS NOT NULL AND resolve_notified_at IS NULL AND level = 'info'",
			  0, nullptr, nullptr),
		     err, el);
}
