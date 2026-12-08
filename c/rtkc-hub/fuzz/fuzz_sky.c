/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du ciel par base (src/sky.c) : deux analyseurs (magasin d'éphémérides commun, station
 * connue, nulle ou changée en route) reçoivent un flux découpé en morceaux à des instants tirés
 * des octets ; chaque fenêtre close doit s'écrire en JSON relisible (json!(sats) et
 * to_value(&suite)) et ses instantanés passent dans DuplicateWatch sous des noms tirés eux aussi.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "sky.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const double st[3] = {4627851.0, 119640.0, 4372993.0}, zero[3] = {0, 0, 0};
	static const char *noms[4] = {"A", "B", "VBS:sonde", "é"};
	mh_shared_nav sh;
	mh_shared_nav_init(&sh);
	mh_sky a[2];
	unsigned f0 = size ? data[0] : 0;
	if (mh_sky_init(&a[0], (f0 & 1) ? st : nullptr) != 0 || mh_sky_init(&a[1], (f0 & 2) ? zero : st) != 0)
		abort();
	if (f0 & 4)
		for (int k = 0; k < 2; k++)
			mh_sky_set_shared(&a[k], &sh);
	mh_dup_watch dw;
	mh_dup_init(&dw);
	int64_t now = 1793437200000;
	size_t i = size ? 1 : 0;
	while (i < size) {
		uint8_t c = data[i++];
		mh_sky *x = &a[c & 1];
		size_t k = (size_t)(c % 113);
		if (k > size - i)
			k = size - i;
		now += (int64_t)(c >> 5) * 97;
		mh_sky_push(x, data + i, k, now);
		i += k;
		if (c % 31 == 0)
			mh_sky_set_station(x, (c & 2) ? st : nullptr);
		if (c % 11 == 0 || i >= size) {
			mh_sky_window w;
			if (mh_sky_close_window(x, now, &w) == 0) {
				json_t *s = mh_json_parse_serde(w.sats_json.data ? w.sats_json.data : "", w.sats_json.len);
				json_t *u = mh_json_parse_serde(w.suite_json.data ? w.suite_json.data : "", w.suite_json.len);
				if (!json_is_array(s) || !json_is_object(u) || json_array_size(s) != w.n)
					abort();
				json_decref(s);
				json_decref(u);
				mh_dup_verdict v;
				(void)mh_dup_observe(&dw, noms[(c >> 2) & 3], now, w.s, w.n, 90000, (c & 8) ? "BANC" : nullptr,
						     &v);
				mh_sky_window_free(&w);
			}
		}
	}
	mh_dup_free(&dw);
	mh_sky_free(&a[0]);
	mh_sky_free(&a[1]);
	mh_shared_nav_free(&sh);
	return 0;
}
