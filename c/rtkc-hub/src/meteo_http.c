/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Client HTTP GET borné de la météo GNSS. Voir meteo_http.h.
 */
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <event2/http.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#include "http.h"
#include "meteo_http.h"

#include "mh_common.h"

typedef struct {
	int status;
	int retry_after; /* secondes de l'en-tête Retry-After (forme numérique), -1 sinon */
	mh_meteo_quota q;
	struct event_base *base;
	mh_buf *resp;
} reponse;

/* Retry-After en secondes entières (« 120 ») : -1 si absent, en date HTTP ou mal formé. Au-dessus de
 * 86 400 s (24 h), la valeur compte pour 86 400 : la lire comme absente ferait revenir le hub au bout de
 * 60 s alors que la source demande d'attendre longtemps. */
static int retry_apres(struct evhttp_request *req)
{
	const char *v = evhttp_find_header(evhttp_request_get_input_headers(req), "Retry-After");
	if (!v || !*v)
		return -1;
	long n = 0;
	size_t i = 0;
	for (; v[i] >= '0' && v[i] <= '9'; i++) {
		n = n * 10 + (v[i] - '0');
		if (n > 86400)
			n = 86400; /* plafond à chaque chiffre : aucun débordement, quelle que soit la longueur */
	}
	return i > 0 && !v[i] ? (int)n : -1;
}

/* Nombre décimal simple (« 598.0 », « 60 ») : chiffres, une partie décimale facultative ; faux sinon. */
static bool nombre_entete(struct evhttp_request *req, const char *nom, double *out)
{
	const char *v = evhttp_find_header(evhttp_request_get_input_headers(req), nom);
	if (!v || !*v)
		return false;
	size_t i = 0;
	double n = 0.0;
	for (; v[i] >= '0' && v[i] <= '9' && i < 18; i++)
		n = n * 10.0 + (v[i] - '0');
	if (i == 0)
		return false;
	if (v[i] == '.') {
		double f = 0.1;
		i++;
		size_t d = 0;
		for (; v[i] >= '0' && v[i] <= '9' && d < 9; i++, d++, f /= 10.0)
			n += (v[i] - '0') * f;
		if (d == 0)
			return false;
	}
	if (v[i])
		return false;
	*out = n;
	return true;
}

static void quota_lire(struct evhttp_request *req, mh_meteo_quota *q)
{
	*q = (mh_meteo_quota){0};
	double x;
	if (nombre_entete(req, "X-RateLimit-Cost", &x) && x >= 0.0 && x <= 1.0e6) {
		q->a_cout = true;
		q->cout = x;
	}
	if (nombre_entete(req, "X-RateLimit-Limit", &x) && x >= 0.0 && x <= 1.0e9) {
		q->a_limite = true;
		q->limite = x;
	}
	if (nombre_entete(req, "X-RateLimit-Remaining", &x) && x >= 0.0 && x <= 1.0e9) {
		q->a_restant = true;
		q->restant = x;
	}
	if (nombre_entete(req, "X-RateLimit-Reset", &x) && x >= 946684800.0 && x <= 4102444800.0) {
		q->a_reset = true;
		q->reset = (int64_t)x;
	}
	if (nombre_entete(req, "X-RateLimit-Window", &x) && x >= 1.0 && x <= 2592000.0) {
		q->a_fenetre = true;
		q->fenetre_s = (int64_t)x;
	}
}

static void fini(struct evhttp_request *req, void *arg)
{
	reponse *a = arg;
	a->status = req ? evhttp_request_get_response_code(req) : 0;
	a->retry_after = req && a->status > 0 ? retry_apres(req) : -1;
	if (req && a->status > 0)
		quota_lire(req, &a->q);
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

static bool est_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

bool mh_meteo_url_ok(const char *url)
{
	size_t n = url ? strlen(url) : 0;
	if (n == 0 || n > 1024)
		return false;
	for (size_t i = 0; i < n; i++)
		if (url[i] <= ' ' || url[i] >= 0x7f)
			return false;
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	if (!u)
		return false;
	const char *sch = evhttp_uri_get_scheme(u), *h = evhttp_uri_get_host(u);
	int port = evhttp_uri_get_port(u);
	bool ok = sch && (!strcmp(sch, "http") || !strcmp(sch, "https")) && h && *h && !evhttp_uri_get_userinfo(u) &&
		  !evhttp_uri_get_fragment(u) && (port == -1 || (port > 0 && port <= 65535));
	evhttp_uri_free(u);
	return ok;
}

bool mh_meteo_entete_ok(const char *nom, const char *valeur)
{
	size_t n = nom ? strlen(nom) : 0, v = valeur ? strlen(valeur) : 0;
	if (n == 0 || n > 64 || v == 0 || v > 1024)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = nom[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
			return false;
	}
	for (size_t i = 0; i < v; i++)
		if ((unsigned char)valeur[i] < ' ' || (unsigned char)valeur[i] >= 0x7f)
			return false;
	/* une espace au milieu est permise (« Bearer jeton »), jamais au début ni à la fin */
	return valeur[0] != ' ' && valeur[v - 1] != ' ';
}

int mh_meteo_get(const char *url, int timeout_s, size_t max_body, int *status, mh_buf *resp)
{
	return mh_meteo_get_ex(url, nullptr, nullptr, timeout_s, max_body, status, nullptr, resp);
}

int mh_meteo_get_ex(const char *url, const char *ent_nom, const char *ent_valeur, int timeout_s, size_t max_body,
		    int *status, int *retry_after, mh_buf *resp)
{
	return mh_meteo_get_q(url, ent_nom, ent_valeur, timeout_s, max_body, status, retry_after, nullptr, resp);
}

int mh_meteo_get_borne(const char *url, const char *ent_nom, const char *ent_valeur, int inactivite_s, int duree_s,
		       size_t max_body, int *status, int *retry_after, mh_meteo_quota *quota, mh_buf *resp)
{
	*status = 0;
	if (quota)
		*quota = (mh_meteo_quota){0};
	if (retry_after)
		*retry_after = -1;
	if (!mh_meteo_url_ok(url) || (ent_nom && !mh_meteo_entete_ok(ent_nom, ent_valeur)))
		return -1;
	int rc = -1;
	struct evhttp_uri *u = evhttp_uri_parse_with_flags(url, 0);
	struct event_base *base = nullptr;
	struct evhttp_connection *cn = nullptr;
	SSL_CTX *ctx = nullptr;
	if (!u)
		return -1;
	const char *host = evhttp_uri_get_host(u);
	bool tls = !strcmp(evhttp_uri_get_scheme(u), "https");
	int port = evhttp_uri_get_port(u);
	if (port < 0)
		port = tls ? 443 : 80;
	base = event_base_new();
	if (!base)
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
		bool ok;
		if (est_ip(host))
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
		cn = evhttp_connection_base_bufferevent_new(base, nullptr, bev, host, (uint16_t)port);
	} else {
		cn = evhttp_connection_base_new(base, nullptr, host, (uint16_t)port);
	}
	if (!cn)
		goto out;
	evhttp_connection_set_timeout(cn, inactivite_s);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, (ev_ssize_t)max_body);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	reponse a = {.status = 0, .retry_after = -1, .base = base, .resp = resp};
	struct evhttp_request *req = evhttp_request_new(fini, &a);
	if (!req)
		goto out;
	struct evkeyvalq *h = evhttp_request_get_output_headers(req);
	char hp[300];
	bool dflt = port == (tls ? 443 : 80), v6 = strchr(host, ':') != nullptr;
	if (dflt)
		snprintf(hp, sizeof hp, v6 ? "[%s]" : "%s", host);
	else
		snprintf(hp, sizeof hp, v6 ? "[%s]:%d" : "%s:%d", host, port);
	mh_buf chemin;
	mh_buf_init(&chemin, 4096);
	const char *path = evhttp_uri_get_path(u), *q = evhttp_uri_get_query(u);
	mh_buf_puts(&chemin, path && *path ? path : "/");
	if (q) {
		mh_buf_putc(&chemin, '?');
		mh_buf_puts(&chemin, q);
	}
	mh_buf_putc(&chemin, 0);
	/* client générique : aucun nom de produit ni d'installation dans les en-têtes */
	if (mh_buf_failed(&chemin) || evhttp_add_header(h, "Host", hp) || evhttp_add_header(h, "Accept", "*/*") ||
	    evhttp_add_header(h, "User-Agent", "RTK Community-hub") || evhttp_add_header(h, "Connection", "close") ||
	    (ent_nom && evhttp_add_header(h, ent_nom, ent_valeur))) {
		mh_buf_free(&chemin);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, EVHTTP_REQ_GET, chemin.data);
	mh_buf_free(&chemin);
	if (mk != 0)
		goto out; /* requête libérée par libevent */
	struct timeval plafond = {.tv_sec = duree_s};
	if (event_base_loopexit(base, &plafond) != 0)
		goto out;
	event_base_dispatch(base);
	if (a.status <= 0 || (resp && mh_buf_failed(resp)))
		goto out;
	*status = a.status;
	if (retry_after)
		*retry_after = a.retry_after;
	if (quota)
		*quota = a.q;
	rc = 0;
out:
	if (cn)
		evhttp_connection_free(cn);
	if (base)
		event_base_free(base);
	SSL_CTX_free(ctx);
	evhttp_uri_free(u);
	return rc;
}

int mh_meteo_get_q(const char *url, const char *ent_nom, const char *ent_valeur, int timeout_s, size_t max_body,
		   int *status, int *retry_after, mh_meteo_quota *quota, mh_buf *resp)
{
	return mh_meteo_get_borne(url, ent_nom, ent_valeur, timeout_s, timeout_s, max_body, status, retry_after, quota,
				  resp);
}
