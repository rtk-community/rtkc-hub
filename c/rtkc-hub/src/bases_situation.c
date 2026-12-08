/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Situation de l'antenne d'une base (bases_situation.h). */
#include <string.h>

#include "bases_situation.h"

const char *const mh_situations[MH_SITUATIONS_N] = {"roof",	"ground_mast", "pylon",	 "coast",
						     "mountain", "offshore",	"mobile"};

int mh_situation_code(const char *s, size_t n)
{
	if (!s)
		return -1;
	for (int i = 0; i < MH_SITUATIONS_N; i++)
		if (strlen(mh_situations[i]) == n && !memcmp(mh_situations[i], s, n))
			return i;
	return -1;
}
