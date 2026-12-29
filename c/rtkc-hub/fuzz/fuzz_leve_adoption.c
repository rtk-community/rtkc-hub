/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : résultat de levé relu en base (src/leve_adoption_texte.c), puis décision.
 * Propriétés : jamais de plantage ; accepté veut dire sans raison et toutes les valeurs présentes ;
 * tout autre verdict a au moins une raison et un texte dans chaque langue.
 */
#include <stdint.h>
#include <stdlib.h>

#include "leve_adoption_texte.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *r = json_loadb((const char *)data, size, JSON_DECODE_ANY, nullptr);
	mh_leve_qualite q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_juger(&q);
	json_t *a = mh_leve_avis(&q, &d);
	if (!a || (d.verdict == MH_LEVE_ACCEPTE) != (d.n == 0) || d.n > MH_LEVE_N_RAISONS)
		abort();
	if (d.verdict == MH_LEVE_ACCEPTE && !(q.controle && q.retenue && q.antenne && q.epoques && q.sigma))
		abort();
	if (d.n && (!json_string_length(json_object_get(a, "fr")) || !json_string_length(json_object_get(a, "en")) ||
		    json_array_size(json_object_get(a, "reasons")) != d.n))
		abort();
	json_decref(a);
	json_decref(r);
	return 0;
}
