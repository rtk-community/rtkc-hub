/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages des données des bases (bases_reglages.h) : lecture pure du document « bases:vigie ».
 */
#include <jansson.h>

#include "bases_reglages.h"

bool mh_bases_reglages_lire(const char *s, size_t n, mh_bases_reglages *out)
{
	*out = (mh_bases_reglages){0};
	if (!s || n > MH_BASES_REGLAGES_MAX)
		return false;
	json_error_t e;
	json_t *v = json_loadb(s, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = json_is_object(v);
	if (ok) {
		out->journal = json_is_true(json_object_get(v, "journal"));
		out->notify_owner = json_is_true(json_object_get(v, "notify_owner"));
	}
	json_decref(v);
	return ok;
}
