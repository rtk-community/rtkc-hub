/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : clé `osnma` de la télémétrie d'une Station (src/osnma_hub.c, propre au hub C),
 * entrée extérieure. Un document quelconque est lu en JSON puis vérifié ; s'il est valide, l'alerte
 * en est déduite. Propriétés : jamais de plantage ni de comportement indéfini ; un document valide
 * donne un message qui tient dans son tampon.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "osnma_hub.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *j = json_loadb((const char *)data, size, 0, nullptr);
	if (!j)
		return 0;
	if (mh_osnma_check(j, nullptr) == 0) {
		char msg[96];
		char *d = nullptr;
		(void)mh_osnma_alerte(j, "BASE", msg, sizeof msg, &d);
		if (strlen(msg) >= sizeof msg)
			abort();
		free(d);
	}
	json_decref(j);
	return 0;
}
