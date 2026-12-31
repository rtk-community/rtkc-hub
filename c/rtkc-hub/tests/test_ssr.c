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
#include "gnss_codec/gc_ssr.h"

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

/* Transport substitué uniquement à l'édition de liens de cet essai. */
struct mh_ntrip {
	bool ferme;
};
static struct mh_ntrip connexions[5];
static size_t ouvertures, n_trace;
static char trace[32]; /* connexion, envoi, lot vide, fermeture */
static bool refuser_ouverture, refuser_envoi;

mh_ntrip *__wrap_mh_ntrip_source_connect(const mh_ntrip_ep *ep, const char *mp, char *err, size_t el)
{
	trace[n_trace++] = 'c';
	CHECK(!strcmp(ep->user, "hub") && !strcmp(mp, "SSR"));
	if (refuser_ouverture) {
		snprintf(err, el, "HTTP 409");
		return nullptr;
	}
	CHECK(ouvertures < sizeof connexions / sizeof *connexions);
	if (ouvertures == sizeof connexions / sizeof *connexions)
		return nullptr;
	return &connexions[ouvertures++];
}

int __wrap_mh_ntrip_source_send(mh_ntrip *conn, const uint8_t *data, size_t n, char *err, size_t el)
{
	trace[n_trace++] = n ? 'e' : 'v';
	CHECK(conn == &connexions[ouvertures - 1] && !conn->ferme && data);
	if (refuser_envoi) {
		snprintf(err, el, "connexion interrompue");
		return -1;
	}
	return 0;
}

void __wrap_mh_ntrip_close(mh_ntrip *conn)
{
	trace[n_trace++] = 'f';
	CHECK(conn == &connexions[ouvertures - 1] && !conn->ferme);
	conn->ferme = true;
}

static void changement_idf004(void)
{
	mh_config conf = {.caster_host = "127.0.0.1", .caster_port = 2101};
	mh_ssr_ctx ctx = {.cfg = &conf, .agent = "Essai"};
	mh_ssr_publisher p = {.mountpoint = strdup("SSR"), .password = strdup("essai")};
	CHECK(p.mountpoint && p.password);
	if (!p.mountpoint || !p.password) {
		mh_ssr_publisher_free(&p);
		return;
	}
	/* Le transport reçoit des lots opaques. Le codec choisit le même indice pour 5 s et 6 s. */
	uint8_t cinq = gc_update_interval_index(5.0), six = gc_update_interval_index(6.0);
	uint8_t dix = gc_update_interval_index(10.0), une = gc_update_interval_index(1.0);
	CHECK(cinq == six && cinq != dix && une == 0);
	char err[80] = "";
	const uint8_t lot[] = {0xd3};
	CHECK(mh_ssr_publisher_send(&ctx, &p, dix, lot, 0, err, sizeof err) == 0);
	CHECK(p.conn == &connexions[0] && !p.has_update_interval && !strcmp(trace, "cv"));
	CHECK(mh_ssr_publisher_send(&ctx, &p, cinq, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(mh_ssr_publisher_send(&ctx, &p, six, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(mh_ssr_publisher_send(&ctx, &p, dix, lot, 0, err, sizeof err) == 0);
	CHECK(!strcmp(trace, "cveev") && p.conn == &connexions[0] && p.update_interval == cinq && p.sent_bytes == 2);

	/* L'ancien POST est fermé même si le premier nouveau POST reçoit 409. */
	refuser_ouverture = true;
	CHECK(mh_ssr_publisher_send(&ctx, &p, dix, lot, sizeof lot, err, sizeof err) == -1);
	CHECK(!strcmp(trace, "cveevfc") && !strcmp(err, "HTTP 409") && connexions[0].ferme);
	CHECK(!p.conn && !p.has_update_interval && p.sent_bytes == 2);
	refuser_ouverture = false;
	CHECK(mh_ssr_publisher_send(&ctx, &p, dix, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(!strcmp(trace, "cveevfcce") && p.conn == &connexions[1] && p.update_interval == dix && p.sent_bytes == 3);

	/* Un échec à l'écriture ferme aussi le nouveau POST. Le réessai repart avec l'indice zéro. */
	refuser_envoi = true;
	CHECK(mh_ssr_publisher_send(&ctx, &p, une, lot, sizeof lot, err, sizeof err) == -1);
	CHECK(!strcmp(trace, "cveevfccefcef") && connexions[1].ferme && connexions[2].ferme);
	CHECK(!p.conn && !p.has_update_interval && p.sent_bytes == 3);
	refuser_envoi = false;
	CHECK(mh_ssr_publisher_send(&ctx, &p, une, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(mh_ssr_publisher_send(&ctx, &p, une, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(!strcmp(trace, "cveevfccefcefcee") && p.conn == &connexions[3] && p.sent_bytes == 5);
	CHECK(p.has_update_interval && p.update_interval == une);
	CHECK(mh_ssr_publisher_send(&ctx, &p, cinq, lot, sizeof lot, err, sizeof err) == 0);
	CHECK(!strcmp(trace, "cveevfccefcefceefce") && connexions[3].ferme);
	CHECK(p.conn == &connexions[4] && p.update_interval == cinq && p.sent_bytes == 6);
	mh_ssr_publisher_free(&p);
	CHECK(!strcmp(trace, "cveevfccefcefceefcef") && !p.conn && connexions[4].ferme);
}


int main(void)
{
	comptes_reserves();
	ecarts_faibles();
	variable_d_identifiants_prefixee();
	ginan_en_echo_par_point_de_montage();
	delais_obliques();
	morceau_lu();
	changement_idf004();
	printf("test_ssr : %d contrôles, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
