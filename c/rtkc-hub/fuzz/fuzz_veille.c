/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz du relevé de la veille (src/veille.c) : fichier d'un dossier où un conteneur écrit. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "veille.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *r = json_loadb((const char *)data, size, 0, nullptr);
	json_t *v = mh_veille_vue(r, 1800000000);
	char *t = json_dumps(v, JSON_COMPACT);
	/* Seulement des valeurs contrôlées : une taille fixe, quoi que contienne le fichier. */
	if (!t || !json_string_value(json_object_get(v, "etat")) || strlen(t) > 160)
		abort();
	free(t);
	json_decref(v);
	json_decref(r);
	return 0;
}
