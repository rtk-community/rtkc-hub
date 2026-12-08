/*
 * Fuzzing des entrées de la surveillance et de l'agent réseau (étape 3d) : champ `agents` de la
 * télémétrie des stations et indices de base_watch (textes JSON quelconques relus comme
 * serde_json), rapprochement (fleet.c : mh_fleet_correlate, describe, contexte d'une station),
 * règles de diagnostic et écriture des indices (watch.c). Aucune lecture hors limites ni
 * comportement indéfini attendus.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "fleet.h"
#include "json.h"
#include "watch.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static mh_optf num(const json_t *a, size_t i)
{
	const json_t *x = json_array_get(a, i);
	return json_is_number(x) ? (mh_optf){true, json_number_value(x)} : (mh_optf){0};
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *v = mh_json_parse_serde((const char *)data, size);
	if (!v)
		return 0;
	/* rapprochement : chaque élément du tableau sert de verdict de base et d'agents de station */
	static const char *const MPS[] = {"A", "B", "C", "D", "E", "F", "G", "H"};
	static const char *const VERDICTS[] = {"ok", "moved", "network", "equipment", "silent", "x"};
	size_t n = json_is_array(v) ? json_array_size(v) : 1;
	if (n > 8)
		n = 8;
	mh_fleet_watch w[8];
	mh_fleet_station s[8];
	for (size_t i = 0; i < n; i++) {
		const json_t *x = json_is_array(v) ? json_array_get(v, i) : v;
		w[i] = (mh_fleet_watch){MPS[i], VERDICTS[i % 6], x};
		s[i] = (mh_fleet_station){MPS[(i + 3) % 8], x, i % 2 ? "2026-11-20T00:00:00Z" : nullptr};
	}
	json_t *ev = nullptr, *per = nullptr;
	if (mh_fleet_correlate(w, n, s, n, &ev, &per) == 0) {
		json_t *f = json_pack("{s:s, s:i, s:i, s:o, s:o}", "at_utc", "x", "watched", (int)n, "reporting", (int)n,
				      "events", ev, "stations", per);
		json_t *ctx = f ? mh_fleet_station_context(f, "A") : nullptr;
		mh_buf b;
		mh_buf_init(&b, 0);
		if (f && mh_json_dump(f, &b) != 0)
			b.len = 0;
		mh_buf_free(&b);
		json_decref(ctx);
		json_decref(f);
	}
	/* describe sur chaque texte du tableau */
	for (size_t i = 0; json_is_array(v) && i < json_array_size(v); i++) {
		const json_t *x = json_array_get(v, i);
		if (json_is_string(x) && !memchr(json_string_value(x), 0, json_string_length(x))) {
			const char *c, *l;
			free(mh_fleet_describe(json_string_value(x), &c, &l));
		}
	}
	/* diagnostic : indices tirés des nombres du tableau */
	mh_evidence e = {
		.ppp_n = (int64_t)(data[0] % 8u) - 1, .ppp_dh_med = num(v, 0), .ppp_du_med = num(v, 1),
		.ppp_off_ratio = num(v, 2), .ppp_dh_prev = num(v, 3), .pos_source = size % 2 ? "rtk" : "réseau",
		.pos1005_dev_m = num(v, 4), .reconnects_1h = (int64_t)(size % 7), .latency_ms = num(v, 5),
		.latency_ms_24h = num(v, 6), .crc_ratio = num(v, 7), .epoch_gap_ratio = num(v, 8), .sats = num(v, 9),
		.sats_24h = num(v, 10), .silent_s = num(v, 11), .state = "active", .origin = "local",
	};
	mh_watch_config c = {.enabled = true, .move_warn_m = 0.05, .move_crit_m = 0.2, .sustain_min = 10,
			     .correct_after_h = 6};
	double conf;
	mh_buf sum, ej;
	mh_buf_init(&sum, 0);
	mh_buf_init(&ej, 0);
	(void)mh_diagnose(&e, &c, 600.0, &conf, &sum);
	mh_evidence_json(&e, &ej);
	mh_buf_free(&sum);
	mh_buf_free(&ej);
	json_decref(v);
	return 0;
}
