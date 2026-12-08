/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : âge des corrections vu par les rovers (src/age_corrections.c, propre au hub C).
 * Entrée extérieure : la valeur du réglage lue en base (clé « bases:age_corrections »).
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture déterministe ;
 * aucune valeur acceptée au-delà de MH_AGEC_REGLAGE_MAX octets ni avec un octet nul ; une valeur
 * refusée laisse le réglage inchangé.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "age_corrections.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	bool a = true, b = false;
	bool ok1 = mh_agec_reglage_lire(s, size, &a);
	bool ok2 = mh_agec_reglage_lire(s, size, &b);
	if (ok1 != ok2 || (ok1 && a != b) || (!ok1 && (!a || b)))
		abort();
	if (ok1 && (size > MH_AGEC_REGLAGE_MAX || memchr(s, '\0', size)))
		abort();
	return 0;
}
