/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing des rovers de contrôle et des sondes VBS (src/service_probe.c) : réglages lus d'un
 * environnement tiré des octets, adresse publique du hub (HUB_PUBLIC_URL) quelconque, flux d'un
 * cycle découpé en morceaux (Collector), classement, message d'alerte, hystérésis, Measurement et
 * Verdict en JSON relisible, et ce que sert le point de montage VBS d'après la fenêtre.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "service_probe.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static const char *KEYS[] = {"SERVICE_PROBE_CONNECT_TIMEOUT_S", "SERVICE_PROBE_MEASURE_S", "SERVICE_PROBE_EPOCHS",
			     "SERVICE_PROBE_FIRST_FRAME_MS", "SERVICE_PROBE_LATENCY_MS", "SERVICE_PROBE_MIN_SATS",
			     "SERVICE_PROBE_RAISE_AFTER", "SERVICE_PROBE_RESOLVE_AFTER", "SERVICE_PROBE_TLS",
			     "SERVICE_PROBE_USER", "SERVICE_PROBE_PASSWORD"};

typedef struct {
	char v[11][24];
	bool set[11];
} env;

static const char *get(void *ctx, const char *k)
{
	env *e = ctx;
	for (size_t i = 0; i < 11; i++)
		if (!strcmp(KEYS[i], k))
			return e->set[i] ? e->v[i] : nullptr;
	return nullptr;
}

/* texte de n octets au plus, tiré de d (sans zéro) */
static size_t take(const uint8_t *d, size_t size, size_t *i, char *out, size_t cap)
{
	size_t n = *i < size ? d[(*i)++] % cap : 0, k = 0;
	while (k < n && *i < size) {
		char ch = (char)d[(*i)++];
		out[k++] = ch ? ch : ' ';
	}
	out[k] = 0;
	return k;
}

static void check_json(const mh_buf *b)
{
	json_t *v = mh_json_parse_serde(b->data ? b->data : "", b->len);
	if (!v)
		abort();
	json_decref(v);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	size_t i = 0;
	env e = {0};
	for (size_t k = 0; k < 11 && i < size; k++)
		if (data[i++] & 1) {
			e.set[k] = true;
			take(data, size, &i, e.v[k], sizeof e.v[k]);
		}
	mh_probe_settings s;
	char err[256];
	if (mh_probe_settings_from_lookup(&s, get, &e, err, sizeof err) != 0)
		mh_probe_settings_default(&s);
	if (s.connect_timeout_ms < 1000 || s.measure_ms < 2000)
		abort();
	char url[64], host[32];
	take(data, size, &i, url, sizeof url);
	take(data, size, &i, host, sizeof host);
	mh_config cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.caster_host = (char *)"caster";
	cfg.caster_port = 2101;
	cfg.public_url = url;
	cfg.public_caster_host = (i < size && (data[i] & 1)) ? host : nullptr;
	cfg.has_public_caster_port = i < size && (data[i] & 2);
	cfg.public_caster_port = 443;
	mh_probe_route r;
	if (mh_probe_route_make(&cfg, i < size && (data[i] & 4), &s, &r) != 0)
		abort();
	/* flux du cycle */
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	int64_t now = 1793437200000;
	uint32_t el = 0;
	while (i < size) {
		uint8_t b = data[i++];
		size_t k = b % 97;
		if (k > size - i)
			k = size - i;
		el += b >> 4;
		now += (int64_t)(b >> 5) * 250;
		mh_probe_collector_push(&c, data + i, k, el, now);
		(void)mh_probe_collector_enough(&c, &s);
		i += k;
	}
	mh_probe_measurement m;
	if (mh_probe_collector_finish(&c, 12, el, now, size & 1 ? "le caster a fermé le flux" : nullptr, &m) == 0) {
		mh_buf j;
		mh_buf_init(&j, 0);
		mh_probe_measurement_json(&m, &j);
		check_json(&j);
		mh_probe_verdict v;
		if (mh_probe_classify(&m, &s, &v) == 0) {
			mh_buf_reset(&j);
			mh_probe_verdict_json(&v, &j);
			check_json(&j);
			mh_buf_reset(&j);
			mh_probe_alert_message(v.state, "NEAR", &v, &r, true, &j);
			mh_probe_hysteresis h;
			mh_probe_hysteresis_resumed(&h, size & 2);
			for (size_t k = 0; k < (size % 13); k++)
				(void)mh_probe_hysteresis_observe(&h, (mh_probe_state)(data[k] % 3), &s);
			mh_probe_verdict_free(&v);
		}
		mh_buf_free(&j);
		mh_probe_measurement_free(&m);
	}
	mh_probe_collector_free(&c);
	/* sonde VBS sur le même flux */
	static mh_qc_analyzer an;
	mh_qc_init(&an, "VBS", nullptr);
	(void)mh_qc_push(&an, data, size, 1793437200000);
	mh_qc_window w;
	if (mh_qc_close_window(&an, 10, 1793437210000, &w) == 0) {
		mh_vbs_known_base b[2] = {{"A", 4627851.0, 119640.0, 4372993.0}, {"B", 0.0, 0.0, 0.0}};
		mh_vbs_probe_assessment a;
		mh_vbs_probe_assess(&w, 45.0, 3.0, b, size % 3, &a);
		mh_buf j;
		mh_buf_init(&j, 0);
		if (mh_vbs_probe_detail_json(&w, &j) == 0)
			check_json(&j);
		mh_buf_reset(&j);
		if (mh_vbs_probe_event_json("p", &w, &a, &j) == 0)
			check_json(&j);
		mh_buf_free(&j);
		mh_qc_window_free(&w);
	}
	mh_qc_free(&an);
	mh_probe_route_free(&r);
	mh_probe_settings_free(&s);
	return 0;
}
