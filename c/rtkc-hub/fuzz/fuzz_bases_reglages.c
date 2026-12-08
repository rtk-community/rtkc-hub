/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : valeur du réglage « bases:vigie » lue en base (src/bases_reglages.c, propre au
 * hub C). Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; résultat
 * déterministe ; un document refusé laisse tout désactivé ; rien n'est activé sans le mot `true`.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_reglages.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool contient_true(const char *s, size_t n)
{
	for (size_t i = 0; i + 4 <= n; i++)
		if (!memcmp(s + i, "true", 4))
			return true;
	return false;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size ? size : 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	mh_bases_reglages a, b;
	bool ra = mh_bases_reglages_lire(txt, size, &a), rb = mh_bases_reglages_lire(txt, size, &b);
	if (ra != rb || a.journal != b.journal || a.notify_owner != b.notify_owner)
		abort();
	if (!ra && (a.journal || a.notify_owner))
		abort();
	if ((a.journal || a.notify_owner) && !contient_true(txt, size))
		abort();
	free(txt);
	return 0;
}
