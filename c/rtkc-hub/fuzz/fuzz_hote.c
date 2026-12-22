/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des entrées de l'hôte : rapport du contrôleur de redondance (fichier d'état lu comme
 * serde_json::from_slice::<Report>), relevé de l'agent (constats de stockage, suggestions),
 * dates RFC 3339 strictes (sauvegarde, relevé), sauvegardes seulement sur ce serveur (propre au C). La sortie doit rester du JSON lisible.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "json.h"
#include "http.h"
#include "local_ctl.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	mh_buf out;
	mh_buf_init(&out, 0);
	mh_redundancy_decode(s, size, 1800000000000u, &out);
	json_t *v = mh_buf_failed(&out) ? nullptr : mh_json_parse_serde(out.data, out.len);
	if (!json_is_object(v) || !json_is_string(json_object_get(v, "state")))
		abort();
	json_decref(v);
	mh_buf_free(&out);
	json_t *b = mh_json_parse_serde(s, size);
	if (b) {
		json_t *f = mh_host_storage_findings(json_object_get(json_object_get(b, "data"), "storage"));
		if (!json_is_array(f) || json_array_size(f) == 0)
			abort();
		json_decref(f);
		double avg[5] = {10, 76, 30, 31, 90};
		bool has[5] = {true, true, true, true, true};
		json_t *g = mh_host_suggest(b, b, true, avg, has, b, 30, (int64_t)1800000000 * 1000000000);
		if (!json_is_array(g) || json_array_size(g) == 0)
			abort();
		json_decref(g);
		/* Propre au C : sauvegardes seulement sur ce serveur (inventaire de l'agent). */
		mh_buf m;
		mh_buf_init(&m, 0);
		int e = mh_host_hors_machine(json_object_get(b, "inventory"), (int64_t)1800000000 * 1000000000, &m);
		if (e < MH_HORS_MACHINE_INCONNU || e > MH_HORS_MACHINE_ALERTE ||
		    (e == MH_HORS_MACHINE_ALERTE && !mh_buf_failed(&m) && (!m.data || !mh_utf8_valid(m.data, m.len))))
			abort();
		mh_buf_free(&m);
		json_decref(b);
	}
	int64_t sec;
	int32_t ns;
	if (mh_rfc3339_strict(s, size, &sec, &ns) && (ns < 0 || ns >= 2000000000))
		abort();
	return 0;
}
