/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Zones de vbsd (--zones) : voir vbs_zones.h. Salle blanche : la seule source est la fiche
 * d'interface (§ 3 bis). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "vbs_zones.h"

void mh_vbsz_free(mh_vbsz_zones *z)
{
	for (size_t i = 0; i < z->n; i++) {
		free(z->v[i].lat);
		free(z->v[i].lon);
	}
	free(z->v);
	z->v = nullptr;
	z->n = 0;
}

/* ------------------------------------------------------------------ lecture du fichier */

typedef struct {
	const char *p;
	size_t n;
} mot;

static bool est_blanc(char c)
{
	return c == ' ' || c == '\t';
}

static size_t couper(const char *l, size_t n, mot *m, size_t cap)
{
	size_t k = 0, i = 0;
	while (i < n) {
		while (i < n && est_blanc(l[i]))
			i++;
		if (i >= n)
			break;
		size_t d = i;
		while (i < n && !est_blanc(l[i]))
			i++;
		if (k < cap)
			m[k] = (mot){l + d, i - d};
		k++;
	}
	return k;
}

static bool egal(mot m, const char *s)
{
	size_t l = strlen(s);
	return m.n == l && memcmp(m.p, s, l) == 0;
}

/* Nombre en degrés décimaux : [+-]chiffres[.chiffres][(e|E)[+-]chiffres] (au moins un chiffre
 * avant ou après le point) ; ni nan, ni inf, ni hexadécimal. */
static bool nombre(mot m, double *v)
{
	size_t i = 0;
	if (m.n == 0 || m.n > 64)
		return false;
	if (m.p[i] == '+' || m.p[i] == '-')
		i++;
	size_t ch = 0;
	while (i < m.n && m.p[i] >= '0' && m.p[i] <= '9')
		i++, ch++;
	if (i < m.n && m.p[i] == '.') {
		i++;
		while (i < m.n && m.p[i] >= '0' && m.p[i] <= '9')
			i++, ch++;
	}
	if (ch == 0)
		return false;
	if (i < m.n && (m.p[i] == 'e' || m.p[i] == 'E')) {
		i++;
		if (i < m.n && (m.p[i] == '+' || m.p[i] == '-'))
			i++;
		size_t e = 0;
		while (i < m.n && m.p[i] >= '0' && m.p[i] <= '9')
			i++, e++;
		if (e == 0)
			return false;
	}
	if (i != m.n)
		return false;
	char b[80];
	memcpy(b, m.p, m.n);
	b[m.n] = '\0';
	char *f;
	*v = strtod(b, &f);
	return *f == '\0' && isfinite(*v);
}

static bool nom_ok(mot m)
{
	if (m.n < 1 || m.n > MH_VBSZ_NOM_MAX)
		return false;
	for (size_t i = 0; i < m.n; i++) {
		char c = m.p[i];
		if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
			return false;
	}
	return true;
}

static bool surface_ok(mot m, int *s)
{
	if (m.n < 1 || m.n > 6)
		return false;
	int v = 0;
	for (size_t i = 0; i < m.n; i++) {
		if (m.p[i] < '0' || m.p[i] > '9')
			return false;
		v = v * 10 + (m.p[i] - '0');
	}
	if (v < MH_VBSZ_SURFACE_MIN || v > MH_VBSZ_SURFACE_MAX)
		return false;
	*s = v;
	return true;
}

static double croix(double ax, double ay, double bx, double by, double cx, double cy)
{
	return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static int signe(double v)
{
	return (v > 0) - (v < 0);
}

static bool sur_segment(double ax, double ay, double bx, double by, double px, double py)
{
	return fmin(ax, bx) <= px && px <= fmax(ax, bx) && fmin(ay, by) <= py && py <= fmax(ay, by);
}

/* Les segments [a b] et [c d] se touchent-ils (bouts compris) ? */
static bool se_touchent(double ax, double ay, double bx, double by, double cx, double cy, double dx, double dy)
{
	int d1 = signe(croix(cx, cy, dx, dy, ax, ay)), d2 = signe(croix(cx, cy, dx, dy, bx, by));
	int d3 = signe(croix(ax, ay, bx, by, cx, cy)), d4 = signe(croix(ax, ay, bx, by, dx, dy));
	if (d1 * d2 < 0 && d3 * d4 < 0)
		return true;
	return (d1 == 0 && sur_segment(cx, cy, dx, dy, ax, ay)) || (d2 == 0 && sur_segment(cx, cy, dx, dy, bx, by)) ||
	       (d3 == 0 && sur_segment(ax, ay, bx, by, cx, cy)) || (d4 == 0 && sur_segment(ax, ay, bx, by, dx, dy));
}

/* Polygone (x = longitude, y = latitude) : NULL s'il est valable, sinon la raison. */
static const char *polygone_ok(const double *lat, const double *lon, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		size_t j = (i + 1) % n;
		if (lat[i] == lat[j] && lon[i] == lon[j])
			return "deux sommets consécutifs égaux";
	}
	for (size_t i = 0; i < n; i++) {
		size_t i2 = (i + 1) % n;
		/* côtés voisins : demi-tour sur la même droite */
		size_t i3 = (i + 2) % n;
		if (croix(lon[i], lat[i], lon[i2], lat[i2], lon[i3], lat[i3]) == 0 &&
		    (lon[i2] - lon[i]) * (lon[i3] - lon[i2]) + (lat[i2] - lat[i]) * (lat[i3] - lat[i2]) < 0)
			return "polygone qui se croise (demi-tour sur un côté)";
		for (size_t j = i + 2; j < n; j++) {
			size_t j2 = (j + 1) % n;
			if (j2 == i)
				continue; /* côté voisin par l'autre bout */
			if (se_touchent(lon[i], lat[i], lon[i2], lat[i2], lon[j], lat[j], lon[j2], lat[j2]))
				return "polygone qui se croise";
		}
	}
	double a = 0;
	for (size_t i = 0; i < n; i++) {
		size_t j = (i + 1) % n;
		a += lon[i] * lat[j] - lon[j] * lat[i];
	}
	/* Même somme, dans le même ordre, et même seuil que vbsd (« the polygon has no area » si
	 * |2A| < 1e-10 degré²) : un polygone que le hub accepte est accepté par vbsd, et l'inverse. */
	if (!(fabs(a) >= 1e-10))
		return "polygone sans surface";
	return nullptr;
}

static const char *bornes_ok(const double *lat, const double *lon, size_t n)
{
	double mn = 1e9, mx = -1e9;
	for (size_t i = 0; i < n; i++) {
		if (lat[i] < -80 || lat[i] > 80)
			return "latitude hors de [-80 ; 80]";
		if (lon[i] < -180 || lon[i] > 180)
			return "longitude hors de [-180 ; 180]";
		mn = fmin(mn, lon[i]);
		mx = fmax(mx, lon[i]);
	}
	if (mx - mn >= 180)
		return "zone étendue sur 180° de longitude ou plus (l'écrire en deux zones)";
	return nullptr;
}

static int refus(char *err, size_t el, size_t ligne, const char *raison)
{
	if (ligne)
		snprintf(err, el, "ligne %zu : %s", ligne, raison);
	else
		snprintf(err, el, "%s", raison);
	return -1;
}

/* Une ligne « zone … » déjà coupée en mots ; 0 et la zone dans `z`, ou la raison. */
static const char *zone_lire(const mot *m, size_t k, mh_vbsz_zone *z)
{
	memset(z, 0, sizeof *z);
	if (k < 5)
		return "ligne incomplète (zone NOM FORME SURFACE box|polygon …)";
	if (!nom_ok(m[1]))
		return "NOM : 1 à 16 caractères parmi A-Z a-z 0-9 _";
	memcpy(z->nom, m[1].p, m[1].n);
	if (egal(m[2], "hex") || egal(m[2], "hexagon"))
		z->carre = false;
	else if (egal(m[2], "square"))
		z->carre = true;
	else
		return "FORME : hex, hexagon ou square";
	if (!surface_ok(m[3], &z->surface))
		return "SURFACE : km² entiers de 25 à 2500, chiffres seulement";
	size_t nv = k - 5;
	if (egal(m[4], "box")) {
		if (nv != 4)
			return "box : exactement 4 nombres";
		z->polygone = false;
		z->n = 2;
	} else if (egal(m[4], "polygon")) {
		if (nv % 2 != 0)
			return "polygon : paires LAT LON";
		z->polygone = true;
		z->n = nv / 2;
		if (z->n > MH_VBSZ_SOMMETS_MAX + 1)
			return "polygon : 256 sommets au plus";
	} else {
		return "emprise : box ou polygon";
	}
	z->lat = calloc(z->n ? z->n : 1, sizeof *z->lat);
	z->lon = calloc(z->n ? z->n : 1, sizeof *z->lon);
	if (!z->lat || !z->lon)
		return "mémoire";
	for (size_t i = 0; i < z->n; i++) {
		if (!nombre(m[5 + 2 * i], &z->lat[i]) || !nombre(m[6 + 2 * i], &z->lon[i]))
			return "nombre illisible (degrés décimaux, point décimal)";
		/* Arrondies à 7 décimales, celles du fichier écrit pour vbsd (mh_vbsz_texte) : les règles
		 * portent sur ce que vbsd lira. Sinon deux sommets distincts ici pourraient devenir le même
		 * point dans le fichier, et vbsd refuserait ce que le hub a accepté. Hors bornes (même
		 * infini) : refusé plus bas. */
		z->lat[i] = round(z->lat[i] * 1e7) / 1e7;
		z->lon[i] = round(z->lon[i] * 1e7) / 1e7;
	}
	if (!z->polygone) {
		if (!(z->lat[0] < z->lat[1]) || !(z->lon[0] < z->lon[1]))
			return "box : LAT_S < LAT_N et LON_W < LON_E";
		return bornes_ok(z->lat, z->lon, 2);
	}
	if (z->n >= 2 && z->lat[0] == z->lat[z->n - 1] && z->lon[0] == z->lon[z->n - 1])
		z->n--; /* premier sommet répété à la fin : ignoré */
	if (z->n < 3)
		return "polygon : 3 sommets au moins";
	if (z->n > MH_VBSZ_SOMMETS_MAX)
		return "polygon : 256 sommets au plus";
	const char *b = bornes_ok(z->lat, z->lon, z->n);
	return b ? b : polygone_ok(z->lat, z->lon, z->n);
}

int mh_vbsz_lire(const char *txt, size_t n, mh_vbsz_zones *z, char *err, size_t el)
{
	z->v = nullptr;
	z->n = 0;
	if (!txt)
		return refus(err, el, 0, "fichier vide");
	if (n > MH_VBSZ_FICHIER_MAX)
		return refus(err, el, 0, "fichier de plus de 1 Mio");
	if (memchr(txt, '\0', n))
		return refus(err, el, 0, "octet NUL : pas un fichier texte");
	z->v = calloc(MH_VBSZ_ZONES_MAX, sizeof *z->v);
	if (!z->v)
		return refus(err, el, 0, "mémoire");
	mot *m = malloc((MH_VBSZ_LIGNE_MAX / 2 + 8) * sizeof *m);
	if (!m) {
		mh_vbsz_free(z);
		return refus(err, el, 0, "mémoire");
	}
	size_t i = 0, ligne = 0, total = 0;
	int rc = 0;
	while (i < n) {
		const char *e = memchr(txt + i, '\n', n - i);
		size_t ll = e ? (size_t)(e - (txt + i)) : n - i;
		const char *l = txt + i;
		i += ll + (e ? 1 : 0);
		ligne++;
		if (ll && l[ll - 1] == '\r')
			ll--;
		if (ll > MH_VBSZ_LIGNE_MAX) {
			rc = refus(err, el, ligne, "ligne de plus de 8191 octets");
			break;
		}
		const char *h = memchr(l, '#', ll);
		if (h)
			ll = (size_t)(h - l);
		size_t k = couper(l, ll, m, MH_VBSZ_LIGNE_MAX / 2 + 8);
		if (k == 0)
			continue;
		if (!egal(m[0], "zone")) {
			rc = refus(err, el, ligne, "mot-clé « zone » attendu (en minuscules)");
			break;
		}
		if (z->n >= MH_VBSZ_ZONES_MAX) {
			rc = refus(err, el, ligne, "64 zones au plus");
			break;
		}
		mh_vbsz_zone *c = &z->v[z->n];
		const char *r = zone_lire(m, k, c);
		z->n++; /* libérée avec les autres, même refusée */
		if (r) {
			rc = refus(err, el, ligne, r);
			break;
		}
		for (size_t j = 0; j + 1 < z->n; j++)
			if (!strcasecmp(z->v[j].nom, c->nom)) {
				rc = refus(err, el, ligne, "NOM déjà pris (sans tenir compte des majuscules)");
				break;
			}
		if (rc)
			break;
		total += c->polygone ? c->n : 4;
		if (total > MH_VBSZ_SOMMETS_TOTAL) {
			rc = refus(err, el, ligne, "4096 sommets en tout au plus");
			break;
		}
	}
	free(m);
	if (!rc && z->n == 0)
		rc = refus(err, el, 0, "aucune zone dans le fichier");
	if (rc)
		mh_vbsz_free(z);
	return rc;
}

/* ------------------------------------------------------------------ écriture */

char *mh_vbsz_texte(const mh_vbsz_zones *z)
{
	size_t cap = 64;
	for (size_t i = 0; i < z->n; i++)
		cap += 64 + 2 * 24 * (z->v[i].polygone ? z->v[i].n : 2);
	char *o = malloc(cap);
	if (!o)
		return nullptr;
	size_t k = 0;
	for (size_t i = 0; i < z->n; i++) {
		const mh_vbsz_zone *c = &z->v[i];
		k += (size_t)snprintf(o + k, cap - k, "zone %s %s %d %s", c->nom, c->carre ? "square" : "hex", c->surface,
				      c->polygone ? "polygon" : "box");
		size_t nv = c->polygone ? c->n : 2;
		for (size_t j = 0; j < nv; j++)
			k += (size_t)snprintf(o + k, cap - k, " %.7f %.7f", c->lat[j], c->lon[j]);
		k += (size_t)snprintf(o + k, cap - k, "\n");
	}
	o[k] = '\0';
	return o;
}

static bool coord(const json_t *v, double *d)
{
	if (!json_is_number(v))
		return false;
	*d = json_number_value(v);
	return isfinite(*d) && fabs(*d) < 1e6;
}

/* Une zone JSON, écrite en ligne de fichier dans `o` (relue ensuite par mh_vbsz_lire). */
static const char *zone_json(const json_t *e, char **o, size_t *len, size_t *cap)
{
	if (!json_is_object(e))
		return "chaque zone est un objet";
	const char *k;
	json_t *v;
	json_object_foreach((json_t *)e, k, v)
	{
		if (strcmp(k, "name") && strcmp(k, "shape") && strcmp(k, "area_km2") && strcmp(k, "box") &&
		    strcmp(k, "polygon"))
			return "clé inconnue (name, shape, area_km2, box ou polygon)";
	}
	const json_t *nm = json_object_get(e, "name"), *sh = json_object_get(e, "shape"),
		     *ar = json_object_get(e, "area_km2"), *bx = json_object_get(e, "box"),
		     *pg = json_object_get(e, "polygon");
	if (!json_is_string(nm) || !nom_ok((mot){json_string_value(nm), json_string_length(nm)}) ||
	    strlen(json_string_value(nm)) != json_string_length(nm))
		return "name : 1 à 16 caractères parmi A-Z a-z 0-9 _";
	if (!json_is_string(sh) || (strcmp(json_string_value(sh), "hex") && strcmp(json_string_value(sh), "square")))
		return "shape : hex ou square";
	if (!json_is_integer(ar) || json_integer_value(ar) < MH_VBSZ_SURFACE_MIN ||
	    json_integer_value(ar) > MH_VBSZ_SURFACE_MAX)
		return "area_km2 : entier de 25 à 2500";
	if ((bx != nullptr) == (pg != nullptr))
		return "une emprise : box ou polygon";
	size_t nv = bx ? 2 : json_array_size(pg);
	if (bx && (!json_is_array(bx) || json_array_size(bx) != 4))
		return "box : [lat_s, lon_w, lat_n, lon_e]";
	if (pg && (!json_is_array(pg) || nv < 3 || nv > MH_VBSZ_SOMMETS_MAX + 1))
		return "polygon : 3 à 256 sommets [lat, lon]";
	size_t need = *len + 64 + nv * 40;
	if (need > *cap) {
		size_t nc = need * 2;
		char *t = realloc(*o, nc);
		if (!t)
			return "mémoire";
		*o = t;
		*cap = nc;
	}
	*len += (size_t)snprintf(*o + *len, *cap - *len, "zone %s %s %d %s", json_string_value(nm),
				 json_string_value(sh), (int)json_integer_value(ar), bx ? "box" : "polygon");
	for (size_t j = 0; j < nv; j++) {
		double la, lo;
		if (bx) {
			if (!coord(json_array_get(bx, 2 * j), &la) || !coord(json_array_get(bx, 2 * j + 1), &lo))
				return "box : nombres attendus";
		} else {
			const json_t *p = json_array_get(pg, j);
			if (!json_is_array(p) || json_array_size(p) != 2 || !coord(json_array_get(p, 0), &la) ||
			    !coord(json_array_get(p, 1), &lo))
				return "polygon : sommets [lat, lon] en nombres";
		}
		*len += (size_t)snprintf(*o + *len, *cap - *len, " %.7f %.7f", la, lo);
	}
	*len += (size_t)snprintf(*o + *len, *cap - *len, "\n");
	return nullptr;
}

int mh_vbsz_depuis_json(const json_t *a, mh_vbsz_zones *z, char *err, size_t el)
{
	z->v = nullptr;
	z->n = 0;
	if (!json_is_array(a))
		return refus(err, el, 0, "zones : tableau attendu");
	if (json_array_size(a) > MH_VBSZ_ZONES_MAX)
		return refus(err, el, 0, "64 zones au plus");
	if (json_array_size(a) == 0)
		return refus(err, el, 0, "aucune zone");
	size_t len = 0, cap = 4096;
	char *o = malloc(cap);
	if (!o)
		return refus(err, el, 0, "mémoire");
	o[0] = '\0';
	for (size_t i = 0; i < json_array_size(a); i++) {
		const char *r = zone_json(json_array_get(a, i), &o, &len, &cap);
		if (r) {
			snprintf(err, el, "zone %zu : %s", i + 1, r);
			free(o);
			return -1;
		}
	}
	int rc = mh_vbsz_lire(o, len, z, err, el);
	free(o);
	if (rc) {
		/* « ligne N » du fichier écrit : zone N */
		char t[512];
		snprintf(t, sizeof t, "%s", err);
		if (!strncmp(t, "ligne ", 6))
			snprintf(err, el, "zone %s", t + 6);
	}
	return rc;
}

json_t *mh_vbsz_json(const mh_vbsz_zones *z)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < z->n; i++) {
		const mh_vbsz_zone *c = &z->v[i];
		json_t *g = json_array();
		if (!g) {
			json_decref(a);
			return nullptr;
		}
		if (c->polygone) {
			for (size_t j = 0; j < c->n; j++)
				json_array_append_new(g, json_pack("[f, f]", c->lat[j], c->lon[j]));
		} else {
			json_array_append_new(g, json_real(c->lat[0]));
			json_array_append_new(g, json_real(c->lon[0]));
			json_array_append_new(g, json_real(c->lat[1]));
			json_array_append_new(g, json_real(c->lon[1]));
		}
		json_t *o = json_pack("{s:s, s:s, s:i, s:o}", "name", c->nom, "shape", c->carre ? "square" : "hex",
				      "area_km2", c->surface, c->polygone ? "polygon" : "box", g);
		if (!o || json_array_append_new(a, o) != 0) {
			json_decref(a);
			return nullptr;
		}
	}
	return a;
}

/* ------------------------------------------------------------------ noms de tuiles */

static bool chiffres(const char *s, size_t n, size_t min)
{
	if (n < min)
		return false;
	for (size_t i = 0; i < n; i++)
		if (s[i] < '0' || s[i] > '9')
			return false;
	return true;
}

bool mh_vbsz_tuile_lire(const char *tile, mh_vbsz_tuile *t)
{
	size_t n = tile ? strlen(tile) : 0;
	if (n == 0 || n > MH_VBSZ_TUILE_MAX)
		return false;
	const char *d1 = memchr(tile, '-', n);
	if (!d1 || !nom_ok((mot){tile, (size_t)(d1 - tile)}))
		return false;
	const char *p = d1 + 1, *fin = tile + n;
	if (p >= fin || (*p != 'H' && *p != 'T'))
		return false;
	bool carre = *p == 'T';
	p++;
	const char *d2 = memchr(p, '-', (size_t)(fin - p));
	if (!d2 || d2 == p || *p == '0')
		return false;
	int s;
	if (!surface_ok((mot){p, (size_t)(d2 - p)}, &s))
		return false;
	const char *r = d2 + 1;
	const char *c = memchr(r, 'C', (size_t)(fin - r));
	if (!c || !chiffres(r, (size_t)(c - r), 4) || !chiffres(c + 1, (size_t)(fin - c - 1), 4))
		return false;
	memset(t, 0, sizeof *t);
	memcpy(t->nom, tile, (size_t)(d1 - tile));
	t->carre = carre;
	t->surface = s;
	return true;
}

bool mh_vbsz_decide_zone(const char *out, size_t n, mh_vbsz_tuile *t)
{
	size_t i = 0;
	while (out && i < n) {
		const char *e = memchr(out + i, '\n', n - i);
		size_t ll = e ? (size_t)(e - (out + i)) : n - i;
		const char *l = out + i;
		i += ll + (e ? 1 : 0);
		if (ll && l[ll - 1] == '\r')
			ll--;
		if (ll < 5 || memcmp(l, "tile ", 5) != 0)
			continue;
		mot m[32];
		size_t k = couper(l, ll, m, 32);
		if (k > 32 || k < 6 || !egal(m[k - 1], "km2") || !egal(m[k - 5], "zone"))
			return false;
		mh_vbsz_tuile z = {0};
		if (!nom_ok(m[k - 4]) || !surface_ok(m[k - 2], &z.surface))
			return false;
		if (egal(m[k - 3], "square"))
			z.carre = true;
		else if (!egal(m[k - 3], "hex"))
			return false;
		memcpy(z.nom, m[k - 4].p, m[k - 4].n);
		*t = z;
		return true;
	}
	return false;
}
