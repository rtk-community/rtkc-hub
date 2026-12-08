/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement des bases : cœur pur (voir mouvement.h et docs/hub-c/mouvement-bases-protocole.md).
 */
#include "mouvement.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"

#define JOURS_AN 365.25
#define PI_ 3.14159265358979323846

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

/* Médiane de v[0..n) (n ≥ 1) ; v est trié sur place. */
static double mediane(double *v, size_t n)
{
	qsort(v, n, sizeof *v, cmp_double);
	return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Vecteurs unitaires Est et Nord au point (lat, lon) en degrés. */
static void repere(double lat, double lon, double e[3], double nn[3])
{
	double la = lat * PI_ / 180.0, lo = lon * PI_ / 180.0;
	e[0] = -sin(lo);
	e[1] = cos(lo);
	e[2] = 0.0;
	nn[0] = -sin(la) * cos(lo);
	nn[1] = -sin(la) * sin(lo);
	nn[2] = cos(la);
}

static double scal(const double a[3], const double b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

static bool point_valide(const mh_mv_point *p)
{
	if (!isfinite(p->jour) || !isfinite(p->x) || !isfinite(p->y) || !isfinite(p->z))
		return false;
	if (fabs(p->jour) > 1e8)
		return false;
	double r = sqrt(p->x * p->x + p->y * p->y + p->z * p->z);
	return r >= 6.3e6 && r <= 6.4e6;
}

/* Moindres carrés y = a + b·t sur les points gardés. Rend faux si moins de 3 points ou dates égales
 * (*egales vrai dans ce dernier cas). */
static bool droite(const double *t, const double *y, const bool *garde, size_t n, double *a, double *b, double *sxx,
		   size_t *m, bool *egales)
{
	double st = 0, sy = 0;
	size_t k = 0;
	for (size_t i = 0; i < n; i++)
		if (garde[i]) {
			st += t[i];
			sy += y[i];
			k++;
		}
	*m = k;
	*egales = false;
	if (k == 0)
		return false;
	double tm = st / (double)k, ym = sy / (double)k, sx = 0, sxy = 0;
	for (size_t i = 0; i < n; i++)
		if (garde[i]) {
			sx += (t[i] - tm) * (t[i] - tm);
			sxy += (t[i] - tm) * (y[i] - ym);
		}
	if (!(sx > 0)) {
		*egales = true;
		return false;
	}
	if (k < 3)
		return false;
	*b = sxy / sx;
	*a = ym - *b * tm;
	*sxx = sx;
	return true;
}

int mh_mv_estimer(const mh_mv_point *p, size_t n, mh_mv_vitesse *out)
{
	memset(out, 0, sizeof *out);
	out->raison = "aucune_position";
	size_t m = 0;
	for (size_t i = 0; i < n; i++)
		m += point_valide(&p[i]);
	if (m == 0)
		return 0;
	/* t, E, N, garde, tampon de médiane */
	double *t = malloc(m * sizeof *t), *e = malloc(m * sizeof *e), *nn = malloc(m * sizeof *nn);
	double *w = malloc(m * sizeof *w), *jr = malloc(m * sizeof *jr);
	bool *garde = malloc(m * sizeof *garde);
	int rc = -1;
	if (!t || !e || !nn || !w || !jr || !garde)
		goto fin;
	/* position médiane */
	double c[3];
	for (int k = 0; k < 3; k++) {
		size_t j = 0;
		for (size_t i = 0; i < n; i++)
			if (point_valide(&p[i]))
				w[j++] = k == 0 ? p[i].x : k == 1 ? p[i].y : p[i].z;
		c[k] = mediane(w, m);
	}
	memcpy(out->pos, c, sizeof c);
	gc_llh l = gc_ecef_to_llh((gc_ecef){c[0], c[1], c[2]});
	out->lat = l.lat;
	out->lon = l.lon;
	double ue[3], un[3];
	repere(l.lat, l.lon, ue, un);
	size_t j = 0;
	for (size_t i = 0; i < n; i++) {
		if (!point_valide(&p[i]))
			continue;
		double d[3] = {p[i].x - c[0], p[i].y - c[1], p[i].z - c[2]};
		t[j] = p[i].jour / JOURS_AN;
		jr[j] = p[i].jour;
		e[j] = scal(ue, d) * 1000.0;
		nn[j] = scal(un, d) * 1000.0;
		garde[j] = true;
		j++;
	}
	double ae = 0, be = 0, an = 0, bn = 0, sxx = 0;
	size_t k = 0;
	bool egales = false;
	for (int it = 0;; it++) {
		size_t k2;
		bool eg2;
		if (!droite(t, e, garde, m, &ae, &be, &sxx, &k, &egales) ||
		    !droite(t, nn, garde, m, &an, &bn, &sxx, &k2, &eg2)) {
			out->raison = egales ? "dates_egales" : "trop_peu_de_jours";
			out->jours = (int)k;
			rc = 0;
			goto fin;
		}
		if (it >= MH_MV_ITER_MAX)
			break;
		/* seuils de rejet, composante par composante */
		double seuil[2];
		for (int q = 0; q < 2; q++) {
			const double *y = q == 0 ? e : nn;
			double a = q == 0 ? ae : an, b = q == 0 ? be : bn;
			size_t h = 0;
			for (size_t i = 0; i < m; i++)
				if (garde[i])
					w[h++] = y[i] - (a + b * t[i]);
			double med = mediane(w, h);
			for (size_t i = 0; i < h; i++)
				w[i] = fabs(w[i] - med);
			double mad = mediane(w, h);
			if (mad < MH_MV_MAD_PLANCHER_MM)
				mad = MH_MV_MAD_PLANCHER_MM;
			seuil[q] = MH_MV_MAD_K * 1.4826 * mad;
		}
		bool change = false;
		for (size_t i = 0; i < m; i++) {
			if (!garde[i])
				continue;
			if (fabs(e[i] - (ae + be * t[i])) > seuil[0] || fabs(nn[i] - (an + bn * t[i])) > seuil[1]) {
				garde[i] = false;
				out->ecartes++;
				change = true;
			}
		}
		if (!change)
			break;
	}
	double re = 0, rn = 0, tmin = INFINITY, tmax = -INFINITY;
	for (size_t i = 0; i < m; i++)
		if (garde[i]) {
			double a = e[i] - (ae + be * t[i]), b = nn[i] - (an + bn * t[i]);
			re += a * a;
			rn += b * b;
			/* Durée en jours tirée des jours eux-mêmes, pas des années : (b − a) / 365,25 × 365,25
			 * peut donner 119,999… pour 120 jours et faire tomber une base sous le seuil. */
			if (jr[i] < tmin)
				tmin = jr[i];
			if (jr[i] > tmax)
				tmax = jr[i];
		}
	out->estimee = true;
	out->ve = be;
	out->vn = bn;
	out->sig_e = sqrt(re / (double)(k - 2)) / sqrt(sxx);
	out->sig_n = sqrt(rn / (double)(k - 2)) / sqrt(sxx);
	out->jours = (int)k;
	out->premier = tmin;
	out->dernier = tmax;
	out->duree_j = tmax - tmin;
	for (int q = 0; q < 3; q++)
		out->v_ecef[q] = be * ue[q] + bn * un[q];
	out->raison = out->duree_j < MH_MV_DUREE_MIN_J ? "historique_court"
		      : out->jours < MH_MV_JOURS_MIN   ? "trop_peu_de_jours"
						       : nullptr;
	rc = 0;
fin:
	free(t);
	free(e);
	free(nn);
	free(w);
	free(jr);
	free(garde);
	return rc;
}

bool mh_mv_mesurable(const mh_mv_vitesse *v)
{
	return v->estimee && !v->raison && v->duree_j >= MH_MV_DUREE_MIN_J && v->jours >= MH_MV_JOURS_MIN;
}

double mh_mv_biais_saison(double t_ans, double a_mm)
{
	const double w = 2.0 * PI_;
	if (!isfinite(t_ans) || !isfinite(a_mm))
		return NAN;
	if (t_ans < 1e-3)
		return fabs(a_mm) * w / sqrt(2.0);
	double h = t_ans / 2.0;
	double i = 2.0 * fabs(sin(w * h) / (w * w) - h * cos(w * h) / w);
	return fabs(a_mm) * 12.0 / (t_ans * t_ans * t_ans) * i / sqrt(2.0);
}

/* ITRF2014-PMM, Altamimi et al. (2017), GJI 209(3), 1906–1912, table 1 : pôles d'Euler (mas/an). */
const char *const mh_mv_plaques[MH_MV_PLAQUES] = {"ANTA", "ARAB", "AUST", "EURA", "INDI", "NAZC",
						  "NOAM", "NUBI", "PCFC", "SOAM", "SOMA"};
static const double POLES[MH_MV_PLAQUES][3] = {
    {-0.248, -0.324, 0.675}, {1.154, -0.136, 1.444}, {1.510, 1.182, 1.215},  {-0.085, -0.531, 0.770},
    {1.154, -0.005, 1.454},  {-0.333, -1.544, 1.623}, {0.024, -0.694, -0.063}, {0.099, -0.614, 0.733},
    {-0.409, 1.047, -2.169}, {-0.270, -0.301, -0.140}, {-0.121, -0.794, 0.884}};
/* Pas de biais de vitesse de l'origine (ORB) : le modèle adopté n'en a pas (« we opted for a
 * model without ORB », même article ; protocole, amendement du 16/12/2026). */

enum { ANTA, ARAB, AUST, EURA, INDI, NAZC, NOAM, NUBI, PCFC, SOAM, SOMA };

/* Pays à l'intérieur stable d'une plaque, limités à une boîte (lat, lon) pour écarter les terres
 * lointaines d'un même pays (Guyane, Canaries, Açores…). Un pays absent : pas de plaque. */
static const struct {
	char iso[4];
	int plaque;
	double lat0, lat1, lon0, lon1;
} PAYS[] = {
    /* Eurasie (Europe de l'Ouest, du Nord et centrale ; sans l'Italie, les Balkans, la Grèce, la
     * Turquie, l'Islande ni la Russie, traversée par des limites) */
    {"FRA", EURA, 41, 52, -6, 10},  {"DEU", EURA, 47, 56, 5, 16},   {"BEL", EURA, 49, 52, 2, 7},
    {"NLD", EURA, 50, 54, 3, 8},    {"LUX", EURA, 49, 51, 5, 7},    {"CHE", EURA, 45, 48, 5, 11},
    {"AUT", EURA, 46, 49, 9, 18},   {"GBR", EURA, 49, 61, -9, 2},   {"IRL", EURA, 51, 56, -11, -5},
    {"DNK", EURA, 54, 58, 7, 16},   {"NOR", EURA, 57, 72, 4, 32},   {"SWE", EURA, 55, 70, 10, 25},
    {"FIN", EURA, 59, 71, 19, 32},  {"POL", EURA, 49, 55, 14, 25},  {"CZE", EURA, 48, 52, 12, 19},
    {"SVK", EURA, 47, 50, 16, 23},  {"HUN", EURA, 45, 49, 16, 23},  {"LTU", EURA, 53, 57, 20, 27},
    {"LVA", EURA, 55, 58, 20, 29},  {"EST", EURA, 57, 60, 21, 29},  {"BLR", EURA, 51, 57, 23, 33},
    {"UKR", EURA, 44, 53, 22, 41},  {"MDA", EURA, 45, 49, 26, 31},  {"ESP", EURA, 36, 44, -10, 4},
    {"PRT", EURA, 36, 43, -10, -6}, {"AND", EURA, 42, 43, 1, 2},    {"MCO", EURA, 43, 44, 7, 8},
    {"LIE", EURA, 47, 48, 9, 10},   {"KAZ", EURA, 40, 56, 46, 88},
    /* Amérique du Nord (sans les États-Unis ni le Mexique, traversés par des limites) */
    {"CAN", NOAM, 41, 84, -142, -52}, {"GRL", NOAM, 59, 84, -74, -11},
    /* Amérique du Sud (sans les pays andins) */
    {"BRA", SOAM, -34, 6, -74, -34}, {"URY", SOAM, -35, -30, -59, -53}, {"PRY", SOAM, -28, -19, -63, -54},
    {"GUY", SOAM, 1, 9, -62, -56},   {"SUR", SOAM, 1, 7, -59, -53},
    /* Nubie (sans le Maghreb ni les pays du rift est-africain) */
    {"ZAF", NUBI, -35, -22, 16, 33}, {"NAM", NUBI, -29, -16, 11, 26}, {"BWA", NUBI, -27, -17, 19, 30},
    {"ZWE", NUBI, -23, -15, 25, 34}, {"AGO", NUBI, -19, -4, 11, 25},  {"NGA", NUBI, 4, 14, 2, 15},
    {"GHA", NUBI, 4, 12, -4, 2},     {"CIV", NUBI, 4, 11, -9, -2},    {"SEN", NUBI, 12, 17, -18, -11},
    {"MLI", NUBI, 10, 25, -13, 5},   {"NER", NUBI, 11, 24, 0, 16},    {"TCD", NUBI, 7, 24, 13, 24},
    {"CMR", NUBI, 1, 13, 8, 17},     {"GAB", NUBI, -4, 3, 8, 15},     {"COG", NUBI, -6, 4, 11, 19},
    {"MRT", NUBI, 14, 28, -18, -4},  {"BFA", NUBI, 9, 16, -6, 3},     {"GIN", NUBI, 7, 13, -16, -7},
    {"SLE", NUBI, 6, 10, -14, -10},  {"LBR", NUBI, 4, 9, -12, -7},    {"TGO", NUBI, 6, 12, -1, 2},
    {"BEN", NUBI, 6, 13, 0, 4},      {"LBY", NUBI, 19, 34, 9, 26},    {"EGY", NUBI, 22, 32, 24, 33},
    /* Inde, Arabie, Australie, Antarctique */
    {"IND", INDI, 7, 30, 68, 90},    {"LKA", INDI, 5, 10, 79, 82},    {"SAU", ARAB, 16, 33, 34, 56},
    {"ARE", ARAB, 22, 27, 51, 57},   {"OMN", ARAB, 16, 27, 51, 60},   {"YEM", ARAB, 12, 19, 42, 54},
    {"QAT", ARAB, 24, 27, 50, 52},   {"KWT", ARAB, 28, 31, 46, 49},   {"BHR", ARAB, 25, 27, 50, 51},
    {"AUS", AUST, -44, -10, 112, 154}, {"ATA", ANTA, -90, -60, -180, 180},
};

int mh_mv_plaque_pays(const char *iso3, double lat, double lon)
{
	if (!iso3 || !isfinite(lat) || !isfinite(lon))
		return -1;
	for (size_t i = 0; i < sizeof PAYS / sizeof PAYS[0]; i++)
		if (!strcmp(PAYS[i].iso, iso3))
			return lat >= PAYS[i].lat0 && lat <= PAYS[i].lat1 && lon >= PAYS[i].lon0 && lon <= PAYS[i].lon1
				   ? PAYS[i].plaque
				   : -1;
	return -1;
}

bool mh_mv_vitesse_plaque(int k, const double pos[3], double *ve, double *vn)
{
	if (k < 0 || k >= MH_MV_PLAQUES || !isfinite(pos[0]) || !isfinite(pos[1]) || !isfinite(pos[2]))
		return false;
	const double mas = PI_ / 180.0 / 3600.0 / 1000.0;
	double w[3] = {POLES[k][0] * mas, POLES[k][1] * mas, POLES[k][2] * mas};
	/* ω × X (m/an) → mm/an */
	double v[3] = {(w[1] * pos[2] - w[2] * pos[1]) * 1000.0, (w[2] * pos[0] - w[0] * pos[2]) * 1000.0,
		       (w[0] * pos[1] - w[1] * pos[0]) * 1000.0};
	gc_llh l = gc_ecef_to_llh((gc_ecef){pos[0], pos[1], pos[2]});
	double ue[3], un[3];
	repere(l.lat, l.lon, ue, un);
	*ve = scal(ue, v);
	*vn = scal(un, v);
	return true;
}

void mh_mv_comparer(const mh_mv_vitesse *v, double ref_e, double ref_n, double sr_e, double sr_n, double a_mm,
		    mh_mv_verdict *out)
{
	memset(out, 0, sizeof *out);
	double b = mh_mv_biais_saison(v->duree_j / JOURS_AN, a_mm);
	double se2 = pow(MH_MV_K_BRUIT * v->sig_e, 2) + b * b + sr_e * sr_e;
	double sn2 = pow(MH_MV_K_BRUIT * v->sig_n, 2) + b * b + sr_n * sr_n;
	out->ref_e = ref_e;
	out->ref_n = ref_n;
	out->de = v->ve - ref_e;
	out->dn = v->vn - ref_n;
	out->ecart = hypot(out->de, out->dn);
	out->sigma = sqrt((se2 + sn2) / 2.0);
	if (!isfinite(out->ecart) || !isfinite(out->sigma)) {
		out->etat = MH_MV_NON_MESURE;
		out->raison = "imprecis";
	} else if (out->ecart > MH_MV_SEUIL_SIGMA * out->sigma && out->ecart > MH_MV_SEUIL_MM_AN)
		out->etat = MH_MV_AUTREMENT;
	else if (out->sigma > MH_MV_SIGMA_MAX) {
		out->etat = MH_MV_NON_MESURE;
		out->raison = "imprecis";
	} else
		out->etat = MH_MV_COMME;
}

static bool voisine_possible(const mh_mv_base *b)
{
	return !b->mobile && mh_mv_mesurable(&b->v) && MH_MV_K_BRUIT * b->v.sig_e <= MH_MV_VOISINE_SIGMA_MAX &&
	       MH_MV_K_BRUIT * b->v.sig_n <= MH_MV_VOISINE_SIGMA_MAX;
}

int mh_mv_evaluer(mh_mv_base *b, size_t n)
{
	double *ve = malloc((n ? n : 1) * sizeof *ve), *vn = malloc((n ? n : 1) * sizeof *vn);
	if (!ve || !vn) {
		free(ve);
		free(vn);
		return -1;
	}
	for (size_t i = 0; i < n; i++) {
		mh_mv_base *x = &b[i];
		x->etat = MH_MV_NON_MESURE;
		x->comparaison = nullptr;
		x->voisines = 0;
		x->a_plaque = false;
		memset(&x->principal, 0, sizeof x->principal);
		memset(&x->plaque_v, 0, sizeof x->plaque_v);
		if (x->mobile) {
			x->raison = "mobile";
			continue;
		}
		if (!mh_mv_mesurable(&x->v)) {
			x->raison = x->v.raison ? x->v.raison : "aucune_position";
			continue;
		}
		double ue[3], un[3], s2 = 0;
		repere(x->v.lat, x->v.lon, ue, un);
		size_t nv = 0;
		for (size_t j = 0; j < n; j++) {
			if (j == i || !voisine_possible(&b[j]))
				continue;
			const double *p = x->v.pos, *q = b[j].v.pos;
			double d = sqrt((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) +
					(p[2] - q[2]) * (p[2] - q[2]));
			if (!(d <= MH_MV_VOISINES_KM * 1000.0))
				continue;
			ve[nv] = scal(ue, b[j].v.v_ecef);
			vn[nv] = scal(un, b[j].v.v_ecef);
			s2 += 0.5 * (pow(MH_MV_K_BRUIT * b[j].v.sig_e, 2) + pow(MH_MV_K_BRUIT * b[j].v.sig_n, 2));
			nv++;
		}
		x->voisines = (int)nv;
		double pe, pn;
		if (x->plaque >= 0 && mh_mv_vitesse_plaque(x->plaque, x->v.pos, &pe, &pn)) {
			mh_mv_comparer(&x->v, pe, pn, MH_MV_SIGMA_MODELE, MH_MV_SIGMA_MODELE, MH_MV_A_PLAQUE_MM,
				       &x->plaque_v);
			x->a_plaque = true;
		}
		if (nv >= MH_MV_VOISINES_MIN) {
			double sr = 1.2533 * sqrt(s2 / (double)nv) / sqrt((double)nv);
			mh_mv_comparer(&x->v, mediane(ve, nv), mediane(vn, nv), sr, sr, MH_MV_A_VOISINES_MM, &x->principal);
			x->comparaison = "voisines";
		} else if (x->a_plaque) {
			x->principal = x->plaque_v;
			x->comparaison = "plaque";
		} else {
			x->raison = "sans_reference";
			continue;
		}
		x->etat = x->principal.etat;
		x->raison = x->principal.raison;
	}
	free(ve);
	free(vn);
	return 0;
}

const char *mh_mv_etat_texte(mh_mv_etat e)
{
	return e == MH_MV_COMME ? "comme" : e == MH_MV_AUTREMENT ? "autrement" : "non_mesure";
}
