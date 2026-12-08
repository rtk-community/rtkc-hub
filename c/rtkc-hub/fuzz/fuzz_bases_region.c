/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : fond de carte GeoJSON et position d'une base (src/bases_region.c, propre au
 * hub C). Entrée : 16 octets (lon, lat en doubles bruts), puis le texte GeoJSON. Propriétés :
 * jamais de plantage, de comportement indéfini ni de fuite ; résultat déterministe ; une entité
 * trouvée contient bien le point.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bases_region.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 16)
		return 0;
	double p[2];
	memcpy(p, data, sizeof p);
	json_t *fc = mh_geo_lire((const char *)data + 16, size - 16);
	if (!fc)
		return 0;
	const json_t *a = mh_geo_trouver(fc, p[0], p[1]), *b = mh_geo_trouver(fc, p[0], p[1]);
	if (a != b)
		abort();
	if (a) {
		bool trouve = false;
		const json_t *fs = json_object_get(fc, "features");
		for (size_t i = 0; !trouve && i < json_array_size(fs); i++) {
			const json_t *f = json_array_get(fs, i);
			trouve = json_object_get(f, "properties") == a && mh_geo_contient(json_object_get(f, "geometry"), p[0], p[1]);
		}
		if (!trouve)
			abort();
	}
	json_decref(fc);
	return 0;
}
