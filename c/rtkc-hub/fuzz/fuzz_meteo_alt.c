/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées numériques de la correction d'altitude (src/meteo_alt.c) :
 *   octet 0 = 0 : cinq réels de 64 bits (pression, température, altitude source, altitude antenne,
 *                 plafond) bruts, NaN et infinis compris, et un octet de méthode : la valeur corrigée
 *                 est finie et dans les bornes, ou refusée avec une raison ; la qualité est cohérente
 *                 (écart = antenne − source, plafond respecté, incertitude finie ≥ 0) ; aller-retour
 *                 (pression corrigée puis ramenée avec la température corrigée) à 1e-6 près ;
 *   octet 0 >= 1 : réglage JSON gardé en base, relu strictement, réécrit et relu à l'identique.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "meteo_alt.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void nombres(const uint8_t *d, size_t n)
{
	double v[5] = {950.0, 10.0, 500.0, 400.0, 1000.0};
	uint8_t m = 0;
	if (n >= 1) {
		m = d[0];
		d++;
		n--;
	}
	for (size_t i = 0; i < 5 && n >= 8; i++, d += 8, n -= 8)
		memcpy(&v[i], d, 8);
	mh_malt_reglage g = {.ecart_max_m = v[4], .methode = (mh_malt_methode)(m % 3)};
	mh_malt_corr q;
	bool a_t = (m & 0x80) == 0;
	mh_malt_etat e = mh_malt_corriger_p(&g, v[0], a_t, v[1], v[2], MH_MALT_ORIG_SOURCE, v[3], &q);
	if (e == MH_MALT_OK) {
		if (!q.corrigee || !isfinite(q.apres) || q.apres < MH_METEO_P_MIN || q.apres > MH_METEO_P_MAX ||
		    !isfinite(q.incertitude) || q.incertitude < 0.0 || fabs(q.ecart_m) > q.plafond_m ||
		    q.ecart_m != v[3] - v[2] || q.methode == MH_MALT_AUTO || q.avant != v[0])
			abort();
		if (q.methode == MH_MALT_TEMPERATURE && a_t) {
			double t2, p2;
			if (mh_malt_t_gradient(v[1], v[2], v[3], MH_MALT_GRADIENT, &t2) &&
			    mh_malt_p_temperature(q.apres, t2, v[3], v[2], &p2) && fabs(p2 - v[0]) > 1e-6 * v[0])
				abort();
		}
	} else if (q.corrigee || q.apres != 0.0) {
		abort();
	}
	mh_malt_etat et = mh_malt_corriger_t(&g, v[1], v[2], MH_MALT_ORIG_RELIEF_IGN, v[3], &q);
	if (et == MH_MALT_OK && (!isfinite(q.apres) || !isfinite(q.incertitude) || q.incertitude < 0.0))
		abort();
	mh_meteo_obs in = {.a_p = true, .a_t = a_t, .a_rh = true, .a_h = true, .p_hpa = v[0], .t_c = v[1],
			   .rh_pct = 50.0, .h_ref_m = v[2]}, out;
	mh_malt_etat eo = mh_malt_corriger_obs(&g, &in, v[2], MH_MALT_ORIG_SOURCE, v[3], &out, nullptr, nullptr);
	if (eo == MH_MALT_OK) {
		if (out.a_rh || !out.a_h || out.h_ref_m != v[3] || (!out.a_p && !out.a_t))
			abort();
	} else if (out.a_p || out.a_t || out.a_rh || out.a_h) {
		abort();
	}
	double p;
	if (mh_malt_p_standard(v[0], v[2], v[3], &p) && !isfinite(p))
		abort();
	double u;
	if (mh_malt_incertitude_p(v[0], v[1], v[2], v[3], &u) && (!isfinite(u) || u < 0.0))
		abort();
}

static void reglage(const uint8_t *d, size_t n)
{
	json_t *j = json_loadb((const char *)d, n, JSON_REJECT_DUPLICATES, nullptr);
	mh_malt_reglage g;
	if (mh_malt_reglage_de_json(j, &g)) {
		if (!mh_malt_reglage_ok(&g, nullptr, 0))
			abort();
		json_t *w = mh_malt_reglage_vers_json(&g);
		mh_malt_reglage h;
		if (!w || !mh_malt_reglage_de_json(w, &h) || h.ecart_max_m != g.ecart_max_m || h.methode != g.methode)
			abort();
		json_decref(w);
	} else if (g.ecart_max_m != 0.0 || g.methode != MH_MALT_AUTO) {
		abort();
	}
	json_decref(j);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	if (data[0] == 0)
		nombres(data + 1, size - 1);
	else
		reglage(data, size);
	return 0;
}
