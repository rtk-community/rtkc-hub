/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : fichier d'état de caster-bascule relu par le hub (secours_caster.c), écrit par
 * un autre programme. Propriétés : jamais de plantage ; un refus ne rend aucun objet ; un fichier
 * accepté donne un objet de 18 clés, et ce même objet, réécrit, est accepté de nouveau à
 * l'identique (aucune valeur hors bornes ne passe).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "secours_caster.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *o = nullptr;
	char err[160];
	if (mh_sc_analyser((const char *)data, size, &o, err, sizeof err) != 0) {
		if (o != nullptr)
			abort();
		return 0;
	}
	if (!json_is_object(o) || json_object_size(o) != 18)
		abort();
	char *t = json_dumps(o, JSON_COMPACT);
	if (!t)
		abort();
	json_t *p = nullptr;
	if (mh_sc_analyser(t, strlen(t), &p, err, sizeof err) != 0 || !json_equal(o, p))
		abort();
	free(t);
	json_decref(p);
	json_decref(o);
	return 0;
}
