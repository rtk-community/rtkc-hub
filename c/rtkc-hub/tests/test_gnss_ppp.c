/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais des commandes outils de gnss-ppp (src/ppp_outils.c), repris de
 * crates/hub/src/bin/gnss_ppp.rs (tests convert_ecrit_le_rapport_signal_sur_bruit,
 * options_de_ppk) ; la paire RINEX de ppk.rs (repères, hauteurs, antennes, repli sans radôme)
 * est comparée au Rust sur des jeux simulés par tools/compare_gnss_ppp.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "log.h"
#include "ppp_cli.h"
#include "ppp_outils.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_time.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static ge_obs_signal sig(uint8_t band, char attr, bool has_cnr, double cnr)
{
	return (ge_obs_signal){.sig = gc_signal_new(band, (uint32_t)attr),
			       .has_code = true,
			       .code = 21000000.0 + band,
			       .has_phase = true,
			       .phase = 110000000.0,
			       .has_doppler = true,
			       .doppler = -1200.0,
			       .has_cnr = has_cnr,
			       .cnr = cnr,
			       .has_lock = true,
			       .lock_ms = 10000};
}

static bool types_are(const ge_rinex_obs_header *h, gc_constellation sys, const char *const *want, size_t n)
{
	const ge_obs_types *t = ge_rinex_obs_types(h, sys);
	if (!t || t->n != n)
		return false;
	for (size_t i = 0; i < n; i++)
		if (t->types[i].len != strlen(want[i]) || memcmp(t->types[i].s, want[i], t->types[i].len) != 0)
			return false;
	return true;
}

static bool cnr_of(const ge_epoch_obs *e, gc_constellation sys, uint8_t prn, uint8_t band, char attr, double *out)
{
	const ge_sat_obs *so = ge_epoch_obs_sat(e, gc_sat_new(sys, prn));
	const ge_obs_signal *s = so ? ge_sat_obs_signal(so, gc_signal_new(band, (uint32_t)attr)) : nullptr;
	if (!s || !s->has_cnr)
		return false;
	*out = s->cnr;
	return true;
}

/* convert_ecrit_le_rapport_signal_sur_bruit : MSM7 tramés → fichier → convert → RINEX relu. */
static void convert_ecrit_le_rapport_signal_sur_bruit(const char *dir)
{
	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ge_epoch t = ge_epoch_from_unix_utc((double)ts.tv_sec, nullptr);
	ge_obs_signal gps[2] = {sig(1, 'C', true, 45.25), sig(2, 'W', false, 0)};
	ge_obs_signal gal[2] = {sig(1, 'C', true, 38.5), sig(5, 'Q', true, 41.0)};
	ge_sat_obs sats[2] = {{.sat = gc_sat_new(GC_GPS, 7), .signals = gps, .n_signals = 2},
			      {.sat = gc_sat_new(GC_GALILEO, 11), .signals = gal, .n_signals = 2}};
	ge_epoch_obs e = {.t = t, .station_id = 54, .sats = sats, .n_sats = 2};
	ge_payloads p = {0};
	CHECK(ge_encode_msm7(&e, 54, &p) == GC_OK);
	char rtcm[512], obs[512];
	snprintf(rtcm, sizeof rtcm, "%s/flux.rtcm", dir);
	snprintf(obs, sizeof obs, "%s/flux.obs", dir);
	FILE *f = fopen(rtcm, "wb");
	CHECK(f != nullptr);
	if (!f) {
		ge_payloads_free(&p);
		return;
	}
	for (size_t i = 0; i < p.n; i++) {
		uint8_t fr[GC_MAX_FRAME];
		size_t fl = 0;
		CHECK(gc_encode_frame(p.items[i].data, p.items[i].len, fr, sizeof fr, &fl) == GC_OK);
		CHECK(fwrite(fr, 1, fl, f) == fl);
	}
	fclose(f);
	ge_payloads_free(&p);
	char *argv[] = {"--rtcm", rtcm, "--obs", obs, "--marker", "STN"};
	char err[MH_CLI_ERR] = "";
	CHECK(mh_ppp_convert(6, argv, err, sizeof err) == 0);
	mh_buf t2;
	mh_buf_init(&t2, SIZE_MAX / 2);
	CHECK(mh_cli_read(obs, &t2, err, sizeof err) == 0);
	CHECK(t2.data && strstr(t2.data, "SIGNAL STRENGTH UNIT"));
	CHECK(t2.data && !strstr(t2.data, " D1C"));
	ge_rinex_obs back;
	memset(&back, 0, sizeof back);
	ge_string pe = {0};
	CHECK(ge_parse_rinex_obs(t2.data ? t2.data : "", t2.len, &back, &pe) == GC_OK);
	static const char *const g[] = {"C1C", "C2W", "L1C", "L2W", "S1C"};
	static const char *const ga[] = {"C1C", "C5Q", "L1C", "L5Q", "S1C", "S5Q"};
	CHECK(types_are(&back.header, GC_GPS, g, 5));
	CHECK(types_are(&back.header, GC_GALILEO, ga, 6));
	CHECK(back.n_epochs == 1);
	if (back.n_epochs) {
		double c;
		CHECK(cnr_of(&back.epochs[0], GC_GPS, 7, 1, 'C', &c) && c == 45.25);
		CHECK(!cnr_of(&back.epochs[0], GC_GPS, 7, 2, 'W', &c));
		CHECK(cnr_of(&back.epochs[0], GC_GALILEO, 11, 1, 'C', &c) && c == 38.5);
		CHECK(cnr_of(&back.epochs[0], GC_GALILEO, 11, 5, 'Q', &c) && c == 41.0);
	}
	ge_rinex_obs_free(&back);
	ge_string_free(&pe);
	mh_buf_free(&t2);
	unlink(rtcm);
	unlink(obs);
}

/* options_de_ppk : les options mal assemblées sont refusées avant toute lecture ; les bonnes
 * vont jusqu'à la lecture des fichiers (absents ici). */
static void options_de_ppk(void)
{
	char err[MH_CLI_ERR];
	struct {
		int n;
		char *a[8];
		const char *msg;
	} mauvais[] = {
	    {6, {"--base", "b.rtcm", "--rover-obs", "r.obs", "--nav", "n"},
	     "--base/--rover (RTCM) ou --base-obs/--rover-obs (RINEX), pas les deux"},
	    {4, {"--base-obs", "b.obs", "--rover-obs", "r.obs"},
	     "--nav requis avec des fichiers RINEX (éphémérides radiodiffusées)"},
	    {4, {"--base-obs", "b.obs", "--nav", "n"}, "--base-obs et --rover-obs vont ensemble"},
	    {6, {"--base", "b.rtcm", "--rover", "r.rtcm", "--systems", "G"},
	     "--nav, --atx, --systems, --elev, --start et --end ne valent qu'avec --base-obs/--rover-obs"},
	    {0, {nullptr}, "--base requis"},
	    {6, {"--base", "b.rtcm", "--rover", "r.rtcm", "--base-pos", "1,2"}, "--base-pos x,y,z"},
	    {3, {"--base", "b.rtcm", "--rover"}, "valeur manquante après --rover"},
	    {2, {"--autre", "x"}, "option inconnue : --autre"},
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		err[0] = '\0';
		CHECK(mh_ppp_ppk(mauvais[i].n, mauvais[i].a, err, sizeof err) != 0);
		CHECK(!strcmp(err, mauvais[i].msg));
	}
	char *bon[] = {"--base-obs", "absent-b.obs", "--rover-obs", "r.obs", "--nav", "brdc.rnx",
		       "--atx", "igs20.atx", "--base-pos", "4627851.8,119640.1,4372993.6", "--systems", "E",
		       "--elev", "15", "--start", "1461888000", "--end", "1461895200"};
	err[0] = '\0';
	CHECK(mh_ppp_ppk(18, bon, err, sizeof err) != 0);
	CHECK(!strcmp(err, "No such file or directory (os error 2)"));
	char *rtcm[] = {"--base", "absent-b.rtcm", "--rover", "r.rtcm", "--q", "0"};
	err[0] = '\0';
	CHECK(mh_ppp_ppk(6, rtcm, err, sizeof err) != 0);
	CHECK(!strcmp(err, "No such file or directory (os error 2)"));
}

int main(void)
{
	mh_log_off();
	char dir[] = "/tmp/test-gnss-ppp-XXXXXX";
	if (!mkdtemp(dir)) {
		perror("mkdtemp");
		return 1;
	}
	convert_ecrit_le_rapport_signal_sur_bruit(dir);
	options_de_ppk();
	rmdir(dir);
	printf("test_gnss_ppp : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
