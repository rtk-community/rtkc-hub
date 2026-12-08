/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Correction d'altitude des valeurs météo (src/meteo_alt.c). AUCUN appel réseau, AUCUNE donnée réelle.
 *
 *   - formules comparées à la forme fermée de l'atmosphère standard (1013,25 × (1 − 2,25577e-5 h)^5,25588,
 *     constantes publiées, écrites ici SANS les constantes de meteo_alt.h) et à la formule
 *     hypsométrique exp(−g Δh / (R T_moyenne)) ;
 *   - cas limites : écart nul, très grand, négatif, altitudes aberrantes, NaN, infinis, température
 *     absente, plafond ;
 *   - relief : petit raster SYNTHÉTIQUE (.asc de 100 × 100 points à 5 m, Lambert-93, fonction affine de
 *     (x, y) que l'interpolation bilinéaire rend exactement) écrit dans un dossier temporaire ;
 *     dossier absent, point hors dalle ;
 *   - géoïde : grille GTX SYNTHÉTIQUE affine écrite dans un dossier temporaire ; grille absente ;
 *   - le tableau chiffré du guide (docs/guides/meteo-altitude-ign.md) est CALCULÉ ici : l'essai le
 *     compare au texte du guide.
 *
 *   build/test-meteo-alt-san [GUIDE.md]     essais ; compare le tableau au guide s'il est donné
 *   build/test-meteo-alt-san --tableau      écrit le tableau (à coller dans le guide)
 */
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "meteo_alt.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool proche(double a, double b, double tol)
{
	return fabs(a - b) <= tol;
}

/* ---- Références indépendantes -------------------------------------------------------------- */

/* Atmosphère standard, forme fermée publiée (troposphère). */
static double isa_p(double h)
{
	return 1013.25 * pow(1.0 - 2.25577e-5 * h, 5.25588);
}

static double isa_t_c(double h)
{
	return 15.0 - 0.0065 * h;
}

/* Formule hypsométrique avec la température moyenne de la couche (gradient 6,5 K/km depuis T_s). */
static double hypso_p(double p_s, double t_s_c, double h_s, double h_a)
{
	double ts = t_s_c + 273.15;
	double ta = ts - 0.0065 * (h_a - h_s);
	double tm = 0.5 * (ts + ta);
	return p_s * exp(-9.80665 * (h_a - h_s) / (287.05 * tm));
}

/* ---- Tableau du guide ------------------------------------------------------------------------ */

static const double k_ecarts[] = {0, 5, 10, 25, 50, 100, 200, 300, 500, 1000};
#define H_TAB 1200.0 /* altitude de la source du tableau (m) */

static void tableau(char *out, size_t n)
{
	size_t k = 0;
	k += (size_t)snprintf(out + k, n - k,
			      "| Antenne plus basse de (m) | Correction, atmosphère standard (hPa) | Correction avec une "
			      "température 15 K plus froide (hPa) | idem 15 K plus chaude (hPa) | Écart entre ces deux "
			      "extrêmes (hPa) | Incertitude du gradient, 0 à 9,8 K/km (hPa) | Retard sec correspondant "
			      "à la correction standard (mm) |\n|---:|---:|---:|---:|---:|---:|---:|\n");
	double ps = isa_p(H_TAB), ts = isa_t_c(H_TAB);
	for (size_t i = 0; i < sizeof k_ecarts / sizeof k_ecarts[0] && k < n; i++) {
		double ha = H_TAB - k_ecarts[i], std, froid, chaud, u;
		if (!mh_malt_p_standard(ps, H_TAB, ha, &std) || !mh_malt_p_temperature(ps, ts - 15.0, H_TAB, ha, &froid) ||
		    !mh_malt_p_temperature(ps, ts + 15.0, H_TAB, ha, &chaud) ||
		    !mh_malt_incertitude_p(ps, ts, H_TAB, ha, &u)) {
			snprintf(out, n, "ERREUR\n");
			return;
		}
		k += (size_t)snprintf(out + k, n - k, "| %.0f | %+.2f | %+.2f | %+.2f | %.2f | %.2f | %+.1f |\n",
				      k_ecarts[i], std - ps, froid - ps, chaud - ps, fabs(froid - chaud), u,
				      (std - ps) * 2.277);
	}
}

static void tableau_guide(const char *guide)
{
	char gen[4096];
	tableau(gen, sizeof gen);
	FILE *f = fopen(guide, "r");
	CHECK(f != nullptr);
	if (!f)
		return;
	static char buf[1 << 17];
	size_t n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	const char *a = strstr(buf, "<!-- tableau-debut -->\n");
	const char *b = strstr(buf, "<!-- tableau-fin -->");
	CHECK(a && b && a < b);
	if (!a || !b || a >= b)
		return;
	a += strlen("<!-- tableau-debut -->\n");
	bool egal = (size_t)(b - a) == strlen(gen) && !strncmp(a, gen, strlen(gen));
	CHECK(egal);
	if (!egal)
		fprintf(stderr, "le tableau du guide n'est plus celui que calcule l'essai : relancer --tableau\n");
}

/* ---- Formules -------------------------------------------------------------------------------- */

static void formules(void)
{
	double p;
	/* Écart nul : valeur inchangée, pour les deux méthodes. */
	CHECK(mh_malt_p_standard(950.0, 500.0, 500.0, &p) && p == 950.0);
	CHECK(mh_malt_p_temperature(950.0, 12.0, 500.0, 500.0, &p) && p == 950.0);
	/* Atmosphère standard : p(h_a) = p_s × isa(h_a) / isa(h_s) ; la méthode « standard » doit
	 * redonner exactement le rapport de la forme fermée publiée (écart relatif < 2e-5 : constantes
	 * arrondies de la forme publiée). */
	static const double hs[] = {-400, 0, 100, 500, 1200, 2500, 4000, 8800};
	for (size_t i = 0; i < sizeof hs / sizeof hs[0]; i++)
		for (size_t j = 0; j < sizeof hs / sizeof hs[0]; j++) {
			double ref = isa_p(hs[j]) * (isa_p(hs[i]) / isa_p(hs[i])); /* p source = isa(h_s) */
			double got;
			CHECK(mh_malt_p_standard(isa_p(hs[i]), hs[i], hs[j], &got));
			CHECK(fabs(got - ref) / ref < 2e-5);
			/* Température réelle = température standard : même résultat que la méthode standard. */
			double got2;
			CHECK(mh_malt_p_temperature(isa_p(hs[i]), isa_t_c(hs[i]), hs[i], hs[j], &got2));
			CHECK(fabs(got2 - got) / got < 1e-12);
		}
	/* Valeurs connues de l'atmosphère standard (tableau ISO 2533, arrondies) : 1013,25 → 898,75 hPa à 1 000 m,
	 * 794,95 à 2 000 m, 701,09 à 3 000 m (arrondis du tableau publié). */
	CHECK(mh_malt_p_standard(1013.25, 0.0, 1000.0, &p) && proche(p, 898.75, 0.01));
	CHECK(mh_malt_p_standard(1013.25, 0.0, 2000.0, &p) && proche(p, 794.95, 0.01));
	CHECK(mh_malt_p_standard(1013.25, 0.0, 3000.0, &p) && proche(p, 701.09, 0.01));
	/* Température réelle : la formule hypsométrique (température moyenne de la couche) donne le même
	 * résultat à mieux que 1e-4 relatif sur 1 000 m (les deux sont exactes à l'ordre 2 en Δh/T). */
	static const double tt[] = {-30, -10, 0, 15, 30, 45};
	static const double dd[] = {-1000, -300, -50, -5, 5, 50, 300, 1000};
	for (size_t i = 0; i < sizeof tt / sizeof tt[0]; i++)
		for (size_t j = 0; j < sizeof dd / sizeof dd[0]; j++) {
			double got, ref = hypso_p(950.0, tt[i], 1000.0, 1000.0 + dd[j]);
			CHECK(mh_malt_p_temperature(950.0, tt[i], 1000.0, 1000.0 + dd[j], &got));
			CHECK(fabs(got - ref) / ref < 1e-4);
		}
	/* Sens : antenne plus basse → pression plus forte ; plus haute → plus faible ; aller-retour. */
	double bas, haut, retour;
	CHECK(mh_malt_p_temperature(950.0, 10.0, 500.0, 400.0, &bas) && bas > 950.0);
	CHECK(mh_malt_p_temperature(950.0, 10.0, 500.0, 600.0, &haut) && haut < 950.0);
	CHECK(proche(bas - 950.0, 11.6, 0.4)); /* environ 1 hPa tous les 8,5 m vers 500 m (ordre de grandeur) */
	/* Aller-retour : on repart de la température à l'altitude d'arrivée (même gradient). */
	double tb;
	CHECK(mh_malt_t_gradient(10.0, 500.0, 400.0, MH_MALT_GRADIENT, &tb) && proche(tb, 10.65, 1e-12));
	CHECK(mh_malt_p_temperature(bas, tb, 400.0, 500.0, &retour) && proche(retour, 950.0, 1e-9));
	/* Gradient nul : formule isotherme ; limite du gradient qui tend vers 0 (continuité). */
	double iso, presque;
	CHECK(mh_malt_p_gradient(950.0, 10.0, 500.0, 400.0, 0.0, &iso));
	CHECK(proche(iso, 950.0 * exp(9.80665 * 100.0 / (287.0531 * 283.15)), 1e-9));
	CHECK(mh_malt_p_gradient(950.0, 10.0, 500.0, 400.0, 1e-9, &presque) && proche(presque, iso, 1e-4));
	/* Gradient hors de [0, 9,8 K/km] : refus. */
	CHECK(!mh_malt_p_gradient(950.0, 10.0, 500.0, 400.0, -0.001, &p));
	CHECK(!mh_malt_p_gradient(950.0, 10.0, 500.0, 400.0, 0.02, &p));
	CHECK(!mh_malt_p_gradient(950.0, 10.0, 500.0, 400.0, NAN, &p));
	/* Entrées aberrantes : refus, sortie non touchée. */
	p = -7.0;
	const double aber[] = {NAN, INFINITY, -INFINITY, -501.0, 9001.0, 1e300, -1e300};
	for (size_t i = 0; i < sizeof aber / sizeof aber[0]; i++) {
		CHECK(!mh_malt_p_standard(950.0, aber[i], 500.0, &p));
		CHECK(!mh_malt_p_standard(950.0, 500.0, aber[i], &p));
		CHECK(!mh_malt_p_temperature(950.0, 10.0, aber[i], 500.0, &p));
		CHECK(!mh_malt_p_temperature(950.0, 10.0, 500.0, aber[i], &p));
		CHECK(!mh_malt_p_standard(aber[i], 500.0, 500.0, &p));
		CHECK(!mh_malt_p_temperature(950.0, aber[i], 500.0, 500.0, &p));
	}
	CHECK(!mh_malt_p_standard(299.0, 500.0, 500.0, &p) && !mh_malt_p_standard(1101.0, 500.0, 500.0, &p));
	CHECK(!mh_malt_p_temperature(950.0, -91.0, 500.0, 500.0, &p) && !mh_malt_p_temperature(950.0, 61.0, 500.0, 500.0, &p));
	CHECK(p == -7.0);
	/* Bornes de l'altitude acceptées : les deux extrémités passent. */
	CHECK(mh_malt_p_standard(900.0, -500.0, 9000.0, &p) && p > 0.0 && p < 900.0);
	/* Température : −0,0065 K/m. */
	double t;
	CHECK(mh_malt_t_gradient(10.0, 500.0, 1500.0, MH_MALT_GRADIENT, &t) && proche(t, 3.5, 1e-12));
	CHECK(mh_malt_t_gradient(10.0, 500.0, 0.0, MH_MALT_GRADIENT, &t) && proche(t, 13.25, 1e-12));
	CHECK(!mh_malt_t_gradient(NAN, 500.0, 0.0, MH_MALT_GRADIENT, &t));
	/* Incertitude : nulle à écart nul, croissante avec l'écart, symétrique en ordre de grandeur. */
	double u0, u1, u2;
	CHECK(mh_malt_incertitude_p(950.0, 10.0, 500.0, 500.0, &u0) && u0 == 0.0);
	CHECK(mh_malt_incertitude_p(950.0, 10.0, 500.0, 450.0, &u1) && mh_malt_incertitude_p(950.0, 10.0, 500.0, 300.0, &u2));
	CHECK(u1 > 0.0 && u2 > u1);
	CHECK(!mh_malt_incertitude_p(NAN, 10.0, 500.0, 300.0, &u2));
}

/* ---- Valeur corrigée ---------------------------------------------------------------------------- */

static void valeurs(void)
{
	mh_malt_reglage g;
	mh_malt_reglage_defaut(&g);
	CHECK(g.ecart_max_m == 0.0 && g.methode == MH_MALT_AUTO);
	mh_malt_corr q;
	/* Plafond 0 : écart nul accepté, écart non nul refusé. */
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 500.0, &q) == MH_MALT_OK && q.corrigee &&
	      q.apres == 950.0 && q.ecart_m == 0.0);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 499.0, &q) == MH_MALT_E_ECART && !q.corrigee &&
	      q.ecart_m == -1.0 && q.plafond_m == 0.0);
	/* Plafond réglé. */
	g.ecart_max_m = 300.0;
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 200.0, &q) == MH_MALT_OK);
	CHECK(q.corrigee && q.methode == MH_MALT_TEMPERATURE && q.incertitude_complete && q.ecart_m == -300.0 &&
	      q.h_source_m == 500.0 && q.h_antenne_m == 200.0 && q.origine_h_source == MH_MALT_ORIG_SOURCE &&
	      q.plafond_m == 300.0 && q.avant == 950.0 && q.apres > 950.0 && q.incertitude > 0.0);
	double ref;
	CHECK(mh_malt_p_temperature(950.0, 10.0, 500.0, 200.0, &ref) && q.apres == ref);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 199.9, &q) == MH_MALT_E_ECART);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 200.0, MH_MALT_ORIG_RELIEF_IGN, 501.0, &q) == MH_MALT_E_ECART);
	/* Au-delà de la borne du réglage : réglage invalide, refus d'entrée. */
	g.ecart_max_m = 9999.0;
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 500.0, &q) == MH_MALT_E_ENTREE);
	g.ecart_max_m = 5000.0;
	/* Très grand écart : accepté sous un plafond de 5 000 m si les altitudes sont admises, résultat borné. */
	CHECK(mh_malt_corriger_p(&g, 1000.0, true, 20.0, -400.0, MH_MALT_ORIG_SOURCE, 4000.0, &q) == MH_MALT_OK && q.apres < 700.0);
	CHECK(mh_malt_corriger_p(&g, 700.0, true, -20.0, 4500.0, MH_MALT_ORIG_SOURCE, -400.0, &q) == MH_MALT_E_RESULTAT);
	g.ecart_max_m = 1000.0;
	/* Méthodes. */
	g.methode = MH_MALT_TEMPERATURE;
	CHECK(mh_malt_corriger_p(&g, 950.0, false, 0.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_TEMPERATURE);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, NAN, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_TEMPERATURE);
	g.methode = MH_MALT_STANDARD;
	CHECK(mh_malt_corriger_p(&g, 950.0, false, 0.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_OK &&
	      q.methode == MH_MALT_STANDARD && !q.incertitude_complete);
	CHECK(mh_malt_p_standard(950.0, 500.0, 400.0, &ref) && q.apres == ref);
	g.methode = MH_MALT_AUTO;
	CHECK(mh_malt_corriger_p(&g, 950.0, false, 0.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_OK &&
	      q.methode == MH_MALT_STANDARD);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_OK &&
	      q.methode == MH_MALT_TEMPERATURE);
	/* Entrées aberrantes. */
	CHECK(mh_malt_corriger_p(&g, NAN, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ENTREE);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, NAN, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ALTITUDE);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, INFINITY, &q) == MH_MALT_E_ALTITUDE);
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 99999.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ALTITUDE);
	CHECK(mh_malt_corriger_p(nullptr, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ENTREE);
	/* Température. */
	CHECK(mh_malt_corriger_t(&g, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_OK && proche(q.apres, 10.65, 1e-12) &&
	      proche(q.incertitude, 0.65, 1e-9));
	CHECK(mh_malt_corriger_t(&g, NAN, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ENTREE);
	CHECK(mh_malt_corriger_t(&g, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 2000.0, &q) == MH_MALT_E_ECART);
	/* Observation entière : humidité retirée, altitude = celle de l'antenne ; refus : grandeur retirée. */
	mh_meteo_obs in = {.t_valid = 5, .a_p = true, .a_t = true, .a_rh = true, .a_h = true, .p_hpa = 950.0, .t_c = 10.0,
			   .rh_pct = 60.0, .h_ref_m = 500.0}, out;
	mh_malt_corr qp, qt;
	CHECK(mh_malt_corriger_obs(&g, &in, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &out, &qp, &qt) == MH_MALT_OK);
	CHECK(out.a_p && out.a_t && !out.a_rh && out.a_h && out.h_ref_m == 400.0 && out.t_valid == 5 && out.p_hpa > 950.0 &&
	      out.p_hpa == qp.apres && out.t_c == qt.apres);
	CHECK(mh_malt_corriger_obs(&g, &in, 500.0, MH_MALT_ORIG_SOURCE, 100.0, &out, &qp, &qt) == MH_MALT_OK); /* 400 m < 1000 */
	g.ecart_max_m = 100.0;
	CHECK(mh_malt_corriger_obs(&g, &in, 500.0, MH_MALT_ORIG_SOURCE, 100.0, &out, &qp, &qt) == MH_MALT_E_ECART);
	CHECK(!out.a_p && !out.a_t && !out.a_rh && !out.a_h && out.h_ref_m == 0.0 && !qp.corrigee && !qt.corrigee);
	/* Pression refusée (température manquante en mode « température »), température corrigée. */
	g.methode = MH_MALT_TEMPERATURE;
	g.ecart_max_m = 1000.0;
	mh_meteo_obs sanst = in;
	sanst.a_t = false;
	CHECK(mh_malt_corriger_obs(&g, &sanst, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &out, &qp, &qt) == MH_MALT_E_TEMPERATURE);
	CHECK(!out.a_p && !out.a_t && !out.a_h);
	CHECK(mh_malt_corriger_obs(&g, &in, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &out, nullptr, nullptr) == MH_MALT_OK);
	/* Observation sans pression ni température : rien. */
	mh_meteo_obs vide = {.a_rh = true, .rh_pct = 50.0};
	CHECK(mh_malt_corriger_obs(&g, &vide, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &out, &qp, &qt) != MH_MALT_OK && !out.a_rh);
	/* JSON de qualité : les champs que l'administration lit. */
	g.methode = MH_MALT_AUTO;
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_RELIEF_IGN, 400.0, &q) == MH_MALT_OK);
	snprintf(q.geoide, sizeof q.geoide, "raf20");
	json_t *j = mh_malt_corr_json(&q);
	CHECK(j != nullptr);
	if (j) {
		CHECK(json_is_true(json_object_get(j, "corrigee")) &&
		      !strcmp(json_string_value(json_object_get(j, "methode")), "temperature") &&
		      !strcmp(json_string_value(json_object_get(j, "origine_h_source")), "relief_ign") &&
		      !strcmp(json_string_value(json_object_get(j, "geoide")), "raf20") &&
		      proche(json_number_value(json_object_get(j, "ecart_m")), -100.0, 1e-12) &&
		      proche(json_number_value(json_object_get(j, "plafond_m")), 1000.0, 1e-12) &&
		      json_object_get(j, "incertitude") && json_object_get(j, "avant") && json_object_get(j, "apres"));
		json_decref(j);
	}
	g.ecart_max_m = 10.0;
	CHECK(mh_malt_corriger_p(&g, 950.0, true, 10.0, 500.0, MH_MALT_ORIG_SOURCE, 400.0, &q) == MH_MALT_E_ECART);
	j = mh_malt_corr_json(&q);
	CHECK(j && !json_is_true(json_object_get(j, "corrigee")) &&
	      !strcmp(json_string_value(json_object_get(j, "etat")), "ecart_trop_grand") && !json_object_get(j, "apres"));
	json_decref(j);
}

/* ---- Réglage ----------------------------------------------------------------------------------- */

static json_t *js(const char *s)
{
	return json_loads(s, 0, nullptr);
}

static void reglage(void)
{
	mh_malt_reglage g;
	json_t *j;
	CHECK(mh_malt_reglage_de_json(nullptr, &g) && g.ecart_max_m == 0.0 && g.methode == MH_MALT_AUTO);
	j = js("{\"ecart_max_m\": 250, \"methode\": \"standard\"}");
	CHECK(mh_malt_reglage_de_json(j, &g) && g.ecart_max_m == 250.0 && g.methode == MH_MALT_STANDARD);
	json_t *w = mh_malt_reglage_vers_json(&g);
	mh_malt_reglage h;
	CHECK(w && mh_malt_reglage_de_json(w, &h) && h.ecart_max_m == 250.0 && h.methode == MH_MALT_STANDARD);
	json_decref(w);
	json_decref(j);
	static const char *const faux[] = {"[]",
					   "{\"ecart_max_m\": -1}",
					   "{\"ecart_max_m\": 5001}",
					   "{\"ecart_max_m\": \"250\"}",
					   "{\"methode\": \"hypso\"}",
					   "{\"methode\": 3}",
					   "{\"extra\": 1}",
					   "{\"ecart_max_m\": 1e999}",
					   "3"};
	for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++) {
		j = js(faux[i]);
		if (!j) /* 1e999 n'est pas lu par jansson : le texte n'est pas du JSON, rien à tester */
			continue;
		g.ecart_max_m = 77.0;
		CHECK(!mh_malt_reglage_de_json(j, &g) && g.ecart_max_m == 0.0 && g.methode == MH_MALT_AUTO);
		json_decref(j);
	}
	char err[100];
	mh_malt_reglage b = {.ecart_max_m = NAN, .methode = MH_MALT_AUTO};
	CHECK(!mh_malt_reglage_ok(&b, err, sizeof err) && err[0]);
	b = (mh_malt_reglage){.ecart_max_m = 1.0, .methode = MH_MALT_METHODES};
	CHECK(!mh_malt_reglage_ok(&b, err, sizeof err));
	CHECK(!strcmp(mh_malt_raison(MH_MALT_E_RELIEF_NON_INSTALLE), "relief_non_installe") && !strcmp(mh_malt_raison((mh_malt_etat)99), "inconnu"));
}

/* ---- Relief et géoïde synthétiques ------------------------------------------------------------------ */

/* z(x, y) affine en Lambert-93 : exacte par interpolation bilinéaire. */
static double z_synth(double x, double y)
{
	return 50.0 + 0.001 * (x - 650000.0) + 0.0005 * (y - 6860000.0);
}

/* N(lat, lon) affine du géoïde synthétique. */
static double n_synth(double lat, double lon)
{
	return 47.0 + 0.2 * (lat - 48.0) + 0.1 * (lon - 2.0);
}

static void ecrire_f32_be(FILE *f, float v)
{
	union {
		float f;
		unsigned char b[4];
	} u = {.f = v};
	const unsigned char be[4] = {u.b[3], u.b[2], u.b[1], u.b[0]}; /* machine petit-boutiste */
	fwrite(be, 1, 4, f);
}

static void ecrire_f64_be(FILE *f, double v)
{
	union {
		double d;
		unsigned char b[8];
	} u = {.d = v};
	unsigned char be[8];
	for (int i = 0; i < 8; i++)
		be[i] = u.b[7 - i];
	fwrite(be, 1, 8, f);
}

static void ecrire_i32_be(FILE *f, int32_t v)
{
	const unsigned char be[4] = {(unsigned char)((uint32_t)v >> 24), (unsigned char)((uint32_t)v >> 16),
				     (unsigned char)((uint32_t)v >> 8), (unsigned char)v};
	fwrite(be, 1, 4, f);
}

static void gtx_synth(const char *chemin)
{
	/* Nœuds tous les 0,5° : latitudes 40 à 52 (25), longitudes -6 à 10 (33) ; ligne 0 au SUD. */
	FILE *f = fopen(chemin, "wb");
	CHECK(f != nullptr);
	if (!f)
		return;
	ecrire_f64_be(f, 40.0);
	ecrire_f64_be(f, -6.0);
	ecrire_f64_be(f, 0.5);
	ecrire_f64_be(f, 0.5);
	ecrire_i32_be(f, 25);
	ecrire_i32_be(f, 33);
	for (int i = 0; i < 25; i++)
		for (int j = 0; j < 33; j++)
			ecrire_f32_be(f, (float)n_synth(40.0 + 0.5 * i, -6.0 + 0.5 * j));
	fclose(f);
}

static void asc_synth(const char *chemin, int64_t tj, int64_t ti)
{
	FILE *f = fopen(chemin, "w");
	CHECK(f != nullptr);
	if (!f)
		return;
	const int n = 100;
	const double c = 5.0;
	double x0 = (double)tj * n * c, y0 = (double)ti * n * c; /* centre du pixel sud-ouest */
	fprintf(f, "ncols %d\nnrows %d\nxllcorner %.1f\nyllcorner %.1f\ncellsize %.1f\nNODATA_value -99999\n", n, n, x0 - c / 2,
		y0 - c / 2, c);
	for (int i = 0; i < n; i++) {
		for (int j = 0; j < n; j++)
			fprintf(f, "%.6f%c", z_synth(x0 + c * j, y0 + c * (n - 1 - i)), j == n - 1 ? '\n' : ' ');
	}
	fclose(f);
}

static const char *pays_fra(double lat, double lon, void *arg)
{
	(void)lat;
	(void)lon;
	(void)arg;
	return "FRA";
}

static void altitudes(void)
{
	char racine[] = "/tmp/test-meteo-alt-XXXXXX";
	CHECK(mkdtemp(racine) != nullptr);
	if (!*racine)
		return;
	char ign[64], geo[64], fichier[128];
	snprintf(ign, sizeof ign, "%s/ign", racine);
	snprintf(geo, sizeof geo, "%s/geoide", racine);
	CHECK(mkdir(ign, 0700) == 0 && mkdir(geo, 0700) == 0);
	/* Paris : x ≈ 652469,02 ; y ≈ 6862035,26 → dalle (tj, ti) = (1304, 13724), point à l'intérieur. */
	const double lat = 48.8566, lon = 2.3522;
	double x, y;
	CHECK(mh_lambert93(lat, lon, &x, &y));
	CHECK(floor(x / 500.0) == 1304.0 && floor(y / 500.0) == 13724.0);
	snprintf(fichier, sizeof fichier, "%s/RGEALTI_synthetique.asc", ign);
	asc_synth(fichier, 1304, 13724);
	snprintf(fichier, sizeof fichier, "%s/essai.gtx", geo);
	gtx_synth(fichier);

	mh_rel_cache *rc = malloc(sizeof *rc);
	CHECK(rc != nullptr);
	mh_gd_cache *gc = malloc(sizeof *gc);
	CHECK(gc != nullptr);
	if (!rc || !gc) {
		free(rc);
		free(gc);
		return;
	}
	const char *dossiers[MH_REL_N] = {[MH_REL_IGN] = ign};
	mh_rel_init(rc, dossiers);
	mh_gd_init(gc, geo, "essai.gtx");

	/* Terrain IGN synthétique : valeur de la fonction affine, système NGF-IGN69. */
	double h;
	mh_alt_datum d;
	const char *det;
	CHECK(mh_malt_terrain(rc, lat, lon, 0, &h, &d, &det) == MH_MALT_OK && proche(h, z_synth(x, y), 0.006) &&
	      d == MH_ALT_NGF_IGN69);
	/* Hors de la dalle (Lyon) : hors couverture, jamais une autre altitude. */
	CHECK(mh_malt_terrain(rc, 45.76, 4.84, 0, &h, &d, &det) == MH_MALT_E_RELIEF_HORS && !strcmp(det, "tuile_absente"));
	CHECK(mh_malt_terrain(rc, NAN, 4.84, 0, &h, &d, &det) == MH_MALT_E_ENTREE);
	CHECK(mh_malt_terrain(rc, 95.0, 4.84, 0, &h, &d, &det) == MH_MALT_E_ENTREE);

	/* Altitude de la source : donnée par la source si elle existe, sinon le relief. */
	mh_meteo_obs o = {.a_p = true, .p_hpa = 1000.0};
	mh_malt_origine orig;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_OK && orig == MH_MALT_ORIG_RELIEF_IGN &&
	      proche(h, z_synth(x, y), 0.006));
	o.a_h = true;
	o.h_ref_m = 123.0;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_OK && orig == MH_MALT_ORIG_SOURCE && h == 123.0);
	o.h_ref_m = 20000.0;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_E_ALTITUDE);
	o.h_ref_m = NAN;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_E_ALTITUDE);
	/* Source sans altitude ET point hors relief : refus (rien de deviné). */
	o.a_h = false;
	CHECK(mh_malt_h_source(&o, rc, 45.76, 4.84, 0, &h, &orig, &det) == MH_MALT_E_RELIEF_HORS);

	/* Antenne : h_ellipsoidale − N (géoïde synthétique, exact par interpolation bilinéaire). */
	double ha;
	mh_gd_id id;
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, lat, lon, 100.0, 0, &ha, &id, &det) == MH_MALT_OK &&
	      id == MH_GD_PERSO && proche(ha, 100.0 - n_synth(lat, lon), 1e-3));
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, lat, lon, NAN, 0, &ha, &id, &det) == MH_MALT_E_ENTREE);
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, NAN, lon, 100.0, 0, &ha, &id, &det) == MH_MALT_E_ENTREE);
	CHECK(mh_malt_antenne(gc, 99, pays_fra, nullptr, lat, lon, 100.0, 0, &ha, &id, &det) == MH_MALT_E_ENTREE);
	/* Hors de la grille synthétique (Antilles) : refus « geoide » avec la raison. */
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, 16.0, -61.0, 100.0, 0, &ha, &id, &det) == MH_MALT_E_GEOIDE &&
	      !strcmp(det, "hors_grille"));
	/* Modèle RAF20 absent du dossier : refus, jamais un autre modèle en silence. */
	CHECK(mh_malt_antenne(gc, MH_GD_RAF20, pays_fra, nullptr, lat, lon, 100.0, 0, &ha, &id, &det) == MH_MALT_E_GEOIDE &&
	      id == MH_GD_RAF20 && !strcmp(det, "grille_absente"));
	CHECK(mh_malt_antenne(gc, MH_GD_AUTO, pays_fra, nullptr, lat, lon, 100.0, 0, &ha, &id, &det) == MH_MALT_E_GEOIDE);
	/* Hauteur ellipsoïdale aberrante. */
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, lat, lon, 99999.0, 0, &ha, &id, &det) == MH_MALT_E_ENTREE);

	/* De bout en bout : source sans altitude (sol IGN synthétique), antenne 40 m plus bas, plafond 100 m. */
	double hs, hant;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &hs, &orig, &det) == MH_MALT_OK);
	CHECK(mh_malt_antenne(gc, MH_GD_PERSO, pays_fra, nullptr, lat, lon, hs - 40.0 + n_synth(lat, lon), 0, &hant, &id, &det) ==
	      MH_MALT_OK);
	CHECK(proche(hant, hs - 40.0, 1e-3));
	mh_malt_reglage g = {.ecart_max_m = 100.0, .methode = MH_MALT_AUTO};
	mh_malt_corr q;
	CHECK(mh_malt_corriger_p(&g, 1000.0, true, 12.0, hs, orig, hant, &q) == MH_MALT_OK && q.origine_h_source == MH_MALT_ORIG_RELIEF_IGN &&
	      q.apres > 1000.0 && proche(q.ecart_m, -40.0, 1e-3));
	g.ecart_max_m = 30.0;
	CHECK(mh_malt_corriger_p(&g, 1000.0, true, 12.0, hs, orig, hant, &q) == MH_MALT_E_ECART);

	/* Relief non installé : refus clair. */
	mh_rel_vider(rc);
	const char *aucun[MH_REL_N] = {0};
	mh_rel_init(rc, aucun);
	CHECK(mh_malt_terrain(rc, lat, lon, 0, &h, &d, &det) == MH_MALT_E_RELIEF_NON_INSTALLE && !strcmp(det, "dossier_absent"));
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_E_RELIEF_NON_INSTALLE);
	/* Mais une source qui donne son altitude n'a pas besoin du relief. */
	o.a_h = true;
	o.h_ref_m = 300.0;
	CHECK(mh_malt_h_source(&o, rc, lat, lon, 0, &h, &orig, &det) == MH_MALT_OK && h == 300.0);
	/* Dossier de relief vide (existe, aucune dalle). */
	char vide[64];
	snprintf(vide, sizeof vide, "%s/vide", racine);
	CHECK(mkdir(vide, 0700) == 0);
	const char *dv[MH_REL_N] = {[MH_REL_IGN] = vide};
	mh_rel_vider(rc);
	mh_rel_init(rc, dv);
	CHECK(mh_malt_terrain(rc, lat, lon, 0, &h, &d, &det) == MH_MALT_E_RELIEF_HORS);

	mh_rel_vider(rc);
	mh_gd_vider(gc);
	free(rc);
	free(gc);
	/* Nettoyage du dossier temporaire. */
	char cmd[128];
	snprintf(cmd, sizeof cmd, "rm -rf '%s'", racine);
	CHECK(system(cmd) == 0);
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "--tableau")) {
		char t[4096];
		tableau(t, sizeof t);
		fputs(t, stdout);
		return 0;
	}
	formules();
	valeurs();
	reglage();
	altitudes();
	if (argc >= 2)
		tableau_guide(argv[1]);
	printf("test_meteo_alt : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
