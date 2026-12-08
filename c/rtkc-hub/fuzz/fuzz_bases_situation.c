/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : code de situation reçu du navigateur (src/bases_situation.c, propre au hub C).
 * Propriétés : jamais de lecture hors de l'entrée ; un code accepté est exactement un code de la
 * liste.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_situation.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size ? size : 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	int i = mh_situation_code(txt, size);
	if (i < -1 || i >= MH_SITUATIONS_N)
		abort();
	if (i >= 0 && (strlen(mh_situations[i]) != size || memcmp(mh_situations[i], txt, size)))
		abort();
	free(txt);
	return 0;
}
