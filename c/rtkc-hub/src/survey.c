/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Levé absolu d'une base, parties propres au hub : port de crates/hub/src/survey.rs (voir survey.h ; le calcul
 * est dans leve_calcul.c). Le téléchargement suit reqwest tel que le hub le règle (client sans compression
 * automatique, redirections suivies jusqu'à 10, délai 300 s, agent « RtkcHub-survey »).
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
#include <openssl/ssl.h>
#include <fcntl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "chrono.h"
#include "http.h"
#include "log.h"
#include "ppp_cli.h"
#include "text.h"

#include "mh_common.h"

extern char **environ;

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

/* Path::with_extension("part"). */
static char *with_part(const char *dest)
{
	const char *name = mh_path_file_name(dest);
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

/* Période à couvrir ; nullptr : aucun contrôle. */
typedef struct {
	mh_hdate debut, fin;
	char *manque;
	size_t nm;
} periode;

/* Le produit `f` du jour `d` va-t-il assez loin ? 1, ou 0 (dit dans p->manque) ; -1 et le message. */
static int couvre(const periode *p, const mh_survey_day *d, mh_leve_genre g, const char *f, char *err, size_t el)
{
	static const char *const NOMS[] = {[MH_LEVE_SP3] = "orbites", [MH_LEVE_CLK] = "horloges", [MH_LEVE_BIA] = "biais"};
	if (!p)
		return 1;
	mh_buf t;
	mh_buf_init(&t, PRODUIT_DECOMPRESSE_MAX);
	char m[MH_CLI_ERR];
	if (mh_cli_read(f, &t, m, sizeof m) != 0) {
		snprintf(err, el, "%s : %s", f, m);
		mh_buf_free(&t);
		return -1;
	}
	double jour = (double)(mh_days_from_civil(d->year, 1, 1) + (int64_t)d->doy - 1) * 86400.0, jusqu_a = 0.0;
	double a = (double)p->debut.secs, b = (double)p->fin.secs;
	a = a > jour ? a : jour;
	b = b < jour + 86400.0 ? b : jour + 86400.0;
	bool ok = mh_leve_produit_couvre(g, t.data ? t.data : "", t.len, a, b, &jusqu_a);
	mh_buf_free(&t);
	if (!ok) {
		int h = (int)((jusqu_a - jour) / 60.0);
		if (jusqu_a > a)
			snprintf(p->manque, p->nm, "%s du jour %04d-%03u arrêtées à %02d:%02d", NOMS[g], (int)d->year, (unsigned)d->doy, h / 60, h % 60);
		else
			snprintf(p->manque, p->nm, "%s du jour %04d-%03u absentes au début du levé", NOMS[g], (int)d->year, (unsigned)d->doy);
	}
	return ok;
}

static int chercher(const mh_survey_family *fams, size_t nf, const mh_survey_day *days, size_t nd, bool want_final_only,
		    const periode *per, mh_survey_products *out, char *err, size_t el)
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
	if (mh_mkdir_all(pdir, err, el) != 0)
		goto out;
	char *man = mh_path_join(pdir, "manuel");
	if (!man) {
		mh_cli_ioerr(ENOMEM, err, el);
		goto out;
	}
	int m = mh_survey_manual_products(man, days, nd, out);
	free(man);
	if (m == 1) {
		/* Dépôt trop court : rien n'est effacé, et la recherche continue. */
		mh_paths *l[3] = {&out->sp3, &out->clk, &out->bia};
		bool tous_les_biais = out->bia.n == nd;
		int c = 1;
		for (size_t k = 0; k < nd && c == 1; k++)
			for (int s = 0; s < 3 && c == 1; s++)
				if (s < 2 || tous_les_biais)
					c = couvre(per, &days[k], (mh_leve_genre)s, l[s]->v[k], err, el);
		if (c != 1)
			mh_survey_products_free(out);
		if (c != 0) {
			rc = c;
			goto out;
		}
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
					if (r == 1 && (r = couvre(per, &days[k], (mh_leve_genre)s, dest, err, el)) == 0) {
						mh_info("levé : produit trop court, à reprendre : %s (%s)", dest, per->manque);
						unlink(dest);
					}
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

int mh_survey_find_products_in(const mh_survey_family *fams, size_t nf, const mh_survey_day *days, size_t nd,
			       bool want_final_only, mh_survey_products *out, char *err, size_t el)
{
	return chercher(fams, nf, days, nd, want_final_only, nullptr, out, err, el);
}

int mh_survey_find_products_periode(const mh_survey_family *fams, size_t nf, mh_hdate debut, mh_hdate fin,
				    bool want_final_only, mh_survey_products *out, char *manque, size_t nm, char *err, size_t el)
{
	size_t nd = 0;
	mh_survey_day *days = mh_survey_days(debut, fin, &nd);
	*manque = '\0';
	if (!days) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	if (!fams)
		fams = mh_survey_families(&nf);
	periode p = {debut, fin, manque, nm};
	int rc = chercher(fams, nf, days, nd, want_final_only, &p, out, err, el);
	free(days);
	return rc;
}

int mh_survey_find_products(const mh_survey_day *days, size_t nd, bool want_final_only, mh_survey_products *out,
			    char *err, size_t el)
{
	size_t n;
	const mh_survey_family *f = mh_survey_families(&n);
	return mh_survey_find_products_in(f, n, days, nd, want_final_only, out, err, el);
}

/* ------------------------------------------------------------------ calcul dans un programme à part */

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

int mh_survey_post_programme(void *ctx, int argc, char *const args[], mh_buf *raison, char *err, size_t el)
{
	const char *exe = ctx;
	char **argv = calloc((size_t)argc + 2, sizeof *argv);
	if (!argv) {
		mh_cli_ioerr(ENOMEM, err, el);
		return -1;
	}
	argv[0] = (char *)(uintptr_t)exe;
	for (int i = 0; i < argc; i++)
		argv[1 + i] = args[i];
	bool ok = false;
	mh_buf eo;
	mh_buf_init(&eo, SIZE_MAX / 4);
	int rc = run_capture(exe, argv, &ok, &eo, err, el);
	free(argv);
	if (rc != 0 || ok) {
		mh_buf_free(&eo);
		return rc;
	}
	mh_buf lossy;
	mh_buf_init(&lossy, SIZE_MAX / 4);
	mh_utf8_lossy(eo.data ? eo.data : "", eo.len, &lossy);
	/* str::lines().last() : dernière ligne (sans \n final, sans \r de fin) */
	const char *s = lossy.data ? lossy.data : "";
	size_t n = lossy.len;
	if (n && s[n - 1] == '\n')
		n--;
	if (lossy.len > 0) {
		size_t st = n;
		while (st > 0 && s[st - 1] != '\n')
			st--;
		size_t ll = n - st;
		if (ll && s[st + ll - 1] == '\r')
			ll--;
		mh_buf_put(raison, s + st, ll);
	} else
		mh_buf_puts(raison, "erreur inconnue");
	mh_buf_free(&lossy);
	mh_buf_free(&eo);
	return 1;
}
