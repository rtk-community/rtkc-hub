/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : valeur du réglage de conservation lue en base (clé « conservation:jours » de la
 * table `settings`, src/conservation.c, mh_conservation_reglage_lire), puis calcul des durées.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; résultat déterministe ;
 * une valeur acceptée est toujours de 1 à 182 ; quelle que soit l'entrée, aucune durée calculée ne
 * dépasse 182 jours (jamais 183) ni le réglage accepté. Même entrée lue comme réglage des positions
 * journalières des bases (« conservation:positions_bases ») : acceptée seulement de 120 à 3 650 jours.
 * Même entrée lue comme réglage des traces des rovers (« rovers:traces ») : acceptée seulement de 0 à
 * 8 784 heures ; puis comme ROVER_TRACK_HOURS (texte jusqu'au premier octet nul) : jamais négative ni
 * au-delà de 8 784, 0 si elle est illisible. Même entrée lue comme réglage des demandes à l'assistant
 * IA (« ia:demandes_jours ») : acceptée seulement de 1 à 182 jours ; la durée appliquée ne dépasse ni
 * le réglage, ni 30 jours sans réglage, ni le plafond ; la ligne entière ne part jamais avant 31 jours.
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
	/* Traces des rovers. */
	int32_t t1 = -1, t2 = -1;
	bool rt1 = mh_traces_reglage_lire(txt, size, &t1), rt2 = mh_traces_reglage_lire(txt, size, &t2);
	if (rt1 != rt2 || t1 != t2 || (rt1 ? !mh_traces_heures_valides(t1) : t1 != -1) ||
	    (size > MH_CONSERVATION_REGLAGE_MAX && rt1))
		abort();
	/* Demandes à l'assistant IA. */
	int32_t i1 = -1, i2 = -1;
	bool ri1 = mh_ia_demandes_reglage_lire(txt, size, &i1), ri2 = mh_ia_demandes_reglage_lire(txt, size, &i2);
	if (ri1 != ri2 || i1 != i2 || ri1 != ra || (ri1 ? !mh_ia_demandes_jours_valides(i1) || i1 != a : i1 != -1) ||
	    (size > MH_CONSERVATION_REGLAGE_MAX && ri1))
		abort();
	int32_t ij = mh_ia_demandes_jours(ri1 ? i1 : r, c.plafond), il = mh_ia_demandes_ligne_jours(ij);
	if (!mh_ia_demandes_jours_valides(ij) || ij > c.plafond || (ri1 && ij > i1) ||
	    (!ri1 && !mh_ia_demandes_jours_valides(r) && ij > MH_IA_DEMANDES_DEFAUT_JOURS) ||
	    il < MH_IA_DEMANDES_CHIFFRES_JOURS || il < ij || il > MH_CONSERVATION_MAX_JOURS)
		abort();
	char *z = malloc(size + 1);
	if (!z) {
		free(txt);
		return 0;
	}
	if (size)
		memcpy(z, data, size);
	z[size] = '\0';
	bool lue, ill;
	int32_t e = mh_traces_env(z, &lue, &ill);
	if (e < 0 || e > MH_TRACES_MAX_HEURES || (ill && (e != 0 || !lue)) || (!lue && (e != 0 || z[0] != '\0')))
		abort();
	mh_traces_origine o;
	int32_t v = mh_traces_resoudre(size > 0, rt1, rt1 ? t1 : 0, lue, e, &o);
	if (v < 0 || v > MH_TRACES_MAX_HEURES || (size > 0 ? o != MH_TRACES_REGLAGE || v != (rt1 ? t1 : 0) : false))
		abort();
	free(z);
	free(txt);
	return 0;
}
