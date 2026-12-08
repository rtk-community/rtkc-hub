/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : rapport de violation envoyé par un navigateur, sans compte, à
 * POST /api/v1/security/csp-reports (src/csp_releve.c, mh_csp_rapport_cle). Propriétés : jamais de
 * plantage, de lecture hors de l'entrée ni de fuite ; résultat déterministe ; une clé rendue est
 * toujours faite de quatre mots des listes fermées (donc jamais d'un texte du rapport).
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "csp_releve.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* Copie de la taille exacte : une lecture au-delà est vue par ASan. */
	char *corps = malloc(size ? size : 1);
	if (!corps)
		return 0;
	if (size)
		memcpy(corps, data, size);
	char a[MH_CSP_CLE_MAX], b[MH_CSP_CLE_MAX], mots[4][24];
	bool ra = mh_csp_rapport_cle(corps, size, a), rb = mh_csp_rapport_cle(corps, size, b);
	if (ra != rb || strcmp(a, b) != 0)
		abort();
	if (ra ? !mh_csp_cle_valide(a, mots) : a[0] != 0)
		abort();
	if (size > MH_CSP_RAPPORT_MAX && ra)
		abort();
	free(corps);
	return 0;
}
