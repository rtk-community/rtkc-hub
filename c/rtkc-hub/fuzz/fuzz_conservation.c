/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : valeur du réglage de conservation lue en base (clé « conservation:jours » de la
 * table `settings`, src/conservation.c, mh_conservation_reglage_lire), puis calcul des durées.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; résultat déterministe ;
 * une valeur acceptée est toujours de 1 à 182 ; quelle que soit l'entrée, aucune durée calculée ne
 * dépasse 182 jours (jamais 183) ni le réglage accepté. Même entrée lue comme réglage des positions
 * journalières des bases (« conservation:positions_bases ») : acceptée seulement de 120 à 3 650 jours.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "conservation.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	char *txt = malloc(size ? size : 1);
	if (!txt)
		return 0;
	if (size)
		memcpy(txt, data, size);
	int32_t a = -1, b = -1;
	bool ra = mh_conservation_reglage_lire(txt, size, &a), rb = mh_conservation_reglage_lire(txt, size, &b);
	if (ra != rb || a != b)
		abort();
	if (ra ? !mh_conservation_jours_valides(a) : a != -1)
		abort();
	if (size > MH_CONSERVATION_REGLAGE_MAX && ra)
		abort();
	int32_t p = -1;
	bool rp = mh_positions_bases_reglage_lire(txt, size, &p);
	if (rp ? !mh_positions_bases_jours_valides(p) : p != -1)
		abort();
	if (size > MH_CONSERVATION_REGLAGE_MAX && rp)
		abort();
	/* RETENTION_DAYS tiré des 8 premiers octets : durées toujours dans le plafond. */
	int64_t r = 0;
	memcpy(&r, txt, size < sizeof r ? size : sizeof r);
	mh_conservation c;
	mh_conservation_calculer(r, ra ? a : 0, &c);
	int32_t plafond = ra ? a : MH_CONSERVATION_MAX_JOURS;
	if (c.plafond != plafond || c.series < 0 || c.series > plafond || c.longues < 0 || c.longues > plafond ||
	    (r >= 1) != (c.series >= 1) || c.longues < c.series)
		abort();
	/* Durée gardée des statistiques : acceptée seulement de 7 à 182, déterministe. */
	int32_t s1 = -1, s2 = -1;
	bool rs1 = mh_conservation_series_lire(txt, size, &s1), rs2 = mh_conservation_series_lire(txt, size, &s2);
	if (rs1 != rs2 || s1 != s2 || (rs1 ? !mh_conservation_series_valides(s1) || !ra || s1 != a : s1 != -1))
		abort();
	int64_t re = mh_conservation_r(r, rs1 ? s1 : 0);
	if (rs1 ? re != s1 : re != r)
		abort();
	free(txt);
	return 0;
}
