/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : nom du hub reçu du navigateur (src/nom_hub.c, propre au hub C).
 * Propriétés : jamais de lecture hors de l'entrée ; un nom accepté est non vide, sans contrôle
 * ASCII, sans espace en tête, en fin ni doublée, et le nettoyer à nouveau le rend à l'identique.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "nom_hub.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size ? size : 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	char *o = nullptr;
	mh_nom_res r = mh_nom_hub_nettoyer(txt, size, &o);
	free(txt);
	if (r != MH_NOM_OK) {
		if (o)
			abort();
		return 0;
	}
	size_t n = o ? strlen(o) : 0;
	if (n == 0 || n > size || o[0] == ' ' || o[n - 1] == ' ' || strstr(o, "  "))
		abort();
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)o[i] < 0x20 || (unsigned char)o[i] == 0x7F)
			abort();
	char *o2 = nullptr;
	if (mh_nom_hub_nettoyer(o, n, &o2) != MH_NOM_OK || strcmp(o, o2))
		abort();
	free(o2);
	free(o);
	return 0;
}
