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

/* Tampon de sortie de la connexion : `arg` (bool) devient vrai dès qu'un octet de la demande est écrit. La
 * demande n'y entre qu'une fois la connexion (et TLS) établie. */
static void on_sortie(struct evbuffer *b, const struct evbuffer_cb_info *i, void *arg)
{
	(void)b;
	if (i->n_deleted > 0)
		*(bool *)arg = true;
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

/* Résout `host` et rend dans `ip` la première adresse, à condition que `filtre` les accepte TOUTES :
 * la connexion se fait ensuite vers cette adresse contrôlée, pas vers une nouvelle résolution du
 * nom (un nom qui change de réponse entre le contrôle et la connexion ne passe pas). */
static mh_http_issue resoudre_filtre(const mh_http_demande *d, const char *host, int port, char *ip, size_t il)
{
	struct addrinfo hints = {0}, *res = nullptr;
	hints.ai_socktype = SOCK_STREAM;
	char ps[8];
	snprintf(ps, sizeof ps, "%d", port);
	if (getaddrinfo(host, ps, &hints, &res) != 0 || !res)
		return MH_HTTP_NOM_INCONNU;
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
		ok = d->filtre(src, len, d->arg);
		if (ok && !pris)
			pris = inet_ntop(p->ai_family, src, ip, (socklen_t)il) != nullptr;
	}
	freeaddrinfo(res);
	return !ok ? MH_HTTP_IP_REFUSEE : pris ? MH_HTTP_REPONSE : MH_HTTP_NOM_INCONNU;
}

static bool filtre_public(const unsigned char *ip, size_t len, void *arg)
{
	(void)arg;
	return mh_ip_publique(ip, len);
}

int mh_http_post_json(const char *url, const char *body, size_t n, int *status)
{
	return mh_http_post(url, nullptr, 0, body, n, HTTP_TIMEOUT_S, 1 << 20, status, nullptr);
}

int mh_http_post_json_public(const char *url, const char *body, size_t n, int *status)
{
	mh_http_demande d = {.url = url, .filtre = filtre_public, .body = body, .n = n, .timeout_s = HTTP_TIMEOUT_S,
			     .max_body = 1 << 20};
	return mh_http_demander(&d, status, nullptr) == MH_HTTP_REPONSE ? 0 : -1;
}

int mh_http_post(const char *url, const char *const *hdrs, size_t nh, const char *body, size_t n, int timeout_s,
		 size_t max_body, int *status, mh_buf *resp)
{
	mh_http_demande d = {.url = url, .hdrs = hdrs, .nh = nh, .body = body, .n = n, .timeout_s = timeout_s,
			     .max_body = max_body};
	return mh_http_demander(&d, status, resp) == MH_HTTP_REPONSE ? 0 : -1;
}

mh_http_issue mh_http_demander(const mh_http_demande *d, int *status, mh_buf *resp)
{
	*status = 0;
	mh_http_issue rc = MH_HTTP_PANNE;
	int timeout_s = d->timeout_s;
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(d->url, 0);
	struct event_base *base = nullptr;
	struct evhttp_connection *cn = nullptr;
	SSL_CTX *ctx = nullptr;
	if (!u)
		return MH_HTTP_PANNE;
	const char *scheme = evhttp_uri_get_scheme(u), *host = evhttp_uri_get_host(u);
	bool tls = scheme && !strcmp(scheme, "https");
	if (!scheme || (!tls && strcmp(scheme, "http") != 0) || !host || !*host)
		goto out;
	int port = evhttp_uri_get_port(u);
	if (port < 0)
		port = tls ? 443 : 80;
	if (port == 0 || port > 65535)
		goto out;
	/* Adresse saisie par un utilisateur : `cible` est l'adresse contrôlée ; le nom reste pour Host
	 * et TLS. */
	char ip[INET6_ADDRSTRLEN];
	const char *cible = host;
	if (d->filtre) {
		mh_http_issue i = resoudre_filtre(d, host, port, ip, sizeof ip);
		if (i != MH_HTTP_REPONSE) {
			rc = i;
			goto out;
		}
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
	evhttp_connection_set_max_body_size(cn, (ev_ssize_t)d->max_body);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	answer a = {0, base, resp};
	bool partie = false;
	if (!evbuffer_add_cb(bufferevent_get_output(evhttp_connection_get_bufferevent(cn)), on_sortie, &partie))
		goto out;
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
	    (!d->get && evhttp_add_header(h, "Content-Type", "application/json")) ||
	    evhttp_add_header(h, "Accept", "*/*") || add_headers(h, d->hdrs, d->nh) ||
	    (!d->get && evbuffer_add(evhttp_request_get_output_buffer(req), d->body, d->n))) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, d->get ? EVHTTP_REQ_GET : EVHTTP_REQ_POST, uri.data);
	mh_buf_free(&uri);
	if (mk != 0)
		goto out; /* req libérée par libevent */
	/* Durée totale bornée : `timeout_s` ne compte que l'inactivité, et un serveur qui répond
	 * un octet de temps en temps retiendrait sinon l'appelant sans fin. */
	struct timeval total = {2 * (timeout_s > 0 ? timeout_s : HTTP_TIMEOUT_S), 0};
	event_base_loopexit(base, &total);
	event_base_dispatch(base);
	if (a.status <= 0) {
		rc = partie ? MH_HTTP_SANS_REPONSE : MH_HTTP_PANNE;
		goto out;
	}
	*status = a.status;
	rc = MH_HTTP_REPONSE;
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

/* Issue d'un envoi : accepté, refusé (le service a répondu autre chose que 2xx : c'est peut-être cette
 * alerte-là qu'il n'aime pas), ou aucune réponse (c'est le canal qui est en panne). */
/* Partiel (courriel à plusieurs) : le canal marche, un destinataire manque ; les alertes suivantes partent. */
typedef enum { ENVOI_OK, ENVOI_REFUS, ENVOI_PANNE, ENVOI_REPORTE, ENVOI_PARTIEL } envoi_t;

/* `compte` : l'adresse vient d'un compte (webhook personnel), pas du réglage du serveur. Elle ne
 * peut viser que l'extérieur, sauf si l'exploitant l'a permis (ALERT_WEBHOOK_PRIVE=1, pour un
 * service de son réseau local). */
static envoi_t poster(const char *url, json_t *body, bool compte)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	envoi_t e = ENVOI_PANNE;
	int st = 0;
	const char *prive = getenv("ALERT_WEBHOOK_PRIVE");
	bool filtre = compte && !(prive && !strcmp(prive, "1"));
	if (body && mh_json_dump(body, &b) == 0 && !mh_buf_failed(&b) &&
	    (filtre ? mh_http_post_json_public(url, b.data ? b.data : "", b.len, &st)
		    : mh_http_post_json(url, b.data ? b.data : "", b.len, &st)) == 0)
		e = st >= 200 && st < 300 ? ENVOI_OK : ENVOI_REFUS;
	json_decref(body);
	mh_buf_free(&b);
	return e;
}

/* ------------------------------------------------------------------ Deliveries */

typedef struct {
	int64_t owner; /* compte ; 0 : réseau */
	bool resolved;
	int64_t id;
	unsigned mask;
} done_e;

typedef struct {
	int64_t owner;
	unsigned ch;
	uint32_t n;
	int64_t at_ms;
} backoff_e;

static pthread_mutex_t dmu = PTHREAD_MUTEX_INITIALIZER;
static done_e *dv;
static size_t dn, dcap;
static backoff_e *bv;
static size_t bn, bcap;
/* Alertes refusées par un canal qui répond, de la plus ancienne à la plus récente. */
typedef struct {
	bool owner;
	unsigned ch;
	int64_t id, at_ms;
} refus_e;
static refus_e rv[MH_DELIV_REFUS_MAX];
static size_t rn;
/* Boucle de notification (un seul fil). Par destinataire (0 : réseau, 1 : propriétaires) et par
 * canal : `en_echec`, dernier passage raté ou trop lent, le canal passe après les autres ;
 * `a_jour`, vrai quand l'arriéré du canal est résorbé (faux au démarrage et après un échec). */
enum { N_CANAUX = 3 };
static bool en_echec[2][N_CANAUX], a_jour[N_CANAUX];

static done_e *done_find(int64_t owner, int64_t id, bool resolved)
{
	for (size_t i = 0; i < dn; i++)
		if (dv[i].owner == owner && dv[i].id == id && dv[i].resolved == resolved)
			return &dv[i];
	return nullptr;
}

bool mh_deliv_pending(int64_t owner, int64_t id, bool resolved, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	done_e *e = done_find(owner, id, resolved);
	bool p = !e || (e->mask & ch) == 0;
	pthread_mutex_unlock(&dmu);
	return p;
}

void mh_deliv_sent(int64_t owner, int64_t id, bool resolved, unsigned ch)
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

void mh_deliv_forget(int64_t owner, int64_t id, bool resolved, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	done_e *e = done_find(owner, id, resolved);
	if (e && (e->mask &= ~ch) == 0)
		*e = dv[--dn];
	pthread_mutex_unlock(&dmu);
}

static void refus_oter(size_t i)
{
	memmove(rv + i, rv + i + 1, (rn - i - 1) * sizeof *rv);
	rn--;
}

void mh_deliv_accepted(bool owner, int64_t id, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	for (size_t i = 0; i < rn; i++)
		if (rv[i].owner == owner && rv[i].ch == ch && rv[i].id == id) {
			refus_oter(i);
			break;
		}
	pthread_mutex_unlock(&dmu);
}

void mh_deliv_refused(bool owner, int64_t id, unsigned ch, int64_t now_ms)
{
	mh_deliv_accepted(owner, id, ch);
	pthread_mutex_lock(&dmu);
	if (rn == MH_DELIV_REFUS_MAX)
		refus_oter(0);
	rv[rn++] = (refus_e){owner, ch, id, now_ms};
	pthread_mutex_unlock(&dmu);
}

size_t mh_deliv_refusals(int64_t now_ms, bool owner, unsigned ch, int64_t *out, size_t max)
{
	size_t k = 0;
	pthread_mutex_lock(&dmu);
	while (rn && rv[0].at_ms + MH_DELIV_REFUS_MS <= now_ms)
		refus_oter(0);
	for (size_t i = 0; i < rn && k < max; i++)
		if (rv[i].owner == owner && rv[i].ch == ch)
			out[k++] = rv[i].id;
	pthread_mutex_unlock(&dmu);
	return k;
}

static backoff_e *bo_find(int64_t owner, unsigned ch)
{
	for (size_t i = 0; i < bn; i++)
		if (bv[i].owner == owner && bv[i].ch == ch)
			return &bv[i];
	return nullptr;
}

void mh_deliv_failed(int64_t owner, unsigned ch, int64_t now_ms)
{
	pthread_mutex_lock(&dmu);
	backoff_e *e = bo_find(owner, ch);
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
		e->ch = ch;
	}
	e->n = n == UINT32_MAX ? n : n + 1;
	e->at_ms = now_ms + (int64_t)wait * 1000;
	pthread_mutex_unlock(&dmu);
}

void mh_deliv_delivered(int64_t owner, unsigned ch)
{
	pthread_mutex_lock(&dmu);
	backoff_e *e = bo_find(owner, ch);
	if (e)
		*e = bv[--bn];
	pthread_mutex_unlock(&dmu);
}

size_t mh_deliv_waiting(int64_t now_ms, unsigned ch, int64_t *out, size_t max)
{
	size_t k = 0;
	pthread_mutex_lock(&dmu);
	for (size_t i = 0; i < bn && k < max; i++)
		if (bv[i].ch == ch && bv[i].at_ms > now_ms)
			out[k++] = bv[i].owner;
	pthread_mutex_unlock(&dmu);
	return k;
}

/* Rendues à l'envoi ordinaire : elles ne sont plus regroupées. Un seul fil appelle mh_alerts_dispatch. */
static int64_t rendues[1024];
static size_t nrendues, irendues;

void mh_deliv_reset(void)
{
	pthread_mutex_lock(&dmu);
	free(dv);
	free(bv);
	dv = nullptr;
	bv = nullptr;
	nrendues = irendues = 0;
	dn = dcap = bn = bcap = rn = 0;
	memset(en_echec, 0, sizeof en_echec);
	memset(a_jour, 0, sizeof a_jour);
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

/* Alertes servies sur un canal et pas encore sur tous : une ligne de `settings`, un objet JSON dont
 * chaque clé est « canal:r:o|f:id:niveau » (réseau, ouverture ou fin) ou « canal:p:o:id:niveau:compte »
 * (propriétaire : une base qui change de mains prévient le nouveau). Le niveau en
 * fait partie : une alerte relevée à un niveau plus grave repart sur tous les canaux ; baissée, elle ne
 * repart pas : une marque vaut pour son niveau et les niveaux moins graves. La ligne n'existe que le
 * temps utile. */
#define CLE_SERVIS "alertes:canaux_servis"
#define SERVI_(CANAL, DEBUT, FIN)                                                                  \
	"COALESCE((SELECT value FROM settings WHERE key = '" CLE_SERVIS "') ?| ARRAY[" CANAL " || '" DEBUT \
	"' || a.id || ':' || a.level" FIN ", " CANAL " || '" DEBUT "' || a.id || ':critical'" FIN "], false)"
#define SERVI(CANAL, QUI, ETAT) SERVI_(CANAL, ":" QUI ":" ETAT ":", "")
/* Au propriétaire « u » de la base de l'alerte. */
#define SERVI_P(CANAL) SERVI_(CANAL, ":p:o:", " || ':' || u.id")
#define RANG(NIVEAU) "CASE " NIVEAU " WHEN 'critical' THEN 3 WHEN 'warning' THEN 2 ELSE 1 END"

/* Arriéré : ce qui attend depuis plus de 2 min (12 tours). */
#define ANCIEN "depuis < now() - interval '2 minutes'"
/* Ordre d'un canal : les alertes qu'il a refusées en dernier ; dans l'arriéré, ce qui est encore
 * ouvert puis critique d'abord. */
#define ORDRE "refus IS NOT NULL, refus, ancien AND fini, ancien AND level <> 'critical', id"

enum {
	PAR_TOUR = 50,		 /* envois lus par tour et par canal */
	ARRIERE_PAR_TOUR = 3,	 /* messages d'arriéré par tour : 18 par minute au plus (loop_notify) */
	BUDGET_CANAL_MS = 10000, /* au-delà, le canal reprend au tour suivant */
};

static const struct {
	unsigned bit;
	mh_envoi_canal canal;
} CANAUX[N_CANAUX] = {{MH_CH_WEBHOOK, MH_ENVOI_WEBHOOK},
		      {MH_CH_TELEGRAM, MH_ENVOI_TELEGRAM},
		      {MH_CH_MAIL, MH_ENVOI_COURRIEL}};

static unsigned canal_bit(mh_envoi_canal canal)
{
	return canal == MH_ENVOI_WEBHOOK ? MH_CH_WEBHOOK : canal == MH_ENVOI_TELEGRAM ? MH_CH_TELEGRAM : MH_CH_MAIL;
}

static int exec0(PGresult *r, char *err, size_t el)
{
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	PQclear(r);
	return 0;
}

static envoi_t telegram(const mh_config *cfg, const char *chat, const char *text)
{
	mh_buf url;
	mh_buf_init(&url, 0);
	mh_buf_putf(&url, "https://api.telegram.org/bot%s/sendMessage", cfg->telegram_token);
	mh_buf_putc(&url, 0);
	envoi_t e = mh_buf_failed(&url) ? ENVOI_PANNE
					: poster(url.data, json_pack("{s:s, s:s}", "chat_id", chat, "text", text), false);
	if (url.data)
		mh_wipe(url.data, url.len);
	mh_buf_free(&url);
	return e;
}

/* Une alerte à servir sur un canal. */
typedef struct {
	int64_t proprietaire; /* son compte ; 0 : réseau */
	int64_t id;
	const char *level;
	bool resolved;
} envoi_ref;

static int noter_cle(mh_db *db, const char *cle, char *err, size_t el)
{
	const char *v[1] = {cle};
	if (exec0(mh_q(db,
			  "INSERT INTO settings (key, value, updated_at)"
			  " VALUES ('" CLE_SERVIS "', jsonb_build_object($1::text, true), now())"
			  " ON CONFLICT (key) DO UPDATE SET updated_at = now(), value ="
			  " CASE WHEN jsonb_typeof(settings.value) = 'object' THEN settings.value ELSE '{}'::jsonb END"
			  " || EXCLUDED.value",
			  1, v, nullptr),
		  err, el) != 0)
		return -1;
	return 0;
}

/* Inscrit « servie sur ce canal » en base ; 0, ou -1 (err) : l'envoi reste alors en mémoire. */
static int inscrire(mh_db *db, const envoi_ref *a, mh_envoi_canal canal, char *err, size_t el)
{
	char cle[128];
	if (a->proprietaire)
		snprintf(cle, sizeof cle, "%s:p:o:%" PRId64 ":%s:%" PRId64, mh_envoi_canal_nom(canal), a->id, a->level,
			 a->proprietaire);
	else
		snprintf(cle, sizeof cle, "%s:r:%s:%" PRId64 ":%s", mh_envoi_canal_nom(canal), a->resolved ? "f" : "o", a->id,
			 a->level);
	if (noter_cle(db, cle, err, el) != 0)
		return -1;
	mh_deliv_forget(a->proprietaire, a->id, a->resolved, canal_bit(canal));
	if (a->proprietaire) /* partie avant la fin de l'alerte, inscrite après */
		mh_deliv_forget(a->proprietaire, a->id, !a->resolved, canal_bit(canal));
	return 0;
}

/* Suites d'un envoi : historique, mémoire, inscription en base. 0, ou -1 (err). */
static int suites(mh_db *db, const envoi_ref *a, size_t c, envoi_t e, char *err, size_t el)
{
	unsigned bit = CANAUX[c].bit;
	mh_db_envoi_noter(db, a->id, CANAUX[c].canal, a->proprietaire != 0, a->resolved, e == ENVOI_OK);
	if (e == ENVOI_REFUS || e == ENVOI_PARTIEL)
		mh_deliv_refused(a->proprietaire != 0, a->id, bit, mono_ms());
	if (e != ENVOI_OK)
		return 0;
	mh_deliv_accepted(a->proprietaire != 0, a->id, bit);
	if (inscrire(db, a, CANAUX[c].canal, err, el) != 0) {
		mh_deliv_sent(a->proprietaire, a->id, a->resolved, bit);
		return -1;
	}
	return 0;
}

static int tableau(const int64_t *v, size_t n, mh_buf *arr, char *err, size_t el)
{
	mh_buf_init(arr, 0);
	mh_pg_i64_array(v, n, arr);
	mh_buf_putc(arr, 0);
	if (!mh_buf_failed(arr))
		return 0;
	mh_buf_free(arr);
	snprintf(err, el, "mémoire");
	return -1;
}

/* Silence d'une base, vu par le caster, par le contrôle qualité ou par la surveillance (après 10 min). Ces
 * alertes sont regroupées quand elles sont nombreuses (regrouper) : aucune ne part dans ses 20 premières
 * secondes, le temps de voir si elle est seule. */
#define SILENCE(T) "(" T ".key LIKE 'base:silent:%' OR " T ".key LIKE 'qc:unreachable:%' OR " T ".key LIKE 'watch:silent:%')"
#define ATTENTE_GROUPE "interval '20 seconds'"
/* Autres effets d'un caster arrêté (retenir_doublons). « caster:down » s'ouvre en 10 s, ou en 30 s s'il est
 * figé : les constats du même arrêt attendent une minute. */
#define CONSTAT_CASTER "a.key IN ('host:container:caster', 'fleet:hub.silent', 'fleet:flux.caster')"
#define RECENTE "((a.resolved_at IS NULL AND " SILENCE("a") " AND a.opened_at > now() - " ATTENTE_GROUPE ")" \
	" OR (" CONSTAT_CASTER " AND a.opened_at > now() - interval '1 minute'))"

/* ---- réseau (administrateur) */

/* Le résumé des bases muettes change dans la page Alertes ; le message envoyé et sa fin gardent le nombre
 * annoncé. */
#define ANNONCE "CASE WHEN a.key = 'bases:silence' THEN a.data->>'annonce' END"

/* Les ouvertures déjà traitées directement par poller_relance.c et comptes.c ne
 * doivent pas partir deux fois. Les alertes de démarrage passent par le circuit normal. */
#define COURRIEL_IMMEDIAT "(a.key = 'hub:poller' OR (a.source = 'securite' AND a.key LIKE 'securite:%'" \
			  " AND a.key NOT LIKE 'securite:demarrage:%'))"

/* Pour l’arrêt du collecteur, le courriel immédiat n’est envoyé qu’à
 * l’ouverture. Le retour reste signalé aux autres canaux. */
#define FIN_SANS_COURRIEL "(a.key = 'hub:poller')"

/* Pour un envoi partiel, conserver uniquement les numéros de compte servis. Une reprise
 * relit les destinataires actifs. Le même budget de temps vaut pour tout le canal. */
static envoi_t courriel_reseau(mh_db *db, const mh_config *cfg, const envoi_ref *a, const char *texte,
			       int64_t debut, int *reste)
{
	char prefixe[96];
	snprintf(prefixe, sizeof prefixe, "email:a:%s:%" PRId64 ":%s:", a->resolved ? "f" : "o", a->id, a->level);
	char ident[32];
	snprintf(ident, sizeof ident, "%" PRId64, a->id);
	char limite[16];
	snprintf(limite, sizeof limite, "%d", *reste + 1);
	const char *v[3] = {prefixe, ident, limite};
	PGresult *r = mh_q(db,
			   "SELECT u.id, u.email, EXISTS (SELECT 1 FROM alerts a JOIN bases b ON b.mountpoint=a.mountpoint"
			   " WHERE a.id=$2 AND b.owner_id=u.id AND (SELECT notify_owner FROM watch_config WHERE id=1))"
			   " FROM users u WHERE " MH_DEST_ADMIN
			   " AND NOT COALESCE((SELECT value FROM settings WHERE key='" CLE_SERVIS "')"
			   " ? ($1::text || u.id), false) ORDER BY u.id LIMIT $3::int", 3, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return ENVOI_PANNE;
	}
	/* Une adresse qui échoue ne retient pas les autres. Refusée pour de bon, elle est tenue pour servie dès
	 * qu'un autre administrateur a reçu l'alerte ; sinon l'alerte reste en attente. */
	envoi_t resultat = ENVOI_OK;
	int64_t *refuses = nullptr;
	int recus = 0, n_refuses = 0, echecs = 0;
	char cle[128], err[256];
	if (PQntuples(r) > 0) {
		refuses = malloc((size_t)PQntuples(r) * sizeof *refuses);
		if (!refuses) {
			PQclear(r);
			return ENVOI_PANNE;
		}
	}
	for (int i = 0; i < PQntuples(r); i++) {
		if (*reste <= 0 || mono_ms() - debut >= BUDGET_CANAL_MS) {
			resultat = ENVOI_REPORTE;
			break;
		}
		(*reste)--;
		mh_mail_refus refus;
		if (mh_mail_alerte(cfg, PQgetvalue(r, i, 1), a->resolved ? "Hub de RTK Community · Résolu"
								      : "Hub de RTK Community · Alerte", texte, &refus) != 0) {
			if (refus == MH_MAIL_REFUS_DESTINATAIRE)
				refuses[n_refuses++] = mh_db_i64(r, i, 0);
			else
				echecs++;
			continue;
		}
		recus++;
		snprintf(cle, sizeof cle, "%s%" PRId64, prefixe, mh_db_i64(r, i, 0));
		if (noter_cle(db, cle, err, sizeof err) != 0) {
			resultat = ENVOI_PANNE;
			break;
		}
		if (!a->resolved && mh_db_bool(r, i, 2)) {
			/* Le même compte est aussi propriétaire. Un seul envoi suffit aux deux rôles. */
			envoi_ref perso = *a;
			perso.proprietaire = mh_db_i64(r, i, 0);
			if (inscrire(db, &perso, MH_ENVOI_COURRIEL, err, sizeof err) != 0) {
				resultat = ENVOI_PANNE;
				break;
			}
		}
	}
	PQclear(r);
	if ((echecs || n_refuses) && resultat != ENVOI_PANNE) {
		bool servi = recus > 0;
		if (!servi) {
			const char *p[1] = {prefixe};
			PGresult *deja = mh_q(db,
					      "SELECT 1 FROM settings s, jsonb_object_keys(s.value) k"
					      " WHERE s.key='" CLE_SERVIS "' AND starts_with(k, $1) LIMIT 1",
					      1, p, nullptr);
			servi = mh_db_ok(deja) && PQntuples(deja) == 1;
			PQclear(deja);
		}
		for (int i = 0; servi && i < n_refuses; i++) {
			snprintf(cle, sizeof cle, "%s%" PRId64, prefixe, refuses[i]);
			if (noter_cle(db, cle, err, sizeof err) != 0)
				servi = false;
		}
		/* Le canal marche (quelqu'un a reçu) : cette alerte repasse après les autres. Personne : panne. */
		if (echecs || !servi)
			resultat = servi ? ENVOI_PARTIEL : n_refuses ? ENVOI_REFUS : ENVOI_PANNE;
	}
	free(refuses);
	return resultat;
}

static envoi_t envoyer_reseau(mh_db *db, const mh_config *cfg, unsigned bit, const PGresult *r, int i,
			      const envoi_ref *a, int64_t debut, int *reste)
{
	const char *level = PQgetvalue(r, i, 1), *source = PQgetvalue(r, i, 2), *message = PQgetvalue(r, i, 4);
	bool resolved = mh_db_bool(r, i, 5);
	mh_buf text;
	mh_buf_init(&text, 0);
	mh_buf_putf(&text, "%s Hub de RTK Community — %s", icon(resolved, level), source);
	if (!PQgetisnull(r, i, 3))
		mh_buf_putf(&text, " [%s]", PQgetvalue(r, i, 3));
	mh_buf_putf(&text, " : %s%s", resolved ? "résolu — " : "", message);
	mh_buf_putc(&text, 0);
	envoi_t e = ENVOI_PANNE;
	if (mh_buf_failed(&text))
		;
	else if (bit == MH_CH_WEBHOOK)
		e = poster(cfg->webhook_url,
			   json_pack("{s:s, s:s, s:s, s:o, s:b, s:s}", "text", text.data, "level", level, "source", source,
				     "mountpoint", opt_str(r, i, 3), "resolved", resolved, "message", message),
			   false);
	else if (bit == MH_CH_MAIL)
		e = courriel_reseau(db, cfg, a, text.data, debut, reste);
	else
		e = telegram(cfg, cfg->telegram_chat_id, text.data);
	mh_buf_free(&text);
	return e;
}

static int servir_reseau(mh_db *db, const mh_config *cfg, size_t c, char *err, size_t el)
{
	unsigned bit = CANAUX[c].bit;
	int reste = PAR_TOUR, arriere = a_jour[c] ? PAR_TOUR : ARRIERE_PAR_TOUR;
	int64_t debut = mono_ms(), refus[MH_DELIV_REFUS_MAX];
	mh_buf arr;
	if (tableau(refus, mh_deliv_refusals(debut, false, bit, refus, MH_DELIV_REFUS_MAX), &arr, err, el) != 0)
		return -1;
	char quota[16], limite[16];
	snprintf(quota, sizeof quota, "%d", a_jour[c] ? PAR_TOUR : ARRIERE_PAR_TOUR);
	snprintf(limite, sizeof limite, "%d", PAR_TOUR);
	const char *v[4] = {mh_envoi_canal_nom(CANAUX[c].canal), arr.data, quota, limite};
	/* La fin d'une alerte part sur un canal dès que son ouverture y est partie. */
	PGresult *r = mh_q(db,
			   "WITH p AS (\n"
			   "  SELECT a.id, a.level, a.source, a.mountpoint, COALESCE(" ANNONCE ", a.message) || CASE WHEN a.key = 'caster:down' THEN COALESCE((\n"
			   "           SELECT ' (bases suivies : ' || count(*) || ', leurs alertes sont regroupées dans ce message)'\n"
			   "             FROM bases WHERE state IN ('active', 'degraded') AND (origin = 'local' OR qc_enabled) AND origin <> 'remote'\n"
			   "            HAVING count(*) > 0), '') ELSE '' END AS message, false AS resolu, a.opened_at AS depuis,\n"
			   "         a.resolved_at IS NOT NULL AS fini FROM alerts a\n"
			   "   WHERE a.notified_at IS NULL AND a.resolve_notified_at IS NULL AND a.level <> 'info'\n"
			   "     AND ($1::text <> 'email' OR NOT " COURRIEL_IMMEDIAT ")\n"
			   "     AND NOT " SERVI("$1::text", "r", "o") " AND NOT " RECENTE "\n"
			   "  UNION ALL\n"
			   "  SELECT a.id, a.level, a.source, a.mountpoint, COALESCE(" ANNONCE ", a.message), true, a.resolved_at, true FROM alerts a\n"
			   "   WHERE a.resolved_at IS NOT NULL AND a.resolve_notified_at IS NULL AND a.level <> 'info'\n"
			   "     AND ($1::text <> 'email' OR NOT " FIN_SANS_COURRIEL ")\n"
			   "     AND (a.notified_at IS NOT NULL OR " SERVI("$1::text", "r", "o") ")\n"
			   "     AND NOT " SERVI("$1::text", "r", "f") "),\n"
			   " q AS (SELECT p.*, " ANCIEN " AS ancien, array_position($2::int8[], id) AS refus FROM p),\n"
			   " o AS (SELECT q.*, row_number() OVER (PARTITION BY ancien ORDER BY " ORDRE ") AS n,\n"
			   "              count(*) FILTER (WHERE ancien) OVER () AS anciens FROM q)\n"
			   " SELECT id, level, source, mountpoint, message, resolu, anciens, ancien FROM o\n"
			   "  WHERE NOT ancien OR n <= $3::int8\n"
			   "  ORDER BY refus IS NOT NULL, ancien, n LIMIT $4::int8",
			   4, v, nullptr);
	mh_buf_free(&arr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	int rc = 0;
	bool rate = false;
	for (int i = 0; i < PQntuples(r) && rc == 0; i++) {
		if (i > 0 && (mono_ms() - debut >= BUDGET_CANAL_MS || reste == 0)) {
			rate = true;
			break;
		}
		envoi_ref a = {0, mh_db_i64(r, i, 0), PQgetvalue(r, i, 1), mh_db_bool(r, i, 5)};
		if (!mh_deliv_pending(0, a.id, a.resolved, bit)) {
			/* partie au tour précédent, base coupée avant l'inscription */
			rc = inscrire(db, &a, CANAUX[c].canal, err, el);
			continue;
		}
		/* Une notification peut viser plusieurs administrateurs. Les limites s’appliquent
		 * aux messages, même quand un tour s’arrête au milieu de la liste des comptes. */
		bool ancien = mh_db_bool(r, i, 7);
		int plafond = ancien && arriere < reste ? arriere : reste, quota_restant = plafond;
		envoi_t e = envoyer_reseau(db, cfg, bit, r, i, &a, debut, &quota_restant);
		reste -= plafond - quota_restant;
		if (ancien)
			arriere -= plafond - quota_restant;
		if (e == ENVOI_REPORTE) {
			rate = true;
			break;
		}
		rc = suites(db, &a, c, e, err, el);
		if (e == ENVOI_PARTIEL) {
			mh_warn("notification d'alerte : un destinataire du %s n'a pas été servi (nouvel essai plus tard)",
				mh_envoi_canal_nom(CANAUX[c].canal));
		} else if (e != ENVOI_OK) {
			mh_warn("notification d'alerte non délivrée par %s (nouvel essai au prochain cycle, l'autre canal "
				"n'est pas retardé)",
				mh_envoi_canal_nom(CANAUX[c].canal));
			rate = true;
			break;
		}
	}
	int64_t anciens = PQntuples(r) ? mh_db_i64(r, 0, 6) : 0;
	a_jour[c] = !rate && rc == 0 && (a_jour[c] || anciens <= ARRIERE_PAR_TOUR);
	en_echec[0][c] = rate;
	PQclear(r);
	return rc;
}

/* ---- propriétaires */

static envoi_t envoyer_proprietaire(const mh_config *cfg, unsigned bit, const PGresult *r, int i)
{
	const char *level = PQgetvalue(r, i, 2), *message = PQgetvalue(r, i, 4), *dest = PQgetvalue(r, i, 6);
	const char *mp = PQgetisnull(r, i, 3) ? "?" : PQgetvalue(r, i, 3);
	bool resolved = mh_db_bool(r, i, 5);
	mh_buf text, subj, body;
	mh_buf_init(&text, 0);
	mh_buf_init(&subj, 0);
	mh_buf_init(&body, 0);
	mh_buf_putf(&text, "%s Votre base %s — %s%s", icon(resolved, level), mp, resolved ? "résolu — " : "", message);
	mh_buf_putc(&text, 0);
	envoi_t e = ENVOI_PANNE;
	if (mh_buf_failed(&text))
		;
	else if (bit == MH_CH_WEBHOOK) {
		e = poster(dest,
			   json_pack("{s:s, s:s, s:o, s:b, s:s}", "text", text.data, "level", level, "mountpoint",
				     opt_str(r, i, 3), "resolved", resolved, "message", message),
			   true);
	} else if (bit == MH_CH_TELEGRAM) {
		e = telegram(cfg, dest, text.data);
	} else {
		mh_buf_putf(&subj, "[Hub de RTK Community] base %s : %s", mp,
			    resolved ? "résolu" : !strcmp(level, "critical") ? "alerte critique" : "avertissement");
		mh_buf_putc(&subj, 0);
		mh_buf_putf(&body,
			    "%s\n\nCe message vous est envoyé parce que vous êtes propriétaire de cette base dans le Hub de RTK Community.\nDétail et historique : %s\n",
			    text.data, cfg->public_url ? cfg->public_url : "(adresse du hub)");
		mh_buf_putc(&body, 0);
		if (!mh_buf_failed(&subj) && !mh_buf_failed(&body) && mh_mail_send(cfg, dest, subj.data, body.data) >= 0)
			e = ENVOI_OK;
		else
			mh_warn("courriel au propriétaire de %s : échec de l'envoi", mp);
	}
	mh_buf_free(&text);
	mh_buf_free(&subj);
	mh_buf_free(&body);
	return e;
}

/* Alertes d'une base envoyées à son propriétaire. */
#define SOURCES_PROPRIETAIRE "a.source IN ('surveillance', 'base', 'ppp', 'qc')"
#define PROPRIETAIRES_AVERTIS "(SELECT notify_owner FROM watch_config WHERE id = 1)"

static int servir_proprietaires(mh_db *db, const mh_config *cfg, size_t c, char *err, size_t el)
{
	unsigned bit = CANAUX[c].bit;
	int64_t debut = mono_ms(), ids[512];
	mh_buf attente, refus;
	if (tableau(ids, mh_deliv_waiting(debut, bit, ids, sizeof ids / sizeof ids[0]), &attente, err, el) != 0)
		return -1;
	if (tableau(ids, mh_deliv_refusals(debut, true, bit, ids, sizeof ids / sizeof ids[0]), &refus, err, el) != 0) {
		mh_buf_free(&attente);
		return -1;
	}
	char quota[16], limite[16];
	snprintf(quota, sizeof quota, "%d", ARRIERE_PAR_TOUR);
	snprintf(limite, sizeof limite, "%d", PAR_TOUR);
	const char *v[5] = {mh_envoi_canal_nom(CANAUX[c].canal), attente.data, refus.data, quota, limite};
	PGresult *r = mh_q(db,
			   "WITH p AS (\n"
			   "  SELECT a.id, u.id AS owner_id, a.level, a.mountpoint, a.message, a.resolved_at IS NOT NULL AS fini,\n"
			   "         CASE $1::text WHEN 'webhook' THEN u.webhook_url WHEN 'telegram' THEN u.telegram_chat_id\n"
			   "              ELSE u.email END AS dest, COALESCE(a.resolved_at, a.opened_at) AS depuis\n"
			   "    FROM alerts a JOIN bases b ON b.mountpoint = a.mountpoint JOIN users u ON u.id = b.owner_id\n"
			   "   WHERE a.owner_notified_at IS NULL AND a.level <> 'info' AND NOT u.disabled AND " SOURCES_PROPRIETAIRE "\n"
			   "     AND NOT " RECENTE " AND (a.notified_at IS NOT NULL OR a.resolve_notified_at IS NULL)\n"
			   "     AND " PROPRIETAIRES_AVERTIS " AND NOT (u.id = ANY($2::int8[]))\n"
			   "     AND NOT " SERVI_P("$1::text") "),\n"
			   " q AS (SELECT p.*, " ANCIEN " AS ancien, array_position($3::int8[], id) AS refus FROM p\n"
			   "        WHERE CASE WHEN $1::text = 'email' THEN dest LIKE '%@%' ELSE dest ~ '\\S' END),\n"
			   " o AS (SELECT q.*, row_number() OVER (PARTITION BY owner_id, ancien ORDER BY " ORDRE ") AS n FROM q)\n"
			   " SELECT id, owner_id, level, mountpoint, message, fini, dest FROM o\n"
			   "  WHERE NOT ancien OR n <= $4::int8\n"
			   "  ORDER BY refus IS NOT NULL, ancien, n, id LIMIT $5::int8",
			   5, v, nullptr);
	mh_buf_free(&attente);
	mh_buf_free(&refus);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	int64_t rates[PAR_TOUR];
	size_t nr = 0;
	int rc = 0;
	bool lent = false;
	for (int i = 0; i < PQntuples(r) && rc == 0; i++) {
		int64_t owner = mh_db_i64(r, i, 1);
		bool saute = false;
		for (size_t k = 0; k < nr; k++)
			saute |= rates[k] == owner;
		if (saute)
			continue;
		if (i > 0 && mono_ms() - debut >= BUDGET_CANAL_MS) {
			lent = true;
			break;
		}
		envoi_ref a = {owner, mh_db_i64(r, i, 0), PQgetvalue(r, i, 2), mh_db_bool(r, i, 5)};
		/* mémoire tenue sans l'état : un propriétaire reçoit un message par alerte et par canal */
		if (!mh_deliv_pending(owner, a.id, a.resolved, bit) || !mh_deliv_pending(owner, a.id, !a.resolved, bit) ||
		    (bit != MH_CH_MAIL && !not_blank(PQgetvalue(r, i, 6)))) {
			rc = inscrire(db, &a, CANAUX[c].canal, err, el);
			continue;
		}
		envoi_t e = envoyer_proprietaire(cfg, bit, r, i);
		rc = suites(db, &a, c, e, err, el);
		if (e == ENVOI_OK) {
			mh_deliv_delivered(owner, bit);
			continue;
		}
		mh_warn("notification au propriétaire de %s non délivrée par %s (nouvel essai plus tard, ses autres canaux "
			"et les autres propriétaires ne sont pas retardés)",
			PQgetisnull(r, i, 3) ? "?" : PQgetvalue(r, i, 3), mh_envoi_canal_nom(CANAUX[c].canal));
		rates[nr++] = owner;
		mh_deliv_failed(owner, bit, mono_ms());
	}
	en_echec[1][c] = lent || nr > 0;
	PQclear(r);
	return rc;
}

/* ---- fin de tour */

static int compter(PGresult *r, bool *change, char *err, size_t el)
{
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	*change |= strcmp(PQcmdTuples(r), "0") != 0;
	PQclear(r);
	return 0;
}

/* Met les inscriptions d'accord avec les alertes. Retirées : celles d'une alerte notée partout ou partie,
 * ou relevée depuis ; celles d'un compte effacé ou qui n'a plus la base. Celles d'une alerte baissée prennent son niveau : relevée de nouveau, elle repart. */
static int recaler(mh_db *db, char *err, size_t el)
{
	if (exec0(mh_q(db,
		       "WITH n AS (SELECT s.value AS avant, COALESCE((SELECT jsonb_object_agg(split_part(k, ':', 1) || ':' ||"
		       "    split_part(k, ':', 2) || ':' || split_part(k, ':', 3) || ':' || a.id || ':' || a.level ||"
		       "    CASE WHEN split_part(k, ':', 2) IN ('p','a') THEN ':' || split_part(k, ':', 6) ELSE '' END, true)"
		       "   FROM jsonb_object_keys(s.value) k JOIN alerts a ON a.id ="
		       /* Chercher par la clé primaire. Une ancienne inscription non numérique ou hors plage
		        * reste ignorée, et la comparaison textuelle exclut toujours les zéros en tête. */
		       "    CASE WHEN split_part(k, ':', 4) ~ '^-?[0-9]{1,19}$' THEN"
		       "     CASE WHEN split_part(k, ':', 4)::numeric BETWEEN -9223372036854775808 AND 9223372036854775807"
		       "      THEN split_part(k, ':', 4)::bigint END END"
		       "    AND a.id::text = split_part(k, ':', 4)"
		       "    AND " RANG("a.level") " <= " RANG("split_part(k, ':', 5)")
		       "  WHERE CASE split_part(k, ':', 2) || split_part(k, ':', 3) WHEN 'ro' THEN a.notified_at IS NULL"
		       "        WHEN 'ao' THEN a.notified_at IS NULL WHEN 'af' THEN a.resolve_notified_at IS NULL"
		       "        WHEN 'rf' THEN a.resolve_notified_at IS NULL ELSE a.owner_notified_at IS NULL AND EXISTS ("
		       "            SELECT 1 FROM bases b JOIN users u ON u.id = b.owner_id"
		       "              WHERE b.mountpoint = a.mountpoint AND u.id::text = split_part(k, ':', 6)) END), '{}'::jsonb) AS apres"
		       "   FROM settings s WHERE s.key = '" CLE_SERVIS "' AND jsonb_typeof(s.value) = 'object')"
		       " UPDATE settings s SET updated_at = now(), value = n.apres FROM n"
		       "  WHERE s.key = '" CLE_SERVIS "' AND n.apres <> n.avant",
		       0, nullptr, nullptr),
		  err, el) != 0)
		return -1;
	return exec0(mh_q(db, "DELETE FROM settings WHERE key = '" CLE_SERVIS "' AND value = '{}'::jsonb", 0, nullptr, nullptr),
		     err, el);
}

/* Alertes servies sur tous les canaux réglés : marquées en base, puis retirées des inscriptions. */
static int clore(mh_db *db, bool webhook, bool tg, bool tg_perso, bool mail, bool admin, char *err, size_t el)
{
	const char *res[3] = {webhook ? "t" : "f", tg ? "t" : "f", admin ? "t" : "f"};
	const char *pro[2] = {tg_perso ? "t" : "f", mail ? "t" : "f"};
	bool change = false;
	if ((webhook || tg || admin) &&
	    (compter(mh_q(db,
			  "UPDATE alerts a SET notified_at = now() WHERE a.notified_at IS NULL AND a.level <> 'info'"
			  " AND (NOT $1::boolean OR " SERVI("'webhook'", "r", "o") ")"
			  " AND (NOT $2::boolean OR " SERVI("'telegram'", "r", "o") ")"
			  " AND (NOT $3::boolean OR " COURRIEL_IMMEDIAT " OR " SERVI("'email'", "r", "o") ")",
			  3, res, nullptr),
		     &change, err, el) != 0 ||
	     compter(mh_q(db,
			  "UPDATE alerts a SET resolve_notified_at = now() WHERE a.resolved_at IS NOT NULL"
			  " AND a.notified_at IS NOT NULL AND a.resolve_notified_at IS NULL AND a.level <> 'info'"
			  " AND (NOT $1::boolean OR " SERVI("'webhook'", "r", "f") ")"
			  " AND (NOT $2::boolean OR " SERVI("'telegram'", "r", "f") ")"
			  " AND (NOT $3::boolean OR " FIN_SANS_COURRIEL " OR " SERVI("'email'", "r", "f") ")",
			  3, res, nullptr),
		     &change, err, el) != 0))
		return -1;
	if (compter(mh_q(db,
			 "UPDATE alerts a SET owner_notified_at = now() FROM bases b, users u"
			 " WHERE b.mountpoint = a.mountpoint AND u.id = b.owner_id AND a.owner_notified_at IS NULL"
			 " AND a.level <> 'info' AND " SOURCES_PROPRIETAIRE " AND " PROPRIETAIRES_AVERTIS
			 " AND (u.telegram_chat_id IS NOT NULL OR u.webhook_url IS NOT NULL OR (u.email IS NOT NULL AND $2::boolean))"
			 /* Compte désactivé : rien ne part, et rien n'attend son retour. */
			 " AND (u.disabled OR ((COALESCE(u.webhook_url, '') !~ '\\S' OR " SERVI_P("'webhook'") ")"
			 " AND (NOT $1::boolean OR COALESCE(u.telegram_chat_id, '') !~ '\\S' OR " SERVI_P("'telegram'") ")"
			 " AND (NOT $2::boolean OR COALESCE(u.email, '') NOT LIKE '%@%' OR " SERVI_P("'email'") ")))",
			 2, pro, nullptr),
		    &change, err, el) != 0)
		return -1;
	return change ? recaler(db, err, el) : 0;
}

/* ---- bases muettes en même temps : un message pour toutes (propre au hub C)
 *
 * Une alerte de silence (SILENCE) attend d'abord 20 s sans partir. Elle reste ensuite regroupée, sans
 * message, tant que le caster est arrêté ou revenu depuis moins de 3 min (l'alerte « caster:down » le dit ;
 * une base lue directement sur un autre caster n'est pas concernée), ou tant que beaucoup de bases sont
 * muettes ensemble (« bases:silence » les résume). Sinon elle repart seule. Un résumé ne vaut que pour les
 * bases qu'il a comptées : les autres sont annoncées dès qu'il a 3 min, seules, ou par un nouveau résumé si
 * elles sont nombreuses. Une base n'est annoncée qu'une fois, même si plusieurs contrôles la voient muette
 * (SUITE). Les lignes restent dans `alerts`, visibles dans la page Alertes. Une alerte ouverte et regroupée,
 * ou retenue, est la seule à avoir resolve_notified_at sans resolved_at : ni son ouverture ni sa fin ne
 * partent, sauf si elle est rendue (dates effacées). Comptée par un résumé, son notified_at est plus
 * récent. */
#define REPRISE "interval '3 minutes'"
#define FINIE_DEPUIS_PEU(T) T ".resolved_at > now() - " REPRISE
#define CASTER_ARRETE                                                                                      \
	"EXISTS (SELECT 1 FROM alerts c WHERE c.key = 'caster:down' AND (c.resolved_at IS NULL OR " FINIE_DEPUIS_PEU("c") "))"
#define GROUPEE "a.resolved_at IS NULL AND a.resolve_notified_at IS NOT NULL AND " SILENCE("a")
#define NON_COMPTEE "a.notified_at <= a.resolve_notified_at"
#define RESUME "FROM alerts WHERE key = 'bases:silence' AND resolved_at IS NULL"
#define DUREE_RESUME "interval '3 minutes'"
/* Le propriétaire d'une base comptée est quand même prévenu si elle reste muette. */
#define PROPRIETAIRE_GROUPE "interval '15 minutes'"
/* Le résumé nomme d'abord les bases du dernier quart d'heure. */
#define NEUVE "interval '15 minutes'"
/* Alertes de silence ouvertes ou finies depuis peu, lues une fois par requête : l'historique peut être long. */
#define VUES                                                                                                       \
	"v AS MATERIALIZED (SELECT * FROM alerts w WHERE w.level <> 'info' AND " SILENCE("w")                      \
	" AND (w.resolved_at IS NULL OR " FINIE_DEPUIS_PEU("w") "))"
/* Une autre alerte de silence de la même base. */
#define MEME_EPISODE(T)                                                                                      \
	" AND " T ".opened_at > a.opened_at - " NEUVE " AND " T ".opened_at < a.opened_at + " NEUVE        \
	" AND (" T ".resolved_at IS NULL OR " T ".resolved_at >= a.opened_at)"
#define REFUS_QC(T) "(" T ".key LIKE 'qc:unreachable:%' AND " T ".message LIKE '%(401)%')"
#define AUTRE                                                                                                \
	"SELECT 1 FROM v o WHERE o.mountpoint = a.mountpoint AND o.key <> a.key" MEME_EPISODE("o")          \
	" AND NOT " REFUS_QC("o") " AND NOT " REFUS_QC("a")
/* Ce silence a déjà son message : une autre alerte de la base est partie seule, ou vient de finir (les
 * contrôles ne voient pas le retour à la même seconde). */
#define SUITE "EXISTS (" AUTRE " AND (o.resolved_at IS NOT NULL OR o.resolve_notified_at IS NULL))"
/* Alertes à compter et à annoncer maintenant (requêtes qui commencent par VUES). */
#define REGROUPEE                                                                                                  \
	GROUPEE " AND a.level <> 'info' AND NOT " SUITE " AND (NOT " CASTER_ARRETE                                 \
		" OR EXISTS (SELECT 1 FROM bases b WHERE b.mountpoint = a.mountpoint AND b.origin = 'remote'))"
enum { NOMS_GROUPE = 10 };

/* Trop de bases à la fois pour un message chacune : 10, ou 3 si c'est plus de 30 % des bases. */
static bool ensemble(int64_t muettes, int64_t bases)
{
	return muettes >= 10 || (muettes >= 3 && muettes * 10 > bases * 3);
}

/* Un caster arrêté se voit aussi au conteneur, aux Stations, à l'agent réseau et aux rovers de contrôle.
 * « caster:down », ou le résumé des bases muettes pour l'agent réseau, porte le message : les autres restent
 * dans la page Alertes, et partent si elles sont encore ouvertes 3 min après sa fin. */
static int retenir_doublons(mh_db *db, char *err, size_t el)
{
/* Restreindre les candidats avant de comparer les dates, sans relire tout l'historique
 * pour chaque alerte du réseau. */
#define RESUMES_RECENTS                                                                                           \
	"WITH resumes AS MATERIALIZED (SELECT opened_at, resolved_at FROM alerts WHERE key = 'bases:silence'"     \
	" AND (resolved_at IS NULL OR resolved_at > now() - " REPRISE ")) "
#define DEJA_DITE                                                                                                  \
	"((" CONSTAT_CASTER " OR a.key LIKE 'service:%') AND (" CASTER_ARRETE " OR (a.key LIKE 'fleet:%' AND"      \
	" EXISTS (SELECT 1 FROM resumes s WHERE true" MEME_EPISODE("s") "))))"
	if (exec0(mh_q(db,
		       RESUMES_RECENTS "UPDATE alerts a SET notified_at = now(), resolve_notified_at = now()"
		       " WHERE a.notified_at IS NULL AND a.level <> 'info' AND " DEJA_DITE
		       " AND NOT " SERVI("'webhook'", "r", "o") " AND NOT " SERVI("'telegram'", "r", "o")
			    " AND NOT " SERVI("'email'", "r", "o"),
		       0, nullptr, nullptr),
		  err, el) != 0)
		return -1;
	return exec0(mh_q(db,
			  RESUMES_RECENTS "UPDATE alerts a SET notified_at = NULL, resolve_notified_at = NULL WHERE a.resolved_at IS NULL"
			  " AND a.resolve_notified_at IS NOT NULL AND (" CONSTAT_CASTER " OR a.key LIKE 'service:%')"
			  " AND NOT " DEJA_DITE,
			  0, nullptr, nullptr),
		     err, el);
#undef DEJA_DITE
#undef RESUMES_RECENTS
}

/* Fin du résumé : la page Alertes garde le nombre annoncé. `remplace` : le nouveau message prend sa place,
 * sans « résolu ». */
static int clore_resume(mh_db *db, bool remplace, char *err, size_t el)
{
	if (exec0(mh_q(db, "UPDATE alerts SET message = COALESCE(data->>'annonce', message)"
			   " WHERE key = 'bases:silence' AND resolved_at IS NULL", 0, nullptr, nullptr),
		  err, el) != 0)
		return -1;
	if (!remplace) {
		mh_alert_resolve(db, "bases:silence");
		return 0;
	}
	return exec0(mh_q(db,
			  "UPDATE alerts SET resolved_at = now(), resolve_notified_at = now(),"
			  " notified_at = COALESCE(notified_at, now())"
			  " WHERE key = 'bases:silence' AND resolved_at IS NULL",
			  0, nullptr, nullptr),
		     err, el);
}

/* Message du résumé, tenu à jour dans la page Alertes. `annoncer` : il part, à la place du précédent, et
 * compte toutes les bases regroupées. */
static int resumer(mh_db *db, int64_t bases, bool annoncer, char *err, size_t el)
{
	if (annoncer && clore_resume(db, true, err, el) != 0)
		return -1;
#define NOMS                                                                                                       \
	" g AS (SELECT mountpoint AS m, max(opened_at) AS t FROM r GROUP BY 1),"                                   \
	" n AS (SELECT m, t > (SELECT max(t) FROM g) - " NEUVE " AS neuve FROM g ORDER BY 2 DESC, 1 LIMIT 10)"     \
	" SELECT (SELECT count(*) FROM g), (SELECT string_agg(m, ', ' ORDER BY neuve DESC, m) FROM n),"            \
	" (SELECT json_agg(m) FROM (SELECT m FROM g ORDER BY t DESC, m LIMIT 500) x)"
	PGresult *r = annoncer ? mh_q(db,
				      "WITH " VUES ", r AS (UPDATE alerts a SET notified_at ="
				      " GREATEST(now(), a.resolve_notified_at + interval '1 millisecond')"
				      " WHERE " REGROUPEE " RETURNING a.mountpoint, a.opened_at)," NOMS,
				      0, nullptr, nullptr)
			       : mh_q(db,
				      "WITH " VUES ", r AS (SELECT a.mountpoint, a.opened_at FROM alerts a WHERE " REGROUPEE ")," NOMS,
				      0, nullptr, nullptr);
#undef NOMS
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		return dberr(r, err, el);
	int64_t muettes = mh_db_i64(r, 0, 0);
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_buf_putf(&m, "%" PRId64 " bases sur %" PRId64 " sans source connectée en même temps (%s", muettes, bases,
		    PQgetvalue(r, 0, 1));
	if (muettes > NOMS_GROUPE)
		mh_buf_putf(&m, " et %" PRId64 " de plus", muettes - NOMS_GROUPE);
	mh_buf_puts(&m, ") : vérifier le caster et l'accès réseau du hub");
	/* « mountpoints » et « sources », comme fleet:hub.silent (fleet.c) : la page « À faire » réunit le résumé
	 * et les alertes de ses bases. */
	json_t *noms = annoncer && !PQgetisnull(r, 0, 2) ? json_loads(PQgetvalue(r, 0, 2), 0, nullptr) : nullptr;
	PQclear(r);
	int rc = 0;
	if (mh_buf_failed(&m) || muettes == 0) {
		; /* au tour suivant */
	} else if (annoncer) {
		json_t *d = json_pack("{s:s,s:I,s:O*,s:[s]}", "annonce", m.data, "nombre", (json_int_t)muettes,
				      "mountpoints", noms, "sources", "hub");
		char *donnees = d ? json_dumps(d, JSON_COMPACT) : nullptr;
		mh_alert_raise_data(db, "bases:silence", "critical", "caster", nullptr, m.data, donnees);
		free(donnees);
		json_decref(d);
	} else {
		const char *v[1] = {m.data};
		rc = exec0(mh_q(db,
				"UPDATE alerts SET message = $1 WHERE key = 'bases:silence' AND resolved_at IS NULL"
				" AND message <> $1",
				1, v, nullptr),
			   err, el);
	}
	json_decref(noms);
	mh_buf_free(&m);
	return rc;
}

/* Une rechute brève après un retour n'est pas la suite de l'alerte close.
 * L'alerte d'instabilité, durable en base, couvre les rechutes rapprochées.
 * Après trois minutes d'arrêt, le silence est annoncé même si elle reste ouverte. */
static int instabilites(mh_db *db, char *err, size_t el)
{
	PGresult *r = mh_q(db,
			   "WITH " VUES " SELECT a.mountpoint FROM alerts a WHERE " REGROUPEE
			   " AND a.key LIKE 'base:silent:%' AND a.opened_at < now() - " ATTENTE_GROUPE
			   " AND a.opened_at > now() - " REPRISE
			   " AND NOT EXISTS (SELECT 1 FROM alerts u WHERE u.key = 'base:unstable:' || a.mountpoint"
			   " AND u.resolved_at IS NULL)"
			   " AND EXISTS (SELECT 1 FROM alerts z WHERE z.key = a.key AND z.resolved_at < a.opened_at"
			   " AND z.opened_at > a.opened_at - " NEUVE " AND z.level <> 'info')",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int k = 0; k < PQntuples(r); k++) {
		const char *mp = PQgetvalue(r, k, 0);
		char cle[600];
		int n = snprintf(cle, sizeof cle, "base:unstable:%s", mp);
		if (n > 0 && (size_t)n < sizeof cle)
			mh_alert_raise_mp(db, cle, "critical", "base", mp, "base instable, coupures répétées en moins de 15 minutes");
	}
	PQclear(r);
	return 0;
}

static int finir_instabilites(mh_db *db, char *err, size_t el)
{
	return exec0(mh_q(db,
			  "UPDATE alerts u SET resolved_at = now() WHERE u.key LIKE 'base:unstable:%' AND u.resolved_at IS NULL"
			  " AND NOT EXISTS (SELECT 1 FROM alerts s WHERE s.key = 'base:silent:' || u.mountpoint"
			  " AND (s.resolved_at IS NULL OR s.resolved_at > now() - " NEUVE "))",
			  0, nullptr, nullptr),
		     err, el);
}

/* Les bases regroupées depuis 20 s repartent, une alerte chacune (la première ouverte ; les autres la
 * suivent, SUITE) ; `nouvelles` : sauf celles d'un résumé. */
static int rendre(mh_db *db, bool nouvelles, char *err, size_t el)
{
	if (!nouvelles && instabilites(db, err, el) != 0)
		return -1;
	const char *v[1] = {nouvelles ? "t" : "f"};
	PGresult *r = mh_q(db,
			   "WITH " VUES ", p AS (SELECT DISTINCT ON (a.mountpoint) a.id FROM alerts a WHERE " REGROUPEE
			   "   AND a.opened_at < now() - " ATTENTE_GROUPE " AND (NOT $1::boolean OR " NON_COMPTEE ")"
			   " AND NOT (a.opened_at > now() - " REPRISE " AND NOT " REFUS_QC("a")
			   " AND EXISTS (SELECT 1 FROM alerts u WHERE u.key = 'base:unstable:' || a.mountpoint AND u.resolved_at IS NULL)"
			   " AND EXISTS (SELECT 1 FROM alerts s WHERE s.key = 'base:silent:' || a.mountpoint"
			   " AND s.resolved_at IS NULL AND s.opened_at > now() - " REPRISE "))"
			   "  ORDER BY a.mountpoint, a.id)"
			   " UPDATE alerts a SET notified_at = NULL, resolve_notified_at = NULL,"
			   " owner_notified_at = NULLIF(a.owner_notified_at, a.resolve_notified_at)"
			   " FROM p WHERE a.id = p.id RETURNING a.id",
			   1, v, nullptr);
	if (!mh_db_ok(r))
		return dberr(r, err, el);
	for (int i = 0; i < PQntuples(r); i++) {
		rendues[irendues] = mh_db_i64(r, i, 0);
		irendues = (irendues + 1) % (sizeof rendues / sizeof rendues[0]);
		nrendues += nrendues < sizeof rendues / sizeof rendues[0];
	}
	PQclear(r);
	return 0;
}

static int regrouper(mh_db *db, char *err, size_t el)
{
	mh_buf arr;
	if (tableau(rendues, nrendues, &arr, err, el) != 0)
		return -1;
	const char *v[1] = {arr.data};
	int rc = exec0(mh_q(db,
			    "UPDATE alerts a SET notified_at = now(), owner_notified_at = now(), resolve_notified_at = now()"
			    " WHERE a.resolved_at IS NULL AND a.notified_at IS NULL AND a.owner_notified_at IS NULL"
			    " AND " SILENCE("a") " AND NOT (a.id = ANY($1::int8[]))"
			    " AND NOT " SERVI("'webhook'", "r", "o") " AND NOT " SERVI("'telegram'", "r", "o")
			    " AND NOT " SERVI("'email'", "r", "o"),
			    1, v, nullptr),
		       err, el);
	mh_buf_free(&arr);
	/* Une base du résumé qu'un autre contrôle voit muette à son tour est déjà comptée. */
	if (rc != 0 ||
	    exec0(mh_q(db,
		       "WITH " VUES " UPDATE alerts a SET notified_at ="
		       " GREATEST(now(), a.resolve_notified_at + interval '1 millisecond') WHERE " GROUPEE
		       " AND " NON_COMPTEE " AND EXISTS (SELECT 1 " RESUME ")"
		       " AND EXISTS (" AUTRE " AND o.resolved_at IS NULL AND o.notified_at > o.resolve_notified_at)",
		       0, nullptr, nullptr),
		  err, el) != 0)
		return -1;
	/* Sans résumé ouvert, toutes sont nouvelles. */
	PGresult *r = mh_q(db,
			   "WITH " VUES ", g AS (SELECT a.mountpoint, a.opened_at, " NON_COMPTEE " OR NOT EXISTS (SELECT 1 " RESUME ") AS nouvelle"
			   "   FROM alerts a WHERE " REGROUPEE ")"
			   "SELECT " CASTER_ARRETE ", (SELECT count(DISTINCT mountpoint) FROM g),"
			   " (SELECT count(*) FROM bases WHERE state IN ('active', 'degraded') AND (origin = 'local' OR qc_enabled)"
			   "   AND (origin = 'remote' OR NOT " CASTER_ARRETE ")),"
			   " EXISTS (SELECT 1 FROM g WHERE nouvelle AND opened_at < now() - " ATTENTE_GROUPE "),"
			   " (SELECT count(DISTINCT mountpoint) FROM g WHERE nouvelle),"
			   " EXISTS (SELECT 1 " RESUME "),"
			   " EXISTS (SELECT 1 " RESUME " AND opened_at > now() - " DUREE_RESUME "),"
			   " COALESCE((SELECT (data->>'nombre')::bigint " RESUME "), 0),"
			   " (SELECT count(DISTINCT mountpoint) FROM g WHERE NOT nouvelle)",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1)
		return dberr(r, err, el);
	bool caster = mh_db_bool(r, 0, 0), mures = mh_db_bool(r, 0, 3);
	bool resume = mh_db_bool(r, 0, 5), recent = mh_db_bool(r, 0, 6);
	int64_t muettes = mh_db_i64(r, 0, 1), bases = mh_db_i64(r, 0, 2), nouvelles = mh_db_i64(r, 0, 4);
	int64_t annonce = mh_db_i64(r, 0, 7), restent = mh_db_i64(r, 0, 8);
	bool partiel = resume && restent >= 3 && annonce > 0 && restent * 2 >= annonce;
	PQclear(r);
	/* Caster arrêté : un résumé déjà ouvert le reste, ses bases ne sont pas revenues. */
	if (!ensemble(muettes, bases) && !partiel) {
		bool garder = caster && resume;
		if (muettes > 0 && (!garder || !recent) && rendre(db, garder, err, el) != 0)
			return -1;
		return garder || !resume ? 0 : clore_resume(db, false, err, el);
	}
	bool annoncer = mures && !recent && (!resume || ensemble(nouvelles, bases));
	if (mures && !recent && !annoncer && rendre(db, true, err, el) != 0)
		return -1;
	if ((annoncer || (resume && !caster)) && resumer(db, bases, annoncer, err, el) != 0)
		return -1;
	return exec0(mh_q(db,
			  "WITH " VUES ", p AS (SELECT DISTINCT ON (a.mountpoint) a.id FROM alerts a WHERE " REGROUPEE
			  "   AND a.owner_notified_at = a.resolve_notified_at AND a.opened_at < now() - " PROPRIETAIRE_GROUPE
			  "   AND NOT EXISTS (" AUTRE " AND o.resolved_at IS NULL"
			  "     AND o.owner_notified_at IS DISTINCT FROM o.resolve_notified_at)"
			  "  ORDER BY a.mountpoint, a.id)"
			  " UPDATE alerts a SET owner_notified_at = NULL FROM p WHERE a.id = p.id",
			  0, nullptr, nullptr),
		     err, el);
}

typedef int (*servir_fn)(mh_db *db, const mh_config *cfg, size_t c, char *err, size_t el);

/* Tous les canaux réglés, ceux qui viennent d'échouer en dernier. */
static int servir(mh_db *db, const mh_config *cfg, const bool *regle, size_t qui, servir_fn f, char *err, size_t el)
{
	bool tard[N_CANAUX];
	memcpy(tard, en_echec[qui], sizeof tard);
	for (int passe = 0; passe < 2; passe++)
		for (size_t c = 0; c < N_CANAUX; c++)
			if (regle[c] && tard[c] == (passe == 1) && f(db, cfg, c, err, el) != 0)
				return -1;
	return 0;
}

/* Le courriel aux administrateurs commence sur un hub qui tourne peut-être depuis longtemps : les alertes déjà
 * tenues pour annoncées ne lui ont jamais été envoyées, leur fin ne doit pas l'être non plus. Une fois à
 * l'arrivée du canal ; le repère s'efface quand le canal disparaît. */
static int reprendre_courriel(mh_db *db, bool admin, char *err, size_t el)
{
	if (!admin)
		return exec0(mh_q(db, "DELETE FROM settings WHERE key = 'alertes:courriel_reseau'", 0, nullptr, nullptr), err, el);
	return exec0(mh_q(db,
			  "WITH m AS (INSERT INTO settings (key, value, updated_at)"
			  "            VALUES ('alertes:courriel_reseau', 'true'::jsonb, now()) ON CONFLICT (key) DO NOTHING"
			  "            RETURNING 1),"
			  " k AS (SELECT jsonb_object_agg('email:r:f:' || a.id || ':' || a.level, true) AS o FROM alerts a, m"
			  "        WHERE a.notified_at IS NOT NULL AND a.resolve_notified_at IS NULL AND a.level <> 'info'"
			  "          AND NOT " SERVI("'email'", "r", "o") ")"
			  " INSERT INTO settings (key, value, updated_at)"
			  " SELECT '" CLE_SERVIS "', o, now() FROM k WHERE o IS NOT NULL"
			  " ON CONFLICT (key) DO UPDATE SET value = settings.value || excluded.value, updated_at = now()",
			  0, nullptr, nullptr),
		     err, el);
}

int mh_alerts_dispatch(mh_db *db, const mh_config *cfg, char *err, size_t el)
{
	bool mail = cfg->smtp_url && cfg->smtp_from, tg = cfg->telegram_token && cfg->telegram_chat_id;
	bool admin = false;
	if (mail) {
		PGresult *r = mh_q(db, "SELECT 1 FROM users WHERE " MH_DEST_ADMIN " LIMIT 1", 0, nullptr, nullptr);
		if (!mh_db_ok(r))
			return dberr(r, err, el);
		admin = PQntuples(r) != 0;
		PQclear(r);
	}
	const bool reseau[N_CANAUX] = {cfg->webhook_url != nullptr, tg, admin};
	const bool proprietaires[N_CANAUX] = {true, cfg->telegram_token != nullptr, mail};
	if (reprendre_courriel(db, admin, err, el) != 0)
		return -1;
	/* Regroupement impossible : les alertes partent une par une, comme avant. */
	if (finir_instabilites(db, err, el) != 0 || retenir_doublons(db, err, el) != 0 ||
	    regrouper(db, err, el) != 0)
		mh_warn("alertes groupées : %s", err);
	/* Le réseau d'abord : les canaux personnels en panne ne retardent pas l'administrateur. */
	if (recaler(db, err, el) != 0 || servir(db, cfg, reseau, 0, servir_reseau, err, el) != 0 ||
	    servir(db, cfg, proprietaires, 1, servir_proprietaires, err, el) != 0 ||
	    clore(db, cfg->webhook_url != nullptr, tg, cfg->telegram_token != nullptr, mail, admin, err, el) != 0)
		return -1;
	/* Les alertes « info » ne sont pas poussées ; sans aucun canal, rien ne s'accumule. */
	const char *v[1] = {cfg->webhook_url || tg || admin ? "f" : "t"};
	if (exec0(mh_q(db, "UPDATE alerts SET notified_at = now() WHERE notified_at IS NULL AND (level = 'info' OR $1::boolean)",
		       1, v, nullptr),
		  err, el) != 0)
		return -1;
	return exec0(mh_q(db,
			  "UPDATE alerts SET resolve_notified_at = now() WHERE resolved_at IS NOT NULL AND resolve_notified_at IS NULL"
			  " AND (level = 'info' OR $1::boolean)",
			  1, v, nullptr),
		     err, el);
}

/* ------------------------------------------------------------------ alerte non inscrite */

bool mh_notifier_administrateurs(const mh_config *cfg, const char *level, const char *source, const char *mp, const char *message,
				 bool resolved, const char *note, char *const *courriels, size_t n)
{
	mh_buf x;
	mh_buf_init(&x, 0);
	mh_buf_putf(&x, "%s Hub de RTK Community — %s%s%s%s : %s%s\n(%s)", icon(resolved, level), source, mp ? " [" : "", mp ? mp : "",
		    mp ? "]" : "", resolved ? "résolu — " : "", message, note);
	mh_buf_putc(&x, 0);
	bool partie = false, ok = !mh_buf_failed(&x);
	if (ok && cfg->webhook_url)
		partie = poster(cfg->webhook_url,
				json_pack("{s:s, s:s, s:s, s:s?, s:b, s:s}", "text", x.data, "level", level, "source", source, "mountpoint",
					  mp, "resolved", resolved, "message", message),
				false) == ENVOI_OK;
	if (ok && cfg->telegram_token && cfg->telegram_chat_id)
		partie = telegram(cfg, cfg->telegram_chat_id, x.data) == ENVOI_OK || partie;
	for (size_t i = 0; ok && i < n; i++)
		if (courriels[i] && cfg->smtp_url && cfg->smtp_from)
			partie = mh_mail_send(cfg, courriels[i], "Hub de RTK Community : alerte", x.data) == 0 || partie;
	mh_buf_free(&x);
	return partie;
}
