/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vues « grand réseau » de Vigie, PROPRES AU HUB C (banc de charge du mode démonstration,
 * docs/hub-c/banc-demo-charge.md). Au-delà de quelques milliers de bases ou de rovers, Vigie ne peut
 * plus tout lire et tout trier dans le navigateur (100 000 rovers : 100 Mo de JSON, 8 s d'attente,
 * 150 000 éléments dessinés). Ces deux routes font le tri, les comptes et le regroupement ici, et ne
 * rendent que ce que la page montre :
 *
 *   GET /api/v1/rovers/browse   rovers en cours, vus comme Rovers › Connectés (vue=liste : comptes,
 *                               filtres, tri, une page de lignes, un nuage borné) ou Rovers › Carte
 *                               (vue=carte : comptes, emprise, rovers regroupés par mailles)
 *   GET /api/v1/bases-compact   toutes les bases (non archivées), en colonnes : ce que les pages
 *                               Accueil et Bases tirent de /bases, /bases-live et /bases-extras
 *                               (booléens en 0/1 ; -1 = absent dans les colonnes d'indices et d'entiers) ;
 *                               « near » : {base: objet near de /bases}, seulement les bases écartées de NEAR
 *
 * Mêmes données que les routes d'origine : celles-ci sont appelées ici, telles quelles (mêmes droits :
 * leur refus est rendu tel quel), et les objets fictifs du mode démonstration sont ajoutés quand il
 * montre quelque chose (demo.h). Sous le seuil (2 000 par défaut), la réponse dit seulement
 * « grand: false » et le total : Vigie garde alors ses pages d'origine, inchangées. Rien n'est écrit,
 * rien n'est gardé d'une requête à l'autre (sauf la zone de chaque maille de 0,01°, bases_lieux.h).
 * Positions telles que les routes d'origine les donnent (arrondies à 0,001°).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_lieux.h"
#include "comptes.h"
#include "demo.h"
#include "json.h"
#include "near.h"
#include "rovers_comptes_db.h"
#include "query.h"
#include "routes.h"

#include "mh_common.h"

void mh_h_rovers_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_rovers_mouvement(mh_ctx *c) __attribute__((weak));
void mh_h_bases_list(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_live(mh_ctx *c) __attribute__((weak));
void mh_h_c_seul_bases_extras(mh_ctx *c) __attribute__((weak));

enum { SEUIL_DEFAUT = 2000, PAGE_MAX = 200, NUAGE_MAX = 1500, MAILLES_MAX = 800, COLONNES = 80 };

/* ------------------------------------------------------------------ appel d'une route d'origine */

/* Appelle le gestionnaire h avec la même requête (mêmes en-têtes, même compte) et cette chaîne de
 * requête. 200 : le document (à libérer). Autre statut : nul, et si `garder` la réponse du
 * gestionnaire devient celle du contexte (refus rendu tel quel). */
static json_t *appel(mh_ctx *c, void (*h)(mh_ctx *), const char *query, bool garder, int *statut, bool *rendu)
{
	*statut = 500;
	if (rendu)
		*rendu = false;
	if (!h)
		return nullptr;
	mh_http_head tete = *c->req;
	size_t n = strlen(query);
	tete.query = (mh_slice){n ? query : nullptr, n};
	const mh_http_head *avant = c->req;
	mh_resp sauve = c->resp;
	c->resp = (mh_resp){0};
	mh_buf_init(&c->resp.headers, sauve.headers.max);
	mh_buf_init(&c->resp.body, sauve.body.max);
	c->req = &tete;
	h(c);
	c->req = avant;
	json_t *doc = nullptr;
	bool attente = c->wait_state != nullptr;
	if (attente) {
		if (c->wait_free)
			c->wait_free(c->wait_state);
		c->wait_state = nullptr;
		c->wait_free = nullptr;
	}
	*statut = attente || c->resp.body_ref ? 500 : c->resp.status;
	if (*statut == 200)
		doc = mh_json_parse_serde(c->resp.body.data ? c->resp.body.data : "", c->resp.body.len);
	if (*statut == 200 && !doc)
		*statut = 500;
	if (garder && c->resp.status != 200 && !attente && !c->resp.body_ref) {
		mh_buf_free(&sauve.headers);
		mh_buf_free(&sauve.body);
		if (rendu)
			*rendu = true;
		return nullptr; /* la réponse du gestionnaire reste celle du contexte */
	}
	mh_buf_free(&c->resp.headers);
	mh_buf_free(&c->resp.body);
	c->resp = sauve;
	return doc;
}

static double num(const json_t *o, const char *k)
{
	const json_t *v = json_object_get(o, k);
	return json_is_number(v) ? json_number_value(v) : NAN;
}

static const char *str(const json_t *o, const char *k)
{
	return json_string_value(json_object_get(o, k));
}

/* Nombre JSON, ou null s'il n'est pas fini. */
static json_t *jnum(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

/* Liste « a,b,c » : vrai si s (m octets) y est. */
static bool dans_liste(const char *l, size_t n, const char *s)
{
	size_t m = strlen(s);
	for (size_t i = 0; l && i <= n;) {
		size_t j = i;
		while (j < n && l[j] != ',')
			j++;
		if (j - i == m && !memcmp(l + i, s, m))
			return true;
		i = j + 1;
	}
	return false;
}

/* Élément k (0, 1, 2…) de « a,b,c » copié dans out (vide s'il manque ou s'il est trop long). */
static void element(const char *l, size_t n, int k, char *out, size_t on)
{
	out[0] = 0;
	size_t i = 0;
	for (int e = 0; l && i <= n; e++) {
		size_t j = i;
		while (j < n && l[j] != ',')
			j++;
		if (e == k) {
			if (j - i < on) {
				memcpy(out, l + i, j - i);
				out[j - i] = 0;
			}
			return;
		}
		i = j + 1;
	}
}

/* « a,b » en deux nombres (NAN : vide ou illisible). */
static void bornes(const char *l, size_t n, double *a, double *b)
{
	char t[40];
	*a = *b = NAN;
	for (int k = 0; k < 2; k++) {
		element(l, n, k, t, sizeof t);
		char *fin = nullptr;
		double v = t[0] ? strtod(t, &fin) : NAN;
		*(k ? b : a) = fin && !*fin && isfinite(v) ? v : NAN;
	}
}

/* ------------------------------------------------------------------ rovers */

typedef struct {
	int64_t id;
	double lat, lon, vit, alt, sol, cap, ttff, dist, duree;
	int q; /* -1 : sans GGA */
	bool pos;
	const char *milieu, *kind, *label, *nom, *served;
	const mh_zone *z;
	int demo;          /* rang du rover fictif, -1 pour un vrai */
	const json_t *s, *m; /* vrais : objets d'origine empruntés (m nul : mouvement non retenu) */
} rg;

typedef struct {
	char c[32], p[8], r[24]; /* chemin de zone (vides au-delà du niveau choisi) */
} chemin;

static bool dans_zone(const rg *r, const chemin *f)
{
	if (!f->c[0])
		return true;
	if (!r->z || strcmp(r->z->cont, f->c))
		return false;
	if (f->p[0] && strcmp(r->z->pays, f->p))
		return false;
	if (f->r[0] && (!r->z->a_region || strcmp(r->z->region, f->r)))
		return false;
	return true;
}

/* Filtre d'altitude ou de vitesse (a, b : NAN si vides) donné : la valeur doit être connue et dedans. */
static bool dans_bornes(bool donne, double a, double b, double v)
{
	if (!donne)
		return true;
	if (isnan(v))
		return false;
	return !(isfinite(a) && v < a) && !(isfinite(b) && v > b);
}

static int rang_solution(int q)
{
	return q == 4 ? 4 : q == 5 ? 3 : q == 2 ? 2 : q == 1 ? 1 : 0;
}

typedef struct {
	double k; /* NAN : sans valeur (en dernier) */
	int64_t id;
	int i;
} cle_tri;

/* Ordre de Vigie (rovers.js, trier) : valeur décroissante, sans valeur en dernier, puis numéro. */
static int par_cle(const void *x, const void *y)
{
	const cle_tri *a = x, *b = y;
	bool na = isnan(a->k), nb = isnan(b->k);
	if (na || nb) {
		if (na && nb)
			return (a->id > b->id) - (a->id < b->id);
		return na ? 1 : -1;
	}
	if (a->k != b->k)
		return a->k < b->k ? 1 : -1;
	return (a->id > b->id) - (a->id < b->id);
}

static double cle(const rg *r, int tri)
{
	switch (tri) {
	case 1:
		return r->alt;
	case 2:
		return r->sol;
	case 3:
		return isnan(r->dist) ? NAN : -r->dist;
	case 4:
		return -(double)rang_solution(r->q);
	case 5:
		return r->duree;
	default:
		return r->vit;
	}
}

static json_t *zone_objet(const mh_zone *z)
{
	if (!z)
		return json_null();
	return json_pack("{s:s, s:{s:s, s:s, s:s}, s:o}", "cont", z->cont, "pays", "id", z->pays, "nom", z->pays_nom, "en",
			 z->pays_en, "region",
			 z->a_region ? json_pack("{s:s, s:s, s:s}", "id", z->region, "nom", z->reg_nom, "en", z->reg_en)
				     : json_null());
}

/* Rover réduit (carte : symbole et infobulle). */
static json_t *rover_court(const rg *r)
{
	json_t *o = json_pack("{s:I, s:f, s:f, s:s, s:s, s:s, s:o, s:o, s:o, s:o, s:o, s:s, s:b}", "id", (json_int_t)r->id,
			      "lat", r->lat, "lon", r->lon, "kind", r->kind, "label", r->label, "milieu", r->milieu, "cap",
			      jnum(r->cap), "q", r->q < 0 ? json_null() : json_integer(r->q), "alt", jnum(r->alt), "vit",
			      jnum(r->vit), "dist", jnum(r->dist), "nom", r->nom, "demo", r->demo >= 0);
	if (o && r->served && json_object_set_new(o, "served", json_string(r->served)) != 0) {
		json_decref(o);
		return nullptr;
	}
	return o;
}

/* Ligne de la liste : objets d'origine (session, mouvement) et zone. */
static json_t *ligne(const rg *r, int64_t t)
{
	json_t *s = r->demo >= 0 ? mh_demo_session_objet(r->demo, t) : json_incref((json_t *)r->s);
	json_t *m = r->demo >= 0 ? mh_demo_mouv_objet(r->demo, t) : r->m ? json_incref((json_t *)r->m) : json_null();
	json_t *z = zone_objet(r->z);
	if (!s || !m || !z) {
		json_decref(s);
		json_decref(m);
		json_decref(z);
		return nullptr;
	}
	return json_pack("{s:o, s:o, s:o}", "s", s, "m", m, "zone", z);
}

/* Compte par clé (textes) : tableau [[clé, libellé, n]…] dans l'ordre d'apparition. */
typedef struct {
	const char *k, *lib;
	int64_t n;
} compte_t;

typedef struct {
	compte_t *v;
	size_t n, cap;
	bool panne;
} comptes;

static void compter(comptes *c, const char *k, const char *lib)
{
	for (size_t i = 0; i < c->n; i++)
		if (!strcmp(c->v[i].k, k)) {
			c->v[i].n++;
			return;
		}
	if (c->n == c->cap) {
		size_t nc = c->cap ? 2 * c->cap : 16;
		compte_t *t = realloc(c->v, nc * sizeof *t);
		if (!t) {
			c->panne = true;
			return;
		}
		c->v = t, c->cap = nc;
	}
	c->v[c->n++] = (compte_t){k, lib, 1};
}

static json_t *comptes_json(const comptes *c)
{
	json_t *a = json_array();
	for (size_t i = 0; a && i < c->n; i++)
		if (json_array_append_new(a, json_pack("[s, s, I]", c->v[i].k, c->v[i].lib ? c->v[i].lib : "", (json_int_t)c->v[i].n)) != 0) {
			json_decref(a);
			return nullptr;
		}
	return a;
}

static json_t *milieux_json(const rg *v, const int *idx, size_t n)
{
	int64_t t = 0, m = 0, a = 0, i0 = 0;
	for (size_t i = 0; i < n; i++) {
		const char *x = v[idx ? idx[i] : (int)i].milieu;
		if (!strcmp(x, "terre"))
			t++;
		else if (!strcmp(x, "mer"))
			m++;
		else if (!strcmp(x, "air"))
			a++;
		else
			i0++;
	}
	return json_pack("{s:I, s:I, s:I, s:I}", "terre", (json_int_t)t, "mer", (json_int_t)m, "air", (json_int_t)a, "inconnu",
			 (json_int_t)i0);
}

static int par_double(const void *x, const void *y)
{
	double a = *(const double *)x, b = *(const double *)y;
	return (a > b) - (a < b);
}

/* Sous-zones du niveau suivant (vigie/rovers-commun.js, sousZones) : [[c, p, r], nom, en, n]. */
static json_t *sous_zones(const rg *v, size_t n, const chemin *f)
{
	comptes cp = {0};
	/* Clés : pointeurs sur les zones gardées (une par pays et région) ; continent : son nom. */
	typedef struct {
		const mh_zone *z;
		int niv;
	} sz;
	sz *t = nullptr;
	size_t nt = 0, ct = 0;
	json_t *a = json_array();
	for (size_t i = 0; a && i < n; i++) {
		const rg *r = &v[i];
		if (!r->z || !dans_zone(r, f))
			continue;
		int niv = !f->c[0] ? 0 : !f->p[0] ? 1 : (!f->r[0] && r->z->a_region) ? 2 : -1;
		if (niv < 0)
			continue;
		const char *k = niv == 0 ? r->z->cont : niv == 1 ? r->z->pays : r->z->region;
		size_t av = cp.n;
		compter(&cp, k, nullptr);
		if (cp.n > av) {
			if (nt == ct) {
				size_t nc = ct ? 2 * ct : 16;
				sz *u = realloc(t, nc * sizeof *u);
				if (!u) {
					json_decref(a);
					a = nullptr;
					break;
				}
				t = u, ct = nc;
			}
			t[nt++] = (sz){r->z, niv};
		}
	}
	for (size_t i = 0; a && !cp.panne && i < cp.n && i < nt; i++) {
		const mh_zone *z = t[i].z;
		int niv = t[i].niv;
		json_t *ch = niv == 0 ? json_pack("[s, s, s]", z->cont, "", "")
				      : niv == 1 ? json_pack("[s, s, s]", f->c, z->pays, "") : json_pack("[s, s, s]", f->c, f->p, z->region);
		const char *nom = niv == 0 ? z->cont : niv == 1 ? z->pays_nom : z->reg_nom;
		const char *en = niv == 0 ? z->cont : niv == 1 ? z->pays_en : z->reg_en;
		if (!ch || json_array_append_new(a, json_pack("[o, s, s, I]", ch, nom, en, (json_int_t)cp.v[i].n)) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	if (cp.panne) {
		json_decref(a);
		a = nullptr;
	}
	free(cp.v);
	free(t);
	return a;
}

/* Noms du chemin choisi (fil d'Ariane) : ceux d'un rover de la zone. */
static json_t *fil(const rg *v, size_t n, const chemin *f)
{
	const mh_zone *zp = nullptr, *zr = nullptr;
	for (size_t i = 0; i < n && ((f->p[0] && !zp) || (f->r[0] && !zr)); i++) {
		const mh_zone *z = v[i].z;
		if (!z || strcmp(z->cont, f->c))
			continue;
		if (f->p[0] && !zp && !strcmp(z->pays, f->p))
			zp = z;
		if (f->r[0] && !zr && z->a_region && !strcmp(z->region, f->r))
			zr = z;
	}
	return json_pack("{s:o, s:o}", "pays", zp ? json_pack("{s:s, s:s}", "nom", zp->pays_nom, "en", zp->pays_en) : json_null(),
			 "region", zr ? json_pack("{s:s, s:s}", "nom", zr->reg_nom, "en", zr->reg_en) : json_null());
}

/* Pays (ou régions de la zone) des rovers placés : [[id, nom, en, n]…] ; id vide : région inconnue. */
static json_t *par_lieu(const rg *v, const int *idx, size_t n, bool region)
{
	comptes cp = {0};
	const mh_zone **zs = nullptr;
	size_t nz = 0, cz = 0;
	json_t *a = json_array();
	for (size_t i = 0; a && i < n; i++) {
		const rg *r = &v[idx ? idx[i] : (int)i];
		if (!r->pos || !r->z)
			continue;
		const char *k = region ? (r->z->a_region ? r->z->region : "") : r->z->pays;
		size_t av = cp.n;
		compter(&cp, k, nullptr);
		if (cp.n > av) {
			if (nz == cz) {
				size_t nc = cz ? 2 * cz : 16;
				const mh_zone **u = realloc(zs, nc * sizeof *u);
				if (!u) {
					json_decref(a);
					a = nullptr;
					break;
				}
				zs = u, cz = nc;
			}
			zs[nz++] = r->z;
		}
	}
	for (size_t i = 0; a && !cp.panne && i < cp.n && i < nz; i++) {
		const mh_zone *z = zs[i];
		bool reg = region && z->a_region;
		json_t *e = region && !reg ? json_pack("[s, n, n, I]", "", (json_int_t)cp.v[i].n)
					   : json_pack("[s, s, s, I]", reg ? z->region : z->pays, reg ? z->reg_nom : z->pays_nom,
						       reg ? z->reg_en : z->pays_en, (json_int_t)cp.v[i].n);
		if (json_array_append_new(a, e) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	if (cp.panne) {
		json_decref(a);
		a = nullptr;
	}
	free(cp.v);
	free(zs);
	return a;
}

/* Rovers regroupés par mailles (vue carte). */
typedef struct {
	uint64_t k;
	int i;
} maille_cle;

static int par_maille(const void *x, const void *y)
{
	const maille_cle *a = x, *b = y;
	if (a->k != b->k)
		return a->k < b->k ? -1 : 1;
	return (a->i > b->i) - (a->i < b->i);
}

/* Mailles des rovers idx (n) : pas `pas` en longitude, `pas * kc` en latitude (cellules carrées à
 * l'écran) ; dans `fin` (si donné), pas fin. Tableau : [lon, lat, n] (centre des rovers) ou
 * {r: rover} pour une maille d'un seul rover. *nm : nombre de mailles. */
static json_t *mailles(const rg *v, const int *idx, size_t n, double pas, double pas_fin, double kc, const double fin[4],
		       size_t *nm)
{
	maille_cle *t = n ? malloc(n * sizeof *t) : nullptr;
	if (n && !t)
		return nullptr;
	for (size_t i = 0; i < n; i++) {
		const rg *r = &v[idx[i]];
		bool f = fin && r->lon >= fin[0] && r->lon <= fin[2] && r->lat >= fin[1] && r->lat <= fin[3];
		double p = f ? pas_fin : pas;
		int64_t ix = (int64_t)floor((r->lon + 180.0) / p), iy = (int64_t)floor((r->lat + 90.0) / (p * kc));
		t[i] = (maille_cle){((uint64_t)f << 63) | ((uint64_t)(ix & 0x7FFFFFFF) << 31) | (uint64_t)(iy & 0x7FFFFFFF), idx[i]};
	}
	if (n)
		qsort(t, n, sizeof *t, par_maille);
	json_t *a = json_array();
	*nm = 0;
	for (size_t i = 0; a && i < n;) {
		size_t j = i;
		double sx = 0, sy = 0;
		while (j < n && t[j].k == t[i].k) {
			sx += v[t[j].i].lon, sy += v[t[j].i].lat;
			j++;
		}
		json_t *e = j - i == 1 ? json_pack("{s:o}", "r", rover_court(&v[t[i].i]))
				       : json_pack("[f, f, I]", round(sx / (double)(j - i) * 1e4) / 1e4,
						   round(sy / (double)(j - i) * 1e4) / 1e4, (json_int_t)(j - i));
		if (json_array_append_new(a, e) != 0) {
			json_decref(a);
			a = nullptr;
		}
		(*nm)++;
		i = j;
	}
	free(t);
	return a;
}

/* Emprise de Vigie (rovers-carte.js, emprise) des rovers placés de idx (n) ; faux s'il n'y en a pas.
 * Différence voulue sur un grand réseau : à partir de 200 rovers, les 0,5 % les plus excentrés de
 * chaque côté sont laissés hors du cadre (une île lointaine, La Réunion pour la France, ne réduit
 * plus la métropole à un point) ; ils restent comptés et accessibles par leur zone. */
static bool emprise(const rg *v, const int *idx, size_t n, double b[4])
{
	size_t np = 0;
	for (size_t i = 0; i < n; i++)
		np += v[idx ? idx[i] : (int)i].pos;
	if (!np)
		return false;
	double *xs = malloc(np * sizeof *xs), *ys = malloc(np * sizeof *ys);
	if (!xs || !ys) {
		free(xs);
		free(ys);
		return false;
	}
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		const rg *r = &v[idx ? idx[i] : (int)i];
		if (r->pos)
			xs[k] = r->lon, ys[k++] = r->lat;
	}
	qsort(xs, np, sizeof *xs, par_double);
	qsort(ys, np, sizeof *ys, par_double);
	size_t e = np >= 200 ? np / 200 : 0;
	double x0 = xs[e], x1 = xs[np - 1 - e], y0 = ys[e], y1 = ys[np - 1 - e];
	free(xs);
	free(ys);
	double dx = fmax(x1 - x0, 1.0) * 1.25, dy = fmax(y1 - y0, 0.6) * 1.25, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
	b[0] = fmax(cx - dx / 2, -180.0), b[1] = fmax(cy - dy / 2, -85.0), b[2] = fmin(cx + dx / 2, 180.0), b[3] = fmin(cy + dy / 2, 85.0);
	return true;
}

/* Paramètres de GET /api/v1/rovers/browse. */
enum { Q_VUE, Q_ZONE, Q_MILIEU, Q_TYPE, Q_ALT, Q_VIT, Q_TRI, Q_LIMIT, Q_OFFSET, Q_CMIL, Q_CTYPES, Q_FIN, Q_SEUIL, Q_CONNEXION, Q_N };

/* Paramètres de connexion d'un rover, uniquement pour une liste vide et après le
 * contrôle des droits de /rovers. Ne jamais proposer le nom DNS interne du conteneur,
 * l'adresse d'administration d'un tunnel ou un compte lu dans le répertoire. */
static bool frontal_public(void)
{
	const char *p = getenv("COMPOSE_PROFILES");
	while (p && *p) {
		p += strspn(p, ", \t");
		size_t n = strcspn(p, ", \t");
		if (n == 6 && !memcmp(p, "public", 6))
			return true;
		p += n;
	}
	return false;
}

static json_t *connexion_rover(mh_ctx *c)
{
	const mh_config *cfg = &c->app->cfg;
	const char *nom = getenv("PUBLIC_NTRIP_NAME"), *hote = cfg->public_caster_host;
	const char *port = getenv("CASTER_PORT_PUBLIC"), *liaison = getenv("CASTER_BIND");
	bool frontal = nom && *nom && frontal_public();
	bool publie = (hote && *hote) || frontal;
	/* Caster publié sur la boucle locale, sans accès public : aucun rover d'une autre machine ne l'atteint. */
	bool local_seul = !publie && liaison &&
			  (!strncmp(liaison, "127.", 4) || !strcmp(liaison, "::1") || !strcmp(liaison, "[::1]") ||
			   !strcmp(liaison, "localhost"));
	if (!hote || !*hote) {
		if (frontal)
			hote = nom;
		else if (liaison && *liaison && strcmp(liaison, "0.0.0.0") && strcmp(liaison, "::"))
			hote = liaison;
		else
			hote = getenv("HUB_LAN_ADDR");
	}
	if (hote && (local_seul || !*hote || !strncmp(hote, "127.", 4) || !strcmp(hote, "::1") || !strcmp(hote, "localhost") ||
		     !strcmp(hote, "0.0.0.0") || !strcmp(hote, "::") || strpbrk(hote, " \t\r\n/@?#")))
		hote = nullptr;
	unsigned long numero = cfg->caster_port;
	if (cfg->has_public_caster_port)
		numero = cfg->public_caster_port;
	else if (frontal)
		numero = 443;
	else if (port && *port)
		numero = port[strspn(port, "0123456789")] ? 0 : strtoul(port, nullptr, 10);
	if (!numero || numero > 65535)
		return nullptr;
	const char *mode = getenv("SERVICE_PROBE_TLS");
	bool tls = publie && numero == 443;
	if (publie && mode && (!strcmp(mode, "on") || !strcmp(mode, "off")))
		tls = !strcmp(mode, "on");

	mh_db *db = mh_db_acquire(c->app->db, 1000);
	if (!db)
		return nullptr;
	json_t *doc = nullptr;
	mh_near_reglage reglage;
	if (mh_near_lire(db, cfg->rover_max_distance_km, &reglage) != 0)
		goto fin;
	/* NEAR est réservable séparément. Si NEAR est éteint, préférer un point
	 * ouvert parmi les bases locales actives. Une base active peut être muette. */
	const char *v[] = {reglage.actif ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "WITH choix AS (SELECT CASE WHEN $1::bool THEN 'NEAR' ELSE ("
			   " SELECT b.mountpoint FROM bases b LEFT JOIN rover_reserved_mounts r USING(mountpoint)"
			   " WHERE b.origin='local' AND b.state='active' ORDER BY r.mountpoint IS NOT NULL, b.mountpoint LIMIT 1"
			   ") END AS point)"
			   " SELECT point, EXISTS(SELECT 1 FROM settings WHERE key='" MH_RC_REGLAGE "'"
			   " AND value->'reserve_all'='true'::jsonb) OR"
			   " EXISTS(SELECT 1 FROM rover_reserved_mounts WHERE mountpoint=point) FROM choix",
			   1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		bool vide = PQgetisnull(r, 0, 0);
		doc = json_pack("{s:s?,s:i,s:b,s:s?,s:o}", "host", hote, "port", (int)numero, "tls", tls,
				"mount", vide ? nullptr : PQgetvalue(r, 0, 0), "account",
				vide ? json_null() : json_boolean(mh_db_bool(r, 0, 1)));
		if (doc && local_seul && json_object_set_new(doc, "local_only", json_true()) != 0) {
			json_decref(doc);
			doc = nullptr;
		}
	}
	PQclear(r);
fin:
	mh_db_release(c->app->db, db);
	return doc;
}

static void rovers_vue(mh_ctx *c)
{
	mh_qfield q[Q_N] = {
		[Q_VUE] = {.name = "vue", .type = MH_Q_STR},	    [Q_ZONE] = {.name = "zone", .type = MH_Q_STR},
		[Q_MILIEU] = {.name = "milieu", .type = MH_Q_STR},	    [Q_TYPE] = {.name = "type", .type = MH_Q_STR},
		[Q_ALT] = {.name = "alt", .type = MH_Q_STR},	    [Q_VIT] = {.name = "vit", .type = MH_Q_STR},
		[Q_TRI] = {.name = "tri", .type = MH_Q_I64},	    [Q_LIMIT] = {.name = "limit", .type = MH_Q_I64},
		[Q_OFFSET] = {.name = "offset", .type = MH_Q_I64},	    [Q_CMIL] = {.name = "cache_milieux", .type = MH_Q_STR},
		[Q_CTYPES] = {.name = "cache_types", .type = MH_Q_STR}, [Q_FIN] = {.name = "fin", .type = MH_Q_STR},
		[Q_SEUIL] = {.name = "seuil", .type = MH_Q_I64},	    [Q_CONNEXION] = {.name = "connexion", .type = MH_Q_BOOL}};
	if (mh_query_deny(c, q, Q_N) != 0)
		return;
	bool carte = q[Q_VUE].present && !strcmp(q[Q_VUE].s, "carte");
	if (q[Q_VUE].present && !carte && strcmp(q[Q_VUE].s, "liste")) {
		mh_api_error(c, MH_E_BAD_REQUEST, "bad_request", "vue : liste ou carte", 0);
		mh_qfields_free(q, Q_N);
		return;
	}
	int st = 0, sm = 0;
	bool rendu = false;
	json_t *liste = appel(c, mh_h_rovers_list, "", true, &st, &rendu);
	if (!liste) {
		if (!rendu)
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		mh_qfields_free(q, Q_N);
		return;
	}
	json_t *mouv = appel(c, mh_h_c_seul_rovers_mouvement, "", false, &sm, nullptr);
	bool demo = mh_demo_actif(c);
	int64_t t = (int64_t)time(nullptr);
	size_t nv = json_array_size(liste), nd = demo ? (size_t)mh_demo_nb_rovers() : 0, n = nv + nd;
	bool mv_on = json_is_true(json_object_get(mouv, "enabled"));
	int64_t seuil = q[Q_SEUIL].present ? q[Q_SEUIL].i : SEUIL_DEFAUT;
	json_t *doc = nullptr;
	rg *v = nullptr;
	int *idx = nullptr, *idx2 = nullptr;
	json_t *parid = json_object();
	if (!parid)
		goto panne;
	if ((int64_t)n <= seuil) {
		doc = json_pack("{s:b, s:I, s:I}", "grand", 0, "total", (json_int_t)n, "seuil", (json_int_t)seuil);
		if (doc && !n && !carte && q[Q_CONNEXION].present && q[Q_CONNEXION].b) {
			json_t *guide = connexion_rover(c);
			if (guide)
				json_object_set_new(doc, "connection", guide);
		}
		goto fin;
	}
	/* Mouvement d'un vrai rover : celui de /rovers/motion si le réglage est allumé (reunir de Vigie). */
	if (mv_on) {
		size_t i;
		json_t *x;
		json_array_foreach(json_object_get(mouv, "rovers"), i, x)
		{
			char k[24];
			json_t *id = json_object_get(x, "session_id");
			if (!json_is_integer(id))
				continue;
			snprintf(k, sizeof k, "%lld", (long long)json_integer_value(id));
			if (json_object_set(parid, k, x) != 0)
				goto panne;
		}
	}
	v = calloc(n ? n : 1, sizeof *v);
	idx = malloc((n ? n : 1) * sizeof *idx);
	idx2 = malloc((n ? n : 1) * sizeof *idx2);
	if (!v || !idx || !idx2)
		goto panne;
	for (size_t i = 0; i < nv; i++) {
		const json_t *s = json_array_get(liste, i);
		rg *r = &v[i];
		char k[24];
		json_int_t id = json_integer_value(json_object_get(s, "session_id"));
		snprintf(k, sizeof k, "%lld", (long long)id);
		const json_t *m = json_object_get(parid, k);
		double la = num(s, "lat"), lo = num(s, "lon"), sp = num(m, "speed_kmh"), ms = num(s, "speed_ms");
		const char *nom = str(s, "software") && *str(s, "software") ? str(s, "software") : str(s, "user_agent") ? str(s, "user_agent") : "";
		*r = (rg){.id = id,
			  .lat = la,
			  .lon = lo,
			  .pos = isfinite(la) && isfinite(lo),
			  .vit = m && isfinite(sp) ? sp : isfinite(ms) ? ms * 3.6 : NAN,
			  .alt = num(m, "alt_m"),
			  .sol = num(m, "agl_m"),
			  .cap = num(m, "heading_deg"),
			  .ttff = num(s, "ttff_s"),
			  .dist = num(s, "distance_km"),
			  .duree = num(s, "duration_s"),
			  .q = json_is_integer(json_object_get(s, "quality")) ? (int)json_integer_value(json_object_get(s, "quality")) : -1,
			  .milieu = m && str(m, "medium") ? str(m, "medium") : "inconnu",
			  .kind = m && str(m, "kind") ? str(m, "kind") : "inconnu",
			  .label = m && str(m, "kind_label") ? str(m, "kind_label") : "Inconnu",
			  .nom = nom,
			  .served = str(s, "served"),
			  .demo = -1,
			  .s = s,
			  .m = m};
	}
	for (size_t i = 0; i < nd; i++) {
		mh_demo_vue w;
		mh_demo_rover_vue((int)i, t, &w);
		v[nv + i] = (rg){.id = MH_DEMO_ID0 + 1 + (int64_t)i,
				 .lat = w.lat,
				 .lon = w.lon,
				 .pos = true,
				 .vit = w.vit,
				 .alt = w.alt,
				 .sol = w.agl,
				 .cap = w.cap,
				 .ttff = w.ttff,
				 .dist = w.dist,
				 .duree = (double)w.duree,
				 .q = w.q,
				 .milieu = w.milieu,
				 .kind = w.kind,
				 .label = w.label,
				 .nom = w.nom,
				 .served = w.served,
				 .demo = (int)i};
	}
	for (size_t i = 0; i < n; i++)
		v[i].z = v[i].pos ? mh_lieux_zone(v[i].lat, v[i].lon) : nullptr;

	/* Comptes de tous les rovers. */
	comptes types = {0};
	int64_t fixes = 0, nt = 0, sans_pos = 0;
	double *tt = malloc((n ? n : 1) * sizeof *tt);
	if (!tt)
		goto panne;
	for (size_t i = 0; i < n; i++) {
		compter(&types, v[i].kind, v[i].label);
		fixes += v[i].q == 4;
		sans_pos += !v[i].pos;
		if (isfinite(v[i].ttff))
			tt[nt++] = v[i].ttff;
	}
	double med = NAN;
	if (nt) {
		qsort(tt, (size_t)nt, sizeof *tt, par_double);
		med = nt % 2 ? tt[nt / 2] : (tt[nt / 2 - 1] + tt[nt / 2]) / 2;
	}
	free(tt);
	/* Zone choisie (carte sans zone : le pays qui a le plus de rovers, comme Vigie). */
	chemin f = {0};
	if (q[Q_ZONE].present) {
		element(q[Q_ZONE].s, q[Q_ZONE].len, 0, f.c, sizeof f.c);
		element(q[Q_ZONE].s, q[Q_ZONE].len, 1, f.p, sizeof f.p);
		element(q[Q_ZONE].s, q[Q_ZONE].len, 2, f.r, sizeof f.r);
	} else if (carte) {
		comptes pz = {0};
		const char *haut = nullptr;
		int64_t nh = 0;
		const mh_zone *zh = nullptr;
		for (size_t i = 0; i < n; i++) {
			if (!v[i].z)
				continue;
			compter(&pz, v[i].z->pays, nullptr);
			for (size_t k = 0; k < pz.n; k++)
				if (!strcmp(pz.v[k].k, v[i].z->pays) && (!haut || pz.v[k].n > nh)) {
					haut = pz.v[k].k, nh = pz.v[k].n, zh = v[i].z;
					break;
				}
		}
		if (zh) {
			snprintf(f.c, sizeof f.c, "%s", zh->cont);
			snprintf(f.p, sizeof f.p, "%s", zh->pays);
		}
		bool panne = pz.panne;
		free(pz.v);
		if (panne) {
			free(types.v);
			goto panne;
		}
	}
	json_t *tj = comptes_json(&types);
	bool tp = types.panne;
	free(types.v);
	if (tp || !tj) {
		json_decref(tj);
		goto panne;
	}
	doc = json_pack("{s:b, s:I, s:I, s:b, s:{s:b, s:b, s:b}, s:o, s:o, s:I, s:o, s:I, s:[s, s, s], s:o, s:o}", "grand", 1,
			"total", (json_int_t)n, "seuil", (json_int_t)seuil, "demo", demo, "mouvement", "enabled", mv_on,
			"agl_enabled", json_is_true(json_object_get(mouv, "agl_enabled")), "demo", demo, "milieux",
			milieux_json(v, nullptr, n), "types", tj, "fixes", (json_int_t)fixes, "ttff_mediane", jnum(med),
			"sans_position", (json_int_t)sans_pos, "zone", f.c, f.p, f.r, "fil", fil(v, n, &f), "sous",
			sous_zones(v, n, &f));
	if (!doc)
		goto panne;
	bool altd = q[Q_ALT].present, vitd = q[Q_VIT].present;
	double a0, a1, v0, v1;
	bornes(altd ? q[Q_ALT].s : nullptr, altd ? q[Q_ALT].len : 0, &a0, &a1);
	bornes(vitd ? q[Q_VIT].s : nullptr, vitd ? q[Q_VIT].len : 0, &v0, &v1);
	int rc = 0;
	if (!carte) {
		/* Rovers › Connectés : comptes de la zone, filtres, tri, page, nuage. */
		size_t nz = 0, nf = 0;
		comptes tz = {0};
		for (size_t i = 0; i < n; i++) {
			const rg *r = &v[i];
			if (!dans_zone(r, &f))
				continue;
			idx2[nz++] = (int)i;
			compter(&tz, r->kind, r->label);
			if (q[Q_MILIEU].present && strcmp(r->milieu, q[Q_MILIEU].s))
				continue;
			if (q[Q_TYPE].present && strcmp(r->kind, q[Q_TYPE].s))
				continue;
			if (!dans_bornes(altd, a0, a1, r->alt) || !dans_bornes(vitd, v0, v1, r->vit))
				continue;
			idx[nf++] = (int)i;
		}
		json_t *tzj = comptes_json(&tz);
		bool pz = tz.panne;
		free(tz.v);
		int tri = q[Q_TRI].present && q[Q_TRI].i >= 0 && q[Q_TRI].i <= 5 ? (int)q[Q_TRI].i : 0;
		int64_t lim = q[Q_LIMIT].present ? q[Q_LIMIT].i : 100, off = q[Q_OFFSET].present ? q[Q_OFFSET].i : 0;
		lim = lim < 0 ? 0 : lim > PAGE_MAX ? PAGE_MAX : lim;
		off = off < 0 ? 0 : off;
		cle_tri *ct = malloc((nf ? nf : 1) * sizeof *ct);
		json_t *lignes = json_array(), *nuage = json_array(), *raisons = json_array();
		rc = pz || !tzj || !ct || !lignes || !nuage || !raisons ? -1 : 0;
		if (rc == 0) {
			for (size_t i = 0; i < nf; i++)
				ct[i] = (cle_tri){cle(&v[idx[i]], tri), v[idx[i]].id, idx[i]};
			qsort(ct, nf, sizeof *ct, par_cle);
			for (int64_t i = off; rc == 0 && i < off + lim && i < (int64_t)nf; i++)
				rc = json_array_append_new(lignes, ligne(&v[ct[i].i], t));
			/* Nuage vitesse × hauteur : rovers filtrés dont les deux sont connues, un sur k. */
			size_t nn = 0, ss = 0;
			for (size_t i = 0; i < nf; i++)
				nn += isfinite(v[idx[i]].vit) && isfinite(v[idx[i]].sol);
			size_t pasn = nn > NUAGE_MAX ? (nn + NUAGE_MAX - 1) / NUAGE_MAX : 1, k = 0;
			for (size_t i = 0; rc == 0 && i < nf; i++) {
				const rg *r = &v[idx[i]];
				if (r->pos && isfinite(r->vit) && !isfinite(r->sol) && r->m) {
					ss++;
					const char *ra = str(r->m, "agl_reason") ? str(r->m, "agl_reason") : "inconnue";
					bool vu = false;
					size_t j;
					json_t *x;
					json_array_foreach(raisons, j, x) vu = vu || !strcmp(json_string_value(x), ra);
					if (!vu)
						rc = json_array_append_new(raisons, json_string(ra));
				}
				if (!isfinite(r->vit) || !isfinite(r->sol) || k++ % pasn)
					continue;
				rc = json_array_append_new(nuage, json_pack("[f, f, s, s, o]", r->vit, r->sol, r->kind, r->milieu, jnum(r->cap)));
			}
			if (rc == 0)
				rc = json_object_set_new(doc, "zone_total", json_integer((json_int_t)nz)) |
				     json_object_set_new(doc, "zone_milieux", milieux_json(v, idx2, nz)) |
				     json_object_set_new(doc, "zone_types", json_incref(tzj)) |
				     json_object_set_new(doc, "filtres_total", json_integer((json_int_t)nf)) |
				     json_object_set_new(doc, "tri", json_integer(tri)) |
				     json_object_set_new(doc, "offset", json_integer((json_int_t)off)) |
				     json_object_set_new(doc, "lignes", json_incref(lignes)) |
				     json_object_set_new(doc, "nuage", json_incref(nuage)) |
				     json_object_set_new(doc, "nuage_total", json_integer((json_int_t)nn)) |
				     json_object_set_new(doc, "sans_sol", json_pack("{s:I, s:O}", "n", (json_int_t)ss, "raisons", raisons));
		}
		json_decref(tzj);
		json_decref(lignes);
		json_decref(nuage);
		json_decref(raisons);
		free(ct);
	} else {
		/* Rovers › Carte : emprise de la zone, rovers proches, filtres d'affichage, mailles. */
		size_t nz = 0, np = 0, nvu = 0;
		for (size_t i = 0; i < n; i++)
			if (dans_zone(&v[i], &f))
				idx2[nz++] = (int)i;
		double b[4];
		bool eb = nz ? emprise(v, idx2, nz, b) : emprise(v, nullptr, n, b);
		if (!eb && nz)
			eb = emprise(v, nullptr, n, b);
		int64_t en_mer = 0;
		for (size_t i = 0; eb && i < n; i++) {
			const rg *r = &v[i];
			if (!r->pos || !(dans_zone(r, &f) || (!r->z && r->lon >= b[0] && r->lon <= b[2] && r->lat >= b[1] && r->lat <= b[3])))
				continue;
			np++;
			en_mer += !strcmp(r->milieu, "mer") || !r->z;
			if (strcmp(r->milieu, "inconnu") && q[Q_CMIL].present && dans_liste(q[Q_CMIL].s, q[Q_CMIL].len, r->milieu))
				continue;
			if (q[Q_CTYPES].present && dans_liste(q[Q_CTYPES].s, q[Q_CTYPES].len, r->kind))
				continue;
			if (!dans_bornes(altd, a0, a1, r->alt) || !dans_bornes(vitd, v0, v1, r->vit))
				continue;
			idx[nvu++] = (int)i;
		}
		json_t *ms = nullptr;
		double fb[4], pas = 0, pasf = 0;
		bool fd = false;
		if (q[Q_FIN].present) {
			char e[40];
			fd = true;
			for (int k = 0; k < 4; k++) {
				element(q[Q_FIN].s, q[Q_FIN].len, k, e, sizeof e);
				char *x = nullptr;
				fb[k] = e[0] ? strtod(e, &x) : NAN;
				fd = fd && x && !*x && isfinite(fb[k]);
			}
			fd = fd && fb[2] > fb[0] && fb[3] > fb[1];
		}
		if (eb) {
			double kc = fmax(cos((b[1] + b[3]) / 2 * 3.14159265358979323846 / 180.0), 0.2);
			pas = (b[2] - b[0]) / (double)COLONNES;
			pasf = fd ? fmin(pas, (fb[2] - fb[0]) / (double)COLONNES) : pas;
			pasf = fmax(pasf, 1e-4);
			size_t nm = 0;
			for (int essai = 0; essai < 8; essai++) {
				json_decref(ms);
				ms = mailles(v, idx, nvu, pas, pasf, kc, fd ? fb : nullptr, &nm);
				if (!ms || nm <= MAILLES_MAX)
					break;
				pas *= 1.5, pasf *= 1.5;
			}
		} else {
			ms = json_array();
		}
		json_t *pp = par_lieu(v, nullptr, n, false), *pr = f.p[0] ? par_lieu(v, idx2, nz, true) : json_array();
		rc = !ms || !pp || !pr ? -1 : 0;
		if (rc == 0)
			rc = json_object_set_new(doc, "emprise", eb ? json_pack("[f, f, f, f]", b[0], b[1], b[2], b[3]) : json_null()) |
			     json_object_set_new(doc, "zone_total", json_integer((json_int_t)nz)) |
			     json_object_set_new(doc, "proches", json_integer((json_int_t)np)) |
			     json_object_set_new(doc, "en_mer", json_integer(en_mer)) |
			     json_object_set_new(doc, "visibles", json_integer((json_int_t)nvu)) |
			     json_object_set_new(doc, "pas", json_real(pas)) | json_object_set_new(doc, "pas_fin", json_real(pasf)) |
			     json_object_set_new(doc, "mailles", json_incref(ms)) | json_object_set_new(doc, "par_pays", json_incref(pp)) |
			     json_object_set_new(doc, "par_region", json_incref(pr));
		json_decref(ms);
		json_decref(pp);
		json_decref(pr);
	}
	if (rc != 0)
		goto panne;
fin:
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	doc = nullptr;
	goto sortie;
panne:
	json_decref(doc);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
sortie:
	free(v);
	free(idx);
	free(idx2);
	json_decref(parid);
	json_decref(liste);
	json_decref(mouv);
	mh_qfields_free(q, Q_N);
}

/* GET /api/v1/rovers/browse (vue, zone, milieu, type, alt, vit, tri, limit, offset, cache_milieux,
 * cache_types, fin, seuil, connexion ; tous facultatifs) */
void mh_h_c_seul_rovers_parcourir(mh_ctx *c)
{
	rovers_vue(c);
}

/* ------------------------------------------------------------------ bases */

/* Dictionnaire de textes : indice de s (ajouté s'il manque), ou -1 (mémoire). */
static json_int_t mot(json_t *mots, json_t *index, const char *s)
{
	json_t *k = json_object_get(index, s);
	if (json_is_integer(k))
		return json_integer_value(k);
	json_int_t i = (json_int_t)json_array_size(mots);
	if (json_array_append_new(mots, json_string(s)) != 0 || json_object_set_new(index, s, json_integer(i)) != 0)
		return -1;
	return i;
}

/* Colonnes d'indices et d'entiers de /bases-compact : -1 pour « absent » (plus court que null). */
static json_t *absent(void) { return json_integer(-1); }

/* null → -1 (entier ou réel lu ailleurs). */
static json_t *ou_absent(json_t *x) { return json_is_null(x) ? absent() : x; }

static json_t *jmot(json_t *mots, json_t *index, const char *s)
{
	if (!s)
		return absent();
	json_int_t i = mot(mots, index, s);
	return i < 0 ? nullptr : json_integer(i);
}

/* {id, name} → indice dans le dictionnaire des lieux ([[id, name]…]), ou -1. */
static json_t *jlieu(json_t *lieux, json_t *index, const json_t *o)
{
	const char *id = str(o, "id");
	if (!id)
		return absent();
	const char *nm = str(o, "name");
	char k[160];
	snprintf(k, sizeof k, "%s\x1f%s", id, nm ? nm : "");
	json_t *x = json_object_get(index, k);
	if (json_is_integer(x))
		return json_integer(json_integer_value(x));
	json_int_t i = (json_int_t)json_array_size(lieux);
	if (json_array_append_new(lieux, json_pack("[s, o]", id, nm ? json_string(nm) : json_null())) != 0 ||
	    json_object_set_new(index, k, json_integer(i)) != 0)
		return nullptr;
	return json_integer(i);
}

/* Secondes depuis l'heure ISO `s` (UTC, « …Z »), ou -1. */
static json_t *age(const char *s, int64_t t)
{
	struct tm tm = {0};
	int an, mo, j, h, mi;
	double se;
	if (!s || sscanf(s, "%d-%d-%dT%d:%d:%lf", &an, &mo, &j, &h, &mi, &se) != 6)
		return absent();
	tm.tm_year = an - 1900, tm.tm_mon = mo - 1, tm.tm_mday = j, tm.tm_hour = h, tm.tm_min = mi, tm.tm_sec = (int)se;
	int64_t e = (int64_t)timegm(&tm);
	return json_integer((json_int_t)(t - e));
}

/* Nombre de vraies bases non archivées que /bases rendrait à ce compte (toutes ; les siennes pour un
 * propriétaire), sans les lire : 0, ou -1 et la réponse écrite (refus du compte, erreur de la base),
 * comme /bases l'aurait écrite. Sert à répondre « grand: false » sans lire la liste entière (un petit
 * réseau, le cas courant : vitesse de l'accueil, docs/hub-c/vigie-vitesse-criteres.md). */
static int compter_reelles(mh_ctx *c, int64_t *n)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return -1;
	mh_user u;
	int rc = -1;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	char owner[32];
	if (u.role == MH_ROLE_OWNER)
		mh_i64s(u.id, owner);
	const char *v[1] = {u.role == MH_ROLE_OWNER ? owner : nullptr};
	PGresult *r = mh_q(db, "SELECT count(*) FROM bases WHERE state IS DISTINCT FROM 'archived' AND ($1::bigint IS NULL OR owner_id = $1)", 1, v,
			   nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 1) {
		*n = mh_db_i64(r, 0, 0);
		rc = 0;
	} else {
		mh_db_error(c, r);
	}
	PQclear(r);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
	return rc;
}

void mh_h_c_seul_bases_compactes(mh_ctx *c)
{
	mh_qfield q[1] = {{.name = "seuil", .type = MH_Q_I64}};
	if (mh_query_deny(c, q, 1) != 0)
		return;
	int64_t seuil = q[0].present ? q[0].i : SEUIL_DEFAUT;
	mh_qfields_free(q, 1);
	/* Sous le seuil : la réponse ne dit que le total (vraies bases non archivées et bases fictives),
	 * le même que la liste entière aurait donné. */
	int64_t reelles = 0;
	if (compter_reelles(c, &reelles) != 0)
		return;
	int64_t fictives = mh_demo_actif(c) ? (int64_t)mh_demo_nb_bases() : 0;
	if (reelles + fictives <= seuil) {
		json_t *petit = json_pack("{s:b, s:I, s:I}", "grand", 0, "total", (json_int_t)(reelles + fictives), "seuil", (json_int_t)seuil);
		if (petit)
			mh_resp_json(c, 200, petit);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int st = 0;
	json_t *items = json_array(), *live = nullptr, *ext = nullptr, *doc = nullptr, *pa = nullptr, *near = nullptr;
	if (!items) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	/* Vraies bases : pages de 2 000 (plafond de /bases). */
	for (int64_t off = 0; off < 2000 * 64; off += 2000) {
		char qs[64];
		snprintf(qs, sizeof qs, "limit=2000&offset=%lld", (long long)off);
		bool rendu = false;
		json_t *p = appel(c, mh_h_bases_list, qs, true, &st, &rendu);
		if (!p) {
			json_decref(items);
			if (!rendu)
				mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			return;
		}
		json_t *it = json_object_get(p, "items");
		size_t k = json_array_size(it);
		bool rate = json_array_extend(items, it) != 0;
		json_decref(p);
		if (rate) {
			json_decref(items);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			return;
		}
		if (k < 2000)
			break;
	}
	live = appel(c, mh_h_c_seul_bases_live, "", false, &st, nullptr);
	ext = appel(c, mh_h_c_seul_bases_extras, "", false, &st, nullptr);
	bool demo = mh_demo_actif(c);
	int64_t t = (int64_t)time(nullptr);
	size_t nd = demo ? (size_t)mh_demo_nb_bases() : 0, nv = 0, i;
	json_t *x;
	json_t *pl = json_object(), *pe = json_object(), *mots = json_array(), *imots = json_object(), *lieux = json_array(),
	       *ilieux = json_object(), *rows = json_array();
	/* Bases proxy absentes de la table des sources (bases_absentes.h) : hors des lignes et des
	 * comptes, comme dans /bases-live ; leur nombre est rendu à part (« absentes »). */
	pa = json_object();
	near = json_object();
	if (!near || !pl || !pe || !mots || !imots || !lieux || !ilieux || !rows || !pa)
		goto panne;
	json_array_foreach(json_object_get(live, "absentes_mp"), i, x) if (json_is_string(x) && json_object_set_new(pa, json_string_value(x), json_true()) != 0) goto panne;
	json_array_foreach(items, i, x)
	{
		const char *e = str(x, "state"), *mp = str(x, "mountpoint");
		nv += !(e && !strcmp(e, "archived")) && !(mp && json_object_get(pa, mp));
	}
	if ((int64_t)(nv + nd) <= seuil) {
		doc = json_pack("{s:b, s:I, s:I}", "grand", 0, "total", (json_int_t)(nv + nd), "seuil", (json_int_t)seuil);
		goto fin;
	}
	json_array_foreach(json_object_get(live, "items"), i, x) if (str(x, "mountpoint") && json_object_set(pl, str(x, "mountpoint"), x) != 0) goto panne;
	json_array_foreach(json_object_get(ext, "items"), i, x) if (str(x, "mountpoint") && json_object_set(pe, str(x, "mountpoint"), x) != 0) goto panne;
	json_array_foreach(items, i, x)
	{
		const char *mp = str(x, "mountpoint"), *e = str(x, "state");
		if (!mp || (e && !strcmp(e, "archived")) || json_object_get(pa, mp))
			continue;
		/* NEAR (near.h) : seules les bases qu'il ne sert pas, comme la clé « near » de /bases. */
		if (json_object_get(x, "near") && json_object_set(near, mp, json_object_get(x, "near")) != 0)
			goto panne;
		const json_t *l = json_object_get(pl, mp), *xe = json_object_get(pe, mp);
		const json_t *lv = json_object_get(l, "live"), *ow = json_object_get(x, "owner_id");
		const char *vu = str(l, "last_seen_at") ? str(l, "last_seen_at") : str(x, "last_seen_at");
		json_t *r = json_pack("[s, s, o, o, o, o, I, i, o, o, o, o, o, o, o, o, o, o, i]", mp,
				      str(x, "identifier") ? str(x, "identifier") : "", jmot(mots, imots, e),
				      jmot(mots, imots, str(x, "origin")), jnum(num(x, "lat")), jnum(num(x, "lon")),
				      (json_int_t)(isfinite(num(x, "clients_now")) ? num(x, "clients_now") : 0),
				      (int)json_is_true(json_object_get(x, "qc_enabled")), json_is_integer(ow) ? json_incref((json_t *)ow) : absent(),
				      jmot(mots, imots, str(x, "country")), json_is_boolean(lv) ? json_integer(json_is_true(lv)) : absent(),
				      ou_absent(jnum(num(l, "silent_s"))), age(vu, t), jmot(mots, imots, str(xe, "situation")),
				      jnum(num(xe, "ellipsoidal_height_m")), jnum(num(xe, "orthometric_height_m")),
				      jlieu(lieux, ilieux, json_object_get(xe, "country")), jlieu(lieux, ilieux, json_object_get(xe, "region")),
				      (int)json_is_true(json_object_get(x, "demo")));
		if (json_array_append_new(rows, r) != 0)
			goto panne;
	}
	int64_t lv_n = 0;
	for (size_t k = 0; k < nd; k++) {
		const mh_demo_base *b = mh_demo_base_n((int)k);
		bool d = mh_demo_diffuse((int)k);
		lv_n += d;
		json_t *pays = nullptr, *reg = nullptr, *dep = nullptr;
		char rid[16];
		mh_lieux_localiser(b->lat, b->lon, &pays, &reg, &dep, rid);
		json_t *r = json_pack("[s, s, o, o, f, f, i, i, i, o, i, o, I, o, f, n, o, o, i]", b->mp, b->lieu,
				      jmot(mots, imots, b->etat), jmot(mots, imots, "local"), b->lat, b->lon, mh_demo_clients((int)k), 1, -1,
				      jmot(mots, imots, b->pays), (int)d, d ? absent() : json_integer(b->silence_s),
				      (json_int_t)(d ? 0 : b->silence_s), jmot(mots, imots, b->situation), b->h, jlieu(lieux, ilieux, pays),
				      jlieu(lieux, ilieux, reg), 1);
		json_decref(pays);
		json_decref(reg);
		json_decref(dep);
		if (json_array_append_new(rows, r) != 0)
			goto panne;
	}
	/* Comptes de l'état de diffusion : ceux de /bases-live, plus les bases fictives. */
	const json_t *bl = json_object_get(live, "bases_live"), *bs = json_object_get(live, "bases_silent");
	doc = json_pack("{s:b, s:I, s:I, s:I, s:o, s:o, s:o, s:o, s:o, s:[s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s, s], s:O, s:O, s:O}",
			"grand", 1, "total", (json_int_t)json_array_size(rows), "seuil", (json_int_t)seuil, "maintenant", (json_int_t)t,
			"demo", json_boolean(demo), "caster_up",
			live ? json_incref(json_object_get(live, "caster_up") ? json_object_get(live, "caster_up") : json_null()) : json_null(),
			"bases_total", json_integer((json_int_t)json_array_size(rows)), "bases_live",
			json_is_integer(bl) || nd ? json_integer((json_is_integer(bl) ? json_integer_value(bl) : 0) + lv_n) : json_null(),
			"bases_silent",
			json_is_integer(bs) || nd ? json_integer((json_is_integer(bs) ? json_integer_value(bs) : 0) + (json_int_t)nd - lv_n)
						  : json_null(),
			"champs", "mountpoint", "identifier", "state", "origin", "lat", "lon", "clients_now", "qc_enabled", "owner_id",
			"country", "live", "silent_s", "last_seen_s", "situation", "ellipsoidal_height_m", "orthometric_height_m",
			"pays", "region", "demo", "mots", mots, "lieux", lieux, "lignes", rows);
	if (!doc || json_object_set_new(doc, "absentes", json_integer((json_int_t)json_object_size(pa))) != 0 ||
	    (json_object_size(near) && json_object_set(doc, "near", near) != 0))
		goto panne;
fin:
	mh_resp_json(c, 200, doc);
	doc = nullptr;
	goto sortie;
panne:
	json_decref(doc);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
sortie:
	json_decref(pa);
	json_decref(near);
	json_decref(items);
	json_decref(live);
	json_decref(ext);
	json_decref(pl);
	json_decref(pe);
	json_decref(mots);
	json_decref(imots);
	json_decref(lieux);
	json_decref(ilieux);
	json_decref(rows);
}
