/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altitude du sol d'après plusieurs modèles de relief : voir relief.h. Écrit pour le hub, sans code
 * repris d'un autre projet.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "relief.h"

#define COPERNICUS_CREDIT                                                                                      \
	"produced using Copernicus WorldDEM-30 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH 2014-2018" \
	" provided under COPERNICUS by the European Union and ESA; all rights reserved"

const mh_rel_info mh_rel_infos[MH_REL_N] = {
    [MH_REL_AUTO] = {"auto", "Automatique (IGN, puis GLO-30, GLO-90, SRTM)", "selon la source", "selon la source",
		     "selon la source"},
    [MH_REL_IGN] = {"ign", "IGN RGE ALTI ou BD ALTI", "MNT (sol nu)", "Licence Ouverte Etalab 2.0",
		    "IGN – RGE ALTI® / BD ALTI® (Lambert-93, NGF-IGN69) – Licence Ouverte Etalab 2.0"},
    [MH_REL_GLO30] = {"glo30", "Copernicus DEM GLO-30", "MNS (surface : arbres, toits)",
		      "licence Copernicus DEM GLO-30 (gratuite, usage commercial permis)", COPERNICUS_CREDIT},
    [MH_REL_GLO90] = {"glo90", "Copernicus DEM GLO-90", "MNS (surface : arbres, toits)",
		      "licence Copernicus DEM GLO-90 (libre)",
		      "produced using Copernicus WorldDEM-90 © DLR e.V. 2010-2014 and © Airbus Defence and Space GmbH"
		      " 2014-2018 provided under COPERNICUS by the European Union and ESA; all rights reserved"},
    [MH_REL_SRTM] = {"srtm", "SRTM (.hgt)", "MNS (surface, an 2000)", "domaine public (NASA/USGS)",
		     "SRTM data courtesy of the U.S. Geological Survey"},
};

int mh_rel_lire(const char *s, size_t n)
{
	for (int i = 0; i < MH_REL_N; i++)
		if (strlen(mh_rel_infos[i].id) == n && !memcmp(s, mh_rel_infos[i].id, n))
			return i;
	return -1;
}

const char *mh_alt_datum_str(mh_alt_datum d)
{
	switch (d) {
	case MH_ALT_EGM96:
		return "EGM96";
	case MH_ALT_EGM2008:
		return "EGM2008";
	case MH_ALT_NGF_IGN69:
		return "NGF-IGN69";
	case MH_ALT_NGF_IGN78:
		return "NGF-IGN78";
	}
	return "EGM96";
}

const char *mh_rel_raison(mh_rel_etat e)
{
	switch (e) {
	case MH_REL_OK:
		return "";
	case MH_REL_E_POSITION:
		return "position";
	case MH_REL_E_DOSSIER:
		return "dossier_absent";
	case MH_REL_E_ABSENTE:
		return "tuile_absente";
	case MH_REL_E_ILLISIBLE:
		return "tuile_illisible";
	case MH_REL_E_VIDE:
		return "point_vide";
	case MH_REL_E_HORS_BORNES:
		return "valeur_hors_bornes";
	}
	return "tuile_illisible";
}

/* ------------------------------------------------------------------ Lambert-93 */

bool mh_lambert93(double lat, double lon, double *x, double *y)
{
	if (!isfinite(lat) || !isfinite(lon) || lat <= -80.0 || lat >= 89.0 || lon < -180.0 || lon > 180.0)
		return false;
	const double pi = 3.14159265358979323846, rad = pi / 180.0;
	const double a = 6378137.0, f = 1.0 / 298.257222101;
	const double e = sqrt(f * (2.0 - f));
	const double p1 = 49.0 * rad, p2 = 44.0 * rad, p0 = 46.5 * rad, l0 = 3.0 * rad;
	const double x0 = 700000.0, y0 = 6600000.0;
	/* m(φ) = cos φ / √(1 − e² sin² φ) ; t(φ) = tan(π/4 − φ/2) / ((1 − e sin φ)/(1 + e sin φ))^(e/2). */
#define M_(p) (cos(p) / sqrt(1.0 - e * e * sin(p) * sin(p)))
#define T_(p) (tan(pi / 4.0 - (p) / 2.0) / pow((1.0 - e * sin(p)) / (1.0 + e * sin(p)), e / 2.0))
	const double m1 = M_(p1), m2 = M_(p2), t1 = T_(p1), t2 = T_(p2), t0 = T_(p0);
	const double n = (log(m1) - log(m2)) / (log(t1) - log(t2));
	const double F = m1 / (n * pow(t1, n));
	const double r0 = a * F * pow(t0, n);
	const double p = lat * rad, t = T_(p);
	const double r = a * F * pow(t, n);
	const double th = n * (lon * rad - l0);
#undef M_
#undef T_
	*x = x0 + r * sin(th);
	*y = y0 + r0 - r * cos(th);
	return isfinite(*x) && isfinite(*y);
}

/* ------------------------------------------------------------------ cache */

void mh_rel_init(mh_rel_cache *c, const char *const dossiers[MH_REL_N])
{
	memset(c, 0, sizeof *c);
	for (int i = 1; i < MH_REL_N; i++) {
		const char *d = dossiers[i];
		size_t n = d ? strlen(d) : 0;
		if (n > 0 && d[0] == '/' && n < MH_REL_DOSSIER_MAX - 128) {
			memcpy(c->dossier[i], d, n + 1);
			c->a_dossier[i] = true;
		}
	}
	mh_srtm_cache_init(&c->srtm, c->a_dossier[MH_REL_SRTM] ? c->dossier[MH_REL_SRTM] : nullptr);
}

static void fermer_dalle(mh_rel_ouverte *o)
{
	mh_rst_fermer(o->r);
	*o = (mh_rel_ouverte){0};
}

static void oublier_index(mh_rel_cache *c)
{
	free(c->ign);
	free(c->noms);
	c->ign = nullptr;
	c->noms = nullptr;
	c->nign = c->nnoms = c->ign_ecartees = 0;
	c->ign_lu = false;
}

void mh_rel_vider(mh_rel_cache *c)
{
	for (int i = 0; i < MH_REL_CACHE; i++)
		fermer_dalle(&c->o[i]);
	mh_srtm_cache_vider(&c->srtm);
	oublier_index(c);
}

/* ------------------------------------------------------------------ index des dalles IGN */

static int cmp_dalle(const void *a, const void *b)
{
	const mh_rel_dalle *x = a, *y = b;
	if (x->pas != y->pas)
		return x->pas < y->pas ? -1 : 1;
	if (x->ti != y->ti)
		return x->ti < y->ti ? -1 : 1;
	if (x->tj != y->tj)
		return x->tj < y->tj ? -1 : 1;
	return 0;
}

static bool finit_asc(const char *s)
{
	size_t n = strlen(s);
	if (n < 5)
		return false;
	const char *e = s + n - 4;
	return e[0] == '.' && (e[1] == 'a' || e[1] == 'A') && (e[2] == 's' || e[2] == 'S') && (e[3] == 'c' || e[3] == 'C');
}

typedef struct {
	mh_rel_cache *c;
	size_t cap, capn;
	size_t vus;
} mh_rel_scan;

/* Rang d'une dalle dans la mosaïque de son pas : nœuds de coin multiples de la taille de la dalle. */
static bool rang(const mh_rst_geo *g, int64_t *ti, int64_t *tj)
{
	double w = (double)g->colonnes * g->dx, h = (double)g->lignes * g->dy;
	double xb = g->x0, yb = g->y0 - (double)(g->lignes - 1) * g->dy;
	double fj = xb / w, fi = yb / h;
	if (!isfinite(fj) || !isfinite(fi) || fabs(fj) > 1e9 || fabs(fi) > 1e9)
		return false;
	double rj = round(fj), ri = round(fi);
	if (fabs(xb - rj * w) > g->dx * 1e-3 || fabs(yb - ri * h) > g->dy * 1e-3)
		return false;
	*ti = (int64_t)ri;
	*tj = (int64_t)rj;
	return true;
}

static bool ajouter(mh_rel_scan *s, const char *rel, const mh_rst_geo *g)
{
	mh_rel_cache *c = s->c;
	int64_t ti, tj;
	if (g->dx != g->dy || !rang(g, &ti, &tj)) {
		c->ign_ecartees++;
		return true;
	}
	size_t lr = strlen(rel) + 1;
	if (c->nign == s->cap) {
		size_t nc = s->cap ? 2 * s->cap : 256;
		mh_rel_dalle *t = realloc(c->ign, nc * sizeof *t);
		if (!t)
			return false;
		c->ign = t;
		s->cap = nc;
	}
	if (c->nnoms + lr > s->capn) {
		size_t nc = s->capn ? 2 * s->capn : 16384;
		while (nc < c->nnoms + lr)
			nc *= 2;
		if (nc > UINT32_MAX)
			return false;
		char *t = realloc(c->noms, nc);
		if (!t)
			return false;
		c->noms = t;
		s->capn = nc;
	}
	memcpy(c->noms + c->nnoms, rel, lr);
	c->ign[c->nign++] = (mh_rel_dalle){.pas = g->dx, .ti = ti, .tj = tj, .chemin = (uint32_t)c->nnoms,
					   .nc = (int32_t)g->colonnes, .nr = (int32_t)g->lignes};
	c->nnoms += lr;
	return true;
}

/* Parcours d'un dossier (profondeur bornée), `rel` : chemin relatif depuis le dossier IGN. */
static bool parcourir(mh_rel_scan *s, int dfd, const char *rel, int profondeur)
{
	DIR *d = fdopendir(dfd);
	if (!d) {
		close(dfd);
		return true;
	}
	bool ok = true;
	const struct dirent *de;
	while (ok && s->vus < MH_REL_IGN_MAX && (de = readdir(d)) != nullptr) {
		s->vus++;
		const char *nom = de->d_name;
		if (nom[0] == '.')
			continue;
		char sous[1024];
		int k = snprintf(sous, sizeof sous, "%s%s%s", rel, rel[0] ? "/" : "", nom);
		if (k < 0 || (size_t)k >= sizeof sous - 1)
			continue;
		struct stat st;
		if (fstatat(dirfd(d), nom, &st, AT_SYMLINK_NOFOLLOW) != 0)
			continue;
		if (S_ISDIR(st.st_mode)) {
			if (profondeur < MH_REL_IGN_PROFONDEUR) {
				int f = openat(dirfd(d), nom, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
				if (f >= 0)
					ok = parcourir(s, f, sous, profondeur + 1);
			}
			continue;
		}
		if (!S_ISREG(st.st_mode) || !finit_asc(nom))
			continue;
		int f = openat(dirfd(d), nom, O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK | O_NOFOLLOW);
		if (f < 0) {
			s->c->ign_ecartees++;
			continue;
		}
		char tete[1024];
		ssize_t n = pread(f, tete, sizeof tete, 0);
		close(f);
		mh_rst_geo g;
		if (n <= 0 || mh_rst_asc_entete(tete, (size_t)n, &g) != MH_RST_OK) {
			s->c->ign_ecartees++;
			continue;
		}
		ok = ajouter(s, sous, &g);
	}
	closedir(d);
	return ok;
}

static void lire_index(mh_rel_cache *c, int64_t maintenant_s)
{
	oublier_index(c);
	c->ign_lu = true;
	c->ign_lu_s = maintenant_s;
	if (!c->a_dossier[MH_REL_IGN])
		return;
	int dfd = open(c->dossier[MH_REL_IGN], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd < 0)
		return;
	mh_rel_scan s = {.c = c};
	if (!parcourir(&s, dfd, "", 0)) {
		oublier_index(c);
		c->ign_lu = true;
		c->ign_lu_s = maintenant_s;
		return;
	}
	if (c->nign)
		qsort(c->ign, c->nign, sizeof *c->ign, cmp_dalle);
	/* Deux dalles au même rang (doublon), ou d'une autre taille que la première de leur pas :
	 * écartées. */
	size_t k = 0, debut = 0;
	for (size_t i = 0; i < c->nign; i++) {
		if (k == 0 || c->ign[k - 1].pas != c->ign[i].pas)
			debut = k;
		if ((k > 0 && cmp_dalle(&c->ign[k - 1], &c->ign[i]) == 0) ||
		    (k > debut && (c->ign[i].nc != c->ign[debut].nc || c->ign[i].nr != c->ign[debut].nr))) {
			c->ign_ecartees++;
			continue;
		}
		c->ign[k++] = c->ign[i];
	}
	c->nign = k;
}

static void index_a_jour(mh_rel_cache *c, int64_t maintenant_s)
{
	int64_t age = maintenant_s - c->ign_lu_s;
	if (!c->ign_lu || age < 0 || age >= MH_REL_INDEX_S)
		lire_index(c, maintenant_s);
}

static const mh_rel_dalle *trouver(const mh_rel_cache *c, double pas, int64_t ti, int64_t tj)
{
	mh_rel_dalle cle = {.pas = pas, .ti = ti, .tj = tj};
	return c->nign ? bsearch(&cle, c->ign, c->nign, sizeof *c->ign, cmp_dalle) : nullptr;
}

/* ------------------------------------------------------------------ dalles ouvertes */

bool mh_rel_nom_glo(int res, int lat0, int lon0, char *out, size_t n)
{
	if (lat0 < -90 || lat0 > 89 || lon0 < -180 || lon0 > 179 || (res != 10 && res != 30))
		return false;
	int k = snprintf(out, n, "Copernicus_DSM_COG_%d_%c%02d_00_%c%03d_00_DEM.tif", res, lat0 < 0 ? 'S' : 'N',
			 lat0 < 0 ? -lat0 : lat0, lon0 < 0 ? 'W' : 'E', lon0 < 0 ? -lon0 : lon0);
	return k > 0 && (size_t)k < n;
}

typedef struct {
	mh_rel_cache *c;
	mh_rel_source src;
	double pas; /* IGN : pas de la mosaïque */
	int64_t t;
} mh_rel_ctx;

static mh_rst_etat dalle(const mh_rel_ctx *x, int64_t ti, int64_t tj, mh_rst **out)
{
	mh_rel_cache *c = x->c;
	*out = nullptr;
	mh_rel_ouverte *o = nullptr;
	for (int i = 0; i < MH_REL_CACHE && !o; i++)
		if (c->o[i].pris && c->o[i].source == (int)x->src && c->o[i].ti == ti && c->o[i].tj == tj &&
		    c->o[i].pas == x->pas)
			o = &c->o[i];
	if (o) {
		int64_t age = x->t - o->ouverte_s, vie = o->r ? MH_REL_CACHE_S : MH_REL_ABSENT_S;
		if (age < 0 || age >= vie)
			fermer_dalle(o);
	}
	if (!o || !o->pris) {
		if (!o) {
			for (int i = 0; i < MH_REL_CACHE && !o; i++)
				if (!c->o[i].pris)
					o = &c->o[i];
			if (!o) {
				int k = 0;
				for (int j = 1; j < MH_REL_CACHE; j++)
					if (c->o[j].servie_s < c->o[k].servie_s)
						k = j;
				o = &c->o[k];
				fermer_dalle(o);
			}
		}
		*o = (mh_rel_ouverte){.source = (int)x->src, .ti = ti, .tj = tj, .pas = x->pas, .etat = MH_RST_E_ABSENT,
				      .ouverte_s = x->t, .pris = true};
		char p[MH_REL_DOSSIER_MAX + 1100];
		int k = -1;
		if (x->src == MH_REL_IGN) {
			const mh_rel_dalle *d = trouver(c, x->pas, ti, tj);
			if (d)
				k = snprintf(p, sizeof p, "%s/%s", c->dossier[MH_REL_IGN], c->noms + d->chemin);
		} else {
			char nom[64];
			if (ti >= INT32_MIN && ti <= INT32_MAX && tj >= INT32_MIN && tj <= INT32_MAX &&
			    mh_rel_nom_glo(x->src == MH_REL_GLO30 ? 10 : 30, (int)ti, (int)tj, nom, sizeof nom))
				k = snprintf(p, sizeof p, "%s/%s", c->dossier[x->src], nom);
		}
		if (k > 0 && (size_t)k < sizeof p) {
			c->ouvertures++;
			o->etat = mh_rst_ouvrir(p, &o->r);
		}
	}
	o->servie_s = x->t;
	*out = o->r;
	return o->r ? MH_RST_OK : o->etat;
}

static mh_rst_etat noeud(const mh_rel_ctx *x, int64_t ti, int64_t tj, int64_t r, int64_t col, double *v)
{
	mh_rst *d;
	mh_rst_etat e = dalle(x, ti, tj, &d);
	if (e != MH_RST_OK)
		return e;
	for (int k = 0; k < 2 && (col < 0 || col >= mh_rst_geo_de(d)->colonnes); k++) {
		if (col < 0) {
			tj--;
			e = dalle(x, ti, tj, &d);
			if (e != MH_RST_OK)
				return e;
			col += mh_rst_geo_de(d)->colonnes;
		} else {
			col -= mh_rst_geo_de(d)->colonnes;
			tj++;
			e = dalle(x, ti, tj, &d);
			if (e != MH_RST_OK)
				return e;
		}
	}
	if (r < 0 || r >= mh_rst_geo_de(d)->lignes)
		return MH_RST_E_HORS;
	return mh_rst_valeur(d, r, col, v);
}

/* Valeur interpolée en x sur la ligne de nœuds `r` de la dalle (ti, tj) (r peut sortir de la dalle :
 * dalle voisine au nord ou au sud). *neg : un nœud négatif. */
static mh_rst_etat ligne(const mh_rel_ctx *x, int64_t ti, int64_t tj, int64_t r, double px, double *v, bool *neg,
			 bool *hb)
{
	mh_rst *d;
	mh_rst_etat e = dalle(x, ti, tj, &d);
	for (int k = 0; e == MH_RST_OK && k < 2 && (r < 0 || r >= mh_rst_geo_de(d)->lignes); k++) {
		if (r < 0) {
			ti++;
			e = dalle(x, ti, tj, &d);
			if (e == MH_RST_OK)
				r += mh_rst_geo_de(d)->lignes;
		} else {
			r -= mh_rst_geo_de(d)->lignes;
			ti--;
			e = dalle(x, ti, tj, &d);
		}
	}
	if (e != MH_RST_OK)
		return e;
	const mh_rst_geo *g = mh_rst_geo_de(d);
	if (r < 0 || r >= g->lignes)
		return MH_RST_E_HORS;
	double fx = (px - g->x0) / g->dx;
	if (!isfinite(fx) || fx < -2.0 || fx > (double)g->colonnes + 1.0)
		return MH_RST_E_HORS;
	int64_t c0 = (int64_t)floor(fx);
	double ax = fx - (double)c0, a, b;
	e = noeud(x, ti, tj, r, c0, &a);
	if (e == MH_RST_OK)
		e = noeud(x, ti, tj, r, c0 + 1, &b);
	if (e != MH_RST_OK)
		return e;
	for (int i = 0; i < 2; i++) {
		double q = i ? b : a;
		if (q < (double)MH_SRTM_MIN || q > (double)MH_SRTM_MAX) {
			*hb = true;
			return MH_RST_E_VIDE;
		}
		if (q < 0.0)
			*neg = true;
	}
	*v = (1.0 - ax) * a + ax * b;
	return MH_RST_OK;
}

static mh_rel_etat de_rst(mh_rst_etat e)
{
	switch (e) {
	case MH_RST_OK:
		return MH_REL_OK;
	case MH_RST_E_ABSENT:
	case MH_RST_E_HORS:
		return MH_REL_E_ABSENTE;
	case MH_RST_E_VIDE:
		return MH_REL_E_VIDE;
	default:
		return MH_REL_E_ILLISIBLE;
	}
}

/* Mosaïque d'une source : point (px, py) dans le repère de la source, dalle de départ (ti, tj). */
static mh_rel_etat mosaique(const mh_rel_ctx *x, int64_t ti, int64_t tj, double px, double py, double *h, bool *neg,
			    double *pas)
{
	mh_rst *d;
	mh_rst_etat e = dalle(x, ti, tj, &d);
	if (e != MH_RST_OK)
		return de_rst(e);
	const mh_rst_geo *g = mh_rst_geo_de(d);
	double fy = (g->y0 - py) / g->dy;
	if (!isfinite(fy) || fy < -2.0 || fy > (double)g->lignes + 1.0)
		return MH_REL_E_ABSENTE;
	*pas = g->dy;
	int64_t r0 = (int64_t)floor(fy);
	double ay = fy - (double)r0, a, b;
	bool n = false, hb = false;
	e = ligne(x, ti, tj, r0, px, &a, &n, &hb);
	if (e == MH_RST_OK)
		e = ligne(x, ti, tj, r0 + 1, px, &b, &n, &hb);
	if (hb)
		return MH_REL_E_HORS_BORNES;
	if (e != MH_RST_OK)
		return de_rst(e);
	*h = (1.0 - ay) * a + ay * b;
	*neg = n;
	return isfinite(*h) ? MH_REL_OK : MH_REL_E_VIDE;
}

/* Corse : dalles IGN en NGF-IGN78 (à l'est de 8,5° E ou au sud de 42° N, dans l'emprise de RAC23). */
static bool corse(double lat, double lon)
{
	return lat >= 41.2 && lat <= 43.25 && lon >= 8.383333 && lon <= 9.75 && (lon > 8.5 || lat < 42.0);
}

static mh_rel_etat une_source(mh_rel_cache *c, mh_rel_source s, double lat, double lon, bool mer, int64_t t,
			      mh_rel_sol *out)
{
	if (!c->a_dossier[s])
		return MH_REL_E_DOSSIER;
	double h = 0.0, pas = 0.0;
	bool neg = false;
	mh_rel_etat e;
	if (s == MH_REL_SRTM) {
		int cote = 0;
		mh_srtm_etat se = mh_srtm_sol(&c->srtm, lat, lon, mer, t, &h, &cote, &neg);
		switch (se) {
		case MH_SRTM_OK:
			e = MH_REL_OK;
			break;
		case MH_SRTM_E_POSITION:
			e = MH_REL_E_POSITION;
			break;
		case MH_SRTM_E_DOSSIER:
			e = MH_REL_E_DOSSIER;
			break;
		case MH_SRTM_E_ABSENTE:
			e = MH_REL_E_ABSENTE;
			break;
		case MH_SRTM_E_VIDE:
			e = MH_REL_E_VIDE;
			break;
		case MH_SRTM_E_HORS_BORNES:
			e = MH_REL_E_HORS_BORNES;
			break;
		default:
			e = MH_REL_E_ILLISIBLE;
			break;
		}
		pas = cote == MH_SRTM_N1 ? 30.0 : 90.0;
		out->datum = MH_ALT_EGM96;
	} else if (s == MH_REL_IGN) {
		double px, py;
		if (!mh_lambert93(lat, lon, &px, &py))
			return MH_REL_E_POSITION;
		index_a_jour(c, t);
		if (c->nign == 0)
			return MH_REL_E_ABSENTE;
		/* Pas le plus fin d'abord : 1 m, puis 5 m, puis 25 m. */
		e = MH_REL_E_ABSENTE;
		for (size_t i = 0; i < c->nign && e == MH_REL_E_ABSENTE;) {
			double p = c->ign[i].pas;
			const mh_rel_dalle *d0 = &c->ign[i];
			mh_rel_ctx x = {.c = c, .src = s, .pas = p, .t = t};
			/* Taille des dalles de ce pas : celle de la première (les autres tailles sont écartées
			 * à la lecture de l'index). */
			double w = (double)d0->nc * p, hh = (double)d0->nr * p;
			int64_t tj = (int64_t)floor(px / w), ti = (int64_t)floor(py / hh);
			if (trouver(c, p, ti, tj))
				e = mosaique(&x, ti, tj, px, py, &h, &neg, &pas);
			while (i < c->nign && c->ign[i].pas == p)
				i++;
		}
		out->datum = corse(lat, lon) ? MH_ALT_NGF_IGN78 : MH_ALT_NGF_IGN69;
	} else {
		if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat >= 90.0 || lon < -180.0 || lon >= 180.0)
			return MH_REL_E_POSITION;
		mh_rel_ctx x = {.c = c, .src = s, .pas = 0.0, .t = t};
		e = mosaique(&x, (int64_t)floor(lat), (int64_t)floor(lon), lon, lat, &h, &neg, &pas);
		pas *= 111320.0;
		out->datum = MH_ALT_EGM2008;
	}
	if (e != MH_REL_OK)
		return e;
	out->h = h;
	out->source = s;
	out->negatif = neg;
	out->pas_m = pas;
	return MH_REL_OK;
}

/* Gravité d'un échec, pour la raison rendue quand aucune source n'a de chiffre. */
static int gravite(mh_rel_etat e)
{
	switch (e) {
	case MH_REL_E_ILLISIBLE:
		return 5;
	case MH_REL_E_HORS_BORNES:
		return 4;
	case MH_REL_E_VIDE:
		return 3;
	case MH_REL_E_ABSENTE:
		return 2;
	case MH_REL_E_POSITION:
		return 1;
	default:
		return 0;
	}
}

mh_rel_etat mh_rel_altitude(mh_rel_cache *c, mh_rel_source choix, double lat, double lon, bool mer,
			    int64_t maintenant_s, mh_rel_sol *out)
{
	if (!isfinite(lat) || !isfinite(lon) || lat < -90.0 || lat >= 90.0 || lon < -180.0 || lon > 180.0)
		return MH_REL_E_POSITION;
	if (choix != MH_REL_AUTO)
		return choix > MH_REL_AUTO && choix < MH_REL_N ? une_source(c, choix, lat, lon, mer, maintenant_s, out)
							     : MH_REL_E_DOSSIER;
	mh_rel_etat pire = MH_REL_E_DOSSIER;
	for (int s = MH_REL_IGN; s < MH_REL_N; s++) {
		mh_rel_etat e = une_source(c, (mh_rel_source)s, lat, lon, mer, maintenant_s, out);
		if (e == MH_REL_OK)
			return e;
		if (gravite(e) > gravite(pire))
			pire = e;
	}
	return pire;
}

long mh_rel_compter(mh_rel_cache *c, mh_rel_source s, int64_t maintenant_s)
{
	if (s <= MH_REL_AUTO || s >= MH_REL_N || !c->a_dossier[s])
		return -1;
	if (s == MH_REL_SRTM)
		return mh_srtm_compter(c->dossier[s]);
	if (s == MH_REL_IGN) {
		int dfd = open(c->dossier[s], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd < 0)
			return -1;
		close(dfd);
		index_a_jour(c, maintenant_s);
		return (long)c->nign;
	}
	int dfd = open(c->dossier[s], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd < 0)
		return -1;
	DIR *d = fdopendir(dfd);
	if (!d) {
		close(dfd);
		return -1;
	}
	const char *pref = s == MH_REL_GLO30 ? "Copernicus_DSM_COG_10_" : "Copernicus_DSM_COG_30_";
	char modele[64];
	size_t lm = mh_rel_nom_glo(10, 45, 6, modele, sizeof modele) ? strlen(modele) : 0;
	long n = 0, vus = 0;
	const struct dirent *de;
	while (vus++ < MH_REL_IGN_MAX && (de = readdir(d)) != nullptr) {
		size_t l = strlen(de->d_name);
		struct stat st;
		if (l == lm && !strncmp(de->d_name, pref, 22) && !strcmp(de->d_name + l - 8, "_DEM.tif") &&
		    fstatat(dfd, de->d_name, &st, 0) == 0 && S_ISREG(st.st_mode))
			n++;
	}
	closedir(d);
	return n;
}
