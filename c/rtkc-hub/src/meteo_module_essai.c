/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Second module du socle des sources météo, POUR LES ESSAIS SEULEMENT : compilé uniquement avec
 * -DMH_METEO_MODULE_ESSAI (les essais du hub, jamais le binaire de production). Il sert à prouver la
 * liste des modules, le choix d'un module et le changement de module (aucune valeur d'une source
 * étiquetée comme d'une autre) avant que Météo-France ou l'IGN n'existent. Format inventé :
 *   {"unix": 1797400000, "p": 1013.2}
 */
#include <math.h>
#include <stdio.h>

#include "meteo_sources.h"

#include "mh_common.h"

#ifdef MH_METEO_MODULE_ESSAI
static mh_meteo_an analyser(const char *corps, size_t n, int64_t maintenant, mh_meteo_obs *obs, char *err, size_t el)
{
	(void)maintenant;
	*obs = (mh_meteo_obs){0};
	json_error_t je;
	json_t *j = n ? json_loadb(corps, n, JSON_REJECT_DUPLICATES, &je) : nullptr;
	const json_t *u = json_object_get(j, "unix"), *p = json_object_get(j, "p");
	mh_meteo_an r = MH_METEO_AN_REJETEE;
	if (json_is_integer(u) && json_is_number(p) && isfinite(json_number_value(p))) {
		*obs = (mh_meteo_obs){.t_valid = (int64_t)json_integer_value(u), .a_p = true, .p_hpa = json_number_value(p)};
		r = mh_meteo_bornes_ok(obs, err, el) ? MH_METEO_AN_OK : MH_METEO_AN_REJETEE;
	} else if (j && json_is_object(j) && !u && !p) {
		r = MH_METEO_AN_SANS_DONNEE;
	} else {
		snprintf(err, el, "réponse illisible");
	}
	json_decref(j);
	return r;
}

const mh_meteo_module mh_meteo_mod_essai = {
	.id = "essai",
	.nom = "Module d'essai",
	.licence = "aucune (module d'essai, données inventées)",
	.kind = "prevision",
	.aide_adresse = "http://127.0.0.1:<port>/essai?lat={lat}&lon={lon} (essais seulement)",
	.max_reponse = 4096,
	.analyser = analyser,
};
#else
typedef int mh_meteo_module_essai_absent;
#endif
