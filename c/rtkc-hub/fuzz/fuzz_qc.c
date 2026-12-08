/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du contrôle qualité (src/qc.c) : flux d'une base reçu du caster, découpé en morceaux à
 * des instants tirés des octets, fenêtres closes en route. Chaque fenêtre doit s'écrire en JSON
 * relisible, avec un score entre 0 et 100.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "qc.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static mh_qc_analyzer a;
	gc_ecef ref = {4627851.0, 119640.0, 4372993.0};
	mh_qc_init(&a, "FUZZ", size && (data[0] & 1) ? &ref : nullptr);
	int64_t now = 1793437200000;
	size_t i = size ? 1 : 0;
	while (i < size) {
		uint8_t c = data[i++];
		size_t k = (size_t)(c % 97);
		if (k > size - i)
			k = size - i;
		now += (int64_t)(c >> 5) * 1250;
		(void)mh_qc_push(&a, data + i, k, now);
		i += k;
		if (c % 7 == 0 || i >= size) {
			mh_qc_window w;
			if (mh_qc_close_window(&a, 10, now, &w) == 0) {
				json_t *v = mh_json_parse_serde(w.json.data ? w.json.data : "", w.json.len);
				if (!v || w.score > 100)
					abort();
				json_decref(v);
				mh_qc_window_free(&w);
			}
		}
	}
	mh_qc_free(&a);
	return 0;
}
