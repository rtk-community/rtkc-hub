/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Variation du centre de phase des antennes de satellite dans le calcul PPP (propre au C ; le Rust ne
 * l'applique pas). Conventions : ANTEX 1.4, § 3 (files.igs.org/pub/data/format/antex14.txt).
 *
 * Le simulateur du moteur ignore les antennes de satellite. L'essai les ajoute lui-même, avec ses propres
 * formules : le SP3 donne le centre de masse, les mesures partent du centre de phase, et chaque distance
 * reçoit la variation. Le calcul doit retrouver la position vraie avec la bonne table.
 *
 * TEST_ATX=<igs20.atx> : mesure en plus l'effet des vraies tables sur la constellation simulée.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_sim.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* Interpolation linéaire de la table au pas de 0,5° et arrondi de ses valeurs (mm). */
#define TOL 0.07
#define DEG (180.0 / 3.14159265358979323846)

/* ------------------------------------------------------------------ table d'antennes de l'essai */

typedef struct {
	bool pco, pcv;	  /* décalage fixe, variation */
	bool l2;	  /* la table a la deuxième fréquence */
	bool perimee;	  /* entrée d'avant, très différente, à ne pas prendre */
	double seconde_z; /* décalage vertical de la deuxième fréquence (mm) */
	int abime;	  /* ce satellite porte `valeur` dans sa table, à la deuxième fréquence */
	const char *valeur; /* sur 8 caractères au plus ; nullptr : ligne de variation absente */
	bool abime_pco;	  /* dans le décalage, et non dans la variation */
} table;

/* Décalages (mm), et variation (mm) selon le nadir et l'azimut (degrés) : valeurs inventées, de la taille
 * de celles des satellites GPS. */
static const double PCO1[3] = {250.0, -40.0, 1500.0}, PCO2[3] = {230.0, -30.0, 1100.0};
static double motif(int prn, double nadir, double azi)
{
	double v = 12.0 * cos(nadir / 8.5 * 3.14159265358979323846) + 0.04 * nadir * nadir;
	return prn % 3 == 0 ? v + 0.2 * nadir * sin((azi + 20.0) / DEG) : v;
}

static void ligne(char **p, const char *fin, const char *txt, const char *label)
{
	*p += snprintf(*p, (size_t)(fin - *p), "%-60s%s\n", txt, label);
}

static void frequence(char **p, const char *fin, char sys, int band, const double pco[3], int prn, bool pcv, double k,
		      const table *abime)
{
	char t[80];
	snprintf(t, sizeof t, "   %c%02d", sys, band);
	ligne(p, fin, t, "START OF FREQUENCY");
	int n = snprintf(t, sizeof t, "%10.2f%10.2f", pco[0], pco[1]);
	if (abime && abime->abime_pco)
		snprintf(t + n, sizeof t - (size_t)n, "%10s", abime->valeur);
	else
		snprintf(t + n, sizeof t - (size_t)n, "%10.2f", pco[2]);
	ligne(p, fin, t, "NORTH / EAST / UP");
	bool azimut = prn % 3 == 0;
	bool sans_ligne = abime && !abime->valeur;
	for (int a = sans_ligne ? 73 : -1; a <= (azimut ? 72 : -1); a++) {
		if (a < 0)
			*p += snprintf(*p, (size_t)(fin - *p), "   NOAZI");
		else
			*p += snprintf(*p, (size_t)(fin - *p), "%8.1f", 5.0 * a);
		for (int z = 0; z <= 34; z++) {
			/* La ligne sans azimut d'un motif qui en dépend est volontairement fausse. */
			double v = a < 0 && azimut ? 99.0 : motif(prn, 0.5 * z, 5.0 * a);
			if (abime && !abime->abime_pco && a == -1 && z == 20)
				*p += snprintf(*p, (size_t)(fin - *p), "%8s", abime->valeur);
			else
				*p += snprintf(*p, (size_t)(fin - *p), "%8.2f", pcv ? k * v : 0.0);
		}
		*p += snprintf(*p, (size_t)(fin - *p), "\n");
	}
	snprintf(t, sizeof t, "   %c%02d", sys, band);
	ligne(p, fin, t, "END OF FREQUENCY");
}

static void antenne(char **p, const char *fin, char sys, int prn, const table *o, const char *de, const char *a, double k)
{
	char t[80];
	const double zero[3] = {0};
	ligne(p, fin, "", "START OF ANTENNA");
	snprintf(t, sizeof t, "BLOC D'ESSAI        %c%02d", sys, prn);
	ligne(p, fin, t, "TYPE / SERIAL NO");
	ligne(p, fin, prn % 3 == 0 ? "     5.0" : "     0.0", "DAZI");
	ligne(p, fin, "     0.0  17.0   0.5", "ZEN1 / ZEN2 / DZEN");
	if (de)
		ligne(p, fin, de, "VALID FROM");
	if (a)
		ligne(p, fin, a, "VALID UNTIL");
	double p2[3] = {PCO2[0], PCO2[1], o->seconde_z != 0.0 ? o->seconde_z : PCO2[2]};
	frequence(p, fin, sys, 1, o->pco ? PCO1 : zero, prn, o->pcv, k, nullptr);
	if (o->l2)
		frequence(p, fin, sys, sys == 'G' ? 2 : 5, o->pco ? p2 : zero, prn, o->pcv, k, prn == o->abime ? o : nullptr);
	ligne(p, fin, "", "END OF ANTENNA");
}

static bool table_lire(const table *o, ge_antex *atx)
{
	size_t cap = (size_t)8 << 20;
	char *t = malloc(cap), *p = t;
	if (!t)
		return false;
	const char *fin = t + cap;
	ligne(&p, fin, "     1.4            M", "ANTEX VERSION / SYST");
	ligne(&p, fin, "", "END OF HEADER");
	for (int s = 0; s < 2; s++)
		for (int prn = 1; prn <= (s ? 36 : 32); prn++) {
			if (o->perimee)
				antenne(&p, fin, "GE"[s], prn, o, "  2020     1     1     0     0    0.0000000",
					"  2026    11     9    23    59   59.9999999", -1.5);
			antenne(&p, fin, "GE"[s], prn, o, o->perimee ? "  2026    11    10     0     0    0.0000000" : nullptr,
				nullptr, 1.0);
		}
	bool ok = ge_parse_antex(t, (size_t)(p - t), atx) == GC_OK;
	free(t);
	return ok;
}

/* ------------------------------------------------------------------ géométrie de l'essai */

static void croix(const double a[3], const double b[3], double o[3])
{
	o[0] = a[1] * b[2] - a[2] * b[1];
	o[1] = a[2] * b[0] - a[0] * b[2];
	o[2] = a[0] * b[1] - a[1] * b[0];
}
static double prod(const double a[3], const double b[3])
{
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
static void unite(double a[3])
{
	double n = sqrt(prod(a, a));
	for (int k = 0; k < 3; k++)
		a[k] /= n;
}

/* Axes du satellite (§ 3 d'ANTEX) : z vers le centre de la Terre, y = z × (direction du Soleil), x = y × z. */
static void axes(const double sat[3], ge_epoch t, double x[3], double y[3], double z[3])
{
	double sun[3], s[3];
	ge_sun_moon_ecef(t, sun, nullptr);
	for (int k = 0; k < 3; k++) {
		z[k] = -sat[k];
		s[k] = sun[k] - sat[k];
	}
	unite(z);
	croix(z, s, y);
	unite(y);
	croix(y, z, x);
}

/* Nadir par le sinus (triangle Terre, satellite, récepteur) et azimut de y vers x, en degrés. */
static void angles(const double sat[3], const double rcv[3], ge_epoch t, double *nadir, double *azi)
{
	double x[3], y[3], z[3], d[3], n[3];
	axes(sat, t, x, y, z);
	for (int k = 0; k < 3; k++)
		d[k] = rcv[k] - sat[k];
	unite(d);
	croix(z, d, n);
	*nadir = asin(sqrt(prod(n, n))) * DEG;
	*azi = atan2(prod(x, d), prod(y, d)) * DEG;
}

/* ------------------------------------------------------------------ monde simulé */

typedef struct {
	ge_sim_world w;
	ge_epoch_obs *eps;
	size_t n;
	ge_sp3 cdm, cdp; /* SP3 au centre de masse, et au centre de phase */
	ge_clock_file clk;
	double vrai[3];
} monde;

static bool produits(monde *m)
{
	enum { PAS = 300, MAX_EP = 200, MAX_SAT = 80 };
	size_t total = 0, ne = 0;
	gc_sat sats[MAX_SAT];
	size_t ns = ge_nav_store_sats(&m->w.nav, sats, MAX_SAT, &total);
	ge_sp3_epoch *a = calloc(MAX_EP, sizeof *a), *b = calloc(MAX_EP, sizeof *b);
	ge_clk_epoch *c = calloc(MAX_EP, sizeof *c);
	ge_sp3_sat_value *va = calloc((size_t)MAX_EP * MAX_SAT, sizeof *va), *vb = calloc((size_t)MAX_EP * MAX_SAT, sizeof *vb);
	ge_clk_sat_value *vc = calloc((size_t)MAX_EP * MAX_SAT, sizeof *vc);
	bool ok = a && b && c && va && vb && vc && ns == total;
	for (double s = -3600.0; ok && s <= m->w.cfg.duration_s + 3600.0 && ne < MAX_EP; s += PAS, ne++) {
		ge_epoch t = ge_epoch_add_secs(m->w.cfg.start, s);
		size_t k = ne * MAX_SAT, n = 0;
		for (size_t i = 0; i < ns; i++) {
			ge_sat_state st;
			if (ge_sim_truth_state(&m->w, sats[i], t, &st) != GC_OK)
				continue;
			double x[3], y[3], z[3];
			axes(st.pos, t, x, y, z);
			va[k + n] = vb[k + n] = (ge_sp3_sat_value){.sat = sats[i]};
			for (int q = 0; q < 3; q++) {
				vb[k + n].pos[q] = st.pos[q];
				va[k + n].pos[q] = st.pos[q] - (PCO1[0] * x[q] + PCO1[1] * y[q] + PCO1[2] * z[q]) * 1e-3;
			}
			vc[k + n] = (ge_clk_sat_value){sats[i], st.clk + 2.0 * prod(st.pos, st.vel) / (GC_C * GC_C)};
			n++;
		}
		a[ne] = (ge_sp3_epoch){t, &va[k], n};
		b[ne] = (ge_sp3_epoch){t, &vb[k], n};
		c[ne] = (ge_clk_epoch){t, &vc[k], n};
	}
	ge_string s = {0}, e = {0};
	ok = ok && ge_write_sp3(a, ne, PAS, &s) == GC_OK && ge_parse_sp3(s.s, s.len, &m->cdm, &e) == GC_OK;
	ge_string_free(&s);
	ok = ok && ge_write_sp3(b, ne, PAS, &s) == GC_OK && ge_parse_sp3(s.s, s.len, &m->cdp, &e) == GC_OK;
	ge_string_free(&s);
	ok = ok && ge_write_clk(c, ne, &s) == GC_OK && ge_parse_clk(s.s, s.len, &m->clk) == GC_OK;
	ge_string_free(&s);
	ge_string_free(&e);
	free(a);
	free(b);
	free(c);
	free(va);
	free(vb);
	free(vc);
	return ok;
}

static bool monde_faire(monde *m, bool galileo, double duree, double bruit_code)
{
	memset(m, 0, sizeof *m);
	ge_sim_config c;
	ge_sim_config_default(&c);
	/* Un mardi : loin du changement de semaine, que ce simulateur passe mal. */
	c.start = ge_epoch_from_utc(2026, 11, 10, 6, 0, 0.0);
	c.duration_s = duree;
	c.interval_s = 60.0;
	c.n_systems = galileo ? 2 : 1;
	c.signals[0].n = 2;
	c.signals[1].n = 2;
	c.noise_code = bruit_code;
	c.noise_phase = 0.0005;
	c.sat_code_bias_m = c.sat_phase_bias_m = c.rcv_code_bias_m = c.rcv_phase_bias_m = 0.0;
	if (ge_sim_world_new(&m->w, &c) != GC_OK || ge_sim_generate(&m->w, &m->eps, nullptr, &m->n) != GC_OK)
		return false;
	ge_sim_truth_position(&m->w, c.start, m->vrai);
	return produits(m);
}

static void monde_vider(monde *m)
{
	for (size_t i = 0; i < m->n; i++)
		ge_epoch_obs_free(&m->eps[i]);
	free(m->eps);
	ge_sp3_free(&m->cdm);
	ge_sp3_free(&m->cdp);
	ge_clock_file_free(&m->clk);
	ge_sim_world_free(&m->w);
}

/* Ne garde que les mesures de code. */
static void code_seul(monde *m)
{
	for (size_t i = 0; i < m->n; i++)
		for (size_t s = 0; s < m->eps[i].n_sats; s++)
			for (size_t g = 0; g < m->eps[i].sats[s].n_signals; g++)
				m->eps[i].sats[s].signals[g].has_phase = false;
}

/* Ajoute aux mesures la variation (`pcv`) et l'écart de décalage de la deuxième fréquence (`pco`). */
static bool ajouter(monde *m, bool pco, bool pcv)
{
	for (size_t i = 0; i < m->n; i++)
		for (size_t s = 0; s < m->eps[i].n_sats; s++) {
			ge_sat_obs *so = &m->eps[i].sats[s];
			ge_sat_state st;
			ge_epoch t = ge_epoch_add_secs(m->eps[i].t, -0.075);
			if (ge_sim_truth_state(&m->w, so->sat, t, &st) != GC_OK)
				return false;
			double nadir, azi, x[3], y[3], z[3], e[3];
			angles(st.pos, m->vrai, t, &nadir, &azi);
			axes(st.pos, t, x, y, z);
			for (int k = 0; k < 3; k++)
				e[k] = st.pos[k] - m->vrai[k];
			unite(e);
			for (size_t g = 0; g < so->n_signals; g++) {
				ge_obs_signal *sg = &so->signals[g];
				double d = pcv ? motif(so->sat.prn, nadir, azi) : 0.0, f;
				if (pco && sg->sig.band != 1)
					for (int k = 0; k < 3; k++)
						d += e[k] * ((PCO2[0] - PCO1[0]) * x[k] + (PCO2[1] - PCO1[1]) * y[k] +
							     (PCO2[2] - PCO1[2]) * z[k]);
				if (gc_frequency(so->sat.sys, sg->sig.band, false, 0, &f) != GC_OK)
					return false;
				sg->code += d * 1e-3;
				sg->phase += d * 1e-3 * f / GC_C;
			}
		}
	return true;
}

/* Mesures éloignées du modèle : écartées par défaut. Toutes gardées, l'effet d'une table est linéaire. */
static bool tout_garder;

/* Position finale du PPP statique (ARP), et son écart au vrai en est, nord, haut (m). */
static bool calculer(const monde *m, const ge_sp3 *sp3, const ge_antex *atx, double pos[3], double enu[3])
{
	ge_ppp_config pc;
	ge_ppp_config_default(&pc);
	pc.mode.kind = GE_POS_STATIC;
	pc.elevation_mask_deg = 10.0;
	if (tout_garder)
		pc.outlier_sigma = 1e6;
	pc.n_systems = m->w.cfg.n_systems;
	pc.systems[0] = GC_GPS;
	pc.systems[1] = GC_GALILEO;
	ge_ppp ppp;
	if (ge_ppp_new(&ppp, &pc) != GC_OK)
		return false;
	ge_precise_provider pp = {.sp3 = sp3, .clk = &m->clk, .antex = atx, .n_points = 10};
	ge_sat_provider prov = ge_precise_provider_as(&pp);
	size_t n = 0;
	for (size_t i = 0; i < m->n; i++) {
		ge_ppp_solution s;
		ge_ppp_error err;
		if (ge_ppp_process(&ppp, &m->eps[i], &prov, &s, &err) != GC_OK)
			continue;
		memcpy(pos, s.pos, sizeof s.pos);
		ge_ppp_solution_free(&s);
		n++;
	}
	ge_ppp_free(&ppp);
	if (n != m->n)
		return false;
	double d[3], e[3], no[3], u[3];
	ge_geodetic g = ge_geodetic_from_ecef(m->vrai);
	ge_geodetic_enu_axes(&g, e, no, u);
	for (int k = 0; k < 3; k++)
		d[k] = pos[k] - m->vrai[k];
	enu[0] = prod(d, e);
	enu[1] = prod(d, no);
	enu[2] = prod(d, u);
	return true;
}

static double norme(const double a[3])
{
	return sqrt(prod(a, a));
}

static void montrer(const char *quoi, const double e[3])
{
	printf("  %-58s est %+6.1f  nord %+6.1f  haut %+6.1f mm\n", quoi, e[0] * 1e3, e[1] * 1e3, e[2] * 1e3);
}

/* ------------------------------------------------------------------ position retrouvée */

static void position_retrouvee(bool galileo)
{
	printf("%s, 6 h, masque 10° :\n", galileo ? "GPS + Galileo" : "GPS seul");
	ge_antex sans, avec, sans_pco, avec_pco;
	CHECK(table_lire(&(table){.l2 = true}, &sans));
	CHECK(table_lire(&(table){.l2 = true, .pcv = true, .perimee = true}, &avec));
	CHECK(table_lire(&(table){.l2 = true, .pco = true}, &sans_pco));
	CHECK(table_lire(&(table){.l2 = true, .pco = true, .pcv = true}, &avec_pco));
	monde m;
	double p[3], q[3], e[3];

	/* Mesures sans antennes de satellite. */
	CHECK(monde_faire(&m, galileo, 21600.0, 0.1));
	CHECK(calculer(&m, &m.cdp, nullptr, p, e));
	montrer("mesures et calcul sans antennes", e);
	CHECK(norme(e) < 0.005);
	/* Table sans variation : mêmes bits que sans table. */
	CHECK(calculer(&m, &m.cdp, &sans, q, e));
	CHECK(memcmp(p, q, sizeof p) == 0);
	/* Deux tables qui ne diffèrent que par la variation : deux positions. */
	CHECK(calculer(&m, &m.cdp, &avec, q, e));
	for (int k = 0; k < 3; k++)
		q[k] -= p[k];
	montrer("mêmes mesures, variation dans la table seulement", e);
	CHECK(norme(q) > 0.01);
	double nu[3], table_seule[3], mesures_seules[3];
	tout_garder = true;
	CHECK(calculer(&m, &m.cdp, &sans, q, nu) && calculer(&m, &m.cdp, &avec, q, table_seule));
	tout_garder = false;
	/* Variation dans les mesures, puis dans la table aussi. */
	CHECK(ajouter(&m, false, true));
	CHECK(calculer(&m, &m.cdp, &sans, p, e));
	montrer("variation dans les mesures, absente de la table", e);
	CHECK(norme(e) > 0.01);
	/* L'effet de la table est l'opposé de celui des mesures : même taille et sens contraire, en est, nord et haut. */
	tout_garder = true;
	CHECK(calculer(&m, &m.cdp, &sans, q, mesures_seules));
	tout_garder = false;
	for (int k = 0; k < 3; k++) {
		table_seule[k] -= nu[k];
		mesures_seules[k] -= nu[k];
	}
	montrer("effet de la table seule", table_seule);
	montrer("effet des mesures seules", mesures_seules);
	CHECK(fabs(table_seule[2]) > 0.01);
	for (int k = 0; k < 3; k++)
		CHECK(fabs(table_seule[k] + mesures_seules[k]) < 0.002);
	CHECK(calculer(&m, &m.cdp, &avec, p, e));
	montrer("variation dans les mesures et dans la table", e);
	CHECK(norme(e) < 0.005);
	monde_vider(&m);

	/* Avec le décalage fixe : orbites au centre de masse, mesures au centre de phase de chaque
	 * fréquence. Compté deux fois, il déplacerait la position ; retrouvée, il l'est une seule. */
	CHECK(monde_faire(&m, galileo, 21600.0, 0.1));
	CHECK(ajouter(&m, true, true));
	CHECK(calculer(&m, &m.cdm, &avec_pco, p, e));
	montrer("décalage et variation, mesures et table", e);
	CHECK(norme(e) < 0.005);
	CHECK(calculer(&m, &m.cdp, &avec_pco, p, e));
	montrer("contre-épreuve : décalage compté deux fois", e);
	CHECK(norme(e) > 0.02);
	monde_vider(&m);
	ge_antex_free(&sans);
	ge_antex_free(&avec);
	ge_antex_free(&sans_pco);
	ge_antex_free(&avec_pco);
}

/* Code seul, presque sans bruit : la phase ne peut pas cacher une variation oubliée sur le code. */
static void position_code(bool galileo)
{
	ge_antex sans, avec;
	CHECK(table_lire(&(table){.l2 = true}, &sans));
	CHECK(table_lire(&(table){.l2 = true, .pcv = true}, &avec));
	monde m;
	double p[3], nu[3], e[3];
	CHECK(monde_faire(&m, galileo, 7200.0, 0.001));
	code_seul(&m);
	CHECK(calculer(&m, &m.cdp, &sans, p, nu));
	montrer("code seul, sans variation", nu);
	CHECK(ajouter(&m, false, true));
	CHECK(calculer(&m, &m.cdp, &sans, p, e));
	montrer("code seul, variation dans les mesures seulement", e);
	for (int k = 0; k < 3; k++)
		e[k] -= nu[k];
	CHECK(norme(e) > 0.005);
	CHECK(calculer(&m, &m.cdp, &avec, p, e));
	montrer("code seul, variation dans les mesures et dans la table", e);
	for (int k = 0; k < 3; k++)
		CHECK(fabs(e[k] - nu[k]) < 0.002);
	monde_vider(&m);
	ge_antex_free(&sans);
	ge_antex_free(&avec);
}

/* ------------------------------------------------------------------ entrées inutilisables */

static void entrees_inutilisables(void)
{
	const gc_sat g04 = {GC_GPS, 4}, g06 = {GC_GPS, 6}, e04 = {GC_GALILEO, 4}, g07 = {GC_GPS, 7};
	const ge_epoch t = ge_epoch_from_utc(2026, 11, 10, 12, 0, 0.0);
	const double sat[3] = {26560e3, 0.0, 0.0}, r[3] = {6378e3 * cos(0.7), 6378e3 * sin(0.7), 0.0};
	const struct {
		const char *valeur;
		bool pco, ecartee;
	} CAS[] = {{"nan", false, true}, {"inf", false, true}, {"-inf", true, true}, {"nan", true, true},
		   {"1e300", false, true}, {"999.99", false, true}, {"-200.01", false, true}, {"-199.99", false, false},
		   {"90000.0", true, true}, {"9999.0", true, false}};
	double v;
	for (size_t i = 0; i < sizeof CAS / sizeof *CAS; i++) {
		ge_antex a;
		CHECK(table_lire(&(table){.l2 = true, .pcv = true, .pco = true, .abime = 4, .valeur = CAS[i].valeur, .abime_pco = CAS[i].pco}, &a));
		CHECK((ge_antex_satellite_utile(&a, g04, t) == nullptr) == CAS[i].ecartee);
		CHECK((ge_antex_satellite_utile(&a, e04, t) == nullptr) == CAS[i].ecartee);
		CHECK((ge_antex_satellite_variation(&a, g04, 1, t, sat, r, &v) == GC_NONE) == CAS[i].ecartee);
		CHECK(ge_antex_satellite_utile(&a, g07, t) != nullptr);
		ge_antex_free(&a);
	}
	/* Une bande sans variation : le satellite garde son décalage, aucune de ses bandes n'est corrigée. */
	static const int PRN[2] = {4, 6}; /* sans et avec azimut */
	const gc_sat s[2] = {g04, g06};
	for (int i = 0; i < 2; i++) {
		ge_antex a;
		CHECK(table_lire(&(table){.l2 = true, .pcv = true, .pco = true, .abime = PRN[i]}, &a));
		CHECK(ge_antex_satellite_utile(&a, s[i], t) != nullptr);
		CHECK(!ge_antenna_satellite_variation_complete(ge_antex_satellite_utile(&a, s[i], t)));
		CHECK(ge_antex_satellite_variation(&a, s[i], 1, t, sat, r, &v) == GC_NONE);
		CHECK(ge_antex_satellite_variation(&a, s[i], 2, t, sat, r, &v) == GC_NONE);
		CHECK(ge_antenna_satellite_variation_complete(ge_antex_satellite_utile(&a, g07, t)));
		CHECK(ge_antex_satellite_variation(&a, g07, 2, t, sat, r, &v) == GC_OK && v != 0.0);
		ge_antex_free(&a);
	}
	CHECK(!ge_antenna_satellite_variation_complete(nullptr));
}

/* ------------------------------------------------------------------ valeur, signe, angles, entrées */

static void valeurs(void)
{
	const gc_sat g01 = {GC_GPS, 1}, g03 = {GC_GPS, 3}, g40 = {GC_GPS, 40}, e05 = {GC_GALILEO, 5};
	const ge_epoch t = ge_epoch_from_utc(2026, 11, 10, 12, 0, 0.0), avant = ge_epoch_from_utc(2026, 11, 1, 12, 0, 0.0);
	ge_antex avec, pco, loin, sans_l2, vieux;
	CHECK(table_lire(&(table){.l2 = true, .pcv = true}, &avec));
	CHECK(table_lire(&(table){.l2 = true, .pcv = true, .pco = true}, &pco));
	CHECK(table_lire(&(table){.l2 = true, .pcv = true, .pco = true, .seconde_z = 9000.0}, &loin));
	CHECK(table_lire(&(table){.pcv = true, .pco = true}, &sans_l2));
	CHECK(table_lire(&(table){.l2 = true, .pcv = true, .perimee = true}, &vieux));

	/* Satellite sur l'axe X, Soleil vers Z : y du satellite = +Y, x du satellite = +Z. Un récepteur
	 * décalé vers +Y est à l'azimut 0, vers +Z à 90°. */
	const double sat[3] = {26560e3, 0.0, 0.0}, sun[3] = {26560e3, 0.0, 1.5e11};
	const ge_antenna_model *a3 = ge_antex_satellite_utile(&avec, g03, t);
	CHECK(a3 != nullptr);
	for (int k = 0; a3 && k < 16; k++) {
		double az = 22.5 * k, nad = 3.0 + 0.65 * k, l = 21000e3;
		double r[3] = {sat[0] - l * cos(nad / DEG), l * sin(nad / DEG) * cos(az / DEG),
			       l * sin(nad / DEG) * sin(az / DEG)};
		double v = ge_antenna_satellite_variation(a3, (ge_ant_key){'G', 1}, sat, r, sun);
		CHECK(fabs(v * 1e3 - motif(3, nad, az)) < TOL);
	}
	/* Au-delà de la table (17°) : dernière valeur. Fréquence absente : 0. */
	const double rasant[3] = {sat[0] - 21000e3 * cos(25.0 / DEG), 21000e3 * sin(25.0 / DEG), 0.0};
	const ge_antenna_model *a1 = ge_antex_satellite_utile(&avec, g01, t);
	CHECK(fabs(ge_antenna_satellite_variation(a1, (ge_ant_key){'G', 1}, sat, rasant, sun) * 1e3 - motif(1, 17.0, 0.0)) < 0.01);
	CHECK(ge_antenna_satellite_variation(a1, (ge_ant_key){'G', 7}, sat, rasant, sun) == 0.0);
	CHECK(ge_antenna_satellite_variation(nullptr, (ge_ant_key){'G', 1}, sat, rasant, sun) == 0.0);

	/* Le décalage fixe n'entre pas dans la variation, quelle que soit sa taille. */
	const double r[3] = {6378e3 * cos(0.7), 6378e3 * sin(0.7), 0.0};
	double v, w, nadir, azi;
	angles(sat, r, t, &nadir, &azi);
	CHECK(ge_antex_satellite_variation(&avec, g03, 2, t, sat, r, &v) == GC_OK && fabs(v * 1e3 - motif(3, nadir, azi)) < TOL);
	CHECK(ge_antex_satellite_variation(&pco, g03, 2, t, sat, r, &w) == GC_OK && v == w);
	CHECK(ge_antex_satellite_variation(&loin, g03, 2, t, sat, r, &w) == GC_OK && v == w);
	/* Bande sans étalonnage : celui dont le décalage est appliqué (bande 1). */
	CHECK(ge_antex_satellite_variation(&sans_l2, g03, 1, t, sat, r, &v) == GC_OK);
	CHECK(ge_antex_satellite_variation(&sans_l2, g03, 5, t, sat, r, &w) == GC_OK && v == w && v != 0.0);
	CHECK(ge_antex_satellite_variation(&avec, e05, 5, t, sat, r, &v) == GC_OK);
	angles(sat, r, t, &nadir, &azi);
	CHECK(fabs(v * 1e3 - motif(5, nadir, azi)) < TOL);
	/* Date de validité ; satellite absent ; pas de table. */
	CHECK(ge_antex_satellite_variation(&vieux, g01, 1, t, sat, r, &v) == GC_OK && fabs(v * 1e3 - motif(1, nadir, azi)) < TOL);
	CHECK(ge_antex_satellite_variation(&vieux, g01, 1, avant, sat, r, &v) == GC_OK &&
	      fabs(v * 1e3 + 1.5 * motif(1, nadir, azi)) < 1.5 * TOL);
	CHECK(ge_antex_satellite_variation(&avec, g40, 1, t, sat, r, &v) == GC_NONE);
	CHECK(ge_antex_satellite_variation(nullptr, g01, 1, t, sat, r, &v) == GC_NONE);

	/* Fournisseurs : SSR seulement avec une table donnée ; jamais radiodiffusé ni ligne de base. */
	ge_sat_provider ssr = {.kind = GE_PROVIDER_SSR};
	CHECK(ge_provider_sat_pcv(&ssr, g01, 1, t, sat, r, &v) == GC_NONE);
	ssr.sat_antex = &avec;
	CHECK(ge_provider_sat_pcv(&ssr, g01, 1, t, sat, r, &v) == GC_OK && fabs(v * 1e3 - motif(1, nadir, azi)) < TOL);
	ge_sat_provider radio = {.kind = GE_PROVIDER_BROADCAST, .sat_antex = &avec};
	CHECK(ge_provider_sat_pcv(&radio, g01, 1, t, sat, r, &v) == GC_NONE);
	ge_sat_provider ligne_base = ge_baseline_provider(nullptr);
	CHECK(ge_provider_sat_pcv(&ligne_base, g01, 1, t, sat, r, &v) == GC_NONE);
	CHECK(ge_provider_sat_pcv(nullptr, g01, 1, t, sat, r, &v) == GC_ERR_NULL);
	ge_antex_free(&avec);
	ge_antex_free(&pco);
	ge_antex_free(&loin);
	ge_antex_free(&sans_l2);
	ge_antex_free(&vieux);
}

/* Vraies tables : écart entre la table entière et la même sans ses variations. Rien n'est jugé ici. */
static void vraies_tables(const char *chemin)
{
	FILE *f = fopen(chemin, "rb");
	size_t cap = (size_t)96 << 20;
	char *t = malloc(cap);
	size_t n = f && t ? fread(t, 1, cap, f) : 0;
	if (f)
		fclose(f);
	ge_antex avec, sans;
	bool ok = n > 0 && ge_parse_antex(t, n, &avec) == GC_OK;
	ok = ok && ge_parse_antex(t, n, &sans) == GC_OK;
	free(t);
	CHECK(ok);
	if (!ok)
		return;
	for (size_t i = 0; i < sans.n_sats; i++)
		for (size_t k = 0; k < sans.sats[i].n; k++)
			for (size_t q = 0; q < sans.sats[i].v[k].model.n_pcv; q++) {
				ge_ant_pcv *p = &sans.sats[i].v[k].model.pcv[q];
				for (size_t j = 0; j < p->noazi.n; j++)
					p->noazi.v[j] = 0.0;
				for (size_t a = 0; a < p->n_azi; a++)
					for (size_t j = 0; j < p->azi[a].n; j++)
						p->azi[a].v[j] = 0.0;
			}
	for (int g = 0; g < 2; g++) {
		monde m;
		double p[3], q[3], e[3], h[3];
		CHECK(monde_faire(&m, g == 1, 43200.0, 0.1));
		CHECK(calculer(&m, &m.cdp, &sans, p, e) && calculer(&m, &m.cdp, &avec, q, h));
		for (int k = 0; k < 3; k++)
			h[k] -= e[k];
		montrer(g ? "vraies tables, GPS + Galileo, 12 h : avec moins sans" : "vraies tables, GPS seul, 12 h : avec moins sans", h);
		monde_vider(&m);
	}
	ge_antex_free(&avec);
	ge_antex_free(&sans);
}

int main(void)
{
	valeurs();
	entrees_inutilisables();
	position_retrouvee(false);
	position_retrouvee(true);
	position_code(false);
	position_code(true);
	if (getenv("TEST_ATX"))
		vraies_tables(getenv("TEST_ATX"));
	printf("antenne satellite : %d contrôles, %d échec(s)\n", checks, failures);
	return failures != 0;
}
