/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture honnête de la carte de couverture VBS (voir vbs_couverture.h). */
#include "vbs_couverture.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"

static bool nombre(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return false;
	double d = json_number_value(v);
	if (!isfinite(d))
		return false;
	*out = d;
	return true;
}

const char *mh_vbsc_classe_moteur(const json_t *tuile)
{
	if (json_is_true(json_object_get(tuile, "served")))
		return "vbs";
	double nk;
	const char *r = json_string_value(json_object_get(tuile, "reason"));
	if (nombre(json_object_get(tuile, "nearest_km"), &nk) && nk == 0.0 && r && strstr(r, "no bases"))
		return "out";
	return "near";
}

/* État de vbsd vu par le hub, du plus grave au meilleur. */
static const char *moteur(const json_t *doc, const mh_vbsc_ctx *x)
{
	if (!x->enabled)
		return "disabled";
	if (!x->bin_ok)
		return "missing";
	static const char *const VIVANT[] = {"ready", "synthesizing", "passthrough", "mixed", "degraded",
					     "configuration_pending"};
	for (size_t i = 0; x->runtime_state && i < sizeof VIVANT / sizeof VIVANT[0]; i++)
		if (!strcmp(x->runtime_state, VIVANT[i]))
			return "running";
	json_t *f = json_object_get(doc, "vbsd_feeds");
	if (json_is_integer(f) && json_integer_value(f) > 0)
		return "running";
	return "not_observed";
}

static int compter(json_t *counts, const char *k)
{
	json_t *v = json_object_get(counts, k);
	return json_object_set_new(counts, k, json_integer(json_integer_value(v) + 1));
}

/* ------------------------------------------------------------------ bases */

typedef struct {
	const char *mp;
	const char *etat; /* "active", "silent", "quarantine", "archived" */
	bool pos;
	double lat, lon;
	long tuiles; /* tuiles servies (rôle master ou aux) */
} base;

static int par_nom(const void *a, const void *b)
{
	return strcmp(((const base *)a)->mp, ((const base *)b)->mp);
}

static base *trouver(base *v, size_t n, const char *mp)
{
	base cle = {.mp = mp};
	return n ? bsearch(&cle, v, n, sizeof *v, par_nom) : nullptr;
}

/* Bases de la table (archivées comprises), triées par nom ; nullptr et *n = 0 si aucune (ou
 * mémoire : *mem vrai). Les noms pointent dans `doc`. */
static base *lire_bases(const json_t *doc, const mh_vbsc_ctx *x, size_t *n, bool *mem)
{
	const json_t *in = json_object_get(doc, "bases");
	size_t cap = json_array_size(in), k = 0;
	*n = 0;
	*mem = false;
	if (!cap)
		return nullptr;
	base *v = calloc(cap, sizeof *v);
	if (!v) {
		*mem = true;
		return nullptr;
	}
	size_t i;
	const json_t *b;
	json_array_foreach(in, i, b)
	{
		const char *mp = json_string_value(json_object_get(b, "mountpoint"));
		const char *st = json_string_value(json_object_get(b, "state"));
		if (!mp || !st)
			continue;
		base *e = &v[k++];
		e->mp = mp;
		double s;
		bool vue = nombre(json_object_get(b, "silent_s"), &s);
		if (!strcmp(st, "archived"))
			e->etat = "archived";
		else if (!strcmp(st, "quarantine"))
			e->etat = "quarantine";
		else if (vue && s <= x->live_after_s)
			e->etat = "active";
		else
			e->etat = "silent";
		/* Position : celle des coordonnées de vbsd d'abord (ce qu'il a calculé), sinon la table. */
		double cx, cy, cz, la, lo;
		if (nombre(json_object_get(b, "x_m"), &cx) && nombre(json_object_get(b, "y_m"), &cy) &&
		    nombre(json_object_get(b, "z_m"), &cz) && sqrt(cx * cx + cy * cy + cz * cz) > 6.0e6) {
			gc_llh l = gc_ecef_to_llh((gc_ecef){cx, cy, cz});
			e->pos = isfinite(l.lat) && isfinite(l.lon);
			e->lat = l.lat;
			e->lon = l.lon;
		} else if (nombre(json_object_get(b, "lat"), &la) && nombre(json_object_get(b, "lon"), &lo) &&
			   fabs(la) <= 90.0 && fabs(lo) <= 180.0) {
			e->pos = true;
			e->lat = la;
			e->lon = lo;
		}
	}
	qsort(v, k, sizeof *v, par_nom);
	*n = k;
	return v;
}

/* Bases du calcul d'une tuile (rôle master ou aux de sa grappe ; à défaut son maître) : tableau
 * de noms, nouvelle référence (nullptr : mémoire). */
static json_t *utilisees(const json_t *t)
{
	json_t *u = json_array();
	if (!u)
		return nullptr;
	size_t i;
	const json_t *b;
	json_array_foreach(json_object_get(t, "cluster"), i, b)
	{
		const char *mp = json_string_value(json_object_get(b, "mp"));
		const char *role = json_string_value(json_object_get(b, "role"));
		if (mp && *mp && role && (!strcmp(role, "master") || !strcmp(role, "aux")) &&
		    json_array_append_new(u, json_string(mp))) {
			json_decref(u);
			return nullptr;
		}
	}
	const char *m = json_string_value(json_object_get(t, "master"));
	if (!json_array_size(u) && m && *m && json_array_append_new(u, json_string(m))) {
		json_decref(u);
		return nullptr;
	}
	return u;
}

static json_t *bases_json(const base *v, size_t n)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < n; i++) {
		if (!v[i].tuiles)
			continue;
		json_t *e = json_pack("{s:s,s:o,s:o,s:s,s:I}", "mp", v[i].mp, "lat",
				      v[i].pos ? json_real(round(v[i].lat * 1e6) / 1e6) : json_null(), "lon",
				      v[i].pos ? json_real(round(v[i].lon * 1e6) / 1e6) : json_null(), "state", v[i].etat,
				      "tiles", (json_int_t)v[i].tuiles);
		if (!e || json_array_append_new(a, e)) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

/* Distance (km) du point à la base active de position connue la plus proche ; INFINITY si aucune. */
static double proche_active(const base *v, size_t n, double lat, double lon)
{
	double best = INFINITY;
	for (size_t i = 0; i < n; i++) {
		if (!v[i].pos || strcmp(v[i].etat, "active"))
			continue;
		/* Écart en latitude seul : borne basse de la distance (un degré ≥ 110 km). */
		if (fabs(v[i].lat - lat) * 110.0 > best)
			continue;
		best = fmin(best, gc_haversine_km(lat, lon, v[i].lat, v[i].lon));
	}
	return best;
}

/* ------------------------------------------------------------------ lecture */

json_t *mh_vbsc_evaluer(const json_t *doc, const mh_vbsc_ctx *x)
{
	size_t nb = 0;
	bool mem_b = false;
	base *bv = lire_bases(doc, x, &nb, &mem_b);
	json_t *out = json_object(), *tiles = json_array(), *inconnues = json_object(),
	       *counts = json_pack("{s:i,s:i,s:i}", "vbs", 0, "near", 0, "out", 0);
	if (mem_b || !out || !tiles || !inconnues || !counts)
		goto mem;
	const json_t *ca = json_object_get(doc, "computed_at");
	double age = NAN;
	bool a = nombre(json_object_get(doc, "age_s"), &age);
	if (a && age < 0)
		age = 0;
	const char *eng = moteur(doc, x);
	bool masque = x->mer != nullptr;
	bool stale = a && age > x->stale_after_s;
	bool hist = a && (stale || !strcmp(eng, "disabled") || !strcmp(eng, "missing"));
	if (json_object_set_new(out, "computed_at", json_is_string(ca) ? json_string(json_string_value(ca)) : json_null()) ||
	    json_object_set_new(out, "age_s", a ? json_real(round(age)) : json_null()) ||
	    json_object_set_new(out, "stale_after_s", json_real(x->stale_after_s)) ||
	    json_object_set_new(out, "stale", json_boolean(stale)) || json_object_set_new(out, "engine", json_string(eng)) ||
	    json_object_set_new(out, "historical", json_boolean(hist)) ||
	    json_object_set_new(out, "max_km", json_real(x->max_km)))
		goto mem;
	const json_t *in = json_object_get(doc, "tiles");
	size_t i;
	const json_t *t;
	json_array_foreach(in, i, t)
	{
		const char *id = json_string_value(json_object_get(t, "tile"));
		const char *em = mh_vbsc_classe_moteur(t);
		const char *st = em;
		const char *why = nullptr;
		json_t *u = utilisees(t);
		if (!u)
			goto mem;
		/* Bases du calcul : comptées, et la tuile servie seulement si l'une est encore active. */
		bool une_active = false;
		size_t k;
		const json_t *m;
		json_array_foreach(u, k, m)
		{
			base *b = trouver(bv, nb, json_string_value(m));
			if (b) {
				b->tuiles++;
				une_active = une_active || !strcmp(b->etat, "active");
			} else if (json_string_value(m) && compter(inconnues, json_string_value(m))) {
				json_decref(u);
				goto mem;
			}
		}
		/* Portée : centre de la tuile à plus de max_km de toute base active (décision de vbsd
		 * « hors couverture » gardée telle quelle). */
		double la, lo, dk = INFINITY;
		bool centre = nombre(json_object_get(t, "clat"), &la) && nombre(json_object_get(t, "clon"), &lo);
		if (centre)
			dk = proche_active(bv, nb, la, lo);
		if (strcmp(em, "out") && centre && !isfinite(dk)) {
			st = "out";
			why = "no_active_base";
		} else if (strcmp(em, "out") && centre && dk > x->max_km) {
			st = "out";
			why = "too_far";
		} else if (!strcmp(em, "vbs") && centre && masque) {
			int milieu = x->mer(la, lo, x->arg);
			if (milieu < 0)
				masque = false;
			else if (milieu > 0) {
				st = "near";
				why = "sea";
			}
		}
		if (!why && !strcmp(em, "vbs") && json_array_size(u) && !une_active) {
			st = "near";
			why = "bases_inactive";
		}
		json_t *e = json_pack("{s:s?,s:s,s:s,s:s?,s:o}", "tile", id, "status", st, "engine_status", em, "why", why,
				      "active_km", isfinite(dk) ? json_real(round(dk * 10.0) / 10.0) : json_null());
		if (!e || (json_array_size(u) && json_object_set(e, "used", u))) {
			json_decref(e);
			json_decref(u);
			goto mem;
		}
		json_decref(u);
		if (json_array_append_new(tiles, e) || compter(counts, st))
			goto mem;
	}
	json_t *bj = bases_json(bv, nb);
	if (!bj)
		goto mem;
	/* Bases du calcul qui ne sont plus du tout dans la table : sans position ni état connus. */
	const char *nom;
	const json_t *w;
	json_object_foreach(inconnues, nom, w)
	{
		json_t *e = json_pack("{s:s,s:n,s:n,s:s,s:I}", "mp", nom, "lat", "lon", "state", "unknown", "tiles",
				      (json_int_t)json_integer_value(w));
		if (!e || json_array_append_new(bj, e)) {
			json_decref(bj);
			goto mem;
		}
	}
	/* json_object_set_new libère la valeur même en cas d'échec. */
	/* Fond de carte absent pour une tuile au moins : le masque n'a pas servi partout. */
	int r3 = json_object_set_new(out, "sea_mask", json_boolean(masque));
	int r0 = json_object_set_new(out, "bases", bj);
	int r1 = json_object_set_new(out, "tiles", tiles);
	int r2 = json_object_set_new(out, "counts", counts);
	tiles = counts = nullptr;
	if (r0 || r1 || r2 || r3)
		goto mem;
	json_decref(inconnues);
	free(bv);
	return out;
mem:
	json_decref(out);
	json_decref(tiles);
	json_decref(counts);
	json_decref(inconnues);
	free(bv);
	return nullptr;
}
