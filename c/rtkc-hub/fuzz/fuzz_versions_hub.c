/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Versions publiées du hub (src/versions_hub.c) : relevé de l'hôte et liste des versions vues
 * quelconques, coupés à un octet NUL. Rien ne doit planter ; une version montrée ou annoncée a toujours
 * une étiquette bien formée, n'est jamais une candidate sans le réglage ni rc installée, et « à jour »
 * n'est jamais rendu sans lecture réussie et récente. La version dite dans le rapport technique est le numéro
 * du programme ou une candidate bien formée de ce numéro, jamais sans date de relevé.
 */
#include <stdint.h>
#include <string.h>

#include "versions_etiquette.h"
#include "versions_hub.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	const char *nul = memchr(s, '\0', size);
	size_t a = nul ? (size_t)(nul - s) : size;
	json_t *rel = json_loadb(s, a, JSON_DECODE_ANY, nullptr);
	json_t *vues = nul ? json_loadb(nul + 1, size - a - 1, JSON_DECODE_ANY, nullptr) : nullptr;
	int64_t maintenant = 1799571600 + (int64_t)(size % 700000);
	const char *dite = mh_vh_installee(rel, "1.0.0", maintenant);
	mh_vh_rang rd;
	if (strcmp(dite, "1.0.0") != 0 && (strncmp(dite, "1.0.0-rc.", 9) != 0 || !mh_vh_etiquette(dite - 1, strlen(dite) + 1, &rd) ||
					   !json_is_string(json_object_get(rel, "tried_at"))))
		__builtin_trap();
	for (int rc = 0; rc < 2; rc++) {
		json_t *d = mh_vh_decider(rel, "hub", rc, vues, maintenant);
		if (!d)
			continue;
		const char *it = json_string_value(json_object_get(d, "installed_tag"));
		mh_vh_rang r, ri = {0};
		bool rci = it && mh_vh_etiquette(it, strlen(it), &ri) && ri.n[3] == 0;
		static const char *const CLES[] = {"version", "banner"};
		for (int k = 0; k < 2; k++) {
			const json_t *v = json_object_get(d, CLES[k]);
			const char *t = json_string_value(json_object_get(v, "tag"));
			if (json_is_object(v) && (!t || !mh_vh_etiquette(t, strlen(t), &r) || (r.n[3] == 0 && !rc && !rci)))
				__builtin_trap();
		}
		const char *st = json_string_value(json_object_get(d, "state"));
		if (!st || (!strcmp(st, "a_jour") && (!json_is_true(json_object_get(d, "last_ok")) ||
						      json_is_true(json_object_get(d, "unfinished")) ||
						      !json_is_string(json_object_get(d, "checked_at")))))
			__builtin_trap();
		json_decref(d);
	}
	json_decref(rel);
	json_decref(vues);
	return 0;
}
