/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Âge des corrections vu par les rovers : lecture du réglage (voir age_corrections.h). */
#include <jansson.h>
#include <string.h>

#include "age_corrections.h"

#include "mh_common.h"

bool mh_agec_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_AGEC_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}
