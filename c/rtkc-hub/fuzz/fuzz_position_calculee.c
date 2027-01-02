/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : corps envoyé par une Station avec une position calculée
 * (POST /api/v1/station/computed-position, contrat 24) et fichier de seuils. Propriétés : jamais
 * de plantage ; un refus ne rend pas d'objet et a un code et un statut ; des seuils lus restent
 * dans leurs bornes.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "position_calculee.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *v = nullptr;
	char champ[65];
	mh_pc_err e = mh_pc_lire((const char *)data, size, "QVNT", &v, champ);
	if ((e == MH_PC_OK) != (v != nullptr) || strlen(champ) > 64)
		abort();
	if (e != MH_PC_OK && (!*mh_pc_code(e) || mh_pc_statut(e) < 400))
		abort();
	json_decref(v);
	json_t *s = json_loadb((const char *)data, size, 0, nullptr);
	mh_pc_seuils t = mh_pc_seuils_lire(s);
	if (t.voisines_min < 2 || !(t.plan_m > 0) || !(t.haut_m > 0) || !(t.jusqu_a_km > 0))
		abort();
	json_decref(s);
	return 0;
}
