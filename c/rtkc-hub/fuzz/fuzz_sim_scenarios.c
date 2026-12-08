/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des scénarios de métier (src/sim_scenarios.c) sur ce qui vient de l'extérieur : le nom
 * d'un scénario (ligne de commande, fichier de flotte), la graine, l'altitude du sol, la cadence
 * GGA imposée et le découpage du temps. Propriétés vérifiées : pas d'erreur mémoire ni de
 * comportement indéfini ; un nom reconnu se relit à l'identique ; avec les paramètres du
 * scénario, positions et qualités restent valides (0, 1, 4 ou 5) ; deux découpages du même
 * temps donnent les mêmes compteurs.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sim_scenarios.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	int s = mh_scenario_parse((const char *)data, size);
	if (s >= 0) {
		const char *nom = mh_scenario_nom((mh_scenario)s);
		if (mh_scenario_parse(nom, strlen(nom)) != s)
			abort();
	}
	if (size < 26)
		return 0;
	uint64_t graine;
	double sol, hz;
	memcpy(&graine, data, 8);
	memcpy(&sol, data + 8, 8);
	memcpy(&hz, data + 16, 8);
	mh_scenario sc = (mh_scenario)(data[24] % MH_SC_NB);
	if (!isfinite(sol) || fabs(sol) > 1e5)
		sol = 0.0;
	mh_trajectoire a, b;
	mh_trajectoire_new(&a, sc, graine, sol);
	mh_trajectoire_new(&b, sc, graine, sol);
	mh_trajectoire_imposer_gga_hz(&a, hz);
	mh_sc_evenements ea = {0}, eb = {0};
	/* découpage tiré des octets suivants, jusqu'à 2 h simulées */
	double cible = 0.0;
	for (size_t i = 25; i < size && cible < 7200.0; i++) {
		cible += (double)data[i] * 0.37;
		mh_trajectoire_avancer_jusqu_a(&a, cible, &ea);
		mh_sc_echantillon e = mh_trajectoire_echantillon(&a);
		if (!isfinite(e.est_m) || !isfinite(e.nord_m) || !isfinite(e.alt_m))
			abort();
		if (!(e.qualite == 0 || e.qualite == 1 || e.qualite == 4 || e.qualite == 5))
			abort();
	}
	while (b.t + b.en_attente < a.t + a.en_attente - 1e-9) {
		double d = fmin(1.0, a.t + a.en_attente - b.t - b.en_attente);
		mh_trajectoire_avancer(&b, d, &eb);
		if (d < 1e-6)
			break;
	}
	if (!ea.oom && !eb.oom && a.t == b.t && (a.compteurs.arrets != b.compteurs.arrets || ea.n != eb.n))
		abort();
	double lat, lon;
	mh_trajectoire_position(&a, (double)data[24] - 90.0, (double)data[25] * 1.4, &lat, &lon);
	if (!isfinite(lat) || !isfinite(lon))
		abort();
	mh_sc_evenements_free(&ea);
	mh_sc_evenements_free(&eb);
	return 0;
}
