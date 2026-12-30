/*
 * Routeur : mêmes règles que axum 0.8 / matchit sur la table complète des routes Rust.
 *
 * - Le chemin brut (non décodé) est comparé segment par segment ; à chaque segment, un segment
 *   fixe l'emporte sur un paramètre « {x} », qui l'emporte sur « {*reste} ».
 * - Chemin connu mais méthode absente : 405, avec l'en-tête allow (GET ajoute HEAD).
 * - Sous /api/v1 : 404 et 405 au format JSON du document 5 ; ailleurs : corps vide.
 * - La garde du navigateur (garde_navigateur du Rust) s'applique à toutes les requêtes, avant
 *   la limite du corps (RequestBodyLimitLayer) et avant la route.
 */
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "garde.h"
#include "log.h"
#include "routes.h"

#include "mh_common.h"

static bool starts(mh_slice s, const char *lit)
{
	size_t n = strlen(lit);
	return s.n >= n && memcmp(s.p, lit, n) == 0;
}

/*
 * Compare `pat` au chemin ; rend le rang (segments fixes = 3, paramètre = 2, reste = 1, écrits
 * dans rank[]) et le nombre de segments, ou -1 si pas de correspondance.
 */
static int match_pattern(const char *pat, mh_slice path, unsigned char *rank, size_t rank_cap,
			 const char **pn, mh_slice *pv, size_t *np)
{
	size_t i = 0, j = 0, seg = 0, npar = 0;
	size_t plen = strlen(pat);
	if (path.n == 0 || path.p[0] != '/' || plen == 0 || pat[0] != '/')
		return -1;
	if (plen == 1)
		return (path.n == 1) ? 0 : -1;
	i = 1;
	j = 1;
	while (i <= plen) {
		size_t ie = i;
		while (ie < plen && pat[ie] != '/')
			ie++;
		size_t je = j;
		while (je < path.n && path.p[je] != '/')
			je++;
		if (seg >= rank_cap)
			return -1;
		const char *ps = pat + i;
		size_t pl = ie - i;
		if (pl >= 3 && ps[0] == '{' && ps[1] == '*' && ps[pl - 1] == '}') {
			/* reste du chemin, non vide */
			if (j >= path.n)
				return -1;
			if (npar < MH_MAX_PARAMS) {
				pn[npar] = ps;
				pv[npar].p = path.p + j;
				pv[npar].n = path.n - j;
				npar++;
			}
			rank[seg++] = 1;
			*np = npar;
			return (int)seg;
		}
		if (j > path.n)
			return -1;
		if (pl >= 2 && ps[0] == '{' && ps[pl - 1] == '}') {
			if (je == j)
				return -1; /* paramètre vide */
			if (npar < MH_MAX_PARAMS) {
				pn[npar] = ps;
				pv[npar].p = path.p + j;
				pv[npar].n = je - j;
				npar++;
			}
			rank[seg++] = 2;
		} else {
			if (je - j != pl || memcmp(path.p + j, ps, pl) != 0)
				return -1;
			rank[seg++] = 3;
		}
		bool pat_end = ie >= plen, path_end = je >= path.n;
		if (pat_end != path_end)
			return -1;
		if (pat_end) {
			*np = npar;
			return (int)seg;
		}
		i = ie + 1;
		j = je + 1;
	}
	return -1;
}

static bool method_is(const mh_http_head *h, const char *m)
{
	if (mh_slice_eq(h->method_str, m))
		return true;
	return h->method == MH_M_HEAD && !strcmp(m, "GET");
}

void mh_route_find(const mh_http_head *h, mh_match *m)
{
	memset(m, 0, sizeof *m);
	mh_slice path = mh_http_request_path(h);
	m->api = mh_slice_eq(path, "/api/v1") || (starts(path, "/api/v1/") && path.n > 8);
	m->max_body = MH_BODY_LIMIT;
	unsigned char best[64] = {0}, cur[64];
	int best_n = -1;
	const char *best_pat = nullptr;
	for (const mh_route *r = mh_routes; r->method; r++) {
		if (best_pat && !strcmp(best_pat, r->pattern))
			continue;
		const char *pn[MH_MAX_PARAMS];
		mh_slice pv[MH_MAX_PARAMS];
		size_t np = 0;
		memset(cur, 0, sizeof cur);
		int n = match_pattern(r->pattern, path, cur, sizeof cur, pn, pv, &np);
		if (n < 0)
			continue;
		size_t cmpn = (size_t)(n > best_n ? n : best_n);
		if (best_n < 0 || memcmp(cur, best, cmpn ? cmpn : 1) > 0) {
			memcpy(best, cur, sizeof best);
			best_n = n;
			best_pat = r->pattern;
			memcpy(m->pnames, pn, sizeof pn);
			memcpy(m->pvals, pv, sizeof pv);
			m->nparams = np;
		}
	}
	if (!best_pat)
		return;
	m->path_matched = true;
	size_t al = 0;
	for (const mh_route *r = mh_routes; r->method; r++) {
		if (strcmp(r->pattern, best_pat) != 0)
			continue;
		if (!m->route && method_is(h, r->method)) {
			m->route = r;
			if (r->max_body)
				m->max_body = r->max_body;
		}
		const char *add[2] = {r->method, !strcmp(r->method, "GET") ? "HEAD" : nullptr};
		for (int k = 0; k < 2 && add[k]; k++) {
			int w = snprintf(m->allow + al, sizeof m->allow - al, "%s%s", al ? "," : "", add[k]);
			if (w > 0 && (size_t)w < sizeof m->allow - al)
				al += (size_t)w;
		}
		/* Routes déclarées sur le routeur extérieur de mod.rs, hors du `nest("/api/v1", …)` : ce
		 * sont celles qui ont leur propre limite de corps, au-delà des 256 Kio généraux (dépôt
		 * d'un journal PPK, d'un binaire de Station, d'un firmware ; tools/routes_rust.py le
		 * garantit). Une méthode refusée y reçoit le 405 d'axum (corps vide, allow), pas le JSON
		 * de `method_not_allowed_fallback`, qui ne vaut que dans le routeur imbriqué. */
		if (r->max_body > MH_BODY_LIMIT)
			m->api = false;
	}
	/* Une route aux limites propres n'est pas soumise aux 256 Kio généraux (mod.rs). */
}

static void refuse(mh_ctx *c, const char *code, const char *msg)
{
	mh_station_error(c, 403, code, msg, -1);
}

bool mh_precheck(mh_ctx *c, const mh_match *m)
{
	const mh_http_head *h = c->req;
	const mh_config *cfg = &c->app->cfg;
	mh_slice path = mh_http_request_path(h);
	const mh_slice *host = mh_http_get(h, "host");
	bool host_ascii = true;
	if (host)
		for (size_t i = 0; i < host->n; i++)
			if (!((unsigned char)host->p[i] == '\t' ||
			      ((unsigned char)host->p[i] >= 0x20 && (unsigned char)host->p[i] < 0x7f)))
				host_ascii = false;
	if (host && host_ascii && !mh_host_allowed(*host, &cfg->allowed_hosts)) {
		mh_buf name;
		mh_buf_init(&name, 4096);
		mh_host_name(*host, &name);
		mh_warn("requête refusée : nom d'hôte « %s » inattendu (à déclarer dans "
			"HUB_ALLOWED_HOSTS s'il est à vous)",
			name.data ? name.data : "");
		mh_buf_free(&name);
		refuse(c, "host_refused",
		       "nom d'hôte inattendu : à déclarer dans HUB_ALLOWED_HOSTS s'il désigne bien ce hub");
		goto done;
	}
	bool rover = starts(path, "/api/v1/rover/");
	if (mh_is_write(h)) {
		bool own_token = !cfg->auth_off && rover && mh_http_get(h, "authorization");
		if (!own_token) {
			const char *code = mh_origin_allowed(h, &cfg->allowed_origins);
			if (code) {
				refuse(c, code,
				       "écriture refusée : page d'un autre site (origine à déclarer dans "
				       "HUB_ALLOWED_ORIGINS si elle est à vous)");
				goto done;
			}
		}
	}
	bool cors = !cfg->auth_off && rover && mh_http_get(h, "origin");
	if (cors && h->method == MH_M_OPTIONS) {
		c->resp.status = 204;
		mh_resp_header(&c->resp, "access-control-allow-origin", "*");
		mh_resp_header(&c->resp, "access-control-allow-methods", "GET, POST, DELETE");
		mh_resp_header(&c->resp, "access-control-allow-headers", "authorization, content-type");
		mh_resp_header(&c->resp, "access-control-max-age", "600");
		goto done;
	}
	/* RequestBodyLimitLayer : seul le premier Content-Length, lu en entier non signé. Aucune
	 * borne sur le nombre de chiffres : des zéros de tête ne font pas échapper à la limite (audit
	 * de décembre 2026, H-01 ; usize::parse du Rust les accepte aussi). */
	const mh_slice *cl = mh_http_get(h, "content-length");
	if (cl && cl->n > 0) {
		unsigned long long v = 0;
		bool ok = true;
		for (size_t i = 0; i < cl->n && ok; i++) {
			if (cl->p[i] < '0' || cl->p[i] > '9' || ckd_mul(&v, v, 10ULL) ||
			    ckd_add(&v, v, (unsigned long long)(cl->p[i] - '0')))
				ok = false; /* usize::parse refusé : la limite ne lit pas l'en-tête */
		}
		if (ok && v > m->max_body) {
			mh_resp_text(c, 413, "text/plain; charset=utf-8", "length limit exceeded", 21);
			goto done;
		}
	}
	return false;
done:
	if (m->path_matched && !m->route)
		mh_resp_header(&c->resp, "allow", m->allow);
	return true;
}

static void decode_params(mh_ctx *c, const mh_match *m)
{
	for (size_t i = 0; i < m->nparams && i < MH_MAX_PARAMS; i++) {
		mh_path_param *p = &c->params[c->nparams++];
		/* nom sans accolades ni « * » : pointe dans le motif (statique) */
		p->name = m->pnames[i];
		mh_buf_init(&p->value, 64 * 1024);
		if (mh_pct_decode(m->pvals[i], &p->value, false) != 0)
			c->params_bad = true;
	}
}

/* Mode démonstration (routes_demo.c, propre au back-office) : objets fictifs ajoutés à quelques
 * réponses lues par Vigie. Faible : absent des autres programmes qui servent ce routeur. */
void mh_demo_apres(mh_ctx *c, const mh_route *r) __attribute__((weak));
/* IA interne (routes_interne.c, propre au back-office) : la cause de chaque base en panne, ajoutée au résumé de
 * situation des agents. Faible, comme ci-dessus. */
void mh_interne_apres(mh_ctx *c, const mh_route *r) __attribute__((weak));

void mh_dispatch(mh_ctx *c, const mh_match *m)
{
	const mh_http_head *h = c->req;
	decode_params(c, m);
	if (m->route && m->route->handler) {
		m->route->handler(c);
		if (mh_demo_apres)
			mh_demo_apres(c, m->route);
		if (mh_interne_apres)
			mh_interne_apres(c, m->route);
	} else if (m->route) {
		mh_station_error(c, 501, "not_converted",
				 "route pas encore convertie dans le hub C (servie par le hub Rust)", -1);
	} else if (m->path_matched) {
		if (m->api)
			mh_station_error(c, 405, "method_not_allowed",
					 "méthode non permise sur cette route", -1);
		else
			c->resp.status = 405;
	} else {
		if (m->api)
			mh_station_error(c, 404, "not_found", "route inconnue", -1);
		else
			c->resp.status = 404;
	}
	if (m->path_matched && !m->route)
		mh_resp_header(&c->resp, "allow", m->allow);
	mh_slice path = mh_http_request_path(h);
	if (!c->app->cfg.auth_off && starts(path, "/api/v1/rover/") && mh_http_get(h, "origin") &&
	    !mh_resp_has_header(&c->resp, "access-control-allow-origin"))
		mh_resp_header(&c->resp, "access-control-allow-origin", "*");
}

/* Nom d'un paramètre : « {mp} » → compare à « mp ». */
const char *mh_param_len(const mh_ctx *c, const char *name, size_t *len)
{
	size_t n = strlen(name);
	for (size_t i = 0; i < c->nparams; i++) {
		const char *pn = c->params[i].name;
		if (pn[0] == '{')
			pn++;
		if (pn[0] == '*')
			pn++;
		if (!strncmp(pn, name, n) && pn[n] == '}') {
			*len = c->params[i].value.len;
			return c->params[i].value.data ? c->params[i].value.data : "";
		}
	}
	*len = 0;
	return nullptr;
}

const char *mh_param(const mh_ctx *c, const char *name)
{
	size_t n = strlen(name);
	for (size_t i = 0; i < c->nparams; i++) {
		const char *pn = c->params[i].name;
		if (pn[0] == '{')
			pn++;
		if (pn[0] == '*')
			pn++;
		if (!strncmp(pn, name, n) && pn[n] == '}')
			return c->params[i].value.data ? c->params[i].value.data : "";
	}
	return nullptr;
}
