/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du service `gnss-ppp live` (src/ppp_live.c), repris des essais de
 * crates/hub/src/bin/gnss_ppp.rs : ecart_de_temps_ssr, ppp_temps_reel_service_plus_lent_que_le_flux
 * (slow_live_ppp), la note d'antennes d'une liaison RTK (repli_sans_radome_signale). L'essai
 * calcul_lourd_hors_de_l_executeur ne se transpose pas (tokio) : en C, chaque base a son fil.
 * Le service lui-même (bases, liaisons, levés, faux caster) : tools/compare_gnss_ppp_live.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "ppp.h"
#include "ppp_live.h"
#include "gnss_engine/ge_combine.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_sim.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

static void ingest_truth(const ge_sim_world *w, ge_ssr_store *store, ge_epoch t, ge_epoch rx)
{
	ge_combine_config cc;
	ge_combine_config_default(&cc);
	ge_ssr_messages ms = {0};
	if (ge_sim_truth_ssr_messages(w, t, &cc, 1, &ms) != GC_OK) {
		CHECK(false);
		return;
	}
	for (size_t i = 0; i < ms.n; i++) {
		size_t nu;
		CHECK(ge_ssr_ingest(store, &ms.v[i], rx, &nu) == GC_OK);
	}
	ge_ssr_messages_free(&ms);
}

static bool gap_is(const ge_ssr_store *s, ge_epoch t, bool want, double g, double m)
{
	double gap = 0, max = 0;
	bool has = mh_live_ssr_time_gap(s, t, &gap, &max);
	return has == want && (!want || (gap == g && max == m));
}

/* ecart_de_temps_ssr */
static void ecart_de_temps_ssr(void)
{
	ge_epoch t = ge_epoch_from_utc(2026, 11, 10, 13, 22, 30.0);
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.start = ge_epoch_from_utc(2026, 11, 10, 13, 0, 0.0);
	ge_sim_world w;
	if (ge_sim_world_new(&w, &c) != GC_OK) {
		CHECK(false);
		return;
	}
	ge_ssr_options o;
	ge_ssr_options_default(&o);
	ge_ssr_store store;
	ge_ssr_store_init(&store, &o);
	CHECK(gap_is(&store, t, false, 0, 0));
	ingest_truth(&w, &store, t, ge_epoch_add_secs(t, 0.2));
	CHECK(gap_is(&store, ge_epoch_add_secs(t, 59.0), false, 0, 0));
	CHECK(gap_is(&store, ge_epoch_add_secs(t, -59.0), false, 0, 0));
	CHECK(gap_is(&store, ge_epoch_add_secs(t, -60.0), true, -60.0, 60.0));
	CHECK(gap_is(&store, ge_epoch_add_secs(t, 75.0), true, 75.0, 60.0));
	CHECK(gap_is(&store, ge_epoch_add_secs(t, -75.0), true, -75.0, 60.0));
	ge_ssr_store_free(&store);
	ge_sim_world_free(&w);
}

/* slow_live_ppp : service qui met 3 s par époque d'un flux à 1 Hz. */
static void slow_live_ppp(bool with_live_edge, size_t *done, size_t *starved, uint64_t *skipped, double *worst)
{
	*done = *starved = 0;
	*skipped = 0;
	*worst = 0.0;
	ge_epoch launch = ge_epoch_from_utc(2026, 11, 10, 13, 22, 28.0);
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.start = ge_epoch_from_utc(2026, 11, 10, 13, 0, 0.0);
	c.duration_s = 7200.0;
	c.interval_s = 1.0;
	ge_sim_world w;
	if (ge_sim_world_new(&w, &c) != GC_OK) {
		CHECK(false);
		return;
	}
	ge_ssr_options so;
	ge_ssr_options_default(&so);
	ge_ssr_store store;
	ge_ssr_store_init(&store, &so);
	ge_ppp_config pc;
	ge_ppp_config_default(&pc);
	pc.bands[0] = (ge_sys_bands){.sys = GC_GPS, .bands = {1, 2}, .n = 2};
	pc.bands[1] = (ge_sys_bands){.sys = GC_GALILEO, .bands = {1, 5}, .n = 2};
	pc.n_bands = 2;
	pc.use_code_bias = true;
	ge_ppp ppp;
	if (ge_ppp_new(&ppp, &pc) != GC_OK) {
		CHECK(false);
		ge_ssr_store_free(&store);
		ge_sim_world_free(&w);
		return;
	}
	mh_live_edge live = {0};
	double clock = 0.0, next_ssr = 0.0;
	for (int k = 0; k < 180; k++) {
		ge_epoch t = ge_epoch_add_secs(launch, (double)k);
		ge_epoch_obs obs;
		if (ge_sim_next_epoch(&w, t, &obs, nullptr) != GC_OK) {
			CHECK(false);
			break;
		}
		double arrival = (double)k + 0.3;
		clock = fmax(clock, arrival);
		while (next_ssr <= clock) {
			ge_epoch ts = ge_epoch_add_secs(launch, next_ssr);
			ingest_truth(&w, &store, ts, ge_epoch_add_secs(ts, 0.2));
			next_ssr += 5.0;
		}
		if (with_live_edge &&
		    mh_live_edge_late(&live, ge_epoch_to_unix_utc(t, nullptr), ge_epoch_to_unix_utc(launch, nullptr) + clock)) {
			ge_epoch_obs_free(&obs);
			continue;
		}
		ge_sat_provider prov = {.kind = GE_PROVIDER_SSR, .nav = &w.nav, .ssr = &store, .fallback_broadcast = false};
		ge_ppp_solution sol;
		ge_ppp_error err;
		int rc = ge_ppp_process(&ppp, &obs, &prov, &sol, &err);
		if (rc == GC_OK) {
			(*done)++;
			*worst = fmax(*worst, clock - arrival);
			clock += 3.0;
			ge_ppp_solution_free(&sol);
		} else if (rc == GC_ERR_DOMAIN && err.kind == GE_PPP_NOT_ENOUGH_SATS && err.n == 0) {
			(*starved)++;
			double gap = 0, max = 0;
			CHECK(mh_live_ssr_time_gap(&store, t, &gap, &max));
			CHECK(gap <= -max && max == 60.0);
		} else {
			fprintf(stderr, "époque %d : %s\n", k, err.msg);
			CHECK(false);
		}
		ge_epoch_obs_free(&obs);
	}
	*skipped = live.skipped;
	ge_ppp_free(&ppp);
	ge_ssr_store_free(&store);
	ge_sim_world_free(&w);
}

static void ppp_temps_reel_service_plus_lent_que_le_flux(void)
{
	size_t done, starved;
	uint64_t skipped;
	double worst;
	slow_live_ppp(false, &done, &starved, &skipped, &worst);
	CHECK(starved > 60 && worst > 59.0);
	CHECK(skipped == 0);
	slow_live_ppp(true, &done, &starved, &skipped, &worst);
	CHECK(starved == 0);
	CHECK(worst <= MH_PPP_MAX_LAG_S + 1e-6);
	CHECK(done >= 55 && done <= 65);
	CHECK(done + skipped == 180);
}

static bool note_is(const char *who, const char *name, bool found, ge_antenna_match how, bool applied,
		    const char *want, bool prefix)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_live_rtk_antenna_note(&b, who, name, found, how, applied);
	bool ok = !mh_buf_failed(&b) && b.data &&
		  (prefix ? !strncmp(b.data, want, strlen(want)) : !strcmp(b.data, want));
	mh_buf_free(&b);
	return ok;
}

/* Note d'une liaison RTK (fin de repli_sans_radome_signale). */
static void note_d_antennes(void)
{
	const char *n = "LEIAR25.R4 LEIT";
	CHECK(note_is("SIM1", n, true, GE_ANTENNA_MATCH_EXACT, true, "SIM1 LEIAR25.R4 LEIT corrigée", false));
	CHECK(note_is("SIM1", n, true, GE_ANTENNA_MATCH_NO_RADOME, true,
		      "SIM1 LEIAR25.R4 LEIT corrigée (calibration sans radôme", true));
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_live_rtk_antenna_note(&b, "SIM1", n, true, GE_ANTENNA_MATCH_NO_RADOME, false);
	CHECK(b.data && strstr(b.data, "connue (calibration sans radôme") && strstr(b.data, "non appliquée"));
	mh_buf_free(&b);
	CHECK(note_is("SIM1", n, false, GE_ANTENNA_MATCH_EXACT, false, "SIM1 LEIAR25.R4 LEIT absente de l'ANTEX", false));
	CHECK(note_is("SIM1", nullptr, false, GE_ANTENNA_MATCH_EXACT, false, "SIM1 inconnue (pas de 1033)", false));
	CHECK(note_is("SIM1", nullptr, true, GE_ANTENNA_MATCH_EXACT, true, "SIM1 inconnue (pas de 1033)", false));
}

/* PPP_SILENT_AFTER_S : 30 min sans réglage, bornes, valeurs refusées. */
static void delai_sans_solution(void)
{
	CHECK(mh_live_silent_after(nullptr) == 1800 && mh_live_silent_after("") == 1800);
	CHECK(mh_live_silent_after("1") == 1 && mh_live_silent_after("3600") == 3600);
	CHECK(mh_live_silent_after("604800") == 604800 && mh_live_silent_after("604801") == -1);
	static const char *const refus[] = {"0", "-5", "+5", " 60", "60 ", "30min", "1e3", "99999999999999999999999999"};
	for (size_t i = 0; i < sizeof refus / sizeof refus[0]; i++)
		CHECK(mh_live_silent_after(refus[i]) == -1);
}

/* Époque en avance sur l'heure du serveur : 5 s admises. */
static void epoque_en_avance(void)
{
	CHECK(!mh_live_epoch_ahead(1000.0, 1000.4));
	CHECK(!mh_live_epoch_ahead(1000.0, 5000.0));
	CHECK(!mh_live_epoch_ahead(1005.0, 1000.0));
	CHECK(mh_live_epoch_ahead(1005.5, 1000.0));
	CHECK(mh_live_epoch_ahead(1000.0 + 302400.0, 1000.0));
}

/* Heure du service : figée par les essais, horloge réelle sinon. */
static void heure_figee(void)
{
	mh_live_clock_fix(1793440830000);
	CHECK(mh_live_now_ms() == 1793440830000);
	mh_live_clock_fix(0);
	CHECK(mh_live_now_ms() > 1700000000000);
}

int main(void)
{
	ecart_de_temps_ssr();
	ppp_temps_reel_service_plus_lent_que_le_flux();
	note_d_antennes();
	heure_figee();
	delai_sans_solution();
	epoque_en_avance();
	printf("test_ppp_live : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
