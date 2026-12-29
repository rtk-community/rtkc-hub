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

bool mh_ia_demandes_jours_valides(int64_t j)
{
	return j >= MH_IA_DEMANDES_MIN_JOURS && j <= MH_IA_DEMANDES_MAX_JOURS;
}

int32_t mh_ia_demandes_jours(int64_t reglage, int32_t plafond)
{
	int32_t j = mh_ia_demandes_jours_valides(reglage) ? (int32_t)reglage : MH_IA_DEMANDES_DEFAUT_JOURS;
	return plafond >= 1 && plafond < j ? plafond : j;
}

int32_t mh_ia_demandes_ligne_jours(int32_t jours)
{
	return jours > MH_IA_DEMANDES_CHIFFRES_JOURS ? jours : MH_IA_DEMANDES_CHIFFRES_JOURS;
}

bool mh_ia_demandes_reglage_lire(const char *txt, size_t n, int32_t *jours)
{
	return lire_jours(txt, n, mh_ia_demandes_jours_valides, jours);
}

bool mh_traces_heures_valides(int64_t h)
{
	return h >= 0 && h <= MH_TRACES_MAX_HEURES;
}

bool mh_traces_reglage_lire(const char *txt, size_t n, int32_t *heures)
{
	if (!txt || n == 0 || n > MH_CONSERVATION_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *h = json_object_get(v, "heures");
		if (json_is_integer(h) && mh_traces_heures_valides((int64_t)json_integer_value(h))) {
			*heures = (int32_t)json_integer_value(h);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

int32_t mh_traces_env(const char *s, bool *lue, bool *illisible)
{
	*lue = false;
	*illisible = false;
	if (s == nullptr || *s == '\0')
		return 0;
	*lue = true;
	if (*s == '+')
		s++;
	if (*s == '\0') {
		*illisible = true;
		return 0;
	}
	int64_t v = 0;
	for (; *s != '\0'; s++) {
		if (*s < '0' || *s > '9') {
			*illisible = true;
			return 0;
		}
		if (v <= MH_TRACES_MAX_HEURES)
			v = v * 10 + (*s - '0');
	}
	return v > MH_TRACES_MAX_HEURES ? MH_TRACES_MAX_HEURES : (int32_t)v;
}

int32_t mh_traces_resoudre(bool reglage_present, bool reglage_lisible, int32_t reglage, bool env_lue, int32_t env,
			   mh_traces_origine *origine)
{
	if (reglage_present) {
		*origine = MH_TRACES_REGLAGE;
		return reglage_lisible && mh_traces_heures_valides(reglage) ? reglage : 0;
	}
	if (env_lue) {
		*origine = MH_TRACES_ENVIRONNEMENT;
		return mh_traces_heures_valides(env) ? env : 0;
	}
	*origine = MH_TRACES_DEFAUT;
	return 0;
}
