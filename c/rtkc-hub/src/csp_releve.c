/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Relevé des violations de la politique de sécurité de contenu : voir csp_releve.h. */
#include "csp_releve.h"

#include <stdckdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

static const char *const PAGES[] = {"backoffice", "rover", "aide", "help", "vie-privee", "service", "autre"};
static const char *const DIRECTIVES[] = {
    "default-src", "script-src",  "script-src-elem", "script-src-attr", "style-src",  "style-src-elem",
    "style-src-attr", "img-src",  "connect-src",     "font-src",        "media-src",  "object-src",
    "frame-src",   "worker-src",  "manifest-src",    "base-uri",        "form-action", "frame-ancestors",
    "autre"};
static const char *const SOURCES[] = {"inline", "eval", "data", "blob", "hub", "externe", "autre"};
static const char *const MODES[] = {"bloquant", "rapport", "inconnu"};

#define N(t) (sizeof(t) / sizeof((t)[0]))

static bool dans(const char *const *liste, size_t nl, const char *s, size_t n)
{
	for (size_t i = 0; i < nl; i++)
		if (strlen(liste[i]) == n && !memcmp(liste[i], s, n))
			return true;
	return false;
}

/* Champ texte d'un objet : pointeur et longueur, ou nul. */
static const char *champ(const json_t *o, const char *nom, size_t *n)
{
	const json_t *v = json_object_get(o, nom);
	if (!json_is_string(v))
		return nullptr;
	*n = json_string_length(v);
	return json_string_value(v);
}

/* Découpe « schéma://hôte[:port]/chemin?… » : hôte (avec le port) et chemin (sans « ? » ni « # »).
 * Faux si le texte n'a pas cette forme. */
static bool decouper(const char *u, size_t n, const char **hote, size_t *nh, const char **chemin, size_t *nc)
{
	size_t i = 0;
	while (i < n && u[i] != ':' && u[i] != '/')
		i++;
	if (i == 0 || i + 2 >= n || u[i] != ':' || u[i + 1] != '/' || u[i + 2] != '/')
		return false;
	size_t d = i + 3, f = d;
	while (f < n && u[f] != '/' && u[f] != '?' && u[f] != '#')
		f++;
	if (f == d)
		return false;
	*hote = u + d;
	*nh = f - d;
	size_t g = f;
	while (g < n && u[g] != '?' && u[g] != '#')
		g++;
	*chemin = u + f;
	*nc = g - f;
	return true;
}

static bool egal(const char *s, size_t n, const char *mot)
{
	return strlen(mot) == n && !memcmp(s, mot, n);
}

static const char *page_de(const char *chemin, size_t n)
{
	if (n == 0 || egal(chemin, n, "/"))
		return "backoffice";
	if (egal(chemin, n, "/rover"))
		return "rover";
	if (egal(chemin, n, "/aide") || egal(chemin, n, "/manuel"))
		return "aide";
	if (egal(chemin, n, "/help"))
		return "help";
	if (egal(chemin, n, "/vie-privee"))
		return "vie-privee";
	if (egal(chemin, n, "/rover-sw.js"))
		return "service";
	return "autre";
}

bool mh_csp_rapport_cle(const char *corps, size_t n, char cle[MH_CSP_CLE_MAX])
{
	cle[0] = 0;
	if (!corps || n == 0 || n > MH_CSP_RAPPORT_MAX)
		return false;
	json_t *doc = json_loadb(corps, n, JSON_REJECT_DUPLICATES, nullptr);
	if (!doc)
		return false;
	bool ok = false;
	const json_t *r = json_object_get(doc, "csp-report");
	if (!json_is_object(r))
		goto fin;

	size_t nd = 0, nb = 0, ne = 0, nm = 0;
	const char *du = champ(r, "document-uri", &nd);
	const char *bu = champ(r, "blocked-uri", &nb);
	const char *ed = champ(r, "effective-directive", &ne);
	if (!ed) {
		/* Anciens navigateurs : « violated-directive » porte la directive puis ses sources. */
		ed = champ(r, "violated-directive", &ne);
		for (size_t i = 0; ed && i < ne; i++)
			if (ed[i] == ' ') {
				ne = i;
				break;
			}
	}
	const char *md = champ(r, "disposition", &nm);
	if (!du || !ed)
		goto fin;

	const char *hd = nullptr, *cd = nullptr;
	size_t nhd = 0, ncd = 0;
	const char *page = decouper(du, nd, &hd, &nhd, &cd, &ncd) ? page_de(cd, ncd) : "autre";
	const char *directive = dans(DIRECTIVES, N(DIRECTIVES), ed, ne) ? nullptr : "autre";

	const char *source = "autre";
	const char *hb = nullptr, *cb = nullptr;
	size_t nhb = 0, ncb = 0;
	if (bu) {
		if (egal(bu, nb, "inline"))
			source = "inline";
		else if (egal(bu, nb, "eval") || egal(bu, nb, "wasm-eval"))
			source = "eval";
		else if (egal(bu, nb, "data") || (nb >= 5 && !memcmp(bu, "data:", 5)))
			source = "data";
		else if (egal(bu, nb, "blob") || (nb >= 5 && !memcmp(bu, "blob:", 5)))
			source = "blob";
		else if (decouper(bu, nb, &hb, &nhb, &cb, &ncb))
			source = hd && nhb == nhd && !memcmp(hb, hd, nhd) ? "hub" : "externe";
	}
	const char *mode = md && egal(md, nm, "enforce") ? "bloquant" : md && egal(md, nm, "report") ? "rapport" : "inconnu";

	int w = directive ? snprintf(cle, MH_CSP_CLE_MAX, "%s|%s|%s|%s", page, directive, source, mode)
			  : snprintf(cle, MH_CSP_CLE_MAX, "%s|%.*s|%s|%s", page, (int)ne, ed, source, mode);
	ok = w > 0 && w < MH_CSP_CLE_MAX;
	if (!ok)
		cle[0] = 0;
fin:
	json_decref(doc);
	return ok;
}

bool mh_csp_cle_valide(const char *cle, char mots[4][24])
{
	static const struct {
		const char *const *l;
		size_t n;
	} listes[4] = {{PAGES, N(PAGES)}, {DIRECTIVES, N(DIRECTIVES)}, {SOURCES, N(SOURCES)}, {MODES, N(MODES)}};
	if (!cle)
		return false;
	const char *p = cle;
	for (size_t k = 0; k < 4; k++) {
		const char *f = strchr(p, '|');
		size_t n = f ? (size_t)(f - p) : strlen(p);
		if ((k < 3) != (f != nullptr) || n == 0 || n >= 24 || !dans(listes[k].l, listes[k].n, p, n))
			return false;
		if (mots) {
			memcpy(mots[k], p, n);
			mots[k][n] = 0;
		}
		p = f ? f + 1 : p + n;
	}
	return true;
}

bool mh_csp_jour(int64_t t, char out[11])
{
	out[0] = 0;
	time_t tt = (time_t)t;
	struct tm tm;
	if ((int64_t)tt != t || !gmtime_r(&tt, &tm) || tm.tm_year < 70 || tm.tm_year > 8099)
		return false;
	int w = snprintf(out, 11, "%04d-%02d-%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday);
	return w == 10;
}

bool mh_csp_jour_limite(int64_t maintenant, char out[11])
{
	int64_t t;
	out[0] = 0;
	if (ckd_sub(&t, maintenant, (int64_t)MH_CSP_RELEVE_JOURS * 86400))
		return false;
	return mh_csp_jour(t, out);
}
