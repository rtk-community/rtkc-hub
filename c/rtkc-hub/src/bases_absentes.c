/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases « proxy » absentes de la table des sources (bases_absentes.h) : lecture pure du réglage
 * « bases:table_sources » et du décalage de l'horloge d'essai.
 */
#include <jansson.h>
#include <string.h>

#include "bases_absentes.h"

mh_ba_reglage mh_ba_defaut(void)
{
	return (mh_ba_reglage){.relayees = false, .jours = MH_BA_JOURS_DEFAUT, .fermer_alertes = true};
}

bool mh_ba_jours_ok(int64_t j)
{
	return j >= MH_BA_JOURS_MIN && j <= MH_BA_JOURS_MAX;
}

bool mh_ba_lire(const char *s, size_t n, mh_ba_reglage *out)
{
	*out = mh_ba_defaut();
	if (!s || n > MH_BA_MAX || memchr(s, 0, n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(s, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = json_is_object(v);
	if (ok) {
		out->relayees = json_is_true(json_object_get(v, "relayees"));
		const json_t *j = json_object_get(v, "absence_jours");
		if (json_is_integer(j) && mh_ba_jours_ok(json_integer_value(j)))
			out->jours = (int)json_integer_value(j);
		const json_t *fa = json_object_get(v, "fermer_alertes");
		if (json_is_boolean(fa))
			out->fermer_alertes = json_is_true(fa);
	}
	json_decref(v);
	return ok;
}
