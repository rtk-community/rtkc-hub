/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durées de conservation de la base du hub C (voir conservation.h). Propre au hub C.
 */
#include <jansson.h>
#include <stdckdint.h>
#include <string.h>

#include "conservation.h"

bool mh_conservation_jours_valides(int64_t j)
{
	return j >= 1 && j <= MH_CONSERVATION_MAX_JOURS;
}

void mh_conservation_calculer(int64_t retention_days, int64_t reglage, mh_conservation *out)
{
	int32_t plafond = mh_conservation_jours_valides(reglage) ? (int32_t)reglage : MH_CONSERVATION_MAX_JOURS;
	out->plafond = plafond;
	out->alertes_ouvertes = plafond > MH_CONSERVATION_PLANCHER_ALERTES ? plafond : MH_CONSERVATION_PLANCHER_ALERTES;
	out->r_ramenee = retention_days > MH_CONSERVATION_MAX_JOURS;
	out->r = retention_days;
	out->r_reglage = false;
	if (retention_days < 1) {
		out->series = 0;
		out->longues = 0;
		return;
	}
	out->series = retention_days < plafond ? (int32_t)retention_days : plafond;
	int64_t q;
	if (ckd_mul(&q, retention_days, (int64_t)4) || q > plafond)
		q = plafond;
	out->longues = (int32_t)q;
}

/* {"jours": N} avec N accepté par valide ; faux sinon. */
static bool lire_jours(const char *txt, size_t n, bool (*valide)(int64_t), int32_t *jours)
{
	if (!txt || n == 0 || n > MH_CONSERVATION_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *j = json_object_get(v, "jours");
		if (json_is_integer(j) && valide((int64_t)json_integer_value(j))) {
			*jours = (int32_t)json_integer_value(j);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

bool mh_conservation_reglage_lire(const char *txt, size_t n, int32_t *jours)
{
	return lire_jours(txt, n, mh_conservation_jours_valides, jours);
}

bool mh_positions_bases_jours_valides(int64_t j)
{
	return j >= MH_POSITIONS_BASES_MIN_JOURS && j <= MH_POSITIONS_BASES_MAX_JOURS;
}

bool mh_positions_bases_reglage_lire(const char *txt, size_t n, int32_t *jours)
{
	return lire_jours(txt, n, mh_positions_bases_jours_valides, jours);
}

bool mh_conservation_series_valides(int64_t j)
{
	return j >= MH_CONSERVATION_SERIES_MIN_JOURS && j <= MH_CONSERVATION_MAX_JOURS;
}

int64_t mh_conservation_r(int64_t retention_days, int64_t reglage_series)
{
	return mh_conservation_series_valides(reglage_series) ? reglage_series : retention_days;
}

bool mh_conservation_series_lire(const char *txt, size_t n, int32_t *jours)
{
	int32_t j;
	if (!mh_conservation_reglage_lire(txt, n, &j) || !mh_conservation_series_valides(j))
		return false;
	*jours = j;
	return true;
}
