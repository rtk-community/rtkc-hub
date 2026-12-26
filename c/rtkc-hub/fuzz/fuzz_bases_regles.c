/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : code de règle reçu dans le chemin de PUT /api/v1/moderation/base-rules/{code}
 * (src/bases_regles.c, propre au hub C). Propriétés : jamais de lecture hors de l'entrée ; un code
 * accepté est exactement un code de la liste ; le masque ne coupe que la règle de ce code (lu comme chaîne C,
 * jusqu'au premier octet nul).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_regles.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size + 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	txt[size] = 0;
	mh_br_page page;
	if (mh_br_curseur(txt, size, &page) && (!page.mp[0] || !page.seq[0] || !page.us[0]))
		abort();
	int i = mh_br_indice(txt, size);
	if (i < -1 || i >= MH_BR_N)
		abort();
	if (i >= 0 && (strlen(MH_BR_CODES[i]) != size || memcmp(MH_BR_CODES[i], txt, size)))
		abort();
	/* mh_br_coupe lit une chaîne C : elle s'arrête au premier octet nul de l'entrée. */
	int j = mh_br_indice(txt, strlen(txt));
	for (int k = 0; k < MH_BR_N; k++) {
		bool c = mh_br_coupe(UINT32_C(1) << k, txt);
		if (c != (j == k))
			abort();
	}
	(void)mh_br_mer_declaree(txt);
	double d;
	if (size >= sizeof d) {
		memcpy(&d, data, sizeof d);
		(void)mh_br_altitude_hors(d);
	}
	free(txt);
	return 0;
}
