/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison SSR (src/ssr.c, src/ssr_db.c, src/ssr_service.c) : les essais du module Rust
 * (crates/hub/src/ssr.rs : comptes_reserves, ecarts_faibles, variable_d_identifiants_prefixee,
 * ginan_en_echo_par_point_de_montage) repris un à un, plus la lecture des délais obliques
 * (slants) et le traitement d'un morceau lu. La parité complète, cas tirés au hasard et service
 * par phases contre de faux casters, est faite par tools/compare_ssr.py contre l'oracle Rust
 * (`make compare-ssr`).
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "ssr.h"
#include "ssr_db.h"
#include "ssr_service.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool reserve(const char *u, const char *h)
{
	static const char r[] = "basegnss,club@euref-ip.net";
	return mh_ssr_is_reserved(u, strlen(u), h, strlen(h), r, strlen(r));
}

static void comptes_reserves(void)
{
	CHECK(reserve("BaseGNSS", "products.igs-ip.net"));
	CHECK(reserve("club", "euref-ip.net"));
	CHECK(!reserve("club", "products.igs-ip.net"));
	CHECK(!reserve("hub", "products.igs-ip.net"));
	CHECK(!reserve("", "x"));
}

static void ecarts_faibles(void)
{
	CHECK(mh_ssr_compare_ok((const double[4]){0.03, 0.08, 0.05, 0.09}));
	CHECK(mh_ssr_compare_ok((const double[4]){-0.05, 0.10, 0.10, -0.10}));
	CHECK(!mh_ssr_compare_ok((const double[4]){0.06, 0.01, 0.01, 0.01}));
	CHECK(!mh_ssr_compare_ok((const double[4]){0.01, 0.01, 0.01, 0.2}));
	CHECK(!mh_ssr_compare_ok((const double[4]){NAN, 0.0, 0.0, 0.0}));
}

static mh_ssr_config cfg(char *orbit)
{
	return (mh_ssr_config){.enabled = true,
			       .output_mountpoint = "SSR",
			       .output_password = "",
			       .update_interval_s = 5.0,
			       .max_clock_dev_m = 0.3,
			       .max_orbit_dev_m = 0.3,
			       .min_providers = 1,
			       .ppp_interval_s = 1.0,
			       .ppp_log_interval_s = 60.0,
			       .ppp_offset_warn_m = 0.1,
			       .eph_mountpoint = "EPH",
			       .ginan_enabled = true,
			       .ginan_mountpoint = "GINAN",
			       .ginan_orbit_mountpoint = orbit};
}

static mh_ssr_source src(char *name, char *host, char *mp)
{
	return (mh_ssr_source){.id = 1,
			       .name = name,
			       .kind = "ssr",
			       .host = host,
			       .mountpoint = mp,
			       .weight = 1.0,
			       .enabled = true};
}

static bool nom_ok(const char *v)
{
	return mh_ssr_auth_env_name_ok(v, strlen(v));
}

static void variable_d_identifiants_prefixee(void)
{
	CHECK(nom_ok("SSR_AUTH_IGS"));
	CHECK(nom_ok("SSR_AUTH_club_2"));
	static const char *const mauvais[] = {"",	      "SSR_AUTH_",    "DATABASE_URL",   "JWT_SECRET",
					      "ssr_auth_igs", "SSR_AUTH_A-B", "SSR_AUTH_É", "XSSR_AUTH_A"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!nom_ok(mauvais[i]));
	/* Variables propres à cet essai (aucune autre ne les lit). */
	CHECK(setenv("SSR_AUTH_ESSAI_P09", "club:secret", 1) == 0);
	CHECK(setenv("ESSAI_P09_HORS_PREFIXE", "base:motdepasse", 1) == 0);
	mh_ssr_source s = src("igs", "products.igs-ip.net", "SSRA00IGS0");
	s.auth_env = " SSR_AUTH_ESSAI_P09 ";
	CHECK(mh_ssr_auth_present(&s) == 1);
	char *u = mh_ssr_effective_username(&s);
	CHECK(u && !strcmp(u, "club"));
	free(u);
	s.auth_env = "ESSAI_P09_HORS_PREFIXE";
	CHECK(mh_ssr_auth_present(&s) == 0);
	u = mh_ssr_effective_username(&s);
	CHECK(!u);
	free(u);
	s.auth_env = nullptr;
	CHECK(mh_ssr_auth_present(&s) == -1);
}

static void ginan_en_echo_par_point_de_montage(void)
{
	/* Orbites de départ = sortie combinée (NULL avec combinaison active, ou désignée). */
	mh_ssr_config cs[2] = {cfg(nullptr), cfg("SSR")};
	for (int i = 0; i < 2; i++) {
		mh_ssr_source a = src("ginan", nullptr, "GINAN");
		CHECK(mh_ssr_ginan_echo(&cs[i], &a));
		/* Renommée : toujours reconnue par son point de montage local. */
		mh_ssr_source b = src("autre-nom", " ", "GINAN");
		CHECK(mh_ssr_ginan_echo(&cs[i], &b));
		/* Même nom de point de montage sur un caster externe : pas Ginan. */
		mh_ssr_source c = src("cnes", "ppp.example", "GINAN");
		CHECK(!mh_ssr_ginan_echo(&cs[i], &c));
		mh_ssr_source d = src("cnes", nullptr, "CLK93");
		CHECK(!mh_ssr_ginan_echo(&cs[i], &d));
	}
	/* Autres orbites, ou aucune : Ginan peut être mêlé. */
	mh_ssr_source g = src("ginan", nullptr, "GINAN");
	mh_ssr_config o = cfg("CLK93");
	CHECK(!mh_ssr_ginan_echo(&o, &g));
	o = cfg("");
	CHECK(!mh_ssr_ginan_echo(&o, &g));
	mh_ssr_config off = cfg(nullptr);
	off.enabled = false;
	CHECK(!mh_ssr_ginan_echo(&off, &g));
}

/* Propre au C : délais obliques lus comme serde (Vec<SlantIono>, unwrap_or_default). */
static size_t slants(const char *s)
{
	ge_slant_iono *v = nullptr;
	size_t n = 99;
	CHECK(mh_ssr_slants_parse(s, strlen(s), &v, &n) == 0);
	free(v);
	return n;
}

static void delais_obliques(void)
{
	const char *un = "[{\"sat\":{\"sys\":\"gps\",\"prn\":5},\"az\":1.5,\"el\":0.5,\"lat_pp\":0.8,"
			 "\"lon_pp\":0.1,\"mf\":1.2,\"stec_tecu\":12.5,\"sigma_tecu\":0.3}]";
	ge_slant_iono *v = nullptr;
	size_t n = 0;
	CHECK(mh_ssr_slants_parse(un, strlen(un), &v, &n) == 0);
	CHECK(n == 1 && v && v[0].sat.prn == 5 && v[0].stec_tecu == 12.5 && v[0].sigma_tecu == 0.3);
	free(v);
	/* forme tableau (serde accepte une séquence pour une structure) */
	CHECK(slants("[[[\"galileo\",11],1,2,3,4,5,6,7]]") == 1);
	/* une entrée illisible : aucune (unwrap_or_default) */
	CHECK(slants("[[[\"galileo\",11],1,2,3,4,5,6,7],{\"sat\":1}]") == 0);
	CHECK(slants("[[[\"gps\",300],1,2,3,4,5,6,7]]") == 0);
	CHECK(slants("{}") == 0);
	CHECK(slants("null") == 0);
	CHECK(slants("[]") == 0);
	CHECK(slants("") == 0);
}

/* Propre au C : un morceau lu compte octets, trames et types (cœur du lecteur, sans réseau). */
static void morceau_lu(void)
{
	mh_ssr_task *t = calloc(1, sizeof *t);
	CHECK(t != nullptr);
	if (!t)
		return;
	pthread_mutex_init(&t->mu_feeder, nullptr);
	pthread_mutex_init(&t->mu_stats, nullptr);
	pthread_mutex_init(&t->mu_status, nullptr);
	ge_feeder_new(&t->feeder);
	gc_framer fr;
	gc_framer_init(&fr);
	/* trame RTCM 3 vide de type 1005 coupée en deux, puis du bruit */
	static const uint8_t trame[] = {0xD3, 0x00, 0x02, 0x3E, 0xD0, 0x00, 0x00, 0x00};
	gc_announced_crs crs;
	uint8_t c[8];
	memcpy(c, trame, sizeof c);
	(void)mh_ssr_feed_chunk(t, &fr, c, 3, &crs);
	(void)mh_ssr_feed_chunk(t, &fr, c + 3, 5, &crs);
	static const uint8_t bruit[] = "pas du RTCM";
	CHECK(!mh_ssr_feed_chunk(t, &fr, bruit, sizeof bruit - 1, &crs));
	mh_ssr_stats s;
	CHECK(mh_ssr_task_stats(t, &s) == 0);
	CHECK(s.bytes == 8 + sizeof bruit - 1);
	mh_ssr_stats_free(&s);
	gc_framer_free(&fr);
	ge_feeder_free(&t->feeder);
	mh_ssr_stats_free(&t->stats);
	pthread_mutex_destroy(&t->mu_feeder);
	pthread_mutex_destroy(&t->mu_stats);
	pthread_mutex_destroy(&t->mu_status);
	free(t);
}

int main(void)
{
	comptes_reserves();
	ecarts_faibles();
	variable_d_identifiants_prefixee();
	ginan_en_echo_par_point_de_montage();
	delais_obliques();
	morceau_lu();
	printf("test_ssr : %d contrôles, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
