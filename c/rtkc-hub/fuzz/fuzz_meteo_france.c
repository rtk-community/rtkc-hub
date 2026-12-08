/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de l'analyseur Météo-France (src/meteo_france.c) : réponse JSON ou CSV non fiable.
 * Les 4 premiers octets choisissent la cellule, la distance permise et la hauteur de la base ; le
 * reste est la réponse. Invariants : si la réponse est acceptée, les valeurs sont dans les bornes
 * plausibles, datées, et la station est à la distance permise ; sinon aucune valeur n'est gardée.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "meteo_france.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

#define NOW 1797206400LL

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 4)
		return 0;
	mh_meteo_cellule c = {.lat_cd = (int32_t)(data[0] * 70 - 8900), .lon_cd = (int32_t)(data[1] * 140 - 17800),
			      .pas_cd = 10};
	mh_mf_params p;
	mh_mf_params_defaut(&p);
	p.dist_max_km = 1.0 + data[2] % 200;
	double h = data[3] & 1 ? NAN : (double)(data[3] * 10);
	mh_meteo_obs o = {.a_p = true, .a_t = true, .a_rh = true, .a_h = true, .t_valid = 7};
	mh_mf_choix ch;
	char err[120];
	mh_meteo_an r = mh_mf_analyser((const char *)data + 4, size - 4, NOW, &c, &p, h, &o, &ch, err, sizeof err);
	if (r == MH_METEO_AN_OK) {
		char e2[120];
		if (!o.a_p || o.t_valid < 946684800 || o.t_valid > NOW + 600 || !mh_meteo_bornes_ok(&o, e2, sizeof e2) ||
		    ch.dist_km > p.dist_max_km + 1e-9 || ch.age_s > p.age_max_s || ch.n_enreg == 0 || strlen(ch.station) > 15)
			__builtin_trap();
		if (o.a_h && isfinite(h) && fabs(o.h_ref_m - h) > p.ecart_alt_max_m + 1e-9)
			__builtin_trap();
	} else if (o.a_p || o.a_t || o.a_rh || o.a_h || o.t_valid != 0) {
		__builtin_trap();
	}
	if (strlen(err) >= sizeof err)
		__builtin_trap();
	return 0;
}
