/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de rtk.c et hybrid.c : ceux des modules Rust (crates/hub/src/rtk.rs, pair_tests ;
 * crates/hub/src/hybrid.rs, tests), plus le message d'un mouvement brusque et le choix du coupable.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hybrid.h"
#include "rtk.h"
#include "gnss_engine/ge_models.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d : échec : %s\n", __FILE__, __LINE__, #cond);        \
		}                                                                                  \
	} while (0)

static void appariement_a_la_seconde_la_plus_proche(void)
{
	int64_t k;
	CHECK(mh_rtk_pair_key((ge_epoch){100, 0.0}, &k) && k == 100);
	CHECK(mh_rtk_pair_key((ge_epoch){100, 0.001}, &k) && k == 100);
	CHECK(mh_rtk_pair_key((ge_epoch){99, 0.999}, &k) && k == 100);
	CHECK(!mh_rtk_pair_key((ge_epoch){100, 0.5}, &k));
	CHECK(!mh_rtk_pair_key((ge_epoch){100, 0.2}, &k));
}

static void message_de_mouvement(void)
{
	double j[3] = {0.031, -0.0049, 0.12};
	mh_buf who, msg;
	mh_buf_init(&who, 0);
	mh_buf_init(&msg, 0);
	mh_rtk_motion_message(GE_CULPRIT_REFERENCE, "B1", "R1", j, &who, &msg);
	CHECK(!mh_buf_failed(&who) && !strcmp(who.data, "R1"));
	CHECK(strstr(msg.data, "est +3,1 cm, nord -0,5 cm, haut +12,0 cm vu par B1") != nullptr);
	mh_buf_reset(&who);
	mh_buf_reset(&msg);
	mh_rtk_motion_message(GE_CULPRIT_EITHER, "B1", "R1", j, &who, &msg);
	CHECK(!strcmp(who.data, "B1") && strstr(msg.data, "saut sur la ligne de base B1 ← R1") == msg.data);
	mh_buf_free(&who);
	mh_buf_free(&msg);

	/* deux liaisons vers la même référence voient le même saut : la référence est désignée */
	mh_rtk_jumps js = {0};
	ge_culprit_kind c;
	const char **o;
	size_t no;
	CHECK(mh_rtk_jumps_record(&js, "B1", "R1", j, 1000000, &c, &o, &no) == 0);
	CHECK(c == GE_CULPRIT_EITHER && no == 0);
	free(o);
	CHECK(mh_rtk_jumps_record(&js, "B2", "R1", j, 1030000, &c, &o, &no) == 0);
	CHECK(c == GE_CULPRIT_REFERENCE && no == 2);
	free(o);
	/* 15 min plus tard, les anciens sont oubliés */
	CHECK(mh_rtk_jumps_record(&js, "B3", "R1", j, 1030000 + 15 * 60000, &c, &o, &no) == 0);
	CHECK(c == GE_CULPRIT_EITHER && js.n == 1);
	free(o);
	mh_rtk_jumps_free(&js);
}

static ge_ppp_solution sol(double t, const double pos[3], double sigma, bool fixed)
{
	ge_ppp_solution s = {.t = ge_epoch_from_unix_utc(t, nullptr),
			     .sigma_enu = {sigma, sigma, sigma * 1.5},
			     .ztd_wet = 0.1,
			     .ztd_sigma = 0.01,
			     .zhd = 2.3,
			     .n_sat = 12,
			     .n_obs = 40,
			     .rms_code = 0.3,
			     .rms_phase = 0.003,
			     .epochs = 600,
			     .fixed = fixed,
			     .ratio = 5.0};
	memcpy(s.pos, pos, sizeof s.pos);
	for (int i = 0; i < 3; i++)
		s.cov[i][i] = sigma * sigma;
	return s;
}

static const double PI = 3.14159265358979323846; /* f64::to_radians */
static const double T0 = 1800000000.0;

static ge_hy_branch ppp(double t, const double pos[3], bool fixed)
{
	ge_ppp_solution s = sol(T0 + t, pos, 0.005, fixed);
	return mh_hybrid_branch(GE_HY_PPP, &s, GE_FRAME_ETRF2000);
}

static ge_hy_branch rtk(double t, const double pos[3], double sigma)
{
	ge_ppp_solution s = sol(T0 + t, pos, sigma, true);
	return mh_hybrid_branch(GE_HY_RTK, &s, GE_FRAME_ETRF2000);
}

static void on_rtk(mh_hybrid_hub *h, const char *ref, ge_hy_branch b)
{
	CHECK(mh_hybrid_on_rtk(h, "B", ref, &b, 0) == 0);
}

static int on_ppp(mh_hybrid_hub *h, ge_hy_branch b, int64_t now, mh_hybrid_step *st)
{
	mh_hybrid_step_free(st);
	return mh_hybrid_on_ppp(h, "B", &b, now, st);
}

static bool same_epoch(ge_epoch a, double t)
{
	ge_epoch b = ge_epoch_from_unix_utc(t, nullptr);
	return a.sec == b.sec && a.frac == b.frac;
}

static void appariement_par_epoque_et_desaccord(void)
{
	mh_hybrid_hub hub = {0};
	ge_geodetic g = {.lat = 45.0 * (PI / 180.0), .lon = 3.0 * (PI / 180.0), .h = 400.0};
	double p[3];
	ge_geodetic_to_ecef(g, p);
	mh_hybrid_step st = {0};
	mh_buf d;
	mh_buf_init(&d, 0);
	CHECK(on_ppp(&hub, ppp(0, p, true), 1000, &st) == 0);
	for (int k = 0; k < 6; k++) {
		on_rtk(&hub, "A", rtk(k, p, 0.004));
		on_rtk(&hub, "C", rtk(k, p, 0.003));
	}
	CHECK(on_ppp(&hub, ppp(4, p, true), 10000, &st) == 1);
	CHECK(!strcmp(mh_hybrid_step_mode(&st), "fused"));
	CHECK(st.rtk_reference && !strcmp(st.rtk_reference, "C"));
	CHECK(st.counters.n_fused == 1);
	CHECK(same_epoch(st.t, T0 + 4));
	CHECK(on_ppp(&hub, ppp(10, p, true), 20000, &st) == 1);
	CHECK(same_epoch(st.t, T0 + 4) && st.counters.n_fused == 1);
	on_rtk(&hub, "A", rtk(10, p, 0.004));
	on_rtk(&hub, "A", rtk(11, p, 0.004));
	CHECK(on_ppp(&hub, ppp(11, p, true), 26000, &st) == 1);
	CHECK(st.counters.n_fused == 2 && same_epoch(st.t, T0 + 10));
	on_rtk(&hub, "A", rtk(14, p, 0.004));
	CHECK(on_ppp(&hub, ppp(12, p, true), 32000, &st) == 1);
	CHECK(!strcmp(mh_hybrid_step_mode(&st), "ppp_only") && !st.rtk_reference);
	CHECK(st.counters.n_fused == 3 && st.counters.n_single == 1);
	on_rtk(&hub, "A", rtk(20, p, 0.004));
	on_rtk(&hub, "A", rtk(21, p, 0.004));
	CHECK(on_ppp(&hub, ppp(20, p, false), 40000, &st) == 1);
	CHECK(!strcmp(mh_hybrid_step_mode(&st), "rtk_only"));
	mh_hybrid_step_detail(&st, &d);
	mh_buf_putc(&d, '\0');
	CHECK(!mh_buf_failed(&d) && !strncmp(d.data, "PPP écarté", strlen("PPP écarté")));
	double q[3], e[3], n[3], u[3];
	ge_geodetic_enu_axes(&g, e, n, u);
	for (int i = 0; i < 3; i++)
		q[i] = p[i] + 0.10 * u[i];
	on_rtk(&hub, "A", rtk(30, q, 0.004));
	on_rtk(&hub, "A", rtk(31, q, 0.004));
	CHECK(on_ppp(&hub, ppp(30, p, true), 50000, &st) == 1);
	CHECK(!strcmp(mh_hybrid_step_mode(&st), "inconsistent"));
	CHECK(st.has_inconsistent_since && st.inconsistent_since_ms == 50000);
	mh_buf_reset(&d);
	mh_hybrid_step_detail(&st, &d);
	mh_buf_putc(&d, '\0');
	CHECK(!mh_buf_failed(&d) && strstr(d.data, "χ²") != nullptr);
	on_rtk(&hub, "A", rtk(32, q, 0.004));
	CHECK(on_ppp(&hub, ppp(31, p, true), 51000, &st) == 0);
	mh_hybrid_reset(&hub, "B");
	on_rtk(&hub, "A", rtk(40, p, 0.004));
	on_rtk(&hub, "A", rtk(41, p, 0.004));
	CHECK(on_ppp(&hub, ppp(40, p, true), 60000, &st) == 1);
	CHECK(st.counters.n_inconsistent == 0 && !strcmp(mh_hybrid_step_mode(&st), "fused"));
	for (int k = 0; k < 12; k++)
		(void)on_ppp(&hub, ppp(50 + k, p, true), 70000 + k * 10000, &st);
	CHECK(on_ppp(&hub, ppp(62, p, true), 200000, &st) == 1);
	CHECK(!strcmp(mh_hybrid_step_mode(&st), "ppp_only"));
	CHECK(ge_epoch_diff(st.t, ge_epoch_from_unix_utc(T0 + 50, nullptr)) >= 0.0);
	mh_hybrid_step_free(&st);
	mh_buf_free(&d);
	mh_hybrid_hub_free(&hub);
}

int main(void)
{
	appariement_a_la_seconde_la_plus_proche();
	message_de_mouvement();
	appariement_par_epoque_et_desaccord();
	printf("test_rtk : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
