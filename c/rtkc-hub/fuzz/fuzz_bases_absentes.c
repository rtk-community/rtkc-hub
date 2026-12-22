/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : texte du réglage « bases:table_sources » lu dans `settings` (src/bases_absentes.c,
 * propre au hub C) et valeur de la variable d'horloge d'essai. Propriétés : jamais de lecture hors de
 * l'entrée ; la durée rendue est toujours dans les bornes ; un texte refusé rend les défauts ; le
 * décalage rendu ne dépasse jamais dix ans.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_absentes.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_ba_reglage g;
	bool ok = mh_ba_lire((const char *)data, size, &g);
	if (!mh_ba_jours_ok(g.jours))
		abort();
	if (!ok && (g.relayees || g.jours != MH_BA_JOURS_DEFAUT || !g.fermer_alertes))
		abort();
	char *txt = malloc(size + 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	txt[size] = 0;
	int64_t d = mh_ba_decalage(txt);
	if (d > 315576000 || d < -315576000)
		abort();
	free(txt);
	return 0;
}
