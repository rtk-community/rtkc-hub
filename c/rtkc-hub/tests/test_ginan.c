/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ginan en mode réseau (src/ginan.c) : les essais du module Rust (crates/hub/src/ginan.rs,
 * mod tests) repris un à un, plus quelques cas propres au C (épuisement des identifiants, aucun
 * fichier temporaire laissé, fichier remplacé par un lien). La parité complète, cas tirés au hasard,
 * est faite par tools/compare_ginan.py contre l'oracle Rust (`make compare-ginan`).
 */
#define _POSIX_C_SOURCE 200809L
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ginan.h"
#include "gnss_engine/ge_models.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static mh_ginan_settings settings_for_test(void)
{
	return (mh_ginan_settings){.ginan_enabled = true,
				   .ginan_mountpoint = "GINAN0",
				   .ginan_password = "pw",
				   .ginan_orbit_mountpoint = nullptr,
				   .enabled = true,
				   .output_mountpoint = "SSRA00RTK0",
				   .eph_enabled = true,
				   .eph_mountpoint = "EPH",
				   .provider_id = 7,
				   .solution_id = 15};
}

static bool pick_is(const char *ident, const char *mp, const char *const *taken, size_t nt, const char *want)
{
	char out[5];
	return mh_ginan_pick_id(ident, mp, taken, nt, out) && !strcmp(out, want);
}

static void identifiants_uniques_et_stables(void)
{
	const char *taken[64] = {nullptr};
	size_t nt = 0;
	CHECK(pick_is("", "SIM0", taken, nt, "SIM0"));
	CHECK(pick_is("monde simule", "ab", taken, nt, "AB00"));
	CHECK(pick_is("lyon", "MP-1", taken, nt, "LYON"));
	CHECK(pick_is("LYON00FRA", "MP-1", taken, nt, "LYON"));
	CHECK(pick_is("Ma base", "BASE-34", taken, nt, "BASE"));
	taken[nt++] = "BASE";
	CHECK(pick_is("", "BASE-35", taken, nt, "BAS0"));
	taken[nt++] = "BAS0";
	CHECK(pick_is("", "BASE-36", taken, nt, "BAS1"));
	static char bas[36][5];
	static const char alph[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	for (size_t i = 0; i < 36; i++) {
		snprintf(bas[i], sizeof bas[i], "BAS%c", alph[i]);
		taken[nt++] = bas[i];
	}
	CHECK(pick_is("", "BASE-99", taken, nt, "BA00"));
}

/* Propre au C : toutes les variantes prises, aucun identifiant. */
static void identifiants_epuises(void)
{
	static const char alph[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
	static char v[1 + 36 + 36 * 36][5];
	const char *taken[1 + 36 + 36 * 36];
	size_t nt = 0;
	snprintf(v[nt], 5, "ZZZZ");
	taken[nt] = v[nt];
	nt++;
	for (size_t i = 0; i < 36; i++, nt++) {
		snprintf(v[nt], 5, "ZZZ%c", alph[i]);
		taken[nt] = v[nt];
	}
	/* « ZZYZ » en dernier : sans lui, c'est le seul libre. */
	for (size_t i = 0; i < 36; i++)
		for (size_t j = 0; j < 36; j++) {
			if (alph[i] == 'Y' && alph[j] == 'Z')
				continue;
			snprintf(v[nt], 5, "ZZ%c%c", alph[i], alph[j]);
			taken[nt] = v[nt];
			nt++;
		}
	snprintf(v[nt], 5, "ZZYZ");
	taken[nt] = v[nt];
	nt++;
	char out[5];
	CHECK(!mh_ginan_pick_id("", "ZZZZ", taken, nt, out));
	CHECK(mh_ginan_pick_id("", "ZZZZ", taken, nt - 1, out) && !strcmp(out, "ZZYZ"));
}

static void antenne_sinex(void)
{
	char o[21];
	CHECK(mh_ginan_sinex_antenna("TRM59800.00 NONE", o) && !strcmp(o, "TRM59800.00     NONE"));
	CHECK(mh_ginan_sinex_antenna("  hxcgnss_a     ", o) && !strcmp(o, "HXCGNSS_A       NONE"));
	CHECK(!mh_ginan_sinex_antenna("A B C", o));
	CHECK(!mh_ginan_sinex_antenna("", o));
	CHECK(!mh_ginan_sinex_antenna("UNNOMDANTENNEBIENTROPLONG NONE", o));
}

static mh_ginan_base base(void)
{
	return (mh_ginan_base){.mountpoint = "SIM1",
			       .origin = "local",
			       .identifier = "",
			       .ginan_id = "SIM1",
			       .has_ref = {true, true, true},
			       .ref = {4510023.0, 236351.0, 4487348.0},
			       .ref_frame = "ITRF2020",
			       .ref_point = "arp",
			       .antenna = "TRM59800.00 NONE",
			       .announced_antenna = "TRM59800.00 NONE",
			       .receiver_type = "SEPT MOSAIC-X5"};
}

static double dist(const double a[3], const double b[3])
{
	double d[3];
	ge_sub(a, b, d);
	return ge_norm(d);
}

static void station_ramenee_a_l_arp_en_itrf2020(void)
{
	ge_epoch t;
	char l[48];
	mh_ginan_apriori_epoch(1793000000.0, &t, l);
	mh_ginan_base b = base();
	mh_ginan_station st, s2, s3;
	mh_buf why;
	mh_buf_init(&why, 0);
	CHECK(mh_ginan_station_of(&b, nullptr, t, &st, &why) == 0);
	CHECK(!strcmp(st.antenna_type, "TRM59800.00     NONE"));
	CHECK(st.apriori_itrf2020[0] == 4510023.0 && st.apriori_itrf2020[1] == 236351.0 &&
	      st.apriori_itrf2020[2] == 4487348.0);
	mh_ginan_base m = b;
	m.ref_point = "marker";
	m.has_arp_height = true;
	m.arp_height_m = 1.5;
	CHECK(mh_ginan_station_of(&m, nullptr, t, &s2, &why) == 0);
	CHECK(fabs(dist(s2.apriori_itrf2020, st.apriori_itrf2020) - 1.5) < 1e-6);
	mh_ginan_base e = b;
	e.ref_frame = "ETRF2000";
	CHECK(mh_ginan_station_of(&e, nullptr, t, &s3, &why) == 0);
	double d = dist(s3.apriori_itrf2020, st.apriori_itrf2020);
	CHECK(d > 0.5 && d < 1.5);
	mh_ginan_station_free(&st);
	mh_ginan_station_free(&s2);
	mh_ginan_station_free(&s3);
	mh_buf_free(&why);
}

static bool skipped_with(const mh_ginan_base *b, ge_epoch t, const char *part)
{
	mh_ginan_station st;
	mh_buf why;
	mh_buf_init(&why, 0);
	int r = mh_ginan_station_of(b, nullptr, t, &st, &why);
	bool ok = r == 1 && (!part || (why.data && strstr(why.data, part)));
	if (r == 0)
		mh_ginan_station_free(&st);
	mh_buf_free(&why);
	return ok;
}

static void bases_ecartees_et_raisons(void)
{
	ge_epoch t;
	char l[48];
	mh_ginan_apriori_epoch(1793000000.0, &t, l);
	mh_ginan_base b = base();
	b.antenna = "ADVNULLANTENNA NONE";
	CHECK(skipped_with(&b, t, "antenne réelle"));
	b = base();
	b.has_ref[0] = false;
	CHECK(skipped_with(&b, t, "référence inconnue"));
	b = base();
	b.ref_point = nullptr;
	b.announced_antenna = "ADVNULLANTENNA";
	CHECK(skipped_with(&b, t, "ANTEX"));
	b = base();
	b.ref_point = "marker";
	CHECK(skipped_with(&b, t, "hauteur"));
	b = base();
	b.origin = "remote";
	CHECK(skipped_with(&b, t, "externe"));
	b = base();
	b.ginan_id = nullptr;
	CHECK(skipped_with(&b, t, nullptr));
}

static bool has(const mh_buf *y, const char *s)
{
	return y->data && strstr(y->data, s);
}

static void fichier_des_stations(void)
{
	mh_ginan_settings s = settings_for_test();
	mh_ginan_station st[1] = {{.id = (char *)"SIM1",
				   .mountpoint = (char *)"SIM1",
				   .antenna_type = "TRM59800.00     NONE",
				   .receiver_type = (char *)"SEPT \"X5\"",
				   .apriori_itrf2020 = {4510023.12346, 236351.0, 4487348.0}}};
	mh_ginan_skipped sk[1] = {{.mountpoint = "SIM0", .reason = "position de référence inconnue\nsur deux lignes"}};
	mh_buf y;
	mh_buf_init(&y, 0);
	mh_ginan_render_stations(&s, "caster:2101", st, 1, sk, 1, "2026-11-01", &y);
	CHECK(!mh_buf_failed(&y));
	CHECK(has(&y, "    satellite_data_root: \"http://caster:2101/\"\n"));
	CHECK(has(&y, "        - \"EPH\"\n        - \"SSRA00RTK0\"\n"));
	CHECK(has(&y, "      SIM1: [\"SIM1\"]\n"));
	CHECK(has(&y, "    apriori_position: [4510023.1235, 236351.0000, 4487348.0000]\n"));
	CHECK(has(&y, "    receiver_type: \"SEPT \\\"X5\\\"\"\n"));
	CHECK(has(&y, "#   - SIM0 : position de référence inconnue sur deux lignes\n"));
	CHECK(has(&y, "        sources: [SSR, BROADCAST]\n"));
	CHECK(has(&y, "    ephemeris_sources: [SSR]\n"));
	CHECK(has(&y, "      url: \"http://<USER>:<PASS>@caster:2101/GINAN0\"\n"));
	CHECK(has(&y, "      provider_id: 7\n      solution_id: 0\n"));
	CHECK(has(&y, "        rtcm_1060: { udi: 5 }\n"));
	CHECK(!has(&y, "pw"));
	mh_ginan_settings b = s;
	b.ginan_orbit_mountpoint = "";
	b.eph_enabled = false;
	mh_buf_reset(&y);
	mh_ginan_render_stations(&b, "caster:2101", nullptr, 0, nullptr, 0, "2026-11-01", &y);
	CHECK(!mh_buf_failed(&y));
	CHECK(has(&y, "      rtcm_inputs: []\n"));
	CHECK(has(&y, "    rtcm_inputs: {}\n"));
	CHECK(has(&y, "        sources: [BROADCAST]\n"));
	CHECK(has(&y, "    ephemeris_sources: [BROADCAST]\n"));
	CHECK(!has(&y, "receiver_options"));
	mh_ginan_settings c = s;
	c.enabled = false;
	size_t n = 0;
	CHECK(mh_ginan_orbit_mountpoint(&c, &n) == nullptr);
	c.ginan_orbit_mountpoint = " SSRA00CNE0 ";
	const char *o = mh_ginan_orbit_mountpoint(&c, &n);
	CHECK(o && n == 10 && !memcmp(o, "SSRA00CNE0", 10));
	mh_buf_free(&y);
}

static size_t entries(const char *d)
{
	DIR *x = opendir(d);
	size_t n = 0;
	if (!x)
		return 0;
	for (struct dirent *e; (e = readdir(x));)
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			n++;
	closedir(x);
	return n;
}

static void secret_et_ecriture_atomique(void)
{
	mh_buf y;
	mh_buf_init(&y, 0);
	mh_ginan_render_secret("a\"b", &y);
	CHECK(!mh_buf_failed(&y) && has(&y, "    user: \"ginan\"\n    pass: \"a\\\"b\"\n"));
	char d[] = "/tmp/test-ginan-XXXXXX";
	CHECK(mkdtemp(d) != nullptr);
	char p[64], q[64];
	snprintf(p, sizeof p, "%s/%s", d, MH_GINAN_SECRET_FILE);
	CHECK(mh_ginan_write_if_changed(p, y.data, y.len, 0600) == 1);
	CHECK(mh_ginan_write_if_changed(p, y.data, y.len, 0600) == 0);
	struct stat sb;
	CHECK(stat(p, &sb) == 0 && (sb.st_mode & 0777) == 0600);
	CHECK(mh_ginan_write_if_changed(p, "autre", 5, 0600) == 1);
	FILE *f = fopen(p, "r");
	char buf[16] = {0};
	CHECK(f && fread(buf, 1, sizeof buf - 1, f) == 5 && !strcmp(buf, "autre"));
	if (f)
		fclose(f);
	CHECK(entries(d) == 1);
	/* Propre au C : mêmes octets mais droits différents → réécrit ; lien remplacé par un fichier. */
	CHECK(mh_ginan_write_if_changed(p, "autre", 5, 0644) == 1);
	CHECK(stat(p, &sb) == 0 && (sb.st_mode & 0777) == 0644);
	snprintf(q, sizeof q, "%s/lien", d);
	CHECK(symlink(MH_GINAN_SECRET_FILE, q) == 0);
	CHECK(mh_ginan_write_if_changed(q, "autre", 5, 0644) == 0);
	CHECK(mh_ginan_write_if_changed(q, "x", 1, 0644) == 1);
	CHECK(lstat(q, &sb) == 0 && S_ISREG(sb.st_mode));
	CHECK(entries(d) == 2);
	CHECK(unlink(q) == 0 && unlink(p) == 0 && rmdir(d) == 0);
	mh_buf_free(&y);
}

static mh_ginan_instant ago(mh_ginan_instant now, int64_t s)
{
	return (mh_ginan_instant){.has = true, .secs = now.secs - s, .nanos = now.nanos};
}

static void ginan_muet(void)
{
	mh_ginan_instant now = {.has = true, .secs = 1794052800, .nanos = 123456789}, none = {0};
	CHECK(!mh_ginan_silent(false, none, ago(now, 600), 3, now));
	CHECK(mh_ginan_silent(false, none, ago(now, 3600), 3, now));
	CHECK(!mh_ginan_silent(false, none, ago(now, 3600), 0, now));
	CHECK(!mh_ginan_silent(false, ago(now, 300), ago(now, 86400), 3, now));
	CHECK(mh_ginan_silent(false, ago(now, 7200), ago(now, 86400), 3, now));
	CHECK(!mh_ginan_silent(true, none, ago(now, 86400), 3, now));
	/* Propre au C : borne de 1 800 s, nanosecondes comprises (whole_seconds tronque). */
	mh_ginan_instant w = ago(now, 1800);
	CHECK(mh_ginan_silent(false, none, w, 1, now));
	w.nanos += 1;
	CHECK(!mh_ginan_silent(false, none, w, 1, now));
}

static void epoque_premier_du_mois(void)
{
	ge_epoch t;
	char l[48];
	mh_ginan_apriori_epoch(1794052800.0, &t, l);
	CHECK(!strcmp(l, "2026-11-01"));
	/* Propre au C : bornes de chrono, dates avant 1970. */
	mh_ginan_apriori_epoch(-1.0, &t, l);
	CHECK(!strcmp(l, "1969-12-01"));
	mh_ginan_apriori_epoch(8210266876799.0, &t, l);
	CHECK(!strcmp(l, "+262142-12-01"));
	mh_ginan_apriori_epoch(-8334601228800.0, &t, l);
	CHECK(!strcmp(l, "-262143-01-01"));
}

int main(void)
{
	identifiants_uniques_et_stables();
	identifiants_epuises();
	antenne_sinex();
	station_ramenee_a_l_arp_en_itrf2020();
	bases_ecartees_et_raisons();
	fichier_des_stations();
	secret_et_ecriture_atomique();
	ginan_muet();
	epoque_premier_du_mois();
	printf("test_ginan : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
