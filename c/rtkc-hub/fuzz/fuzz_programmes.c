/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz du relevé des programmes extérieurs (src/programmes.c) : fichier d'un dossier où un conteneur écrit. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "programmes.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *up = json_loadb((const char *)data, size, JSON_ALLOW_NUL, nullptr);
	json_t *s = json_object();
	if (up)
		json_object_set_new(s, "updates", up);
	mh_programmes_vue(s, 1798200000000000000);
	const json_t *p = json_object_get(json_object_get(s, "updates"), "programs");
	if (p) {
		/* Vue contrôlée : huit programmes, taille bornée, aucun caractère de balise. */
		char *t = json_dumps(p, JSON_COMPACT);
		if (!t || json_array_size(json_object_get(p, "items")) != MH_PROGRAMMES_N || strlen(t) > 1500 || strpbrk(t, "<>&'\\"))
			abort();
		free(t);
	}
	json_decref(s);
	return 0;
}
