/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Banc uniquement. Le navigateur ajoute un second moteur au catalogue réel.
 * Calculer la décision avec le même code C que pour une activation ordinaire. */
#include <stdio.h>
#include "moteurs_controle.h"

int main(void)
{
	json_t *doc = json_loadf(stdin, JSON_REJECT_DUPLICATES, nullptr);
	if (!doc)
		return 1;
	mh_engine_limits limits = {.cpu_milli=2000, .memory_mib=1300};
	json_t *v = mh_engine_assess(doc, "vbs-plus", false, limits);
	bool ok = v && json_is_false(json_object_get(v, "allowed")) &&
		  json_array_size(json_object_get(v, "conflicts")) == 1 && !json_dumpf(v, stdout, JSON_COMPACT);
	json_decref(v);
	json_decref(doc);
	return ok ? 0 : 1;
}
