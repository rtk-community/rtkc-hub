/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Pays, région et département d'une position, gardés en mémoire (bases_lieux.h). */
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_lieux.h"
#include "bases_region.h"
#include "statics_carte.h"

/* {id, name} d'un niveau : absent (null JSON), ou id et nom (nom nul : null JSON). */
typedef struct {
	char *id;
	char *nom; /* texte du nom (n octets, zéros compris) */
	size_t n;
} niveau;

typedef struct entree {
	struct entree *suiv;
	uint64_t la, lo; /* bits des deux doubles */
	niveau n[3];     /* pays, région, département */
	char rid[16];
} entree;

typedef struct {
	char *nom;
	json_t *fc; /* nul : fond absent ou illisible */
	/* Boîte (lon0, lat0, lon1, lat1) de chaque entité, pour ne tester que les contours qui peuvent
	 * contenir le point (même résultat que mh_geo_trouver, sans parcourir tous les contours). Entité
	 * sans boîte lisible : boîte infinie (toujours testée). Nul si la mémoire manque (tout testé). */
	double (*bb)[4];
	size_t nf;
	struct ent_plate *ep; /* contours de chaque entité en tableaux de doubles (nul : mémoire) */
} fond_lu;

/* Contours d'une entité copiés en tableaux de doubles : même calcul que mh_geo_contient (bases_region.c),
 * sans relire le JSON à chaque point. Une entité dont un contour serait illisible n'est pas copiée
 * (plate = faux) : elle passe alors par mh_geo_contient, qui dit lui-même ce qu'il en fait. */
typedef struct {
	size_t n;     /* points (0 : anneau de moins de 3 points, qui ne compte pas) */
	double *xy;   /* x0, y0, x1, y1… */
	double y0, y1; /* latitudes extrêmes : hors de [y0, y1[, aucun côté n'est traversé */
} anneau_plat;
typedef struct {
	size_t na;
	anneau_plat *a;
} poly_plat;
typedef struct ent_plate {
	bool plate;
	size_t np;
	poly_plat *p;
} ent_plate;

enum { SEAUX = 4096 };

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static entree *seaux[SEAUX];
static size_t compte;
static fond_lu *fonds;
static size_t nfonds;
static unsigned long gen_vue;
static bool gen_connue;

static void oublier_zones(void);
static void liberer_plates(fond_lu *f);

static void oublier_positions(void)
{
	for (size_t i = 0; i < SEAUX; i++) {
		for (entree *e = seaux[i], *s; e; e = s) {
			s = e->suiv;
			for (int k = 0; k < 3; k++) {
				free(e->n[k].id);
				free(e->n[k].nom);
			}
			free(e);
		}
		seaux[i] = nullptr;
	}
	compte = 0;
}

static void oublier_tout(void)
{
	oublier_positions();
	for (size_t i = 0; i < nfonds; i++) {
		free(fonds[i].nom);
		liberer_plates(&fonds[i]);
		free(fonds[i].bb);
		json_decref(fonds[i].fc);
	}
	free(fonds);
	fonds = nullptr;
	nfonds = 0;
	oublier_zones();
}

/* Agrandit la boîte b aux coordonnées de c (tableaux imbriqués de [lon, lat]) ; faux si illisible. */
static bool etendre(const json_t *c, double b[4], int prof)
{
	if (!json_is_array(c) || prof > 4)
		return false;
	if (json_array_size(c) >= 2 && json_is_number(json_array_get(c, 0))) {
		double x = json_number_value(json_array_get(c, 0)), y = json_number_value(json_array_get(c, 1));
		if (!json_is_number(json_array_get(c, 1)) || !isfinite(x) || !isfinite(y))
			return false;
		b[0] = fmin(b[0], x), b[1] = fmin(b[1], y), b[2] = fmax(b[2], x), b[3] = fmax(b[3], y);
		return true;
	}
	for (size_t i = 0; i < json_array_size(c); i++)
		if (!etendre(json_array_get(c, i), b, prof + 1))
			return false;
	return true;
}

static void liberer_plate(ent_plate *e)
{
	for (size_t i = 0; i < e->np; i++) {
		for (size_t j = 0; j < e->p[i].na; j++)
			free(e->p[i].a[j].xy);
		free(e->p[i].a);
	}
	free(e->p);
	*e = (ent_plate){0};
}

static void liberer_plates(fond_lu *f)
{
	if (f->ep)
		for (size_t i = 0; i < f->nf; i++)
			liberer_plate(&f->ep[i]);
	free(f->ep);
	f->ep = nullptr;
}

/* Polygone (tableau d'anneaux) copié dans q ; faux s'il est illisible (ou mémoire). */
static bool copier_poly(const json_t *pg, poly_plat *q)
{
	if (!json_is_array(pg))
		return false;
	size_t na = json_array_size(pg);
	q->a = na ? calloc(na, sizeof *q->a) : nullptr;
	if (na && !q->a)
		return false;
	q->na = na;
	for (size_t i = 0; i < na; i++) {
		const json_t *a = json_array_get(pg, i);
		if (!json_is_array(a))
			return false;
		size_t n = json_array_size(a);
		if (n < 3)
			continue;
		anneau_plat *r = &q->a[i];
		r->xy = malloc(2 * n * sizeof *r->xy);
		if (!r->xy)
			return false;
		r->n = n, r->y0 = INFINITY, r->y1 = -INFINITY;
		for (size_t k = 0; k < n; k++) {
			const json_t *pt = json_array_get(a, k);
			const json_t *jx = json_array_get(pt, 0), *jy = json_array_get(pt, 1);
			if (!json_is_number(jx) || !json_is_number(jy))
				return false;
			double x = json_number_value(jx), y = json_number_value(jy);
			if (!isfinite(x) || !isfinite(y))
				return false;
			r->xy[2 * k] = x, r->xy[2 * k + 1] = y;
			r->y0 = fmin(r->y0, y), r->y1 = fmax(r->y1, y);
		}
	}
	return true;
}

static void aplatir(const json_t *g, ent_plate *e)
{
	*e = (ent_plate){0};
	const char *t = json_string_value(json_object_get(g, "type"));
	const json_t *c = json_object_get(g, "coordinates");
	if (!json_is_object(g) || !t || !json_is_array(c) || (strcmp(t, "Polygon") && strcmp(t, "MultiPolygon")))
		return;
	bool multi = !strcmp(t, "MultiPolygon");
	size_t np = multi ? json_array_size(c) : 1;
	e->p = np ? calloc(np, sizeof *e->p) : nullptr;
	if (np && !e->p)
		return;
	e->np = np;
	for (size_t i = 0; i < np; i++)
		if (!copier_poly(multi ? json_array_get(c, i) : c, &e->p[i])) {
			liberer_plate(e);
			return;
		}
	e->plate = true;
}

/* Même parcours que anneau() de bases_region.c (mêmes opérations, même ordre). */
static bool dans_anneau(const anneau_plat *r, double x, double y)
{
	if (r->n < 3 || y < r->y0 || y >= r->y1)
		return false;
	bool dedans = false;
	double px = r->xy[2 * (r->n - 1)], py = r->xy[2 * (r->n - 1) + 1];
	for (size_t i = 0; i < r->n; i++) {
		double qx = r->xy[2 * i], qy = r->xy[2 * i + 1];
		if (((py > y) != (qy > y)) && x < (qx - px) * (y - py) / (qy - py) + px)
			dedans = !dedans;
		px = qx, py = qy;
	}
	return dedans;
}

static bool dans_plate(const ent_plate *e, double x, double y)
{
	for (size_t i = 0; i < e->np; i++) {
		bool d = false;
		for (size_t j = 0; j < e->p[i].na; j++)
			if (dans_anneau(&e->p[i].a[j], x, y))
				d = !d;
		if (d)
			return true;
	}
	return false;
}

static void boites(fond_lu *f)
{
	const json_t *fs = json_object_get(f->fc, "features");
	size_t n = json_array_size(fs);
	f->bb = n ? calloc(n, sizeof *f->bb) : nullptr;
	if (!f->bb)
		return;
	f->nf = n;
	for (size_t i = 0; i < n; i++) {
		double *b = f->bb[i];
		b[0] = b[1] = INFINITY, b[2] = b[3] = -INFINITY;
		const json_t *g = json_object_get(json_array_get(fs, i), "geometry");
		if (!etendre(json_object_get(g, "coordinates"), b, 0) || b[0] > b[2])
			b[0] = b[1] = -INFINITY, b[2] = b[3] = INFINITY;
	}
	f->ep = calloc(n, sizeof *f->ep);
	if (f->ep)
		for (size_t i = 0; i < n; i++)
			aplatir(json_object_get(json_array_get(fs, i), "geometry"), &f->ep[i]);
}

/* Même résultat que mh_geo_trouver(f->fc, lon, lat). */
static const json_t *trouver(const fond_lu *f, double lon, double lat)
{
	if (!f || !f->fc)
		return nullptr;
	if (!f->bb)
		return mh_geo_trouver(f->fc, lon, lat);
	const json_t *fs = json_object_get(f->fc, "features");
	for (size_t i = 0; i < f->nf && i < json_array_size(fs); i++) {
		const double *b = f->bb[i];
		if (!(lon >= b[0] && lon <= b[2] && lat >= b[1] && lat <= b[3]))
			continue;
		const json_t *e = json_array_get(fs, i);
		const json_t *pr = json_object_get(e, "properties");
		if (!json_is_object(pr))
			continue;
		bool d = f->ep && f->ep[i].plate && isfinite(lon) && isfinite(lat)
				 ? dans_plate(&f->ep[i], lon, lat)
				 : mh_geo_contient(json_object_get(e, "geometry"), lon, lat);
		if (d)
			return pr;
	}
	return nullptr;
}

/* Fond `nom` analysé (lu une fois), ou nul s'il est absent. Sous le verrou. *manque est vrai si la
 * mémoire a manqué : rien n'est alors gardé, pour que l'échec ne devienne pas durable (un fond
 * présent mais non analysé est relu à la demande suivante). Les boîtes et les polygones aplatis
 * sont facultatifs : s'ils manquent, trouver() revient à mh_geo_trouver(), même résultat. */
static const fond_lu *fond(const char *nom, bool *manque)
{
	*manque = false;
	for (size_t i = 0; i < nfonds; i++)
		if (!strcmp(fonds[i].nom, nom))
			return &fonds[i];
	const mh_carte_file *cf = mh_carte_find(MH_CARTE_GEO, nom, strlen(nom));
	json_t *fc = cf ? mh_geo_lire(cf->data, cf->len) : nullptr;
	if (cf && !fc) {
		*manque = true;
		return nullptr;
	}
	fond_lu *t = realloc(fonds, (nfonds + 1) * sizeof *t);
	char *n = t ? strdup(nom) : nullptr;
	if (t)
		fonds = t;
	if (!n) {
		json_decref(fc);
		*manque = true;
		return nullptr;
	}
	fonds[nfonds++] = (fond_lu){.nom = n, .fc = fc};
	if (fc)
		boites(&fonds[nfonds - 1]);
	return &fonds[nfonds - 1];
}

/* Niveau du fond `nom` qui contient le point ; id[16] comme avant (vide si rien ou trop long).
 * Faux si la mémoire manque. */
static bool lieu(const char *nom, double lon, double lat, niveau *v, char id[16])
{
	id[0] = 0;
	*v = (niveau){0};
	bool manque;
	const fond_lu *f = fond(nom, &manque);
	if (manque)
		return false;
	const json_t *p = trouver(f, lon, lat);
	const char *i = p ? json_string_value(json_object_get(p, "id")) : nullptr;
	if (!i)
		return true;
	if (strlen(i) < 16)
		memcpy(id, i, strlen(i) + 1);
	const json_t *n = json_object_get(p, "nom");
	v->id = strdup(i);
	if (json_is_string(n)) {
		v->n = json_string_length(n);
		v->nom = malloc(v->n + 1);
		if (v->nom)
			memcpy(v->nom, json_string_value(n), v->n + 1);
	}
	return v->id && (!json_is_string(n) || v->nom);
}

/* La carte mondiale est simplifiée à 12 km. Une marge de 20 km de chaque
 * côté des traits évite d'utiliser son approximation pour attribuer un pays.
 * Distance au segment entier, y compris les contours intérieurs. Les axes
 * sont minorés localement pour élargir la marge aux latitudes élevées. */
static bool voisin(const anneau_plat *r, double lat, double lon, double est)
{
	if (r->n < 3 || lat < r->y0 - 0.2 || lat > r->y1 + 0.2)
		return false;
	double x = (r->xy[2 * (r->n - 1)] - lon) * est;
	double y = (r->xy[2 * (r->n - 1) + 1] - lat) * 110;
	for (size_t i = 0; i < r->n; i++) {
		double a = (r->xy[2 * i] - lon) * est;
		double b = (r->xy[2 * i + 1] - lat) * 110;
		double dx = a - x, dy = b - y, d = dx * dx + dy * dy;
		double k = d ? -(x * dx + y * dy) / d : 0.0;
		k = k < 0 ? 0 : k > 1 ? 1 : k;
		double px = x + k * dx, py = y + k * dy;
		if (px * px + py * py <= 20 * 20)
			return true;
		x = a;
		y = b;
	}
	return false;
}

/* Le fond livré utilise ADM0_A3. Écarter les zones sans correspondance
 * univoque et traduire les quatre codes distincts de l'ISO alpha-3. */
static const char *code_pays(const char *id)
{
	if (!id || strlen(id) != 3 || strspn(id, "ABCDEFGHIJKLMNOPQRSTUVWXYZ") != 3)
		return "";
	static const char *const codes[][2] = {
	    {"ALD", "ALA"}, {"PSX", "PSE"}, {"SAH", "ESH"}, {"SDS", "SSD"},
	    {"ATC", ""}, {"CYN", ""}, {"IOA", ""}, {"KAS", ""}, {"KOS", ""}, {"SOL", ""}};
	for (size_t i = 0; i < sizeof codes / sizeof codes[0]; i++)
		if (!strcmp(id, codes[i][0]))
			return codes[i][1];
	return id;
}

static const char *pays_interieur(const fond_lu *f, double lat, double lon, double est)
{
	if (!f || !f->ep || !f->bb)
		return "";
	const json_t *fs = json_object_get(f->fc, "features");
	const char *seul = nullptr;
	for (size_t i = 0; i < f->nf; i++) {
		const double *b = f->bb[i];
		if (lat < b[1] - 0.2 || lat > b[3] + 0.2 || lon < b[0] - 20 / est || lon > b[2] + 20 / est)
			continue;
		const ent_plate *e = &f->ep[i];
		if (!e->plate)
			return "";
		for (size_t p = 0; p < e->np; p++)
			for (size_t a = 0; a < e->p[p].na; a++)
				if (voisin(&e->p[p].a[a], lat, lon, est))
					return "";
		if (dans_plate(e, lon, lat)) {
			if (seul)
				return "";
			const json_t *prop = json_object_get(json_array_get(fs, i), "properties");
			seul = json_string_value(json_object_get(prop, "id"));
			if (!seul)
				return "";
		}
	}
	return code_pays(seul);
}

void mh_lieux_pays(double lat, double lon, char pays[4])
{
	pays[0] = 0;
	if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 85)
		return;
	double est = 110 * cos((fabs(lat) + 0.25) * 0.017453292519943295);
	if (fabs(lon) >= 180 - 20 / est)
		return;
	pthread_mutex_lock(&mu);
	unsigned long g = mh_carte_generation();
	if (!gen_connue || g != gen_vue) {
		oublier_tout();
		gen_vue = g, gen_connue = true;
	}
	bool manque;
	const char *id = pays_interieur(fond("monde.json", &manque), lat, lon, est);
	if (*id)
		memcpy(pays, id, 4);
	pthread_mutex_unlock(&mu);
}

/* Même suite qu'avant : pays (monde.json), région (pays/<id>.json), département en France
 * (fr/<région>.json). */
static bool calculer(entree *e, double lat, double lon)
{
	char pid[16], did[16], nom[64];
	if (!lieu("monde.json", lon, lat, &e->n[0], pid))
		return false;
	e->rid[0] = 0;
	snprintf(nom, sizeof nom, "pays/%s.json", pid);
	if (pid[0] && mh_carte_geo_name_ok(nom) && !lieu(nom, lon, lat, &e->n[1], e->rid))
		return false;
	snprintf(nom, sizeof nom, "fr/%s.json", e->rid);
	if (!strcmp(pid, "FRA") && e->rid[0] && mh_carte_geo_name_ok(nom) && !lieu(nom, lon, lat, &e->n[2], did))
		return false;
	return true;
}

static json_t *objet(const niveau *v)
{
	if (!v->id)
		return json_null();
	return json_pack("{s:s, s:o}", "id", v->id, "name", v->nom ? json_stringn(v->nom, v->n) : json_null());
}

static size_t seau(uint64_t la, uint64_t lo)
{
	uint64_t h = la * 0x9E3779B97F4A7C15u ^ (lo + 0x632BE59BD9B4E019u + (la << 6) + (la >> 2));
	h ^= h >> 29;
	return (size_t)(h % SEAUX);
}

void mh_lieux_localiser(double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16])
{
	uint64_t la, lo;
	memcpy(&la, &lat, sizeof la);
	memcpy(&lo, &lon, sizeof lo);
	*pays = *reg = *dep = nullptr;
	rid[0] = 0;
	pthread_mutex_lock(&mu);
	unsigned long g = mh_carte_generation();
	if (!gen_connue || g != gen_vue) {
		oublier_tout();
		gen_vue = g, gen_connue = true;
	}
	size_t k = seau(la, lo);
	entree *e = seaux[k];
	while (e && (e->la != la || e->lo != lo))
		e = e->suiv;
	if (!e) {
		if (compte >= MH_LIEUX_MAX) {
			oublier_positions();
			k = seau(la, lo);
		}
		e = calloc(1, sizeof *e);
		if (e) {
			e->la = la, e->lo = lo;
			if (calculer(e, lat, lon)) {
				e->suiv = seaux[k];
				seaux[k] = e;
				compte++;
			} else {
				for (int i = 0; i < 3; i++) {
					free(e->n[i].id);
					free(e->n[i].nom);
				}
				free(e);
				e = nullptr;
			}
		}
	}
	if (e) {
		*pays = objet(&e->n[0]);
		*reg = objet(&e->n[1]);
		*dep = objet(&e->n[2]);
		memcpy(rid, e->rid, sizeof e->rid);
	}
	pthread_mutex_unlock(&mu);
}

void mh_lieux_vider(void)
{
	pthread_mutex_lock(&mu);
	oublier_tout();
	gen_connue = false;
	pthread_mutex_unlock(&mu);
}

size_t mh_lieux_compte(void)
{
	pthread_mutex_lock(&mu);
	size_t n = compte;
	pthread_mutex_unlock(&mu);
	return n;
}

/* ------------------------------------------------------------------ zone d'un rover */

typedef struct zone_in {
	struct zone_in *suiv;
	mh_zone z;
} zone_in;

typedef struct cellule {
	struct cellule *suiv;
	int32_t la, lo;
	const mh_zone *z; /* nul : en mer (aucun pays) */
} cellule;

enum { ZSEAUX = 65536 };

static cellule *zseaux[ZSEAUX];
static size_t zcompte;
static zone_in *zones;

static void oublier_cellules(void)
{
	for (size_t i = 0; i < ZSEAUX; i++) {
		for (cellule *c = zseaux[i], *s; c; c = s) {
			s = c->suiv;
			free(c);
		}
		zseaux[i] = nullptr;
	}
	zcompte = 0;
}

static void oublier_zones(void)
{
	oublier_cellules();
	for (zone_in *z = zones, *s; z; z = s) {
		s = z->suiv;
		free(z->z.pays_nom);
		free(z->z.pays_en);
		free(z->z.reg_nom);
		free(z->z.reg_en);
		free(z);
	}
	zones = nullptr;
}

static const char *texte(const json_t *o, const char *k)
{
	return json_string_value(json_object_get(o, k));
}

static bool copier(char *d, size_t n, const char *s)
{
	if (!s || strlen(s) >= n)
		return false;
	memcpy(d, s, strlen(s) + 1);
	return true;
}

/* Zone gardée identique à z (mêmes pays et région), ou une nouvelle (nul : mémoire). Sous le verrou. */
static const mh_zone *interner(const char *cont, const char *pid, const char *pn, const char *pe, const char *rid,
			       const char *rn, const char *re)
{
	for (zone_in *z = zones; z; z = z->suiv)
		if (!strcmp(z->z.pays, pid) && z->z.a_region == (rid != nullptr) && (!rid || !strcmp(z->z.region, rid)))
			return &z->z;
	zone_in *n = calloc(1, sizeof *n);
	if (!n)
		return nullptr;
	bool ok = copier(n->z.cont, sizeof n->z.cont, cont) && copier(n->z.pays, sizeof n->z.pays, pid);
	n->z.pays_nom = strdup(pn);
	n->z.pays_en = strdup(pe);
	ok = ok && n->z.pays_nom && n->z.pays_en;
	if (ok && rid) {
		n->z.a_region = true;
		n->z.reg_nom = strdup(rn);
		n->z.reg_en = strdup(re);
		ok = copier(n->z.region, sizeof n->z.region, rid) && n->z.reg_nom && n->z.reg_en;
	}
	if (!ok) {
		free(n->z.pays_nom);
		free(n->z.pays_en);
		free(n->z.reg_nom);
		free(n->z.reg_en);
		free(n);
		return nullptr;
	}
	n->suiv = zones;
	zones = n;
	return &n->z;
}

/* Même recherche que la zone de Vigie (rovers-commun.js, zone()) : pays du fond du monde, région du
 * fond du pays, Belgique ramenée à ses deux régions. Faux si la mémoire manque. Sous le verrou. */
static bool calculer_zone(double lat, double lon, const mh_zone **out)
{
	*out = nullptr;
	bool manque;
	const fond_lu *fm = fond("monde.json", &manque);
	if (manque)
		return false;
	const json_t *p = trouver(fm, lon, lat);
	const char *pid = p ? texte(p, "id") : nullptr;
	if (!pid || strlen(pid) >= sizeof(((mh_zone *)0)->pays))
		return true;
	const char *pn = texte(p, "nom") ? texte(p, "nom") : pid;
	const char *pe = texte(p, "en") ? texte(p, "en") : pn;
	const char *cont = texte(p, "cont") ? texte(p, "cont") : "";
	if (strlen(cont) >= sizeof(((mh_zone *)0)->cont))
		cont = "";
	char nom[64];
	const json_t *r = nullptr;
	bool trois = strlen(pid) == 3 && pid[0] >= 'A' && pid[0] <= 'Z' && pid[1] >= 'A' && pid[1] <= 'Z' && pid[2] >= 'A' &&
		     pid[2] <= 'Z';
	/* Copies : fond() peut déplacer les fonds déjà lus (les textes de p restent valides, le fond aussi). */
	if (trois) {
		snprintf(nom, sizeof nom, "pays/%s.json", pid);
		if (mh_carte_geo_name_ok(nom)) {
			const fond_lu *fp = fond(nom, &manque);
			if (manque)
				return false;
			r = trouver(fp, lon, lat);
		}
	}
	const char *rid = r ? texte(r, "id") : nullptr, *rn = nullptr, *re = nullptr;
	if (rid) {
		rn = texte(r, "nom") ? texte(r, "nom") : rid;
		re = texte(r, "en") ? texte(r, "en") : rn;
		if (!strcmp(pid, "BEL") && !strncmp(rid, "BE-", 3) && (rid[3] == 'W' || rid[3] == 'V')) {
			bool w = rid[3] == 'W';
			rid = w ? "BE-WAL" : "BE-VLG", rn = w ? "Wallonie" : "Flandre", re = w ? "Wallonia" : "Flanders";
		}
		if (strlen(rid) >= sizeof(((mh_zone *)0)->region))
			rid = nullptr;
	}
	*out = interner(cont, pid, pn, pe, rid, rn, re);
	return *out != nullptr;
}

const mh_zone *mh_lieux_zone(double lat, double lon)
{
	if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90.0 || fabs(lon) > 180.0)
		return nullptr;
	int32_t la = (int32_t)lround(lat * 100.0), lo = (int32_t)lround(lon * 100.0);
	uint64_t h = ((uint64_t)(uint32_t)la * 0x9E3779B97F4A7C15u) ^ ((uint64_t)(uint32_t)lo * 0xC2B2AE3D27D4EB4Fu);
	size_t k = (size_t)((h ^ (h >> 31)) % ZSEAUX);
	const mh_zone *z = nullptr;
	pthread_mutex_lock(&mu);
	unsigned long g = mh_carte_generation();
	if (!gen_connue || g != gen_vue) {
		oublier_tout();
		gen_vue = g, gen_connue = true;
	}
	cellule *c = zseaux[k];
	while (c && (c->la != la || c->lo != lo))
		c = c->suiv;
	if (c) {
		z = c->z;
	} else {
		if (zcompte >= MH_ZONES_MAX)
			oublier_cellules();
		/* Centre de la maille : même zone pour tous les rovers d'une maille, quel que soit l'ordre. */
		if (calculer_zone((double)la / 100.0, (double)lo / 100.0, &z) && (c = malloc(sizeof *c))) {
			*c = (cellule){.suiv = zseaux[k], .la = la, .lo = lo, .z = z};
			zseaux[k] = c;
			zcompte++;
		}
	}
	pthread_mutex_unlock(&mu);
	return z;
}
