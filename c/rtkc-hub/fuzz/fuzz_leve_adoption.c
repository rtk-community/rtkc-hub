/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : résultat de levé relu en base (src/leve_adoption_texte.c), puis décision.
 * Propriétés : jamais de plantage ; accepté veut dire sans raison et toutes les valeurs présentes, donc
 * jamais un levé sans « mesures_n » ; un objet « mesures_n » se relit à l'identique ;
 * tout autre verdict a au moins une raison et un texte dans chaque langue.
 */
#include <stdint.h>
#include <stdlib.h>

#include "leve_adoption_texte.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *r = json_loadb((const char *)data, size, JSON_DECODE_ANY, nullptr);
	mh_leve_mesures q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_controler(&q);
	json_t *a = mh_leve_avis(&q, &d);
	if (!a || (d.verdict == MH_LEVE_ACCEPTE) != (d.n == 0) || d.n > MH_LEVE_N_RAISONS)
		abort();
	if (d.verdict == MH_LEVE_ACCEPTE &&
	    (q.ancien || !q.antenne || q.satellites_dans_table == MH_LEVE_NON || q.satellites_dans_table == MH_LEVE_INCONNU || !(q.duree_h >= 23 && q.trou_h <= 2 && q.part_5gps >= 0.95 && q.part_4gal >= 0.8 && q.ecart_plan_m <= 0.01 &&
					 q.ecart_haut_m <= 0.02 && q.moities_plan_m <= 0.02 && q.moities_haut_m <= 0.03 && q.sigma_plan_m <= 0.01)))
		abort();
	json_t *o = mh_leve_mesures_json(&q, MH_LEVE_CLES_TOUTES);
	mh_leve_mesures q2 = mh_leve_mesures_vides();
	mh_leve_mesures_relire(o, &q2);
	mh_leve_decision d2 = mh_leve_controler(&q2);
	if (!o || (!q.ancien && (d2.verdict < d.verdict)))
		abort();
	json_decref(o);
	if (d.n && (!json_string_length(json_object_get(a, "fr")) || !json_string_length(json_object_get(a, "en")) ||
		    json_array_size(json_object_get(a, "reasons")) != d.n))
		abort();
	json_decref(a);
	json_decref(r);
	return 0;
}
