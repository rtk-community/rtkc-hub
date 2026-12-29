/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu d'une base, parties sans base de données : port de crates/hub/src/survey.rs (voir
 * survey.h). Le téléchargement suit reqwest tel que le hub le règle (client sans compression
 * automatique, redirections suivies jusqu'à 10, délai 300 s, agent « RtkcHub-survey ») ; la
 * décompression suit flate2 1.1 (MultiGzDecoder, mêmes messages d'erreur).
 */
/* posix_spawn_file_actions_addclosefrom_np (glibc ≥ 2.34). */
#define _DEFAULT_SOURCE 1
#include "survey.h"

#include <dirent.h>
#include <errno.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/bufferevent_ssl.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <arpa/inet.h>
#include <math.h>
#include <openssl/ssl.h>
#include <fcntl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <spawn.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <zlib.h>

#include "chrono.h"
#include "http.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "ppp.h"
#include "ppp_cli.h"
#include "text.h"

#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_time.h"

#include "gnss_codec/gc_geo.h"

#include "mh_common.h"

extern char **environ;

/* ------------------------------------------------------------------ chemins */

char *mh_survey_dir(void)
{
	const char *v = getenv("SURVEY_DIR");
	return strdup(v ? v : "/var/lib/hub/surveys");
}

char *mh_path_join(const char *base, const char *name)
{
	if (name[0] == '/')
		return strdup(name);
	size_t bl = strlen(base);
	bool sep = bl > 0 && base[bl - 1] != '/';
	if (bl == 0)
		return strdup(name);
	size_t n = bl + (sep ? 1 : 0) + strlen(name) + 1;
	char *p = malloc(n);
	if (p)
		snprintf(p, n, "%s%s%s", base, sep ? "/" : "", name);
	return p;
}

/* Composants d'un chemin pour l'égalité et l'ordre de PathBuf : séparateurs répétés et « . »
 * intérieurs ignorés. Écrit la forme normalisée dans out. */
static void path_norm(const char *p, mh_buf *out)
{
	size_t n = strlen(p), i = 0;
	bool first = true;
	if (n && p[0] == '/') {
		mh_buf_putc(out, '/');
		i = 1;
	}
	while (i <= n) {
		size_t j = i;
		while (j < n && p[j] != '/')
			j++;
		size_t l = j - i;
		bool keep = l > 0 && !(l == 1 && p[i] == '.' && !(first && p[0] != '/'));
		if (keep) {
			if (out->len && out->data[out->len - 1] != '/')
				mh_buf_putc(out, '/');
			mh_buf_put(out, p + i, l);
		}
		if (l > 0)
			first = false;
		i = j + 1;
	}
}

static bool path_eq(const char *a, const char *b)
{
	mh_buf x, y;
	mh_buf_init(&x, 0);
	mh_buf_init(&y, 0);
	path_norm(a, &x);
	path_norm(b, &y);
	bool eq = !mh_buf_failed(&x) && !mh_buf_failed(&y) && x.len == y.len &&
		  (x.len == 0 || memcmp(x.data, y.data, x.len) == 0);
	mh_buf_free(&x);
	mh_buf_free(&y);
	return eq;
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

int mh_paths_push(mh_paths *p, const char *s)
{
	if (p->n == p->cap) {
		size_t c = p->cap ? p->cap * 2 : 8;
		char **v = realloc(p->v, c * sizeof *v);
		if (!v)
			return -1;
		p->v = v;
		p->cap = c;
	}
	p->v[p->n] = strdup(s);
	if (!p->v[p->n])
		return -1;
	p->n++;
	return 0;
}

void mh_paths_free(mh_paths *p)
{
	for (size_t i = 0; i < p->n; i++)
		free(p->v[i]);
	free(p->v);
	p->v = nullptr;
	p->n = p->cap = 0;
}

void mh_survey_products_free(mh_survey_products *p)
{
	mh_paths_free(&p->sp3);
	mh_paths_free(&p->clk);
	mh_paths_free(&p->bia);
}

/* Dernier composant (file_name) ; nullptr si aucun (« / », « .. »). */
static const char *file_name(const char *p)
{
	size_t n = strlen(p);
	while (n > 1 && p[n - 1] == '/')
		n--;
	const char *s = p;
	for (size_t i = 0; i < n; i++)
		if (p[i] == '/')
			s = p + i + 1;
	if (s >= p + n || !strncmp(s, "..", (size_t)(p + n - s) > 2 ? 3 : 2))
		return nullptr;
	return s;
}

/* ------------------------------------------------------------------ jours */

static void civil_of(int64_t days, int32_t *y, uint32_t *doy)
{
	int64_t yy, m, d;
	mh_civil_from_days(days, &yy, &m, &d);
	*y = (int32_t)yy;
	*doy = (uint32_t)(days - mh_days_from_civil(yy, 1, 1) + 1);
}

static int64_t floor_div(int64_t a, int64_t b)
{
	int64_t q = a / b;
	return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

static mh_survey_day day_of_days(int64_t days)
{
	mh_survey_day d;
	civil_of(days, &d.year, &d.doy);
	ge_epoch e = ge_epoch_from_unix_utc((double)(days * 86400), nullptr);
	double tow;
	ge_epoch_to_gps(e, &d.week, &tow);
	return d;
}

mh_survey_day mh_survey_day_of(mh_hdate t)
{
	return day_of_days(floor_div(t.secs, 86400));
}

mh_survey_day *mh_survey_days(mh_hdate a, mh_hdate b, size_t *n)
{
	int64_t da = floor_div(a.secs, 86400), db = floor_div(b.secs, 86400);
	*n = 0;
	size_t cnt = db >= da ? (size_t)(db - da + 1) : 0;
	mh_survey_day *v = malloc((cnt ? cnt : 1) * sizeof *v);
	if (!v)
		return nullptr;
	for (int64_t d = da; d <= db; d++)
		v[(*n)++] = day_of_days(d);
	return v;
}

/* str::replace : toutes les occurrences de `pat` remplacées dans `s`. */
static void replace_all(const char *s, const char *pat, const char *by, mh_buf *out)
{
	size_t pl = strlen(pat);
	const char *p = s;
	for (;;) {
		const char *q = strstr(p, pat);
		if (!q) {
			mh_buf_puts(out, p);
			return;
		}
		mh_buf_put(out, p, (size_t)(q - p));
		mh_buf_puts(out, by);
		p = q + pl;
	}
}

void mh_survey_fill(const mh_survey_day *d, const char *tpl, mh_buf *out)
{
	char y[24], dd[24], w[24];
	snprintf(y, sizeof y, "%04d", (int)d->year);
	snprintf(dd, sizeof dd, "%03u", (unsigned)d->doy);
	snprintf(w, sizeof w, "%04lld", (long long)d->week);
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	replace_all(tpl, "{yyyy}", y, &a);
	replace_all(mh_buf_failed(&a) ? "" : a.data, "{ddd}", dd, &b);
	replace_all(mh_buf_failed(&b) ? "" : b.data, "{wwww}", w, out);
	mh_buf_free(&a);
	mh_buf_free(&b);
}

/* ------------------------------------------------------------------ familles */

static const char *const CODE_FIN_O[] = {
    "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_05M_ORB.SP3"};
static const char *const CODE_FIN_C[] = {
    "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK",
    "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_05S_CLK.CLK"};
static const char *const CODE_FIN_B[] = {
    "https://www.aiub.unibe.ch/download/CODE/{yyyy}/COD0OPSFIN_{yyyy}{ddd}0000_01D_01D_OSB.BIA"};
static const char *const IGN_FIN_O[] = {
    "https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_15M_ORB.SP3"};
static const char *const IGN_FIN_C[] = {
    "https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK"};
static const char *const BKG_FIN_O[] = {
    "https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_15M_ORB.SP3"};
static const char *const BKG_FIN_C[] = {
    "https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSFIN_{yyyy}{ddd}0000_01D_30S_CLK.CLK"};
static const char *const CODE_RAP_O[] = {
    "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_05M_ORB.SP3"};
static const char *const CODE_RAP_C[] = {
    "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_30S_CLK.CLK",
    "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_05S_CLK.CLK"};
static const char *const CODE_RAP_B[] = {
    "https://www.aiub.unibe.ch/download/CODE/COD0OPSRAP_{yyyy}{ddd}0000_01D_01D_OSB.BIA"};
static const char *const IGN_RAP_O[] = {
    "https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3"};
static const char *const IGN_RAP_C[] = {
    "https://igs.ign.fr/pub/igs/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_05M_CLK.CLK"};
static const char *const BKG_RAP_O[] = {
    "https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_15M_ORB.SP3"};
static const char *const BKG_RAP_C[] = {
    "https://igs.bkg.bund.de/root_ftp/IGS/products/{wwww}/IGS0OPSRAP_{yyyy}{ddd}0000_01D_05M_CLK.CLK"};

#define N(a) (sizeof(a) / sizeof *(a))
static const mh_survey_family FAMILIES[] = {
    {"CODE final", "final", CODE_FIN_O, N(CODE_FIN_O), CODE_FIN_C, N(CODE_FIN_C), CODE_FIN_B, N(CODE_FIN_B)},
    {"IGS final (IGN)", "final", IGN_FIN_O, N(IGN_FIN_O), IGN_FIN_C, N(IGN_FIN_C), nullptr, 0},
    {"IGS final (BKG)", "final", BKG_FIN_O, N(BKG_FIN_O), BKG_FIN_C, N(BKG_FIN_C), nullptr, 0},
    {"CODE rapide", "rapid", CODE_RAP_O, N(CODE_RAP_O), CODE_RAP_C, N(CODE_RAP_C), CODE_RAP_B, N(CODE_RAP_B)},
    {"IGS rapide (IGN)", "rapid", IGN_RAP_O, N(IGN_RAP_O), IGN_RAP_C, N(IGN_RAP_C), nullptr, 0},
    {"IGS rapide (BKG)", "rapid", BKG_RAP_O, N(BKG_RAP_O), BKG_RAP_C, N(BKG_RAP_C), nullptr, 0},
};

const mh_survey_family *mh_survey_families(size_t *n)
{
	*n = N(FAMILIES);
	return FAMILIES;
}

/* ------------------------------------------------------------------ client HTTP (GET) */

#define FETCH_TIMEOUT_S 300
#define FETCH_MAX_REDIRECTS 10
/* Un produit (orbites, horloges, biais) : quelques dizaines de Mio. Au-delà de ces plafonds le
 * fichier est refusé (serveur fautif, ou archive qui se décompresse sans fin). */
#define PRODUIT_MAX ((size_t)256 * 1024 * 1024)
#define PRODUIT_DECOMPRESSE_MAX ((size_t)1024 * 1024 * 1024)

typedef struct {
	int status;
	struct event_base *base;
	mh_buf *body;
	char *location;
} get_answer;

static void on_get(struct evhttp_request *req, void *arg)
{
	get_answer *a = arg;
	a->status = req ? evhttp_request_get_response_code(req) : 0;
	if (req && a->status > 0) {
		const char *loc = evhttp_find_header(evhttp_request_get_input_headers(req), "Location");
		if (loc)
			a->location = strdup(loc);
		struct evbuffer *in = evhttp_request_get_input_buffer(req);
		size_t n = evbuffer_get_length(in);
		unsigned char *p = n ? evbuffer_pullup(in, (ev_ssize_t)n) : nullptr;
		if (n && !p)
			a->body->failed = true;
		else if (n)
			mh_buf_put(a->body, p, n);
	}
	event_base_loopexit(a->base, nullptr);
}

static bool is_ip(const char *h)
{
	unsigned char b[16];
	return inet_pton(AF_INET, h, b) == 1 || inet_pton(AF_INET6, h, b) == 1;
}

/* Un GET sans suivre de redirection : 0 et le statut (corps, Location), ou -1 (connexion). */
static int get_once(const char *url, int *status, mh_buf *body, char **location)
{
	*status = 0;
	*location = nullptr;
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
		cn = evhttp_connection_base_bufferevent_new(base, nullptr, bev, host, (uint16_t)port);
	} else {
		cn = evhttp_connection_base_new(base, nullptr, host, (uint16_t)port);
	}
	if (!cn)
		goto out;
	evhttp_connection_set_timeout(cn, FETCH_TIMEOUT_S);
	evhttp_connection_set_retries(cn, 0);
	evhttp_connection_set_max_body_size(cn, (ev_ssize_t)PRODUIT_MAX);
	evhttp_connection_set_max_headers_size(cn, (ev_ssize_t)MH_HTTPC_MAX_HEAD);
	get_answer a = {0, base, body, nullptr};
	struct evhttp_request *req = evhttp_request_new(on_get, &a);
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
	if (mh_buf_failed(&uri) || evhttp_add_header(h, "user-agent", "RtkcHub-survey") ||
	    evhttp_add_header(h, "accept", "*/*") || evhttp_add_header(h, "host", hostport)) {
		mh_buf_free(&uri);
		evhttp_request_free(req);
		goto out;
	}
	int mk = evhttp_make_request(cn, req, EVHTTP_REQ_GET, uri.data);
	mh_buf_free(&uri);
	if (mk != 0)
		goto out;
	event_base_dispatch(base);
	if (a.status <= 0) {
		free(a.location);
		goto out;
	}
	*status = a.status;
	*location = a.location;
	rc = 0;
out:
	if (cn)
		evhttp_connection_free(cn);
	if (base)
		event_base_free(base);
	SSL_CTX_free(ctx);
	if (u)
		evhttp_uri_free(u);
	return rc;
}

/* Adresse de la redirection `loc` depuis `base` (absolue, sans schéma, absolue au chemin ou
 * relative au dossier). */
static char *resolve(const char *base, const char *loc)
{
	if (!strncmp(loc, "http://", 7) || !strncmp(loc, "https://", 8))
		return strdup(loc);
	const char *se = strstr(base, "://");
	if (!se)
		return nullptr;
	mh_buf b;
	mh_buf_init(&b, 0);
	if (loc[0] == '/' && loc[1] == '/') {
		mh_buf_put(&b, base, (size_t)(se - base) + 1);
		mh_buf_puts(&b, loc);
	} else {
		const char *auth = se + 3;
		const char *pe = auth + strcspn(auth, "/?#");
		if (loc[0] == '/') {
			mh_buf_put(&b, base, (size_t)(pe - base));
			mh_buf_puts(&b, loc);
		} else {
			const char *pq = pe + strcspn(pe, "?#");
			const char *slash = pe;
			for (const char *c = pe; c < pq; c++)
				if (*c == '/')
					slash = c + 1;
			if (slash == pe) {
				mh_buf_put(&b, base, (size_t)(pe - base));
				mh_buf_putc(&b, '/');
			} else
				mh_buf_put(&b, base, (size_t)(slash - base));
			mh_buf_puts(&b, loc);
		}
	}
	size_t n;
	char *r = mh_buf_failed(&b) ? nullptr : mh_buf_steal(&b, &n);
	mh_buf_free(&b);
	return r;
}

/* client.get(url).send() : 0 et la réponse finale (redirections suivies), ou -1 (erreur). */
static int http_get(const char *url, int *status, mh_buf *body)
{
	char *cur = strdup(url);
	if (!cur)
		return -1;
	for (int hop = 0;; hop++) {
		char *loc = nullptr;
		mh_buf_reset(body);
		if (get_once(cur, status, body, &loc) != 0) {
			free(cur);
			return -1;
		}
		bool redirect = (*status == 301 || *status == 302 || *status == 303 || *status == 307 ||
				 *status == 308) &&
				loc;
		if (!redirect) {
			free(loc);
			free(cur);
			return 0;
		}
		if (hop >= FETCH_MAX_REDIRECTS) {
			free(loc);
			free(cur);
			return -1;
		}
		char *next = resolve(cur, loc);
		free(loc);
		free(cur);
		if (!next)
			return -1;
		cur = next;
	}
}

/* ------------------------------------------------------------------ gzip (flate2) */

#define FTEXT_MASK 0xE0
#define FHCRC 0x02
#define FEXTRA 0x04
#define FNAME 0x08
#define FCOMMENT 0x10
#define MAX_HEADER_BUF 65535

static const char *const E_EOF = "unexpected end of file";
static const char *const E_HEADER = "invalid gzip header";
static const char *const E_CORRUPT = "corrupt gzip stream does not have a matching checksum";

/* read_to_nul : vrai et *pos après le NUL ; faux et le message sinon. */
static bool to_nul(const uint8_t *p, size_t n, size_t *pos, const char **e)
{
	size_t len = 0;
	for (;;) {
		if (*pos >= n) {
			*e = E_EOF;
			return false;
		}
		uint8_t c = p[(*pos)++];
		if (c == 0)
			return true;
		if (len == MAX_HEADER_BUF) {
			*e = "gzip header field too long";
			return false;
		}
		len++;
	}
}

/* MultiGzDecoder::new(body).read_to_end : 0, ou -1 et le message d'io::Error de flate2. */
int mh_survey_gunzip(const uint8_t *p, size_t n, mh_buf *out, const char **e)
{
	size_t pos = 0;
	for (;;) {
		size_t h0 = pos;
		if (n - pos < 10) {
			*e = E_EOF;
			return -1;
		}
		if (p[pos] != 0x1f || p[pos + 1] != 0x8b || p[pos + 2] != 8 || (p[pos + 3] & FTEXT_MASK)) {
			*e = E_HEADER;
			return -1;
		}
		uint8_t flags = p[pos + 3];
		pos += 10;
		if (flags & FEXTRA) {
			if (n - pos < 2) {
				*e = E_EOF;
				return -1;
			}
			size_t xlen = (size_t)p[pos] | ((size_t)p[pos + 1] << 8);
			pos += 2;
			if (n - pos < xlen) {
				*e = E_EOF;
				return -1;
			}
			pos += xlen;
		}
		if ((flags & FNAME) && !to_nul(p, n, &pos, e))
			return -1;
		if ((flags & FCOMMENT) && !to_nul(p, n, &pos, e))
			return -1;
		if (flags & FHCRC) {
			if (n - pos < 2) {
				*e = E_EOF;
				return -1;
			}
			uLong c = crc32(0L, p + h0, (uInt)(pos - h0));
			unsigned stored = (unsigned)p[pos] | ((unsigned)p[pos + 1] << 8);
			if ((c & 0xFFFF) != stored) {
				*e = E_CORRUPT;
				return -1;
			}
			pos += 2;
		}
		/* corps : deflate brut */
		z_stream z;
		memset(&z, 0, sizeof z);
		if (inflateInit2(&z, -15) != Z_OK) {
			*e = "corrupt deflate stream";
			return -1;
		}
		/* miniz_oxide (flate2) décode dans un anneau de 32 Kio remis à zéro à chaque membre : une
		 * distance qui remonte avant le début des données y lit des zéros au lieu d'être refusée.
		 * Même chose ici avec un dictionnaire de 32 Kio de zéros. */
		static const unsigned char zeros[32768];
		if (inflateSetDictionary(&z, zeros, sizeof zeros) != Z_OK) {
			inflateEnd(&z);
			*e = "corrupt deflate stream";
			return -1;
		}
		uLong crc = crc32(0L, Z_NULL, 0);
		uint32_t amount = 0;
		unsigned char tmp[1 << 16];
		int zr = Z_OK;
		for (;;) {
			size_t avail = n - pos;
			z.next_in = (Bytef *)(uintptr_t)(p + pos);
			z.avail_in = avail > (1u << 30) ? (1u << 30) : (uInt)avail;
			z.next_out = tmp;
			z.avail_out = sizeof tmp;
			zr = inflate(&z, Z_NO_FLUSH);
			size_t used = (avail > (1u << 30) ? (1u << 30) : avail) - z.avail_in;
			size_t got = sizeof tmp - z.avail_out;
			pos += used;
			if (got) {
				mh_buf_put(out, tmp, got);
				crc = crc32(crc, tmp, (uInt)got);
				amount += (uint32_t)got;
			}
			if (zr == Z_STREAM_END)
				break;
			if (zr == Z_DATA_ERROR || zr == Z_STREAM_ERROR || zr == Z_NEED_DICT || zr == Z_MEM_ERROR) {
				inflateEnd(&z);
				*e = "corrupt deflate stream";
				return -1;
			}
			if (used == 0 && got == 0 && pos >= n) {
				inflateEnd(&z);
				*e = "incomplete deflate stream";
				return -1;
			}
		}
		inflateEnd(&z);
		if (n - pos < 8) {
			*e = E_EOF;
			return -1;
		}
		uint32_t s_crc = (uint32_t)p[pos] | ((uint32_t)p[pos + 1] << 8) | ((uint32_t)p[pos + 2] << 16) |
				 ((uint32_t)p[pos + 3] << 24);
		uint32_t s_amt = (uint32_t)p[pos + 4] | ((uint32_t)p[pos + 5] << 8) | ((uint32_t)p[pos + 6] << 16) |
				 ((uint32_t)p[pos + 7] << 24);
		pos += 8;
		if (s_crc != (uint32_t)crc || s_amt != amount) {
			*e = E_CORRUPT;
			return -1;
		}
		if (pos >= n)
			return 0;
	}
}

/* Path::with_extension("part"). */
static char *with_part(const char *dest)
{
	const char *name = file_name(dest);
	size_t dl = strlen(dest);
	size_t stem_end = dl;
	if (name) {
		size_t nl = strlen(name);
		while (nl > 1 && name[nl - 1] == '/')
			nl--;
		const char *dot = nullptr;
		for (size_t i = 1; i < nl; i++)
			if (name[i] == '.')
				dot = name + i;
		stem_end = (size_t)((dot ? dot : name + nl) - dest);
	}
	size_t n = stem_end + 6;
	char *r = malloc(n);
	if (r)
		snprintf(r, n, "%.*s.part", (int)stem_end, dest);
	return r;
}

int mh_survey_fetch(const char *url, const char *dest, char *err, size_t el)
{
	struct stat sb;
	if (stat(dest, &sb) == 0)
		return 1;
	for (int k = 0; k < 2; k++) {
		bool gz = k == 0;
		mh_buf u;
		mh_buf_init(&u, 0);
		mh_buf_puts(&u, url);
		if (gz)
			mh_buf_puts(&u, ".gz");
		if (mh_buf_failed(&u)) {
			mh_buf_free(&u);
			continue;
		}
		mh_buf body;
		mh_buf_init(&body, PRODUIT_MAX);
		int status = 0;
		if (http_get(u.data, &status, &body) != 0 || mh_buf_failed(&body)) {
			mh_debug("levé : %s : erreur de requête", u.data);
			mh_buf_free(&body);
			mh_buf_free(&u);
			continue;
		}
		if (status < 200 || status > 299) {
			mh_buf_free(&body);
			mh_buf_free(&u);
			continue;
		}
		mh_buf data;
		mh_buf_init(&data, PRODUIT_DECOMPRESSE_MAX);
		const uint8_t *b = (const uint8_t *)(body.data ? body.data : "");
		if (gz || (body.len >= 2 && b[0] == 0x1f && b[1] == 0x8b)) {
			const char *e = nullptr;
			if (mh_survey_gunzip(b, body.len, &data, &e) != 0 || mh_buf_failed(&data)) {
				snprintf(err, el, "%s : décompression : %s", u.data, e ? e : "out of memory");
				mh_buf_free(&data);
				mh_buf_free(&body);
				mh_buf_free(&u);
				return -1;
			}
		} else
			mh_buf_put(&data, body.data, body.len);
		mh_buf_free(&body);
		if (data.len < 200 || data.data[0] == '<') {
			mh_buf_free(&data);
			mh_buf_free(&u);
			continue;
		}
		char *tmp = with_part(dest);
		if (!tmp) {
			mh_cli_ioerr(ENOMEM, err, el);
			mh_buf_free(&data);
			mh_buf_free(&u);
			return -1;
		}
		int wr = mh_cli_write(tmp, data.data, data.len, err, el);
		mh_buf_free(&data);
		if (wr == 0 && rename(tmp, dest) != 0) {
			mh_cli_ioerr(errno, err, el);
			wr = -1;
		}
		free(tmp);
		mh_buf_free(&u);
		if (wr != 0)
			return -1;
		mh_info("levé : produit %s", dest);
		return 1;
	}
	return 0;
}

/* ------------------------------------------------------------------ produits */

typedef struct {
	char *path, *upper; /* chemin, nom en majuscules ASCII (lossy) */
} dir_entry;

static int cmp_entry(const void *a, const void *b)
{
	const dir_entry *x = a, *y = b;
	return strcmp(x->path, y->path);
}

static bool ends_with(const char *s, const char *suf)
{
	size_t n = strlen(s), m = strlen(suf);
	return n >= m && !memcmp(s + n - m, suf, m);
}

int mh_survey_manual_products(const char *dir, const mh_survey_day *days, size_t nd, mh_survey_products *out)
{
	memset(out, 0, sizeof *out);
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	dir_entry *ents = nullptr;
	size_t ne = 0, cap = 0;
	int rc = 0;
	struct dirent *de;
	while ((de = readdir(d))) {
		if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
			continue;
		if (ne == cap) {
			size_t c = cap ? cap * 2 : 32;
			dir_entry *p = realloc(ents, c * sizeof *p);
			if (!p) {
				rc = -1;
				goto done;
			}
			ents = p;
			cap = c;
		}
		mh_buf u;
		mh_buf_init(&u, 0);
		mh_utf8_lossy(de->d_name, strlen(de->d_name), &u);
		for (size_t i = 0; i < u.len; i++)
			if (u.data[i] >= 'a' && u.data[i] <= 'z')
				u.data[i] = (char)(u.data[i] - 32);
		size_t ul;
		ents[ne].upper = mh_buf_failed(&u) ? nullptr : mh_buf_steal(&u, &ul);
		mh_buf_free(&u);
		ents[ne].path = mh_path_join(dir, de->d_name);
		if (!ents[ne].upper || !ents[ne].path) {
			free(ents[ne].upper);
			free(ents[ne].path);
			rc = -1;
			goto done;
		}
		ne++;
	}
	if (ne)
		qsort(ents, ne, sizeof *ents, cmp_entry);
	out->family = "dépôt manuel";
	out->kind = "final";
	for (size_t k = 0; k < nd; k++) {
		char tag[32];
		snprintf(tag, sizeof tag, "%04d%03u", (int)days[k].year, (unsigned)days[k].doy);
		const char *suffix[3] = {"ORB.SP3", "CLK.CLK", ".BIA"};
		mh_paths *lists[3] = {&out->sp3, &out->clk, &out->bia};
		for (int s = 0; s < 3; s++) {
			const char *pick = nullptr;
			for (size_t i = 0; i < ne && !pick; i++)
				if (strstr(ents[i].upper, tag) && ends_with(ents[i].upper, suffix[s]))
					pick = ents[i].path;
			if (!pick && s < 2) {
				mh_survey_products_free(out);
				rc = 0;
				goto done;
			}
			if (pick && mh_paths_push(lists[s], pick) != 0) {
				mh_survey_products_free(out);
				rc = -1;
				goto done;
			}
		}
	}
	rc = 1;
done:
	for (size_t i = 0; i < ne; i++) {
		free(ents[i].path);
		free(ents[i].upper);
	}
	free(ents);
	closedir(d);
	return rc;
}

/* create_dir_all : 0, ou -1 et le message d'io::Error. */
static int mkdir_all(const char *path, char *err, size_t el)
{
	size_t n = strlen(path);
	char *p = strdup(path);
	if (!p) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	for (size_t i = 1; i <= n; i++) {
		if (i < n && p[i] != '/')
			continue;
		char c = p[i];
		p[i] = 0;
		if (mkdir(p, 0777) != 0 && errno != EEXIST) {
			int e = errno;
			free(p);
			mh_cli_ioerr(e, err, el);
			return -1;
		}
		p[i] = c;
	}
	struct stat sb;
	if (stat(path, &sb) != 0 || !S_ISDIR(sb.st_mode)) {
		int e = stat(path, &sb) != 0 ? errno : EEXIST;
		free(p);
		mh_cli_ioerr(e, err, el);
		return -1;
	}
	free(p);
	return 0;
}

int mh_survey_find_products_in(const mh_survey_family *fams, size_t nf, const mh_survey_day *days, size_t nd,
			       bool want_final_only, mh_survey_products *out, char *err, size_t el)
{
	memset(out, 0, sizeof *out);
	char *sd = mh_survey_dir();
	char *pdir = sd ? mh_path_join(sd, "products") : nullptr;
	free(sd);
	if (!pdir) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	int rc = -1;
	if (mkdir_all(pdir, err, el) != 0)
		goto out;
	char *man = mh_path_join(pdir, "manuel");
	if (!man) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	int m = mh_survey_manual_products(man, days, nd, out);
	free(man);
	if (m == 1) {
		rc = 1;
		goto out;
	}
	if (m < 0) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	const char *dl = getenv("SURVEY_DOWNLOAD");
	if (dl && !strcmp(dl, "0")) {
		rc = 0;
		goto out;
	}
	for (size_t f = 0; f < nf; f++) {
		const mh_survey_family *fa = &fams[f];
		if (want_final_only && strcmp(fa->kind, "final") != 0)
			continue;
		mh_survey_products p;
		memset(&p, 0, sizeof p);
		p.family = fa->name;
		p.kind = fa->kind;
		bool skip = false;
		for (size_t k = 0; k < nd && !skip; k++) {
			const char *const *lists[3] = {fa->orbit, fa->clock, fa->bias};
			size_t nl[3] = {fa->n_orbit, fa->n_clock, fa->n_bias};
			mh_paths *outs[3] = {&p.sp3, &p.clk, &p.bia};
			for (int s = 0; s < 3 && !skip; s++) {
				bool got = false;
				for (size_t t = 0; t < nl[s] && !got; t++) {
					mh_buf url;
					mh_buf_init(&url, 0);
					mh_survey_fill(&days[k], lists[s][t], &url);
					if (mh_buf_failed(&url)) {
						mh_buf_free(&url);
						mh_survey_products_free(&p);
						mh_cli_ioerr(ENOMEM, err, el);
						goto out;
					}
					const char *slash = strrchr(url.data, '/');
					const char *name = slash ? slash + 1 : url.data;
					char *dest = mh_path_join(pdir, name);
					int r = dest ? mh_survey_fetch(url.data, dest, err, el) : -1;
					if (!dest)
						mh_cli_ioerr(ENOMEM, err, el);
					mh_buf_free(&url);
					if (r < 0) {
						free(dest);
						mh_survey_products_free(&p);
						goto out;
					}
					if (r == 1) {
						if (mh_paths_push(outs[s], dest) != 0) {
							free(dest);
							mh_survey_products_free(&p);
							mh_cli_ioerr(ENOMEM, err, el);
							goto out;
						}
						got = true;
					}
					free(dest);
				}
				if (s < 2 && !got)
					skip = true;
			}
		}
		if (skip) {
			mh_survey_products_free(&p);
			continue;
		}
		*out = p;
		rc = 1;
		goto out;
	}
	rc = 0;
out:
	free(pdir);
	return rc;
}

int mh_survey_find_products(const mh_survey_day *days, size_t nd, bool want_final_only, mh_survey_products *out,
			    char *err, size_t el)
{
	return mh_survey_find_products_in(FAMILIES, N(FAMILIES), days, nd, want_final_only, out, err, el);
}

/* ------------------------------------------------------------------ résultat */

static bool v3(const json_t *v, double out[3])
{
	if (!json_is_array(v) || json_array_size(v) < 3)
		return false;
	for (size_t i = 0; i < 3; i++) {
		const json_t *x = json_array_get(v, i);
		if (!json_is_number(x))
			return false;
		out[i] = json_number_value(x);
	}
	return true;
}

static const json_t *at(const json_t *o, const char *k)
{
	return json_is_object(o) ? json_object_get(o, k) : nullptr;
}

static bool num(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static json_t *llh(const double p[3])
{
	ge_geodetic g = ge_geodetic_from_ecef(p);
	double v[3] = {gc_to_degrees(g.lat), gc_to_degrees(g.lon), g.h};
	return mh_cli_jv(v, 3);
}

static json_t *pts(ge_ref_frame f, ge_epoch t, const double arp[3], const double *marker, const double *l1)
{
	json_t *o = json_object();
	double x[3];
	ge_ref_frame_from_itrf2020(f, arp, t, x);
	json_object_set_new(o, "arp", mh_cli_jv(x, 3));
	json_object_set_new(o, "arp_llh", llh(x));
	if (marker) {
		ge_ref_frame_from_itrf2020(f, marker, t, x);
		json_object_set_new(o, "marker", mh_cli_jv(x, 3));
		json_object_set_new(o, "marker_llh", llh(x));
	} else {
		json_object_set_new(o, "marker", json_null());
		json_object_set_new(o, "marker_llh", json_null());
	}
	if (l1) {
		ge_ref_frame_from_itrf2020(f, l1, t, x);
		json_object_set_new(o, "l1_pc", mh_cli_jv(x, 3));
		json_object_set_new(o, "l1_pc_llh", llh(x));
	} else {
		json_object_set_new(o, "l1_pc", json_null());
		json_object_set_new(o, "l1_pc_llh", json_null());
	}
	return o;
}

/* time::Duration b - a : secondes et nanosecondes de même signe (|ns| < 10^9). */
static void duration(mh_hdate a, mh_hdate b, int64_t *ds, int64_t *dn)
{
	*ds = b.secs - a.secs;
	*dn = (int64_t)b.nanos - a.nanos;
	if (*ds > 0 && *dn < 0) {
		(*ds)--;
		*dn += 1000000000;
	} else if (*ds < 0 && *dn > 0) {
		(*ds)++;
		*dn -= 1000000000;
	}
}

double mh_survey_hours(mh_hdate a, mh_hdate b)
{
	int64_t ds, dn;
	duration(a, b, &ds, &dn);
	/* whole_minutes : secondes entières (vers zéro) / 60 (vers zéro) */
	return (double)(ds / 60) / 60.0;
}

void mh_hdate_display(mh_hdate t, mh_buf *out)
{
	int64_t days = floor_div(t.secs, 86400), sod = t.secs - days * 86400;
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	if (y >= 0 && y <= 9999)
		mh_buf_putf(out, "%04lld", (long long)y);
	else
		mh_buf_putf(out, "%+05lld", (long long)y);
	mh_buf_putf(out, "-%02lld-%02lld %02lld:%02lld:%02lld", (long long)m, (long long)d, (long long)(sod / 3600),
		    (long long)(sod / 60 % 60), (long long)(sod % 60));
	int32_t ns = t.nanos;
	if (ns != 0) {
		if (ns % 1000000 == 0)
			mh_buf_putf(out, ".%03d", ns / 1000000);
		else if (ns % 1000 == 0)
			mh_buf_putf(out, ".%06d", ns / 1000);
		else
			mh_buf_putf(out, ".%09d", ns);
	}
	mh_buf_puts(out, " UTC");
}

static int par_valeur(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

bool mh_survey_step(const json_t *epochs, double *step)
{
	size_t n = json_array_size(epochs), m = 0;
	double *d = n > 2 ? malloc((n - 1) * sizeof *d) : nullptr;
	if (!d)
		return false;
	double avant = NAN;
	for (size_t i = 0; i < n; i++) {
		double t;
		if (!num(at(json_array_get(epochs, i), "t_gps"), &t))
			break;
		if (t - avant > 0.0)
			d[m++] = t - avant;
		avant = t;
	}
	/* Cadence du moment : valeur du milieu des onze intervalles autour de chacun. Un intervalle plus long est une
	 * lacune et compte pour cette cadence ; une base qui change de cadence garde donc sa vraie durée. Moins de la
	 * moitié des intervalles à 10 % près de leur cadence : pas de cadence régulière. */
	bool ok = m == n - 1;
	if (ok) {
		double utile = 0.0;
		size_t proches = 0;
		for (size_t i = 0; i < m; i++) {
			double v[11];
			size_t k = 0;
			for (size_t j = i < 5 ? 0 : i - 5; j < m && j <= i + 5; j++)
				v[k++] = d[j];
			qsort(v, k, sizeof *v, par_valeur);
			double cadence = v[(k - 1) / 2];
			utile += fmin(d[i], cadence);
			proches += fabs(d[i] - cadence) <= 0.1 * cadence;
		}
		*step = utile / (double)m;
		ok = 2 * proches >= m;
	}
	free(d);
	return ok;
}

/* Dernière solution d'un calcul et position qu'il retient : la moyenne des solutions fixées si la moitié au
 * moins des solutions le sont, sinon la dernière. Faux : calcul sans solution. */
static bool retenue(const json_t *sum, double derniere[3], double pos[3], bool *moyenne)
{
	const json_t *last = at(sum, "last");
	if (!num(at(last, "x"), &derniere[0]) || !num(at(last, "y"), &derniere[1]) || !num(at(last, "z"), &derniere[2]))
		return false;
	double n_sol = 0.0, n_fix = 0.0, m[3];
	if (!num(at(sum, "solutions"), &n_sol))
		n_sol = 0.0;
	if (!num(at(sum, "fixed"), &n_fix))
		n_fix = 0.0;
	*moyenne = v3(at(sum, "fixed_mean_ecef"), m) && n_sol > 0.0 && n_fix / n_sol >= 0.5;
	memcpy(pos, *moyenne ? m : derniere, 3 * sizeof *pos);
	return true;
}

json_t *mh_survey_assemble(const json_t *sum, const mh_survey_input *j, const mh_survey_products *p)
{
	const json_t *last = at(sum, "last");
	double st[3], pos[3];
	bool moyenne;
	if (!retenue(sum, st, pos, &moyenne))
		return nullptr;
	double n_sol = 0.0, n_fix = 0.0;
	if (!num(at(sum, "solutions"), &n_sol))
		n_sol = 0.0;
	if (!num(at(sum, "fixed"), &n_fix))
		n_fix = 0.0;
	const char *solution =
	    moyenne ? "fixée (moyenne des solutions fixées)" : "flottante (estimation statique finale)";
	double sigma[3];
	const char *sk[3] = {"sigma_e", "sigma_n", "sigma_u"};
	for (int k = 0; k < 3; k++)
		if ((moyenne && !json_is_true(at(last, "fixed"))) || !num(at(last, sk[k]), &sigma[k]))
			sigma[k] = NAN;
	ge_geodetic geo = ge_geodetic_from_ecef(pos);
	double arp[3], marker[3];
	bool has_marker = j->has_arp_height;
	if (has_marker) {
		memcpy(marker, pos, sizeof marker);
		double d[3], up[3] = {0.0, 0.0, j->arp_height_m};
		ge_geodetic_from_enu(&geo, up, d);
		for (int k = 0; k < 3; k++)
			arp[k] = pos[k] + d[k];
	} else
		memcpy(arp, pos, sizeof arp);
	json_t *warnings = json_array();
	const json_t *ant = at(sum, "antenna");
	double pco[3], l1[3];
	bool has_l1 = v3(at(at(ant, "pco_neu"), "G1"), pco);
	if (has_l1) {
		double d[3], enu[3] = {pco[1], pco[0], pco[2]};
		ge_geodetic_from_enu(&geo, enu, d);
		for (int k = 0; k < 3; k++)
			l1[k] = arp[k] + d[k];
	}
	mh_buf w;
	mh_buf_init(&w, 0);
	if (json_is_string(at(ant, "name"))) {
	} else if (j->antenna && !mh_survey_is_null_antenna(j->antenna, strlen(j->antenna))) {
		mh_buf_putf(&w,
			    "antenne « %s » absente des fichiers ANTEX : position du centre de phase, hauteur incertaine "
			    "de plusieurs centimètres",
			    j->antenna);
		json_array_append_new(warnings, json_string(w.data));
	} else
		json_array_append_new(warnings,
				      json_string("aucun modèle d'antenne (ADVNULLANTENNA) : la position est celle du "
						  "centre de phase sans ionosphère, pas de l'ARP ; déclarer l'antenne "
						  "réelle"));
	const json_t *po = at(ant, "pco_neu");
	if (json_is_object(po)) {
		bool g1 = json_object_get(po, "G1") != nullptr, g2 = json_object_get(po, "G2") != nullptr;
		if (!g1 || !g2) {
			mh_buf_reset(&w);
			mh_buf_puts(&w, "calibration d'antenne sans ");
			if (!g1 && !g2)
				mh_buf_puts(&w, "G1 ni G2");
			else
				mh_buf_puts(&w, !g1 ? "G1" : "G2");
			mh_buf_puts(&w, " : valeurs de la bande voisine utilisées, hauteur incertaine de 1 à 3 cm");
			json_array_append_new(warnings, json_string(w.data));
		}
	}
	if (!strcmp(p->kind, "rapid"))
		json_array_append_new(warnings, json_string("produits rapides : recalcul automatique avec les produits "
							    "finaux (environ deux semaines après)"));
	if (p->bia.n == 0)
		json_array_append_new(warnings, json_string("sans biais de phase (OSB) : ambiguïtés flottantes"));
	/* Durée utile, sans les lacunes : nombre de solutions fois leur pas (run_post le mesure : 30 s, ou plus
	 * pour une base plus lente). Pas inconnu : aucune durée. Résumé sans ce champ : pas du calcul, 30 s. */
	const json_t *pas = at(sum, "step_s");
	double pas_s = 30.0;
	bool connue = !pas || num(pas, &pas_s);
	double hours = connue ? fmin(mh_survey_hours(j->starts_at, j->ends_at), n_sol * pas_s / 3600.0) : NAN;
	if (!connue && n_sol < 3.0)
		json_array_append_new(warnings, json_string("trop peu de solutions, durée utile inconnue : 24 h recommandées "
							    "pour le centimètre en hauteur"));
	else if (!connue)
		json_array_append_new(warnings, json_string("mesures irrégulières, durée utile inconnue : 24 h recommandées "
							    "pour le centimètre en hauteur"));
	else if (hours < 23.0) {
		mh_buf_reset(&w);
		mh_buf_puts(&w, "session de ");
		mh_fmt_fixed(&w, hours, 1, false);
		mh_buf_puts(&w, " h : 24 h recommandées pour le centimètre en hauteur");
		json_array_append_new(warnings, json_string(w.data));
	}
	mh_buf_free(&w);
	/* époque moyenne : starts + (ends - starts) / 2, division du Duration vers zéro */
	int64_t ds, dn;
	duration(j->starts_at, j->ends_at, &ds, &dn);
	/* (ds·10⁹ + dn) / 2 vers zéro, ds et dn de même signe */
	int64_t inner = (ds % 2) * 1000000000 + dn;
	int64_t half_s = ds / 2, half_n = inner / 2;
	int64_t mid_s = j->starts_at.secs + half_s, mid_n = j->starts_at.nanos + half_n;
	mid_s += mid_n >= 0 ? mid_n / 1000000000 : -((-mid_n + 999999999) / 1000000000);
	ge_epoch t = ge_epoch_from_unix_utc((double)mid_s, nullptr);
	double year = ge_decimal_year(t);
	json_t *r = json_object();
	json_object_set_new(r, "epoch_year", mh_cli_jf(year));
	json_object_set_new(r, "itrf2020",
			    pts(GE_FRAME_ITRF2020, t, arp, has_marker ? marker : nullptr, has_l1 ? l1 : nullptr));
	json_object_set_new(r, "etrf2000",
			    pts(GE_FRAME_ETRF2000, t, arp, has_marker ? marker : nullptr, has_l1 ? l1 : nullptr));
	json_object_set_new(r, "sigma_enu", mh_cli_jv(sigma, 3));
	json_object_set_new(r, "solution", json_string(solution));
	json_object_set_new(r, "solutions", mh_cli_jf(n_sol));
	json_object_set_new(r, "fixed", mh_cli_jf(n_fix));
	json_object_set_new(r, "products", json_string(p->family));
	json_object_set_new(r, "products_kind", json_string(p->kind));
	json_object_set_new(r, "antenna", ant ? json_deep_copy(ant) : json_null());
	json_object_set_new(r, "arp_height_m", j->has_arp_height ? mh_cli_jf(j->arp_height_m) : json_null());
	json_object_set_new(r, "hours", mh_cli_jf(hours));
	json_object_set_new(r, "warnings", warnings);
	return r;
}

/* ------------------------------------------------------------------ calcul */

void mh_survey_f64_display(double v, mh_buf *out)
{
	mh_f64_display(v, out);
}

int mh_survey_antex_files(mh_paths *out)
{
	memset(out, 0, sizeof *out);
	const char *env = getenv("PPP_ANTEX");
	if (!env)
		return 0;
	size_t ts, tl;
	mh_trim_unicode(env, strlen(env), &ts, &tl);
	if (tl == 0)
		return 0;
	char *main = strndup(env + ts, tl);
	if (!main)
		return -1;
	struct stat sb;
	if (stat(main, &sb) == 0 && mh_paths_push(out, main) != 0)
		goto fail;
	/* parent : tout avant le dernier composant (« » pour un nom seul : read_dir échoue) */
	{
		size_t n = strlen(main);
		while (n > 1 && main[n - 1] == '/')
			n--;
		size_t cut = 0;
		bool has_parent = false;
		for (size_t i = 0; i < n; i++)
			if (main[i] == '/') {
				cut = i;
				has_parent = true;
			}
		const char *fn = file_name(main);
		if (fn && has_parent) {
			char *d = cut == 0 ? strdup("/") : strndup(main, cut);
			if (!d)
				goto fail;
			DIR *dir = opendir(d);
			mh_paths extra = {0};
			if (dir) {
				struct dirent *de;
				while ((de = readdir(dir))) {
					if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
						continue;
					const char *nm = de->d_name;
					size_t nl = strlen(nm);
					const char *dot = nullptr;
					for (size_t i = 1; i < nl; i++)
						if (nm[i] == '.')
							dot = nm + i;
					if (!dot || strcasecmp(dot + 1, "atx") != 0)
						continue;
					char *p = mh_path_join(d, nm);
					if (!p) {
						closedir(dir);
						free(d);
						mh_paths_free(&extra);
						goto fail;
					}
					bool same = path_eq(p, main);
					int pr = same ? 0 : mh_paths_push(&extra, p);
					free(p);
					if (pr != 0) {
						closedir(dir);
						free(d);
						mh_paths_free(&extra);
						goto fail;
					}
				}
				closedir(dir);
			}
			free(d);
			if (extra.n)
				qsort(extra.v, extra.n, sizeof *extra.v, cmp_str);
			for (size_t i = 0; i < extra.n; i++)
				if (mh_paths_push(out, extra.v[i]) != 0) {
					mh_paths_free(&extra);
					goto fail;
				}
			mh_paths_free(&extra);
		} else if (fn && !has_parent) {
			/* parent Some("") : read_dir("") échoue, rien de plus */
		}
	}
	free(main);
	return 0;
fail:
	free(main);
	mh_paths_free(out);
	return -1;
}

/* Lance `exe` avec `argv` (sortie standard et d'erreur capturées, entrée fermée) : 0, le code de
 * sortie (succès) et la sortie d'erreur ; -1 et le message si le lancement échoue. */
static int run_capture(const char *exe, char *const argv[], bool *success, mh_buf *errout, char *err, size_t el)
{
	int pout[2], perr[2];
	if (pipe(pout) != 0) {
		mh_cli_ioerr(errno, err, el);
		return -1;
	}
	if (pipe(perr) != 0) {
		int e = errno;
		close(pout[0]);
		close(pout[1]);
		mh_cli_ioerr(e, err, el);
		return -1;
	}
	posix_spawn_file_actions_t fa;
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
	posix_spawn_file_actions_adddup2(&fa, pout[1], 1);
	posix_spawn_file_actions_adddup2(&fa, perr[1], 2);
	posix_spawn_file_actions_addclose(&fa, pout[0]);
	posix_spawn_file_actions_addclose(&fa, perr[0]);
	/* Le programme lancé n'hérite de rien d'autre : ni la base, ni les flux ouverts (P-11). */
	posix_spawn_file_actions_addclosefrom_np(&fa, 3);
	pid_t pid;
	int sr = posix_spawn(&pid, exe, &fa, nullptr, argv, environ);
	posix_spawn_file_actions_destroy(&fa);
	close(pout[1]);
	close(perr[1]);
	if (sr != 0) {
		close(pout[0]);
		close(perr[0]);
		mh_cli_ioerr(sr, err, el);
		return -1;
	}
	/* lecture des deux tubes jusqu'à leur fin (poll) */
	struct pollfd fds[2] = {{pout[0], POLLIN, 0}, {perr[0], POLLIN, 0}};
	int open_n = 2;
	char tmp[8192];
	while (open_n > 0) {
		if (poll(fds, 2, -1) < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		for (int k = 0; k < 2; k++) {
			if (fds[k].fd < 0 || !(fds[k].revents & (POLLIN | POLLHUP | POLLERR)))
				continue;
			ssize_t r = read(fds[k].fd, tmp, sizeof tmp);
			if (r > 0) {
				if (k == 1)
					mh_buf_put(errout, tmp, (size_t)r);
			} else if (r == 0 || errno != EINTR) {
				close(fds[k].fd);
				fds[k].fd = -1;
				open_n--;
			}
		}
	}
	for (int k = 0; k < 2; k++)
		if (fds[k].fd >= 0)
			close(fds[k].fd);
	int stw = 0;
	while (waitpid(pid, &stw, 0) < 0 && errno == EINTR) {
	}
	*success = WIFEXITED(stw) && WEXITSTATUS(stw) == 0;
	return 0;
}

/* run_post(tag, systems, base) : 0, le résumé et les époques (json_t à libérer), ou -1 et le message. */
static int run_post(const char *exe, const char *tag, const char *systems, const char *const *base, size_t nb,
		    json_t **summary, json_t **epochs, char *err, size_t el)
{
	char *sd = mh_survey_dir();
	if (!sd) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	char perr[256];
	(void)mkdir_all(sd, perr, sizeof perr);
	char sys_nc[32];
	size_t k = 0;
	for (const char *c = systems; *c && k + 1 < sizeof sys_nc; c++)
		if (*c != ',')
			sys_nc[k++] = *c;
	sys_nc[k] = 0;
	char name[512];
	snprintf(name, sizeof name, "leve-%s-%s.json", tag, sys_nc);
	char *out = mh_path_join(sd, name);
	free(sd);
	if (!out) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	char **argv = calloc(nb + 6, sizeof *argv);
	if (!argv) {
		free(out);
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	argv[0] = (char *)(uintptr_t)exe;
	for (size_t i = 0; i < nb; i++)
		argv[1 + i] = (char *)(uintptr_t)base[i];
	argv[1 + nb] = (char *)"--systems";
	argv[2 + nb] = (char *)(uintptr_t)systems;
	argv[3 + nb] = (char *)"--json";
	argv[4 + nb] = out;
	argv[5 + nb] = nullptr;
	bool ok = false;
	mh_buf eo;
	mh_buf_init(&eo, SIZE_MAX / 4);
	int rc = run_capture(exe, argv, &ok, &eo, err, el);
	free(argv);
	if (rc != 0) {
		mh_buf_free(&eo);
		free(out);
		return -1;
	}
	if (!ok) {
		mh_buf lossy;
		mh_buf_init(&lossy, SIZE_MAX / 4);
		mh_utf8_lossy(eo.data ? eo.data : "", eo.len, &lossy);
		/* str::lines().last() : dernière ligne (sans \n final, sans \r de fin) */
		const char *s = lossy.data ? lossy.data : "";
		size_t n = lossy.len;
		if (n && s[n - 1] == '\n')
			n--;
		const char *line = nullptr;
		size_t ll = 0;
		if (lossy.len > 0) {
			size_t st = n;
			while (st > 0 && s[st - 1] != '\n')
				st--;
			line = s + st;
			ll = n - st;
			if (ll && line[ll - 1] == '\r')
				ll--;
		}
		snprintf(err, el, "calcul %s en échec : %.*s", systems, line ? (int)ll : (int)strlen("erreur inconnue"),
			 line ? line : "erreur inconnue");
		mh_buf_free(&lossy);
		mh_buf_free(&eo);
		free(out);
		return -1;
	}
	mh_buf_free(&eo);
	mh_buf doc;
	mh_buf_init(&doc, SIZE_MAX / 4);
	if (mh_cli_read(out, &doc, err, el) != 0) {
		mh_buf_free(&doc);
		free(out);
		return -1;
	}
	json_t *v = mh_json_parse_serde(doc.data ? doc.data : "", doc.len);
	mh_buf_free(&doc);
	if (!v) {
		snprintf(err, el, "résumé JSON illisible");
		free(out);
		return -1;
	}
	unlink(out);
	free(out);
	json_t *s = json_object_get(v, "summary");
	double pas;
	if (json_is_object(s))
		json_object_set_new(s, "step_s", mh_survey_step(json_object_get(v, "epochs"), &pas) ? mh_cli_jf(pas) : json_null());
	*summary = s ? json_incref(s) : json_null();
	*epochs = json_incref(json_object_get(v, "epochs"));
	json_decref(v);
	return 0;
}

/* Part des solutions GPS + Galileo où Galileo apporte au moins quatre satellites de plus que le calcul GPS seul
 * à la même époque : quatre suffisent à calculer une position. Faux : époques illisibles. */
static bool part_galileo(const json_t *ge, const json_t *g, double *part)
{
	size_t n = json_array_size(ge), m = json_array_size(g), k = 0, avec = 0;
	if (!n || !json_is_array(g))
		return false;
	for (size_t i = 0; i < n; i++) {
		const json_t *e = json_array_get(ge, i);
		double t, tg = NAN, sat, sat_g = 0.0;
		if (!num(at(e, "t_gps"), &t) || !num(at(e, "n_sat"), &sat))
			return false;
		for (; k < m; k++) {
			if (!num(at(json_array_get(g, k), "t_gps"), &tg))
				return false;
			if (tg >= t)
				break;
		}
		if (k < m && tg == t && !num(at(json_array_get(g, k), "n_sat"), &sat_g))
			return false;
		avec += sat - sat_g >= 4.0;
	}
	*part = (double)avec / (double)n;
	return true;
}

/* a - b (ECEF) en est, nord, haut au point b. */
static void ecart_enu(const double a[3], const double b[3], double enu[3])
{
	ge_geodetic geo = ge_geodetic_from_ecef(b);
	double s[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
	ge_geodetic_to_enu(&geo, s, enu);
}

int mh_survey_compute(const char *exe, const mh_survey_input *inp, const mh_survey_products *p, json_t **result,
		      json_t **primary, char *err, size_t el)
{
	*result = *primary = nullptr;
	mh_paths base = {0};
	mh_paths atx = {0};
	json_t *ge = nullptr, *g = nullptr, *ge_ep = nullptr, *g_ep = nullptr;
	int rc = -1;
	bool oom = mh_paths_push(&base, "post") != 0;
	for (size_t i = 0; i < inp->n_source; i++)
		oom |= mh_paths_push(&base, inp->source[i]) != 0;
	const char *fixed[] = {"--mode", "static", "--decimate", "30", "--quiet"};
	for (size_t i = 0; i < 5; i++)
		oom |= mh_paths_push(&base, fixed[i]) != 0;
	const char *flags[3] = {"--sp3", "--clk", "--bia"};
	const mh_paths *lists[3] = {&p->sp3, &p->clk, &p->bia};
	for (int f = 0; f < 3; f++)
		for (size_t i = 0; i < lists[f]->n; i++) {
			oom |= mh_paths_push(&base, flags[f]) != 0;
			oom |= mh_paths_push(&base, lists[f]->v[i]) != 0;
		}
	if (mh_survey_antex_files(&atx) != 0)
		oom = true;
	for (size_t i = 0; i < atx.n; i++) {
		oom |= mh_paths_push(&base, "--atx") != 0;
		oom |= mh_paths_push(&base, atx.v[i]) != 0;
	}
	if (inp->antenna) {
		size_t ts, tl;
		mh_trim_unicode(inp->antenna, strlen(inp->antenna), &ts, &tl);
		if (tl > 0 && !mh_survey_is_null_antenna(inp->antenna, strlen(inp->antenna))) {
			char *t = strndup(inp->antenna + ts, tl);
			oom |= !t || mh_paths_push(&base, "--antenna") != 0 || mh_paths_push(&base, t) != 0;
			free(t);
		}
	}
	if (inp->has_arp_height) {
		mh_buf h;
		mh_buf_init(&h, 0);
		mh_f64_display(inp->arp_height_m, &h);
		oom |= mh_buf_failed(&h) || mh_paths_push(&base, "--arp-height") != 0 || mh_paths_push(&base, h.data) != 0;
		mh_buf_free(&h);
	}
	if (oom) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	if (run_post(exe, inp->tag, "G,E", (const char *const *)base.v, base.n, &ge, &ge_ep, err, el) != 0)
		goto out;
	if (run_post(exe, inp->tag, "G", (const char *const *)base.v, base.n, &g, &g_ep, err, el) != 0)
		goto out;
	const json_t *pco = at(at(ge, "antenna"), "pco_neu");
	bool has_pco = json_is_object(pco);
	bool band5 = has_pco && (json_object_get(pco, "G5") || json_object_get(pco, "E5"));
	bool gps_only = has_pco && !band5;
	json_t *prim = gps_only ? g : ge;
	json_t *res = mh_survey_assemble(prim, inp, p);
	if (!res) {
		snprintf(err, el, "calcul sans solution");
		goto out;
	}
	double a[3], b[3], ra[3], rb[3], d[3];
	bool moyenne;
	bool pa = retenue(ge, a, ra, &moyenne), pb = retenue(g, b, rb, &moyenne);
	/* Propres au C, pour l'adoption (docs/hub-c/adoption-leve.md) : la position retenue contre la dernière
	 * solution du même calcul, puis contre celle de l'autre calcul. Aucun ne change la position. */
	if (gps_only)
		ecart_enu(rb, b, d);
	else
		ecart_enu(ra, a, d);
	json_object_set_new(res, "check_retained_minus_last_enu", mh_cli_jv(d, 3));
	double part;
	if (part_galileo(ge_ep, g_ep, &part))
		json_object_set_new(res, "galileo_share", mh_cli_jf(part));
	if (pa && pb) {
		ecart_enu(ra, rb, d);
		json_object_set_new(res, "check_retained_enu", mh_cli_jv(d, 3));
		ecart_enu(a, b, d);
		json_object_set_new(res, "systems", json_string(gps_only ? "GPS" : "GPS + Galileo"));
		json_object_set_new(res, "check_ge_minus_g_enu", mh_cli_jv(d, 3));
		json_t *w = json_object_get(res, "warnings");
		if (!json_is_array(w)) {
			w = json_array();
			json_object_set_new(res, "warnings", w);
		}
		if (gps_only)
			json_array_append_new(w, json_string("calibration d'antenne sans L5/E5a : position calculée en GPS "
							     "seul (L1/L2), Galileo servant de contrôle"));
		if (sqrt(d[0] * d[0] + d[1] * d[1]) > 0.01 || fabs(d[2]) > 0.02) {
			mh_buf m;
			mh_buf_init(&m, 0);
			mh_buf_puts(&m, "écart GPS+Galileo / GPS seul : E ");
			mh_fmt_fixed(&m, d[0], 3, true);
			mh_buf_puts(&m, " N ");
			mh_fmt_fixed(&m, d[1], 3, true);
			mh_buf_puts(&m, " U ");
			mh_fmt_fixed(&m, d[2], 3, true);
			mh_buf_puts(&m, " m (au-delà de 1 cm en plan ou 2 cm en hauteur : à examiner)");
			if (!mh_buf_failed(&m))
				json_array_append_new(w, json_string(m.data));
			mh_buf_free(&m);
		}
	}
	*result = res;
	*primary = json_incref(prim);
	rc = 0;
out:
	json_decref(ge);
	json_decref(g);
	json_decref(ge_ep);
	json_decref(g_ep);
	mh_paths_free(&base);
	mh_paths_free(&atx);
	return rc;
}

void mh_survey_sans_propres(json_t *result)
{
	json_object_del(result, "check_retained_enu");
	json_object_del(result, "check_retained_minus_last_enu");
	json_object_del(result, "galileo_share");
}
