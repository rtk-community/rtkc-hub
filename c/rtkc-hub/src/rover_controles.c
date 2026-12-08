/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Interrupteurs des contrôles automatiques des rovers : fonctions pures (voir rover_controles.h).
 */
#include "rover_controles.h"

#include <string.h>

const char *const MH_RC_CODES[MH_RC_N] = {"saut_position",	"gga_invalides", "gga_absente",
					  "gga_trop_frequente", "hors_couverture", "position_fixe",
					  "sessions_multiples", "reconnexions"};

int mh_rc_indice(const char *code, size_t n)
{
	if (!code)
		return -1;
	for (int i = 0; i < MH_RC_N; i++)
		if (strlen(MH_RC_CODES[i]) == n && !memcmp(MH_RC_CODES[i], code, n))
			return i;
	return -1;
}

bool mh_rc_coupe(uint32_t coupes, const char *code)
{
	int i = code ? mh_rc_indice(code, strlen(code)) : -1;
	return i >= 0 && (coupes & (UINT32_C(1) << i)) != 0;
}
