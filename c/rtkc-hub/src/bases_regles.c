/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases : fonctions pures (voir bases_regles.h).
 */
#include "bases_regles.h"

#include <math.h>
#include <string.h>

const char *const MH_BR_CODES[MH_BR_N] = {"muette", "deplacee", "hors_plaque", "altitude", "mobile", "mer"};

int mh_br_indice(const char *code, size_t n)
{
	if (!code)
		return -1;
	for (int i = 0; i < MH_BR_N; i++)
		if (strlen(MH_BR_CODES[i]) == n && !memcmp(MH_BR_CODES[i], code, n))
			return i;
	return -1;
}

bool mh_br_coupe(uint32_t coupes, const char *code)
{
	int i = code ? mh_br_indice(code, strlen(code)) : -1;
	return i >= 0 && (coupes & (UINT32_C(1) << i)) != 0;
}

bool mh_br_altitude_hors(double du)
{
	return isfinite(du) && fabs(du) > MH_BR_ALTITUDE_M;
}

bool mh_br_mer_declaree(const char *situation)
{
	return situation && (!strcmp(situation, "offshore") || !strcmp(situation, "mobile"));
}
