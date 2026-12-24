/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz du suivi d'une mise à jour (src/maj_suivi.c) : fichier d'un dossier où un conteneur écrit. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "maj_suivi.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *s = json_loadb((const char *)data, size, 0, nullptr);
	json_t *v = mh_maj_vue(s, 1000.0);
	char *t = json_dumps(v, JSON_COMPACT);
	/* La vue ne contient que des valeurs contrôlées : jamais plus longue que le fichier permis. */
	if (!t || !json_string_value(json_object_get(v, "etat")) || (size <= MH_MAJ_MAX && strlen(t) > 2 * MH_MAJ_MAX))
		abort();
	free(t);
	json_decref(v);
	json_decref(s);
	return 0;
}
