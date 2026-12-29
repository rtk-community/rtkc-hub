/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PPP des bases (src/ppp.c) : les essais du module Rust (crates/hub/src/ppp.rs, mod tests) repris
 * un à un, plus le rendu JSON et les nombres à la Rust. La parité complète, cas tirés au hasard,
 * est faite par tools/compare_ppp.py contre l'oracle Rust (`make compare-ppp`).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ppp.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Point fictif (45° N, 4° E, 200 m). */
static const double P[3] = {4506727.331382301, 315141.0745822487, 4487489.830222157};

static void convention_de_point(void)
{
	CHECK(mh_ppp_is_null_antenna("ADVNULLANTENNA"));
	CHECK(mh_ppp_is_null_antenna("ADVNULLANTENNA NONE"));
	CHECK(mh_ppp_is_null_antenna("  "));
	CHECK(mh_ppp_is_null_antenna(nullptr));
	CHECK(!mh_ppp_is_null_antenna("TWIVC6050       NONE"));
	CHECK(mh_ppp_ref_point_of(nullptr, "ADVNULLANTENNA") == MH_RP_APC_L1);
	CHECK(mh_ppp_ref_point_of(nullptr, "HXCGPS500       NONE") == MH_RP_ARP);
	CHECK(mh_ppp_ref_point_of("marker", "ADVNULLANTENNA") == MH_RP_MARKER);
	mh_ref_point p;
	CHECK(mh_ref_point_parse("l1_pc", 5, &p) && p == MH_RP_APC_L1);
	CHECK(mh_ppp_ref_point_of(nullptr, nullptr) == MH_RP_ARP);
	CHECK(mh_ppp_ref_point_of(nullptr, " ") == MH_RP_ARP);
	/* propre au C : noms et libellés */
	CHECK(!strcmp(mh_ref_point_name(MH_RP_MARKER), "marker"));
	CHECK(!strcmp(mh_ref_point_label(MH_RP_APC_L1), "centre de phase L1"));
	CHECK(!mh_ref_point_parse(" arpx", 5, &p));
}

static void decalage_arp_vers_point(void)
{
	ge_antenna_model m = {0};
	const double pco[3] = {0.001, -0.002, 0.065};
	CHECK(ge_antenna_set_pco(&m, (ge_ant_key){'G', 1}, pco) == 0);
	double d[3];
	CHECK(mh_ppp_arp_to_point_enu(MH_RP_APC_L1, &m, false, 0, d) && d[0] == -0.002 && d[1] == 0.001 &&
	      d[2] == 0.065);
	CHECK(mh_ppp_arp_to_point_enu(MH_RP_ARP, nullptr, false, 0, d) && d[0] == 0 && d[1] == 0 && d[2] == 0);
	CHECK(mh_ppp_arp_to_point_enu(MH_RP_MARKER, nullptr, true, 1.5, d) && d[2] == -1.5);
	CHECK(!mh_ppp_arp_to_point_enu(MH_RP_APC_L1, nullptr, false, 0, d));
	ge_antenna_model_free(&m);
	double up[3], enu[3];
	mh_ppp_shift_enu(P, (const double[3]){0.0, 0.0, 0.065}, up);
	mh_ppp_offset_enu(up, P, enu);
	CHECK(fabs(enu[2] - 0.065) < 1e-9 && fabs(enu[0]) < 1e-9 && fabs(enu[1]) < 1e-9);
}

static void repere_suspect(void)
{
	ge_epoch t = ge_epoch_from_utc(2026, 11, 3, 10, 0, 0.0);
	double etrf[3], back[3], d[3], same[3];
	ge_ref_frame_from_itrf2020(GE_FRAME_ETRF2000, P, t, etrf);
	const char *f = mh_ppp_frame_mismatch(P, etrf, GE_FRAME_ETRF2000, P, t);
	CHECK(f && !strcmp(f, "ITRF2020"));
	CHECK(!mh_ppp_frame_mismatch(etrf, etrf, GE_FRAME_ETRF2000, P, t));
	mh_ppp_change_frame(etrf, GE_FRAME_ETRF2000, GE_FRAME_ITRF2020, t, back);
	ge_sub(back, P, d);
	CHECK(ge_norm(d) < 1e-6);
	mh_ppp_change_frame(P, GE_FRAME_ITRF2020, GE_FRAME_ITRF2020, t, same);
	CHECK(!memcmp(same, P, sizeof same));
}

/* Position de référence portée à l'instant de la mesure : valeurs inventées. */
static void reference_datee(void)
{
	ge_epoch t = ge_epoch_from_utc(2026, 11, 3, 10, 0, 0.0);
	double an = ge_decimal_year(t), p[3], d[3];
	/* date ou vitesse inconnue : la position telle quelle, bit pour bit */
	mh_ref_date r = {.connue = false, .an = an - 10.0, .v = {0.03, -0.04, 0.05}};
	mh_ppp_reference_a(P, &r, t, p);
	CHECK(!memcmp(p, P, sizeof p));
	r.connue = true;
	mh_ppp_reference_a(P, &r, t, p);
	ge_sub(p, P, d);
	CHECK(fabs(d[0] - 0.3) < 1e-6 && fabs(d[1] + 0.4) < 1e-6 && fabs(d[2] - 0.5) < 1e-6);
	/* mesurée aujourd'hui, ou immobile : rien ne change */
	r.an = an;
	mh_ppp_reference_a(P, &r, t, p);
	CHECK(!memcmp(p, P, sizeof p));
	r = (mh_ref_date){.connue = true, .an = 1990.0};
	mh_ppp_reference_a(P, &r, t, p);
	CHECK(!memcmp(p, P, sizeof p));
	/* date après la mesure (essai rejoué) : le mouvement se fait à l'envers ; sur place */
	r = (mh_ref_date){.connue = true, .an = an + 1.0, .v = {0.1, 0.0, 0.0}};
	memcpy(p, P, sizeof p);
	mh_ppp_reference_a(p, &r, t, p);
	CHECK(fabs(p[0] - P[0] + 0.1) < 1e-6 && p[1] == P[1] && p[2] == P[2]);
}

/* Boucle temps réel simulée (slow_consumer du Rust). */
static void slow_consumer(mh_live_edge *live, double cost, double latency, size_t n, size_t *done, double *worst,
			  double *last)
{
	double clock = -INFINITY;
	*done = 0;
	*worst = 0.0;
	*last = 0.0;
	for (size_t k = 0; k < n; k++) {
		double t = (double)k, arrival = (double)k + latency;
		clock = fmax(clock, arrival);
		if (live && mh_live_edge_late(live, t, clock))
			continue;
		*last = clock - arrival;
		*worst = fmax(*worst, *last);
		(*done)++;
		clock += cost;
	}
}

static void fil_de_l_eau_service_plus_lent(void)
{
	size_t n = 600, done;
	double worst, last;
	slow_consumer(nullptr, 2.5, 0.4, n, &done, &worst, &last);
	CHECK(done == n);
	CHECK(last > 300.0 && worst > 60.0);
	const double lat[] = {0.4, 20.0, -5.0};
	for (int i = 0; i < 3; i++) {
		mh_live_edge live = {0};
		slow_consumer(&live, 2.5, lat[i], n, &done, &worst, &last);
		CHECK(worst <= MH_PPP_MAX_LAG_S + 1e-6);
		CHECK(done >= 230 && done <= 245);
		CHECK(live.skipped == n - done);
		CHECK(live.lag_s <= MH_PPP_MAX_LAG_S + 2.5);
	}
}

static void fil_de_l_eau_a_l_heure(void)
{
	const double lat[] = {0.4, 20.0, -5.0};
	for (int i = 0; i < 3; i++) {
		mh_live_edge live = {0};
		size_t done;
		double worst, last;
		slow_consumer(&live, 0.2, lat[i], 600, &done, &worst, &last);
		CHECK(done == 600 && live.skipped == 0);
		CHECK(worst < 1e-9 && fabs(live.lag_s) < 1e-9);
	}
	mh_live_edge live = {0};
	for (unsigned k = 0; k < 600; k++) {
		double arrival = (double)((k / 5) * 5 + 4) + 0.4;
		CHECK(!mh_live_edge_late(&live, (double)k, arrival));
		CHECK(live.lag_s <= 4.0 + 1e-9);
	}
}

static void fil_de_l_eau_latence_qui_change(void)
{
	mh_live_edge live = {0};
	for (int k = 0; k < 100; k++)
		CHECK(!mh_live_edge_late(&live, k, k + 1.0));
	int first = -1, last = -1, n = 0;
	for (int k = 100; k < 300; k++)
		if (mh_live_edge_late(&live, k, k + 40.0)) {
			if (first < 0)
				first = k;
			last = k;
			n++;
		}
	CHECK(first == 100 && last == 130 && n == 31);
	CHECK(fabs(live.lag_s) < 1e-9);
	for (int k = 300; k < 400; k++)
		CHECK(!mh_live_edge_late(&live, k, k + 1.0));
	CHECK(mh_live_edge_late(&live, 400.0, 413.0));
	CHECK(live.skipped == 32);
}

static void fil_de_l_eau_rattrapage_lent(void)
{
	mh_live_edge live = {0};
	CHECK(!mh_live_edge_late(&live, 0.0, 0.5));
	int first_kept = -1;
	for (int k = 1; k <= 200; k++) {
		double t = k, now = 100.0 + k / 2.0 + 0.5;
		if (!mh_live_edge_late(&live, t, now) && first_kept < 0) {
			first_kept = k;
			CHECK(live.lag_s <= MH_PPP_MAX_LAG_S);
		}
	}
	CHECK(first_kept == 180);
	CHECK(live.skipped == 179);
	CHECK(mh_live_edge_late(&live, 300.0, 311.0));
}

/* Propre au C : JSON et nombres comme serde_json et format! du Rust. */
static void rendus(void)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_fmt_fixed(&b, NAN, 3, true);
	mh_buf_putc(&b, ' ');
	mh_fmt_fixed(&b, INFINITY, 3, true);
	mh_buf_putc(&b, ' ');
	mh_fmt_fixed(&b, -0.0, 3, true);
	mh_buf_putc(&b, ' ');
	mh_fmt_fixed(&b, 0.0, 3, true);
	mh_buf_putc(&b, ' ');
	mh_fmt_fixed(&b, 1.0005, 3, false);
	CHECK(b.data && !strcmp(b.data, "NaN +inf -0.000 +0.000 1.000"));
	mh_buf_reset(&b);
	mh_ppp_feed f = {.frames = 3, .provider = nullptr, .lag_s = NAN, .point = "ARP"};
	mh_ppp_feed_json(&f, &b);
	CHECK(b.data && strstr(b.data, "\"lag_s\":null") && strstr(b.data, "\"provider\":\"\"") &&
	      strstr(b.data, "\"point\":\"ARP\""));
	mh_buf_reset(&b);
	ge_ar_summary a = {.has_refusal = true, .refusal = {.kind = GE_AR_TOO_FEW_CANDIDATES, .n = 2, .min_n = 4}};
	mh_ar_summary_json(&a, &b);
	CHECK(b.data && strstr(b.data, "\"refusal\":{\"kind\":\"too_few_candidates\",\"n\":2,\"min\":4}"));
	mh_buf_reset(&b);
	mh_ppp_mean m = {0};
	double v[3];
	CHECK(!mh_ppp_mean_value(&m, v));
	mh_ppp_mean_push(&m, (const double[3]){1, 2, 3});
	mh_ppp_mean_push(&m, (const double[3]){3, 4, 5});
	CHECK(mh_ppp_mean_value(&m, v) && v[0] == 2 && v[1] == 3 && v[2] == 4);
	mh_buf_free(&b);
}

int main(void)
{
	convention_de_point();
	decalage_arp_vers_point();
	repere_suspect();
	reference_datee();
	fil_de_l_eau_service_plus_lent();
	fil_de_l_eau_a_l_heure();
	fil_de_l_eau_latence_qui_change();
	fil_de_l_eau_rattrapage_lent();
	rendus();
	printf("test_ppp : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
