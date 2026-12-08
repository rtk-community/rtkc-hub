/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : hauteur d'une base à partir de sa position de référence, telle qu'elle a été
 * saisie ou reçue (src/bases_hauteur.c, propre au hub C). Entrée : trois doubles bruts.
 * Propriétés : jamais de plantage ni de comportement indéfini ; une hauteur rendue est finie,
 * entre −100 km et +100 km (bornes de rayon), et reste inchangée si la position est refusée.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_hauteur.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	double v[3] = {0};
	memcpy(v, data, size < sizeof v ? size : sizeof v);
	double h = 12345.0;
	if (mh_base_hauteur(v[0], v[1], v[2], &h)) {
		if (!isfinite(h) || h < -1.0e5 || h > 1.0e5)
			abort();
	} else if (h != 12345.0) {
		abort();
	}
	return 0;
}
