/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : réponse de /adm/api/v1/livesources du caster (entrée extérieure), lue par
 * src/bases_live.c (GET /api/v1/bases-live, propre au hub C). Propriétés : jamais de plantage, de
 * lecture hors de l'entrée ni de fuite ; résultat déterministe ; ensemble trié, sans doublon, sans
 * nom vide ; chaque nom rendu est retrouvé ; rien n'est rendu pour un texte illisible.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_live.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_live_set a, b;
	int ra = mh_live_parse((const char *)data, size, &a), rb = mh_live_parse((const char *)data, size, &b);
	if (ra != rb || a.n != b.n)
		abort();
	if (ra != 0 && a.n != 0)
		abort();
	for (size_t i = 0; i < a.n; i++) {
		if (!a.v[i][0] || strcmp(a.v[i], b.v[i]) || !mh_live_has(&a, a.v[i], strlen(a.v[i])))
			abort();
		if (i && strcmp(a.v[i - 1], a.v[i]) >= 0)
			abort();
	}
	/* L'entrée elle-même, prise comme nom, ne fait jamais lire hors de ses octets. */
	(void)mh_live_has(&a, (const char *)data, size);
	mh_live_free(&a);
	mh_live_free(&b);
	return 0;
}
