/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais des rovers de contrôle (src/service_probe.c) : les essais de service_probe.rs repris
 * (collecte d'un flux d'octets, trames corrompues, classement, hystérésis, réglages, chemin,
 * message d'alerte, GGA, et les six cycles contre un faux caster sur 127.0.0.1), plus un cycle TLS
 * vers un caster en clair (erreur écrite comme rustls) et la part pure des sondes VBS. La
 * comparaison au Rust est faite par tools/compare_qc.py (oracle-qc).
 *
 * Faux caster : libevent (evconnlistener) dans un fil, comme les autres essais (regles-c.md § 0 bis).
 */
#include <arpa/inet.h>
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/listener.h>
#include <event2/thread.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "service_probe.h"

#include "gnss_codec/gc_bits.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_codec/gc_time.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

/* ------------------------------------------------------------------ flux d'essai */

static void put_frame(const uint8_t *p, size_t n, mh_buf *out)
{
	uint8_t f[1100];
	size_t k = 0;
	if (gc_encode_frame(p, n, f, sizeof f, &k) == GC_OK)
		mh_buf_put(out, f, k);
}

/* MSM4 GPS complet, variantes volontairement inexploitables à CRC valide. */
enum variante { NORMAL, TRONQUE, AUTRE_ID, VIDE, PARTIEL, INVALIDE };
static enum variante cas_msm;
static uint16_t station = 42;
static void msm(uint16_t t, uint32_t epoch, const uint8_t *sats, size_t ns, const uint8_t *sigs, size_t ng, mh_buf *out)
{
	uint8_t p[1023] = {0};
	gc_bitwriter w;
	gc_bw_init(&w, p, sizeof p);
	gc_bw_u(&w, t, 12);
	gc_bw_u(&w, cas_msm == AUTRE_ID ? 1 : station, 12);
	gc_bw_u(&w, epoch, 30);
	gc_bw_u(&w, 0, 1 + 3 + 7 + 2 + 2 + 1 + 3);
	uint64_t sm = 0, gm = 0;
	for (size_t i = 0; i < ns; i++)
		sm |= 1ull << (64 - sats[i]);
	for (size_t i = 0; i < ng; i++)
		gm |= 1ull << (32 - sigs[i]);
	gc_bw_u(&w, sm, 64);
	gc_bw_u(&w, gm, 32);
	size_t n = ns * ng;
	size_t actifs = cas_msm == VIDE ? 0 : cas_msm == PARTIEL ? ng : n;
	gc_bw_u(&w, (1ull << actifs) - 1, n);
	if (cas_msm != TRONQUE) {
		for (size_t i = 0; i < ns; i++)
			gc_bw_u(&w, cas_msm == INVALIDE ? 255 : 70, 8);
		for (size_t i = 0; i < ns; i++)
			gc_bw_u(&w, 40, 10);
		for (size_t i = 0; i < actifs; i++)
			gc_bw_i(&w, 10, 15);
		for (size_t i = 0; i < actifs; i++)
			gc_bw_i(&w, 20, 22);
		for (size_t i = 0; i < actifs; i++)
			gc_bw_u(&w, 5, 4);
		gc_bw_u(&w, 0, actifs);
		for (size_t i = 0; i < actifs; i++)
			gc_bw_u(&w, 45, 6);
	}
	CHECK(!w.overflow);
	if (n == 20 && cas_msm == NORMAL)
		CHECK(gc_bw_len_bytes(&w) == 167);
	put_frame(p, gc_bw_len_bytes(&w), out);
}

static void base_1005(mh_buf *out)
{
	gc_station_position s = {.msg_type = 1005, .station_id = station, .gps = true, .x = 4627851.7652, .y = 119640.0711,
				 .z = 4372993.5263};
	uint8_t p[64];
	size_t n = 0;
	if (gc_encode_1005(&s, p, sizeof p, &n) == GC_OK)
		put_frame(p, n, out);
}

static const uint8_t SATS[10] = {1, 3, 5, 7, 9, 11, 13, 15, 17, 19};

static void good_stream(int64_t now, int64_t n, int64_t step, mh_buf *out)
{
	base_1005(out);
	for (int64_t i = 0; i < n; i++)
		msm(1074, (uint32_t)gc_gps_tow_ms(now - (n - 1 - i) * step), SATS, 10, (const uint8_t[]){2, 15}, 2, out);
}

static void fast(mh_probe_settings *s)
{
	mh_probe_settings_default(s);
	s->connect_timeout_ms = 400;
	s->measure_ms = 600;
	s->enough_epochs = 5;
}

static int64_t unix_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_REALTIME, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int64_t mono_ms(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ collecte */

static void mesure_calculee_depuis_un_flux_d_octets(void)
{
	int64_t now = 1793437200000;
	mh_probe_settings f;
	fast(&f);
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	mh_buf st;
	mh_buf_init(&st, 0);
	good_stream(now, 5, 1000, &st);
	const uint8_t *d = (const uint8_t *)st.data;
	mh_probe_collector_push(&c, d, 10, 120, now);
	CHECK(!mh_probe_collector_enough(&c, &f));
	mh_probe_collector_push(&c, d + 10, st.len - 10, 480, now);
	CHECK(mh_probe_collector_enough(&c, &f));
	mh_probe_measurement m;
	CHECK(mh_probe_collector_finish(&c, 35, 900, now, nullptr, &m) == 0);
	CHECK(m.has_connect && m.connect_ms == 35);
	CHECK(m.has_first_frame && m.first_frame_ms == 480);
	CHECK(m.frames == 6 && m.bytes == st.len && m.epochs == 5 && m.crc_errors == 0);
	CHECK(m.nsats == 1 && !strcmp(m.sats[0].code, "G") && m.sats[0].n == 10);
	CHECK(m.has_1005 && m.has_station_id && m.station_id == 42 && m.has_position);
	CHECK(m.has_latency && m.latency_ms_avg > 1999.0 && m.latency_ms_avg < 2001.0);
	CHECK(m.latency_ms_max > 3999.0 && m.latency_ms_max < 4001.0);
	mh_probe_measurement_free(&m);
	mh_probe_collector_free(&c);
	mh_buf_free(&st);
}

static void mesure_compte_les_trames_corrompues(void)
{
	int64_t now = 1793437200000;
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	mh_buf st, bad;
	mh_buf_init(&st, 0);
	mh_buf_init(&bad, 0);
	good_stream(now, 3, 1000, &st);
	msm(1074, (uint32_t)gc_gps_tow_ms(now) + 1000, SATS, 10, (const uint8_t[]){2}, 1, &bad);
	bad.data[bad.len - 1] ^= (char)0xff;
	mh_buf_put(&st, bad.data, bad.len);
	msm(1074, (uint32_t)gc_gps_tow_ms(now) + 2000, SATS, 10, (const uint8_t[]){2}, 1, &st);
	mh_probe_collector_push(&c, (const uint8_t *)st.data, st.len, 10, now);
	mh_probe_measurement m;
	CHECK(mh_probe_collector_finish(&c, 1, 500, now, nullptr, &m) == 0);
	CHECK(m.crc_errors == 1 && m.epochs == 4);
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DEGRADED);
	bool crc = false;
	for (size_t i = 0; i < v.nreasons; i++)
		crc = crc || strstr(v.reasons[i], "CRC");
	CHECK(crc);
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	mh_probe_collector_free(&c);
	mh_buf_free(&st);
	mh_buf_free(&bad);
}

/* ------------------------------------------------------------------ classement */

static mh_probe_measurement good(void)
{
	mh_probe_measurement m = {.has_connect = true,
				  .connect_ms = 40,
				  .has_first_frame = true,
				  .first_frame_ms = 300,
				  .frames = 60,
				  .bytes = 9000,
				  .epochs = 10,
				  .has_latency = true,
				  .latency_ms_avg = 350.0,
				  .latency_ms_max = 600.0,
				  .nsats = 2,
				  .has_1005 = true,
				  .has_station_id = true,
				  .station_id = 42,
				  .duration_ms = 10000};
	snprintf(m.sats[0].code, 4, "E");
	m.sats[0].n = 8;
	snprintf(m.sats[1].code, 4, "G");
	m.sats[1].n = 9;
	return m;
}

static bool one_reason(const mh_probe_measurement *m, const char *expected)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	mh_probe_verdict v;
	if (mh_probe_classify(m, &s, &v) != 0)
		return false;
	bool ok = v.state == MH_PROBE_DEGRADED && v.nreasons == 1 && strstr(v.reasons[0], expected);
	if (!ok)
		fprintf(stderr, "  %s : %zu motif(s), %s\n", expected, v.nreasons, v.nreasons ? v.reasons[0] : "");
	mh_probe_verdict_free(&v);
	return ok;
}

static void classement_ok_degrade_en_panne(void)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	mh_probe_measurement g = good();
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&g, &s, &v) == 0 && v.state == MH_PROBE_OK && v.nreasons == 0);
	mh_probe_verdict_free(&v);
	mh_probe_measurement f;
	mh_probe_measurement_failed(&f, "connexion impossible : refusée");
	CHECK(mh_probe_classify(&f, &s, &v) == 0 && v.state == MH_PROBE_DOWN && v.nreasons == 1 &&
	      !strcmp(v.reasons[0], "connexion impossible : refusée"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&f);
	mh_probe_measurement silent = {.has_connect = true, .connect_ms = 30, .duration_ms = 20000};
	CHECK(mh_probe_classify(&silent, &s, &v) == 0 && v.state == MH_PROBE_DOWN && v.nreasons == 1 &&
	      !strcmp(v.reasons[0], "aucune trame RTCM valide en 20 s"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement m = good();
	m.latency_ms_avg = 2500.0;
	CHECK(one_reason(&m, "vieilles de 2500 ms"));
	m = good();
	m.first_frame_ms = 6000;
	CHECK(one_reason(&m, "première trame après 6000 ms"));
	m = good();
	m.nsats = 1;
	snprintf(m.sats[0].code, 4, "G");
	m.sats[0].n = 5;
	CHECK(one_reason(&m, "5 satellites seulement"));
	m = good();
	m.has_1005 = false;
	CHECK(one_reason(&m, "1005/1006"));
	m = good();
	m.epochs = 0;
	m.nsats = 0;
	CHECK(one_reason(&m, "aucune observation"));
	m = good();
	m.has_latency = false;
	CHECK(!mh_probe_classify(&m, &s, &v) && v.state == MH_PROBE_OK);
	mh_probe_verdict_free(&v);
	m = good();
	m.epochs = s.enough_epochs - 1;
	CHECK(!mh_probe_classify(&m, &s, &v) && v.state == MH_PROBE_OK);
	mh_probe_verdict_free(&v);
	m = good();
	m.crc_errors = 3;
	CHECK(one_reason(&m, "CRC"));
	m = good();
	m.error = (char *)"le caster a fermé le flux";
	m.duration_ms = 4000;
	CHECK(one_reason(&m, "le caster a fermé le flux après 4 s"));
	m = good();
	m.latency_ms_avg = 2000.0;
	m.first_frame_ms = 5000;
	m.nsats = 1;
	snprintf(m.sats[0].code, 4, "G");
	m.sats[0].n = 8;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_OK);
	mh_probe_verdict_free(&v);
	/* Verdict en JSON, comme serde */
	mh_probe_measurement d = good();
	d.has_1005 = false;
	CHECK(mh_probe_classify(&d, &s, &v) == 0);
	mh_buf j;
	mh_buf_init(&j, 0);
	mh_probe_verdict_json(&v, &j);
	CHECK(j.data && !strcmp(j.data, "{\"state\":\"degraded\",\"reasons\":[\"position de la base (1005/1006) non reçue\"]}"));
	mh_buf_free(&j);
	mh_probe_verdict_free(&v);
}

/* ------------------------------------------------------------------ hystérésis */

static mh_probe_action_kind obs(mh_probe_hysteresis *h, mh_probe_state st, const mh_probe_settings *s,
				mh_probe_state *lvl)
{
	mh_probe_action a = mh_probe_hysteresis_observe(h, st, s);
	if (lvl)
		*lvl = a.level;
	return a.kind;
}

static void hysteresis(void)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	mh_probe_hysteresis h;
	mh_probe_state l;
	/* un cycle perdu n'alerte pas */
	mh_probe_hysteresis_resumed(&h, false);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, &l) == MH_PROBE_RAISE && l == MH_PROBE_DOWN);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DEGRADED, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_RESOLVE);
	CHECK(!h.open);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	/* dégradé puis panne : l'alerte est relevée */
	mh_probe_hysteresis_resumed(&h, false);
	CHECK(obs(&h, MH_PROBE_DEGRADED, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DEGRADED, &s, &l) == MH_PROBE_RAISE && l == MH_PROBE_DEGRADED);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_ESCALATE);
	CHECK(obs(&h, MH_PROBE_DOWN, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_RESOLVE);
	/* reprise avec une alerte ouverte */
	mh_probe_hysteresis_resumed(&h, true);
	CHECK(obs(&h, MH_PROBE_DEGRADED, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_NONE);
	CHECK(obs(&h, MH_PROBE_OK, &s, nullptr) == MH_PROBE_RESOLVE);
	mh_probe_settings strict = s;
	strict.raise_after = 1;
	strict.resolve_after = 1;
	mh_probe_hysteresis_resumed(&h, false);
	CHECK(obs(&h, MH_PROBE_DOWN, &strict, &l) == MH_PROBE_RAISE && l == MH_PROBE_DOWN);
	CHECK(obs(&h, MH_PROBE_OK, &strict, nullptr) == MH_PROBE_RESOLVE);
}

/* ------------------------------------------------------------------ réglages, chemin */

typedef struct {
	const char *k, *v;
} kv;

static const char *lookup(void *ctx, const char *k)
{
	for (const kv *p = ctx; p->k; p++)
		if (!strcmp(p->k, k))
			return p->v;
	return nullptr;
}

static void reglages_par_defaut_bornes_et_refus(void)
{
	mh_probe_settings s, d;
	char err[256];
	mh_probe_settings_default(&d);
	kv none[] = {{nullptr, nullptr}};
	CHECK(mh_probe_settings_from_lookup(&s, lookup, none, err, sizeof err) == 0);
	CHECK(s.connect_timeout_ms == d.connect_timeout_ms && s.measure_ms == d.measure_ms &&
	      s.enough_epochs == d.enough_epochs && s.tls == MH_PROBE_TLS_AUTO && !s.user && !s.password);
	mh_probe_settings_free(&s);
	kv env[] = {{"SERVICE_PROBE_MEASURE_S", "5"},
		    {"SERVICE_PROBE_CONNECT_TIMEOUT_S", "900"},
		    {"SERVICE_PROBE_RAISE_AFTER", "0"},
		    {"SERVICE_PROBE_TLS", "ON"},
		    {"SERVICE_PROBE_USER", "controle"},
		    {"SERVICE_PROBE_PASSWORD", "  "},
		    {nullptr, nullptr}};
	CHECK(mh_probe_settings_from_lookup(&s, lookup, env, err, sizeof err) == 0);
	CHECK(s.measure_ms == 5000 && s.connect_timeout_ms == 25000 && s.raise_after == 1 && s.tls == MH_PROBE_TLS_ON);
	CHECK(s.user && !strcmp(s.user, "controle") && !s.password);
	mh_probe_settings_free(&s);
	kv bad1[] = {{"SERVICE_PROBE_MIN_SATS", "huit"}, {nullptr, nullptr}};
	CHECK(mh_probe_settings_from_lookup(&s, lookup, bad1, err, sizeof err) != 0 &&
	      !strcmp(err, "SERVICE_PROBE_MIN_SATS : « huit » n'est pas un nombre entier"));
	kv bad2[] = {{"SERVICE_PROBE_TLS", "Peut-Être"}, {nullptr, nullptr}};
	CHECK(mh_probe_settings_from_lookup(&s, lookup, bad2, err, sizeof err) != 0 &&
	      !strcmp(err, "SERVICE_PROBE_TLS : « peut-Être » inconnu (auto, on ou off)"));
}

static mh_config config(const char *public_url, const char *host, int port)
{
	mh_config c;
	memset(&c, 0, sizeof c);
	c.caster_host = (char *)"caster";
	c.caster_port = 2101;
	c.public_url = (char *)public_url;
	c.public_caster_host = (char *)host;
	c.has_public_caster_port = port > 0;
	c.public_caster_port = (uint16_t)(port > 0 ? port : 0);
	return c;
}

static bool label_is(const mh_probe_route *r, const char *want)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_probe_route_label(r, &b);
	bool ok = b.data && !strcmp(b.data, want);
	mh_buf_free(&b);
	return ok;
}

static void chemin_public_si_configure_sinon_interne(void)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	mh_probe_route r;
	mh_config c = config(nullptr, nullptr, 0);
	CHECK(mh_probe_route_make(&c, true, &s, &r) == 0 && !r.public_ && label_is(&r, "caster:2101"));
	mh_probe_route_free(&r);
	/* hôte tiré de l'adresse publique du hub ; port public du caster par défaut */
	c = config("https://hub.exemple.fr:8443/x", nullptr, 0);
	CHECK(mh_probe_route_make(&c, true, &s, &r) == 0 && r.public_ && label_is(&r, "hub.exemple.fr:2101") && !r.tls);
	mh_probe_route_free(&r);
	/* hôte et port du caster public : TLS déduit du port 443 */
	c = config("https://hub.exemple.fr", "caster.exemple.fr", 443);
	CHECK(mh_probe_route_make(&c, true, &s, &r) == 0 && r.public_ && r.tls &&
	      label_is(&r, "caster.exemple.fr:443 (TLS)"));
	mh_probe_route_free(&r);
	CHECK(mh_probe_route_make(&c, false, &s, &r) == 0 && !r.public_ && !strcmp(r.host, "caster"));
	mh_probe_route_free(&r);
	mh_probe_settings forced = s;
	forced.tls = MH_PROBE_TLS_OFF;
	forced.user = (char *)"controle";
	forced.password = (char *)"secret";
	CHECK(mh_probe_route_make(&c, true, &forced, &r) == 0 && !r.tls && r.user && !strcmp(r.user, "controle"));
	mh_probe_route_free(&r);
	c = config("http://[2001:db8::1]:8080", nullptr, 0);
	char *h = mh_probe_public_host(&c);
	CHECK(h && !strcmp(h, "2001:db8::1"));
	free(h);
	c = config("pas une adresse", nullptr, 0);
	CHECK(mh_probe_public_host(&c) == nullptr);
	/* message d'alerte en clair */
	c = config(nullptr, "caster.exemple.fr", 443);
	char *reason = (char *)"5 satellites seulement (moins de 8)";
	mh_probe_verdict v = {.state = MH_PROBE_DEGRADED, .reasons = &reason, .nreasons = 1};
	CHECK(mh_probe_route_make(&c, true, &s, &r) == 0);
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_probe_alert_message(MH_PROBE_DEGRADED, "NEAR", &v, &r, true, &m);
	CHECK(m.data && !strcmp(m.data, "le service rendu aux rovers sur NEAR est dégradé : 5 satellites seulement (moins "
					 "de 8) (mesuré par l'adresse publique caster.exemple.fr:443 (TLS))"));
	mh_buf_free(&m);
	mh_probe_route_free(&r);
	c = config(nullptr, nullptr, 0);
	CHECK(mh_probe_route_make(&c, true, &s, &r) == 0);
	mh_buf_init(&m, 0);
	mh_probe_alert_message(MH_PROBE_DOWN, "NEAR", &v, &r, true, &m);
	static const char panne[] = "le service rendu aux rovers sur NEAR est en panne : ";
	CHECK(m.data && !strncmp(m.data, panne, sizeof panne - 1) &&
	      strstr(m.data, "chemin public non essayé"));
	mh_buf_free(&m);
	mh_probe_route_free(&r);
	mh_buf_init(&m, 0);
	mh_probe_alert_key("lyon", &m);
	CHECK(m.data && !strcmp(m.data, "service:probe:lyon"));
	mh_buf_free(&m);
	/* GGA de la position annoncée : 2026-11-10T12:34:56Z */
	char g[160];
	CHECK(mh_probe_gga(45.75, 4.85, 180.0, 1794314096, g, sizeof g) == 0);
	CHECK((!strncmp(g, "$GPGGA,123456", 13) || !strncmp(g, "$GNGGA,123456", 13)) && strstr(g, ",N,") &&
	      strstr(g, ",E,"));
}

/* ------------------------------------------------------------------ faux caster */

typedef enum { FC_STREAM, FC_HEAD_ONLY, FC_SILENT, FC_401, FC_CUT, FC_HTTP400 } fc_mode;

typedef struct {
	struct event_base *base;
	struct evconnlistener *lst;
	fc_mode mode;
	mh_buf head;   /* requête reçue (jusqu'à la ligne vide) */
	mh_buf stream; /* octets servis */
	bool done;
	uint16_t port;
	_Atomic bool stop; /* demandé par le fil des essais, vu par la minuterie du faux caster */
	struct event *tick;
	struct bufferevent *conns[8]; /* connexions encore ouvertes, libérées à l'arrêt */
} fake;

static void fc_close(fake *f, struct bufferevent *bev)
{
	for (size_t i = 0; i < 8; i++)
		if (f->conns[i] == bev)
			f->conns[i] = nullptr;
	bufferevent_free(bev);
}

static void fc_read(struct bufferevent *bev, void *arg)
{
	fake *f = arg;
	struct evbuffer *in = bufferevent_get_input(bev);
	if (f->done) {
		evbuffer_drain(in, evbuffer_get_length(in));
		return;
	}
	struct evbuffer_ptr p = evbuffer_search(in, "\r\n\r\n", 4, nullptr);
	if (f->mode == FC_HTTP400) {
		/* un caster en clair qui reçoit un ClientHello */
		evbuffer_drain(in, evbuffer_get_length(in));
		bufferevent_write(bev, "HTTP/1.1 400 Bad Request\r\n\r\n", 28);
		f->done = true;
		return;
	}
	if (p.pos < 0)
		return;
	size_t n = (size_t)p.pos + 4;
	char *h = malloc(n);
	evbuffer_remove(in, h, n);
	mh_buf_put(&f->head, h, n);
	free(h);
	f->done = true;
	static const char ok[] = "HTTP/1.1 200 OK\r\nContent-Type: gnss/data\r\n\r\n";
	switch (f->mode) {
	case FC_STREAM:
	case FC_CUT:
		bufferevent_write(bev, ok, sizeof ok - 1);
		bufferevent_write(bev, f->stream.data, f->stream.len);
		if (f->mode == FC_CUT) {
			bufferevent_setwatermark(bev, EV_WRITE, 0, 0);
			bufferevent_flush(bev, EV_WRITE, BEV_FINISHED);
		}
		break;
	case FC_HEAD_ONLY:
		bufferevent_write(bev, ok, sizeof ok - 1);
		break;
	case FC_401:
		bufferevent_write(bev, "HTTP/1.1 401 Unauthorized\r\n\r\n", 29);
		break;
	default:
		break;
	}
}

static void fc_write(struct bufferevent *bev, void *arg)
{
	fake *f = arg;
	/* FC_CUT et FC_401 : tout est parti, le caster raccroche */
	if (f->done && (f->mode == FC_CUT || f->mode == FC_401 || f->mode == FC_HTTP400))
		fc_close(f, bev);
}

static void fc_event(struct bufferevent *bev, short what, void *arg)
{
	if (what & (BEV_EVENT_EOF | BEV_EVENT_ERROR))
		fc_close(arg, bev);
}

static void fc_accept(struct evconnlistener *l, evutil_socket_t fd, struct sockaddr *sa, int sl, void *arg)
{
	(void)l;
	(void)sa;
	(void)sl;
	fake *f = arg;
	struct bufferevent *bev = bufferevent_socket_new(f->base, fd, BEV_OPT_CLOSE_ON_FREE);
	for (size_t i = 0; i < 8; i++)
		if (!f->conns[i]) {
			f->conns[i] = bev;
			break;
		}
	bufferevent_setcb(bev, fc_read, fc_write, fc_event, f);
	bufferevent_enable(bev, EV_READ | EV_WRITE);
}

static void fc_tick(evutil_socket_t fd, short what, void *arg)
{
	(void)fd;
	(void)what;
	fake *f = arg;
	if (f->stop)
		event_base_loopbreak(f->base);
}

static void *fc_run(void *arg)
{
	fake *f = arg;
	event_base_dispatch(f->base);
	return nullptr;
}

static bool fc_start(fake *f, fc_mode mode, pthread_t *th)
{
	memset(f, 0, sizeof *f);
	f->mode = mode;
	mh_buf_init(&f->head, 0);
	mh_buf_init(&f->stream, 0);
	f->base = event_base_new();
	struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = 0};
	sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	f->lst = evconnlistener_new_bind(f->base, fc_accept, f, LEV_OPT_CLOSE_ON_FREE | LEV_OPT_REUSEABLE, 4,
					 (struct sockaddr *)&sa, sizeof sa);
	if (!f->lst)
		return false;
	struct sockaddr_in a;
	socklen_t al = sizeof a;
	getsockname(evconnlistener_get_fd(f->lst), (struct sockaddr *)&a, &al);
	f->port = ntohs(a.sin_port);
	f->tick = event_new(f->base, -1, EV_PERSIST, fc_tick, f);
	struct timeval tv = {0, 50000};
	if (!f->tick || event_add(f->tick, &tv) != 0)
		return false;
	return pthread_create(th, nullptr, fc_run, f) == 0;
}

static void fc_join(fake *f, pthread_t th)
{
	f->stop = true;
	pthread_join(th, nullptr);
	event_free(f->tick);
	for (size_t i = 0; i < 8; i++)
		if (f->conns[i])
			bufferevent_free(f->conns[i]);
	memset(f->conns, 0, sizeof f->conns);
}

static void fc_stop(fake *f, pthread_t th)
{
	fc_join(f, th);
	evconnlistener_free(f->lst);
	event_base_free(f->base);
	mh_buf_free(&f->head);
	mh_buf_free(&f->stream);
}

static void route_to(mh_probe_route *r, uint16_t port, bool tls)
{
	*r = (mh_probe_route){.host = (char *)"127.0.0.1", .port = port, .tls = tls};
}

/* Temps de réception simulés. Une cadence lente n'est pas une interruption. */
static void verifier_flux(enum variante cas, uint32_t pas, uint32_t duree, unsigned envois, int manque,
			  uint32_t seuil, bool degrade)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	s.enough_epochs = seuil;
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	int64_t depart = 1793437200000;
	cas_msm = cas;
	for (unsigned i = 0; i < envois; i++) {
		if ((int)i == manque)
			continue;
		mh_buf st;
		mh_buf_init(&st, 0);
		if (!i)
			base_1005(&st);
		uint32_t ms = i * pas;
		msm(1074, (uint32_t)gc_gps_tow_ms(depart + ms), SATS, 10, (const uint8_t[]){2, 15}, 2, &st);
		mh_probe_collector_push(&c, (const uint8_t *)st.data, st.len, ms, depart + ms);
		mh_buf_free(&st);
	}
	cas_msm = NORMAL;
	mh_probe_measurement m;
	CHECK(!mh_probe_collector_finish(&c, 1, duree, depart + duree, nullptr, &m));
	CHECK(!m.crc_errors);
	if (cas == TRONQUE || cas == VIDE || cas == INVALIDE)
		CHECK(!m.epochs && !mh_probe_total_sats(&m) && !m.has_latency);
	if (cas == PARTIEL)
		CHECK(mh_probe_total_sats(&m) == 1);
	mh_probe_verdict v;
	CHECK(!mh_probe_classify(&m, &s, &v));
	if (v.state != (degrade ? MH_PROBE_DEGRADED : MH_PROBE_OK))
		fprintf(stderr, "flux %d, pas %u ms, %u époques, motif %s\n", cas, pas, m.epochs,
			v.nreasons ? v.reasons[0] : "aucun");
	CHECK(v.state == (degrade ? MH_PROBE_DEGRADED : MH_PROBE_OK));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	mh_probe_collector_free(&c);
}

static void contenu_et_cadence(void)
{
	for (int k = NORMAL; k <= INVALIDE; k++)
		verifier_flux((enum variante)k, 1000, 10000, 10, -1, 10, k != NORMAL);
	verifier_flux(NORMAL, 2000, 20000, 10, 7, 10, false);
	verifier_flux(NORMAL, 5000, 20000, 4, -1, 10, false);
	verifier_flux(NORMAL, 10000, 20000, 2, -1, 10, false);
	verifier_flux(NORMAL, 30000, 20000, 1, -1, 10, false);
	verifier_flux(NORMAL, 1000, 5000, 5, -1, 10, false);
	verifier_flux(NORMAL, 1000, 20000, 20, -1, 30, false);
	verifier_flux(NORMAL, 1000, 4000, 2, -1, 10, false);
	verifier_flux(NORMAL, 1000, 4001, 2, -1, 10, true);
}

/* Identifiants de station, un message par seconde : majuscule, un 1005 ; minuscule, une époque MSM. */
static void verifier_identifiants(const char *suite, bool incoherent)
{
	mh_probe_settings s;
	mh_probe_settings_default(&s);
	s.enough_epochs = 1;
	mh_probe_collector c;
	mh_probe_collector_init(&c, "NEAR");
	int64_t depart = 1793437200000;
	uint32_t ms = 0;
	for (const char *p = suite; *p; p++, ms += 1000) {
		mh_buf st;
		mh_buf_init(&st, 0);
		station = (uint16_t)(*p | 32);
		if (*p < 'a')
			base_1005(&st);
		else
			msm(1074, (uint32_t)gc_gps_tow_ms(depart + ms), SATS, 10, (const uint8_t[]){2, 15}, 2, &st);
		mh_probe_collector_push(&c, (const uint8_t *)st.data, st.len, ms, depart + ms);
		mh_buf_free(&st);
	}
	station = 42;
	mh_probe_measurement m;
	CHECK(!mh_probe_collector_finish(&c, 1, ms, depart + ms, nullptr, &m));
	mh_probe_verdict v;
	CHECK(!mh_probe_classify(&m, &s, &v));
	if (m.station_mismatch != incoherent)
		fprintf(stderr, "identifiants « %s » : %d\n", suite, m.station_mismatch);
	CHECK(m.station_mismatch == incoherent);
	CHECK(v.state == (incoherent ? MH_PROBE_DEGRADED : MH_PROBE_OK) && v.nreasons == incoherent);
	CHECK(!incoherent || strstr(v.reasons[0], "identifiants de station RTCM incohérents"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	mh_probe_collector_free(&c);
}

static void bascule_de_base(void)
{
	static const char *const sains[] = {"Aaaaa", "aaaAa", "aaaaA", /* une seule base */
					    "Aaabbb", "AaabbBbb", "AaaBbbb", "aabbB", /* un changement durable */
					    "AaAaabbBbBb"};
	static const char *const incoherents[] = {"Abbbb", "bbbbA", "bbAbb", /* 1005 d'une autre base */
						  "Aababa", "AaabbAb", "AaabbBAb", "AaabbbA", /* retour de l'ancienne */
						  "Aaabbcc", "aaabbC"};
	for (size_t i = 0; i < sizeof sains / sizeof sains[0]; i++)
		verifier_identifiants(sains[i], false);
	for (size_t i = 0; i < sizeof incoherents / sizeof incoherents[0]; i++)
		verifier_identifiants(incoherents[i], true);
}

static void cycle_une_epoque_puis_silence(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_STREAM, &th));
	good_stream(unix_ms(), 1, 100, &f.stream);
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	mh_probe_measurement m;
	mh_probe_measure(&r, "BASE1", nullptr, &s, nullptr, &m);
	CHECK(m.has_connect && !m.error && m.has_1005 && m.epochs == 1 && m.has_latency);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_OK && v.nreasons == 0);
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

static void cycle_flux_normal_ok(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_STREAM, &th));
	good_stream(unix_ms(), 6, 100, &f.stream);
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	char g[160];
	CHECK(mh_probe_gga(45.75, 4.85, 180.0, unix_ms() / 1000, g, sizeof g) == 0);
	int64_t t0 = mono_ms();
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", g, &s, nullptr, &m);
	/* assez d'époques et la 1005 : le cycle s'arrête avant la fin de la durée de lecture */
	CHECK(mono_ms() - t0 < s.measure_ms);
	CHECK(m.error == nullptr && m.has_connect && m.has_first_frame);
	CHECK(m.frames == 7 && m.epochs == 6 && m.crc_errors == 0);
	CHECK(m.has_1005 && m.has_station_id && m.station_id == 42 && mh_probe_total_sats(&m) == 10);
	CHECK(m.has_latency && m.latency_ms_avg < 1500.0);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_OK && v.nreasons == 0);
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

/* Requête d'un rover : point de montage, agent interne du hub, position annoncée (relue après
 * l'arrêt du fil du faux caster). */
static void requete_du_rover(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_STREAM, &th));
	good_stream(unix_ms(), 6, 100, &f.stream);
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	char g[160];
	CHECK(mh_probe_gga(45.75, 4.85, 180.0, unix_ms() / 1000, g, sizeof g) == 0);
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", g, &s, nullptr, &m);
	mh_probe_measurement_free(&m);
	fc_join(&f, th);
	mh_buf_putc(&f.head, 0);
	const char *h = f.head.data ? f.head.data : "";
	CHECK(!strncmp(h, "GET /NEAR HTTP/1.1\r\n", 20));
	CHECK(strstr(h, "User-Agent: NTRIP RtkcHub-internal/") != nullptr);
	size_t gl = strlen(g);
	while (gl && (g[gl - 1] == '\r' || g[gl - 1] == '\n'))
		g[--gl] = 0;
	char want[200];
	snprintf(want, sizeof want, "Ntrip-GGA: %s\r\n", g);
	CHECK(strstr(h, want) != nullptr);
	evconnlistener_free(f.lst);
	event_base_free(f.base);
	mh_buf_free(&f.head);
	mh_buf_free(&f.stream);
}

static void cycle_caster_muet_apres_l_en_tete_en_panne(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_HEAD_ONLY, &th));
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	int64_t t0 = mono_ms();
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	int64_t el = mono_ms() - t0;
	CHECK(el >= s.measure_ms && el < 3000);
	CHECK(m.has_connect && m.frames == 0 && !m.has_first_frame);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DOWN &&
	      !strncmp(v.reasons[0], "aucune trame RTCM valide", 24));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

static void cycle_caster_qui_accepte_sans_repondre_en_panne(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_SILENT, &th));
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	int64_t t0 = mono_ms();
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	int64_t el = mono_ms() - t0;
	CHECK(el >= s.connect_timeout_ms && el < 3000);
	CHECK(!m.has_connect);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DOWN && v.nreasons == 1 &&
	      !strcmp(v.reasons[0], "pas de réponse du caster en 0.4 s"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

static void cycle_connexion_refusee_en_panne(void)
{
	/* port lié puis libéré : plus personne n'écoute */
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_SILENT, &th));
	uint16_t port = f.port;
	fc_stop(&f, th);
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, port, false);
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	CHECK(!m.has_connect);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DOWN &&
	      !strncmp(v.reasons[0], "connexion impossible", 20));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
}

static void cycle_point_de_montage_refuse_en_panne(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_401, &th));
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DOWN);
	CHECK(m.error && !strcmp(m.error, "authentification refusée (401)"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

static void cycle_flux_coupe_par_le_caster_degrade(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_CUT, &th));
	good_stream(unix_ms(), 2, 100, &f.stream);
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, false);
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	CHECK(m.epochs == 2);
	mh_probe_verdict v;
	CHECK(mh_probe_classify(&m, &s, &v) == 0 && v.state == MH_PROBE_DEGRADED && v.nreasons > 0 &&
	      strstr(v.reasons[0], "le caster a fermé le flux"));
	mh_probe_verdict_free(&v);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

static void cycle_tls_vers_un_caster_en_clair(void)
{
	fake f;
	pthread_t th;
	CHECK(fc_start(&f, FC_HTTP400, &th));
	mh_probe_settings s;
	fast(&s);
	mh_probe_route r;
	route_to(&r, f.port, true);
	s.connect_timeout_ms = 10000; /* négociation TLS lente sous valgrind (autorités du système chargées) */
	mh_probe_measurement m;
	mh_probe_measure(&r, "NEAR", nullptr, &s, nullptr, &m);
	CHECK(!m.has_connect && m.error && !strcmp(m.error, "TLS : received corrupt message of type InvalidContentType"));
	if (m.error && strcmp(m.error, "TLS : received corrupt message of type InvalidContentType"))
		fprintf(stderr, "  erreur : %s\n", m.error);
	mh_probe_measurement_free(&m);
	fc_stop(&f, th);
}

/* ------------------------------------------------------------------ sondes VBS */

static void sondes_vbs(void)
{
	mh_vbs_known_base b[3] = {{"LOIN", 4627851.0 + 1000, 119640.0, 4372993.0},
				  {"NEAR1", 4627851.0, 119640.0, 4372993.0},
				  {"NEAR2", 4627851.0, 119640.0, 4372993.0}};
	double pos[3] = {4627851.0, 119640.0, 4372993.0}, km = -1;
	/* min_by : la première à égalité */
	CHECK(mh_vbs_nearest_known_base(pos, b, 3, &km) == 1 && km < 1e-9);
	CHECK(mh_vbs_nearest_known_base(pos, b, 0, &km) == -1);
	mh_buf m;
	mh_buf_init(&m, 0);
	mh_vbs_probe_silent_message("p1", "VBS", &m);
	CHECK(m.data && !strcmp(m.data, "sonde VBS p1 : aucune donnée reçue sur VBS"));
	mh_buf_free(&m);
	mh_qc_window w = {0};
	mh_vbs_probe_assessment a;
	mh_vbs_probe_assess(&w, 45.0, 3.0, b, 3, &a);
	CHECK(a.kind && !strcmp(a.kind, "down") && !a.served_by);
	w.frames = 3;
	w.has_position = true;
	w.position.x = 4627851.0 + 30; /* 30 m : pass-through (moins de 50 m) */
	w.position.y = 119640.0;
	w.position.z = 4372993.0;
	w.position.station_id = 7;
	mh_vbs_probe_assess(&w, 45.0, 3.0, b, 3, &a);
	CHECK(a.kind && !strcmp(a.kind, "passthrough") && a.served_by && !strcmp(a.served_by, "NEAR1") &&
	      a.has_station_id && a.station_id == 7);
	w.position.x = 4627851.0 + 400;
	mh_vbs_probe_assess(&w, 45.0, 3.0, b, 3, &a);
	CHECK(a.kind && !strcmp(a.kind, "synthesised") && !a.served_by);
	w.has_position = false;
	mh_vbs_probe_assess(&w, 45.0, 3.0, b, 3, &a);
	CHECK(!a.kind && !a.has_station_id);
}

int main(void)
{
	signal(SIGPIPE, SIG_IGN);
	if (evthread_use_pthreads() != 0)
		return 1;
	mesure_calculee_depuis_un_flux_d_octets();
	mesure_compte_les_trames_corrompues();
	classement_ok_degrade_en_panne();
	hysteresis();
	reglages_par_defaut_bornes_et_refus();
	chemin_public_si_configure_sinon_interne();
	contenu_et_cadence();
	bascule_de_base();
	cycle_flux_normal_ok();
	cycle_une_epoque_puis_silence();
	requete_du_rover();
	cycle_caster_muet_apres_l_en_tete_en_panne();
	cycle_caster_qui_accepte_sans_repondre_en_panne();
	cycle_connexion_refusee_en_panne();
	cycle_point_de_montage_refuse_en_panne();
	cycle_flux_coupe_par_le_caster_degrade();
	cycle_tls_vers_un_caster_en_clair();
	sondes_vbs();
	libevent_global_shutdown();
	printf("test_service_probe : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
