/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : mouvement des bases (src/mouvement.c, propre au hub C). Les positions viennent
 * de la table base_ppp (suivi PPP) : on les prend ici comme des doubles quelconques (NaN, infinis,
 * dates égales ou énormes). Entrée : un octet de découpe, puis des quadruplets (jour, x, y, z) de
 * doubles bruts, répartis entre quelques bases.
 * Propriétés : jamais de plantage ni de comportement indéfini ; une vitesse estimée est finie ; un
 * verdict « comme » ou « autrement » a une comparaison et une norme finie.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mouvement.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

enum { BASES = 4 };

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	unsigned decoupe = data[0];
	data++;
	size--;
	size_t n = size / sizeof(mh_mv_point);
	if (n > 4096)
		n = 4096;
	mh_mv_point *p = malloc((n ? n : 1) * sizeof *p);
	if (!p)
		return 0;
	if (n)
		memcpy(p, data, n * sizeof *p);
	/* Rendre une partie des points plausibles, pour aller au-delà du filtre de rayon. */
	for (size_t i = 0; i < n; i++)
		if (decoupe & 1) {
			p[i].x = 4.2e6 + fmod(isfinite(p[i].x) ? p[i].x : 0.0, 10.0);
			p[i].y = 1.7e5 + fmod(isfinite(p[i].y) ? p[i].y : 0.0, 10.0);
			p[i].z = 4.78e6 + fmod(isfinite(p[i].z) ? p[i].z : 0.0, 10.0);
			p[i].jour = fmod(isfinite(p[i].jour) ? p[i].jour : 0.0, 1000.0);
		}
	mh_mv_base b[BASES];
	memset(b, 0, sizeof b);
	size_t debut = 0;
	for (int k = 0; k < BASES; k++) {
		size_t fin = k == BASES - 1 ? n : debut + (n - debut) * (size_t)((decoupe >> 1) % 4 + 1) / 5;
		if (mh_mv_estimer(p + debut, fin - debut, &b[k].v) != 0)
			goto out;
		if (b[k].v.estimee && (!isfinite(b[k].v.ve) || !isfinite(b[k].v.vn)))
			abort();
		b[k].plaque = (int)((decoupe >> (k + 3)) % 2) * 3 - (k == 3);
		b[k].mobile = k == 2 && (decoupe & 0x80);
		debut = fin;
	}
	if (mh_mv_evaluer(b, BASES) != 0)
		goto out;
	for (int k = 0; k < BASES; k++)
		if (b[k].etat != MH_MV_NON_MESURE && (!b[k].comparaison || !isfinite(b[k].principal.ecart)))
			abort();
out:
	free(p);
	return 0;
}
