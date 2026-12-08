/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement, milieu et type deviné des rovers : fonctions pures (voir rover_type.h). Propre au
 * hub C.
 */
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rover_type.h"

#include "mh_common.h"

/* Noms des classes de rovers.h (mh_rv_class_str), dans l'ordre de l'énumération ; l'essai
 * unitaire vérifie qu'ils restent identiques. */
static const char *const CLASSES[] = {"inconnu", "statique", "pieton",        "agricole",
				      "vehicule", "drone",    "position_fixe", "mobile"};
enum { NCLASSES = sizeof CLASSES / sizeof CLASSES[0], CLASSE_DRONE = 5 };

static const char *const MILIEUX[MH_MILIEU_N] = {"inconnu", "terre", "mer", "air"};

const char *mh_milieu_str(mh_milieu m)
{
	return (unsigned)m < MH_MILIEU_N ? MILIEUX[m] : "inconnu";
}

bool mh_milieu_lire(const char *s, size_t n, mh_milieu *m)
{
	for (int i = 0; i < MH_MILIEU_N; i++)
		if (strlen(MILIEUX[i]) == n && !memcmp(s, MILIEUX[i], n)) {
			*m = (mh_milieu)i;
			return true;
		}
	return false;
}

/* ------------------------------------------------------------------ couche de polygones */

void mh_couche_free(mh_couche *c)
{
	if (!c)
		return;
	for (size_t i = 0; i < c->n; i++) {
		for (size_t k = 0; k < c->z[i].na; k++)
			free(c->z[i].a[k].pts);
		free(c->z[i].a);
	}
	free(c->z);
	c->z = nullptr;
	c->n = 0;
}

/* Ajoute l'anneau `r` (tableau de [lon, lat]) à la zone. 0, ou -1. */
static int anneau(const json_t *r, mh_zone *z, size_t *total)
{
	if (!json_is_array(r) || json_array_size(r) < 3)
		return -1;
	size_t n = json_array_size(r);
	if (n > MH_COUCHE_MAX_POINTS - *total)
		return -1;
	*total += n;
	double *p = malloc(2 * n * sizeof *p);
	if (!p)
		return -1;
	mh_anneau a = {.pts = p, .n = n, .lon0 = INFINITY, .lat0 = INFINITY, .lon1 = -INFINITY, .lat1 = -INFINITY};
	for (size_t i = 0; i < n; i++) {
		const json_t *q = json_array_get(r, i);
		if (!json_is_array(q) || json_array_size(q) < 2 || !json_is_number(json_array_get(q, 0)) ||
		    !json_is_number(json_array_get(q, 1)))
			goto bad;
		double lo = json_number_value(json_array_get(q, 0)), la = json_number_value(json_array_get(q, 1));
		if (!(lo >= -180.0 && lo <= 180.0 && la >= -90.0 && la <= 90.0))
			goto bad;
		p[2 * i] = lo;
		p[2 * i + 1] = la;
		a.lon0 = fmin(a.lon0, lo);
		a.lon1 = fmax(a.lon1, lo);
		a.lat0 = fmin(a.lat0, la);
		a.lat1 = fmax(a.lat1, la);
	}
	mh_anneau *na = realloc(z->a, (z->na + 1) * sizeof *na);
	if (!na)
		goto bad;
	z->a = na;
	z->a[z->na++] = a;
	z->lon0 = fmin(z->lon0, a.lon0);
	z->lon1 = fmax(z->lon1, a.lon1);
	z->lat0 = fmin(z->lat0, a.lat0);
	z->lat1 = fmax(z->lat1, a.lat1);
	return 0;
bad:
	free(p);
	return -1;
}

/* Polygone : tableau d'anneaux. */
static int polygone(const json_t *pg, mh_zone *z, size_t *total)
{
	if (!json_is_array(pg) || json_array_size(pg) == 0)
		return -1;
	for (size_t i = 0; i < json_array_size(pg); i++)
		if (anneau(json_array_get(pg, i), z, total) != 0)
			return -1;
	return 0;
}

int mh_couche_lire(const char *json, size_t n, mh_couche *out)
{
	out->z = nullptr;
	out->n = 0;
	if (!json || n == 0 || n > MH_COUCHE_MAX_OCTETS)
		return -1;
	json_error_t e;
	json_t *d = json_loadb(json, n, 0, &e);
	json_t *f = json_is_object(d) ? json_object_get(d, "features") : nullptr;
	size_t total = 0;
	if (!json_is_array(f))
		goto bad;
	out->z = calloc(json_array_size(f) + 1, sizeof *out->z);
	if (!out->z)
		goto bad;
	for (size_t i = 0; i < json_array_size(f); i++) {
		const json_t *ft = json_array_get(f, i), *g = json_object_get(ft, "geometry");
		const json_t *t = json_object_get(g, "type"), *c = json_object_get(g, "coordinates");
		if (!json_is_string(t))
			goto bad;
		mh_zone *z = &out->z[out->n++];
		z->lon0 = z->lat0 = INFINITY;
		z->lon1 = z->lat1 = -INFINITY;
		const json_t *id = json_object_get(json_object_get(ft, "properties"), "id");
		if (json_is_string(id))
			snprintf(z->id, sizeof z->id, "%s", json_string_value(id));
		if (!strcmp(json_string_value(t), "Polygon")) {
			if (polygone(c, z, &total) != 0)
				goto bad;
		} else if (!strcmp(json_string_value(t), "MultiPolygon")) {
			if (!json_is_array(c) || json_array_size(c) == 0)
				goto bad;
			for (size_t k = 0; k < json_array_size(c); k++)
				if (polygone(json_array_get(c, k), z, &total) != 0)
					goto bad;
		} else {
			goto bad;
		}
	}
	json_decref(d);
	return 0;
bad:
	json_decref(d);
	mh_couche_free(out);
	return -1;
}

/* Rayon de la Terre utilisé pour les distances approchées (km). */
#define RT_KM 6371.0
#define DEG (3.14159265358979323846 / 180.0)

/* Distance (km) du point P au segment AB, en projection locale équirectangulaire autour de P. */
static double d_segment(double plat, double plon, double alat, double alon, double blat, double blon)
{
	double k = cos(plat * DEG);
	double ax = (alon - plon) * k, ay = alat - plat, bx = (blon - plon) * k, by = blat - plat;
	double dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
	double t = l2 > 0.0 ? -(ax * dx + ay * dy) / l2 : 0.0;
	t = t < 0.0 ? 0.0 : t > 1.0 ? 1.0 : t;
	double x = ax + t * dx, y = ay + t * dy;
	return sqrt(x * x + y * y) * DEG * RT_KM;
}

static bool boite(double lat, double lon, double lat0, double lon0, double lat1, double lon1, double mlat,
		  double mlon)
{
	return lat >= lat0 - mlat && lat <= lat1 + mlat && lon >= lon0 - mlon && lon <= lon1 + mlon;
}

void mh_couche_point(const mh_couche *c, double lat, double lon, double rayon_km, bool *dedans, double *d_km,
		     const char **ids, size_t nmax, size_t *nid)
{
	*dedans = false;
	*d_km = INFINITY;
	*nid = 0;
	if (!c || !isfinite(lat) || !isfinite(lon))
		return;
	double mlat = rayon_km / (RT_KM * DEG);
	double k = cos(lat * DEG);
	double mlon = k > 1e-6 ? mlat / k : 360.0;
	for (size_t i = 0; i < c->n; i++) {
		const mh_zone *z = &c->z[i];
		bool proche = boite(lat, lon, z->lat0, z->lon0, z->lat1, z->lon1, mlat, mlon);
		bool dans_boite = boite(lat, lon, z->lat0, z->lon0, z->lat1, z->lon1, 0.0, 0.0);
		if (!proche)
			continue;
		bool impair = false;
		for (size_t r = 0; r < z->na; r++) {
			const mh_anneau *a = &z->a[r];
			bool pr = boite(lat, lon, a->lat0, a->lon0, a->lat1, a->lon1, mlat, mlon);
			if (!pr)
				continue;
			for (size_t p = 0, q = a->n - 1; p < a->n; q = p++) {
				double xi = a->pts[2 * p], yi = a->pts[2 * p + 1], xj = a->pts[2 * q], yj = a->pts[2 * q + 1];
				if (dans_boite && ((yi > lat) != (yj > lat)) && lon < (xj - xi) * (lat - yi) / (yj - yi) + xi)
					impair = !impair;
				double d = d_segment(lat, lon, yi, xi, yj, xj);
				if (d < *d_km)
					*d_km = d;
			}
		}
		if (impair)
			*dedans = true;
		if (*nid < nmax && z->id[0])
			ids[(*nid)++] = z->id;
	}
	if (*d_km > rayon_km)
		*d_km = INFINITY;
}

mh_milieu mh_milieu_sol(const mh_couche *monde, mh_couche_pays_fn pays, void *arg, double lat, double lon,
			double *marge_km, const char **source)
{
	*marge_km = INFINITY;
	*source = "aucune";
	if (!monde || monde->n == 0 || !(lat >= -90.0 && lat <= 90.0) || !(lon >= -180.0 && lon <= 180.0))
		return MH_MILIEU_INCONNU;
	bool dedans;
	double d;
	const char *ids[16];
	size_t nid;
	mh_couche_point(monde, lat, lon, MH_MILIEU_RAYON_MONDE_KM, &dedans, &d, ids, 16, &nid);
	if (!(d <= (double)MH_MILIEU_RAYON_MONDE_KM)) {
		*marge_km = 12.0;
		*source = "monde";
		return dedans ? MH_MILIEU_TERRE : MH_MILIEU_MER;
	}
	/* Près d'une côte ou d'une frontière : fonds fins des pays voisins. */
	bool dans_un = false, tous = nid > 0;
	double dmin = INFINITY, marge = 3.0;
	for (size_t i = 0; i < nid; i++) {
		const mh_couche *p = pays ? pays(ids[i], arg) : nullptr;
		if (!p) {
			tous = false;
			continue;
		}
		if (!strcmp(ids[i], "FRA"))
			marge = fmin(marge, 1.0);
		bool di;
		double dd;
		const char *sid[1];
		size_t ns;
		mh_couche_point(p, lat, lon, MH_MILIEU_BORD_PAYS_KM, &di, &dd, sid, 0, &ns);
		dans_un = dans_un || di;
		dmin = fmin(dmin, dd);
	}
	if (dans_un) {
		*marge_km = marge;
		*source = "pays";
		return MH_MILIEU_TERRE;
	}
	if (tous && !(dmin <= (double)MH_MILIEU_BORD_PAYS_KM)) {
		*marge_km = marge;
		*source = "pays";
		return MH_MILIEU_MER;
	}
	*source = tous ? "pays" : "monde";
	return MH_MILIEU_INCONNU;
}

double mh_cap_deg(double lat1, double lon1, double lat2, double lon2)
{
	double p1 = lat1 * DEG, p2 = lat2 * DEG, dl = (lon2 - lon1) * DEG;
	double y = sin(dl) * cos(p2), x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
	double c = atan2(y, x) / DEG;
	c = fmod(c + 360.0, 360.0);
	return c >= 360.0 ? 0.0 : c;
}

/* ------------------------------------------------------------------ règles du type */

const char MH_TYPE_REGLES_DEFAUT[] =
    "{\"rules\": ["
    "{\"kind\": \"bateau\", \"label\": \"Bateau\", \"when\": {\"medium\": [\"mer\"]}},"
    "{\"kind\": \"drone\", \"label\": \"Drone\", \"when\": {\"class\": [\"drone\"]}},"
    "{\"kind\": \"position_fixe\", \"label\": \"Position fixe\", \"when\": {\"class\": [\"position_fixe\"]}},"
    "{\"kind\": \"geometre\", \"label\": \"Géomètre\", \"when\": {\"class\": [\"statique\"], \"quality\": [4, 5]}},"
    "{\"kind\": \"agricole\", \"label\": \"Engin agricole\", \"when\": {\"dominant_class\": [\"agricole\"]}},"
    "{\"kind\": \"travaux_publics\", \"label\": \"Travaux publics\", \"when\": {\"class\": [\"mobile\"], "
    "\"speed_max_kmh\": 25}},"
    "{\"kind\": \"voiture\", \"label\": \"Voiture\", \"when\": {\"class\": [\"vehicule\"], \"medium\": [\"terre\", "
    "\"inconnu\"]}},"
    "{\"kind\": \"a_pied\", \"label\": \"À pied\", \"when\": {\"class\": [\"pieton\"]}}"
    "]}";

static void erreur(char *err, size_t el, const char *m, size_t i)
{
	if (i == (size_t)-1)
		snprintf(err, el, "%s", m);
	else
		snprintf(err, el, "règle %zu : %s", i + 1, m);
}

/* UTF-8 strict sans caractère de commande. */
static bool texte_ok(const char *s, size_t n)
{
	const unsigned char *p = (const unsigned char *)s;
	for (size_t i = 0; i < n;) {
		unsigned char b = p[i];
		size_t l = b < 0x80 ? 1 : b >= 0xC2 && b <= 0xDF ? 2 : b >= 0xE0 && b <= 0xEF ? 3 : b >= 0xF0 && b <= 0xF4 ? 4 : 0;
		if (l == 0 || i + l > n)
			return false;
		uint32_t c = l == 1 ? b : l == 2 ? b & 0x1Fu : l == 3 ? b & 0x0Fu : b & 0x07u;
		for (size_t k = 1; k < l; k++) {
			if ((p[i + k] & 0xC0) != 0x80)
				return false;
			c = (c << 6) | (p[i + k] & 0x3Fu);
		}
		if ((l == 2 && c < 0x80) || (l == 3 && c < 0x800) || (l == 4 && c < 0x10000) || c > 0x10FFFF ||
		    (c >= 0xD800 && c <= 0xDFFF) || c < 0x20 || c == 0x7F || (c >= 0x80 && c < 0xA0))
			return false;
		i += l;
	}
	return true;
}

/* Liste de noms → masque. 0, ou -1. */
static int noms(const json_t *v, const char *const *tab, size_t nt, uint32_t *mask)
{
	if (!json_is_array(v) || json_array_size(v) == 0 || json_array_size(v) > 16)
		return -1;
	*mask = 0;
	for (size_t i = 0; i < json_array_size(v); i++) {
		const json_t *s = json_array_get(v, i);
		if (!json_is_string(s))
			return -1;
		size_t k = 0;
		while (k < nt && strcmp(tab[k], json_string_value(s)))
			k++;
		if (k == nt || strlen(json_string_value(s)) != json_string_length(s))
			return -1;
		*mask |= 1u << k;
	}
	return 0;
}

static int vitesse(const json_t *v, double *out)
{
	if (!json_is_number(v))
		return -1;
	double x = json_number_value(v);
	if (!(x >= 0.0 && x <= 2000.0))
		return -1;
	*out = x;
	return 0;
}

int mh_type_regles_lire(const char *json, size_t n, mh_type_regles *out, char *err, size_t el)
{
	memset(out, 0, sizeof *out);
	if (!json || n == 0 || n > MH_TYPE_JSON_MAX || memchr(json, '\0', n)) {
		erreur(err, el, "règles : texte vide ou trop long", (size_t)-1);
		return -1;
	}
	json_error_t e;
	json_t *d = json_loadb(json, n, JSON_REJECT_DUPLICATES, &e);
	int rc = -1;
	if (!json_is_object(d) || json_object_size(d) != 1 || !json_is_array(json_object_get(d, "rules"))) {
		erreur(err, el, "règles : objet {\"rules\": [...]} attendu", (size_t)-1);
		goto fin;
	}
	const json_t *rs = json_object_get(d, "rules");
	if (json_array_size(rs) == 0 || json_array_size(rs) > MH_TYPE_REGLES_MAX) {
		erreur(err, el, "règles : de 1 à 16", (size_t)-1);
		goto fin;
	}
	for (size_t i = 0; i < json_array_size(rs); i++) {
		const json_t *r = json_array_get(rs, i);
		mh_type_regle *g = &out->r[i];
		if (!json_is_object(r)) {
			erreur(err, el, "objet attendu", i);
			goto fin;
		}
		const char *k;
		const json_t *v;
		json_object_foreach((json_t *)r, k, v)
		{
			if (strcmp(k, "kind") && strcmp(k, "label") && strcmp(k, "when")) {
				erreur(err, el, "clé inconnue (kind, label, when)", i);
				goto fin;
			}
		}
		const json_t *kind = json_object_get(r, "kind"), *label = json_object_get(r, "label");
		if (!json_is_string(kind) || json_string_length(kind) == 0 || json_string_length(kind) >= MH_TYPE_KIND_MAX) {
			erreur(err, el, "kind : 1 à 23 caractères a-z, 0-9, _", i);
			goto fin;
		}
		for (size_t c = 0; c < json_string_length(kind); c++) {
			char ch = json_string_value(kind)[c];
			if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_')) {
				erreur(err, el, "kind : 1 à 23 caractères a-z, 0-9, _", i);
				goto fin;
			}
		}
		if (!strcmp(json_string_value(kind), "inconnu")) {
			erreur(err, el, "kind : « inconnu » est réservé (aucune règle ne convient)", i);
			goto fin;
		}
		for (size_t j = 0; j < i; j++)
			if (!strcmp(out->r[j].kind, json_string_value(kind))) {
				erreur(err, el, "kind déjà employé par une règle plus haut", i);
				goto fin;
			}
		if (!json_is_string(label) || json_string_length(label) == 0 || json_string_length(label) >= MH_TYPE_LABEL_MAX ||
		    !texte_ok(json_string_value(label), json_string_length(label))) {
			erreur(err, el, "label : 1 à 63 octets de texte, sans caractère de commande", i);
			goto fin;
		}
		memcpy(g->kind, json_string_value(kind), json_string_length(kind) + 1);
		memcpy(g->label, json_string_value(label), json_string_length(label) + 1);
		const json_t *w = json_object_get(r, "when");
		if (w && !json_is_object(w)) {
			erreur(err, el, "when : objet attendu", i);
			goto fin;
		}
		json_object_foreach((json_t *)w, k, v)
		{
			int ok = -1;
			if (!strcmp(k, "class"))
				ok = noms(v, CLASSES, NCLASSES, &g->classes);
			else if (!strcmp(k, "dominant_class"))
				ok = noms(v, CLASSES, NCLASSES, &g->dominantes);
			else if (!strcmp(k, "medium"))
				ok = noms(v, MILIEUX, MH_MILIEU_N, &g->milieux);
			else if (!strcmp(k, "quality")) {
				ok = json_is_array(v) && json_array_size(v) > 0 && json_array_size(v) <= 10 ? 0 : -1;
				for (size_t q = 0; ok == 0 && q < json_array_size(v); q++) {
					const json_t *x = json_array_get(v, q);
					if (!json_is_integer(x) || json_integer_value(x) < 0 || json_integer_value(x) > 9)
						ok = -1;
					else
						g->qualites |= 1u << json_integer_value(x);
				}
			} else if (!strcmp(k, "speed_min_kmh")) {
				ok = vitesse(v, &g->vmin_kmh);
				g->has_vmin = ok == 0;
			} else if (!strcmp(k, "speed_max_kmh")) {
				ok = vitesse(v, &g->vmax_kmh);
				g->has_vmax = ok == 0;
			}
			if (ok != 0) {
				char m[256];
				snprintf(m, sizeof m,
					 "when.%.40s : inconnu ou invalide (class, dominant_class, medium : listes de noms ; "
					 "quality : entiers 0 à 9 ; speed_min_kmh, speed_max_kmh : 0 à 2000)",
					 k);
				erreur(err, el, m, i);
				goto fin;
			}
		}
		if (g->has_vmin && g->has_vmax && g->vmin_kmh > g->vmax_kmh) {
			erreur(err, el, "speed_min_kmh plus grand que speed_max_kmh", i);
			goto fin;
		}
		out->n = i + 1;
	}
	rc = 0;
fin:
	json_decref(d);
	if (rc != 0)
		out->n = 0;
	return rc;
}

static json_t *liste(uint32_t mask, const char *const *tab, size_t nt)
{
	json_t *a = json_array();
	for (size_t k = 0; a && k < nt; k++)
		if ((mask & (1u << k)) && json_array_append_new(a, json_string(tab[k])) != 0) {
			json_decref(a);
			return nullptr;
		}
	return a;
}

int mh_type_regles_json(const mh_type_regles *r, mh_buf *out)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < r->n; i++) {
		const mh_type_regle *g = &r->r[i];
		json_t *w = json_object();
		bool ok = w != nullptr;
		if (ok && g->classes)
			ok = json_object_set_new(w, "class", liste(g->classes, CLASSES, NCLASSES)) == 0;
		if (ok && g->dominantes)
			ok = json_object_set_new(w, "dominant_class", liste(g->dominantes, CLASSES, NCLASSES)) == 0;
		if (ok && g->milieux)
			ok = json_object_set_new(w, "medium", liste(g->milieux, MILIEUX, MH_MILIEU_N)) == 0;
		if (ok && g->qualites) {
			json_t *q = json_array();
			for (int b = 0; q && b < 10; b++)
				if ((g->qualites & (1u << b)) && json_array_append_new(q, json_integer(b)) != 0) {
					json_decref(q);
					q = nullptr;
				}
			ok = json_object_set_new(w, "quality", q) == 0;
		}
		if (ok && g->has_vmin)
			ok = json_object_set_new(w, "speed_min_kmh", json_real(g->vmin_kmh)) == 0;
		if (ok && g->has_vmax)
			ok = json_object_set_new(w, "speed_max_kmh", json_real(g->vmax_kmh)) == 0;
		json_t *o = ok ? json_pack("{s:s, s:s, s:o}", "kind", g->kind, "label", g->label, "when", w) : nullptr;
		if (!ok)
			json_decref(w);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	json_t *d = a ? json_pack("{s:o}", "rules", a) : nullptr;
	char *s = d ? json_dumps(d, JSON_COMPACT | JSON_PRESERVE_ORDER | JSON_REAL_PRECISION(10)) : nullptr;
	json_decref(d);
	if (!s)
		return -1;
	mh_buf_puts(out, s);
	free(s);
	return mh_buf_failed(out) ? -1 : 0;
}

int mh_type_classe(const char *s)
{
	for (size_t k = 0; s && k < NCLASSES; k++)
		if (!strcmp(s, CLASSES[k]))
			return (int)k;
	return -1;
}

int mh_type_deviner(const mh_type_regles *r, const mh_type_entree *e)
{
	for (size_t i = 0; i < r->n; i++) {
		const mh_type_regle *g = &r->r[i];
		if (g->classes && !(e->classe >= 0 && e->classe < (int)NCLASSES && (g->classes & (1u << e->classe))))
			continue;
		if (g->dominantes &&
		    !(e->dominante >= 0 && e->dominante < (int)NCLASSES && (g->dominantes & (1u << e->dominante))))
			continue;
		if (g->milieux && !((unsigned)e->milieu < MH_MILIEU_N && (g->milieux & (1u << e->milieu))))
			continue;
		if (g->qualites && !(e->has_q && e->qualite >= 0 && e->qualite <= 9 && (g->qualites & (1u << e->qualite))))
			continue;
		if (g->has_vmin && !(e->has_v && e->v_kmh >= g->vmin_kmh))
			continue;
		if (g->has_vmax && !(e->has_v && e->v_kmh <= g->vmax_kmh))
			continue;
		return (int)i;
	}
	return -1;
}

/* ------------------------------------------------------------------ CSV */

void mh_csv_champ(const char *s, size_t n, mh_buf *out)
{
	if (!s)
		return;
	bool formule = n > 0 && (s[0] == '=' || s[0] == '+' || s[0] == '-' || s[0] == '@' || s[0] == '\t' || s[0] == '\r');
	bool guillemets = formule;
	for (size_t i = 0; i < n && !guillemets; i++)
		guillemets = s[i] == ',' || s[i] == '"' || s[i] == '\n' || s[i] == '\r' || s[i] == ';';
	if (!guillemets) {
		mh_buf_put(out, s, n);
		return;
	}
	mh_buf_putc(out, '"');
	if (formule)
		mh_buf_putc(out, '\'');
	for (size_t i = 0; i < n; i++) {
		if (s[i] == '"')
			mh_buf_putc(out, '"');
		mh_buf_putc(out, s[i]);
	}
	mh_buf_putc(out, '"');
}
