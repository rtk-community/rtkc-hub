/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outil GNSS du banc et de la comparaison avec l'oracle Rust (oracle-gnss) :
 *
 *   mh-gnss archive DOSSIER BASE DEBUT SECONDES PAS GRAINE GRAINE_RCV LAT LON H GZ_AVANT [REF [CIEL]]
 *       flux RTCM 3 simulé d'une base immobile (port C de gnss-engine : SimWorld, MSM7, 1005,
 *       éphémérides), écrit dans l'archive du hub (<DOSSIER>/<BASE>/AAAAMMJJ/HH.rtcm3) ; les
 *       heures finies avant GZ_AVANT (secondes Unix) sont compressées (HH.rtcm3.gz, zlib).
 *   mh-gnss rover FICHIER DEBUT SECONDES PAS GRAINE GRAINE_RCV LAT LON H CERCLE SAUT [REF]
 *       journal RTCM 3 d'un rover (CERCLE : rayon en m, 0 immobile ; SAUT : une époque sur SAUT
 *       manque, 0 aucune).
 *   CIEL : « plein » simule une soixantaine de satellites (GPS, Galileo, GLONASS, BeiDou, quatre ou cinq
 *       signaux chacun) au lieu d'une quinzaine.
 *   REF : début du monde simulé (secondes Unix ; défaut : minuit UTC du jour de DEBUT) ; une base
 *       et un rover de même graine et de même REF voient le même ciel.
 *   mh-gnss rinex DOSSIER BASE DE_MS A_MS PAS SYSTEMES XYZ|- ANTENNE RECEPTEUR SORTIE
 *       archive::build (hours + build) : SORTIE.obs, SORTIE.nav, et une ligne de bilan
 *       (époques, attendues, éphémérides, trous), ou « err <texte> ».
 *   mh-gnss lire FICHIER        archive::read_hour : octets en hexadécimal, ou « err <texte> ».
 *
 * Mode « oracle » : en plus, antex, str, streams, frame et reserved (moteur côté hub : engine.h),
 * et ginan_pick, ginan_sinex, ginan_station, ginan_rendu, ginan_epoch, ginan_silent, ginan_write
 * (ginan.h ; paramètres en JSON, réels par leurs 64 bits en hexadécimal : voir oracle-gnss).
 * Les paramètres textuels (ANTENNE, RECEPTEUR, SYSTEMES) sont en hexadécimal (« - » : vide).
 * Outil d'essai, jamais livré.
 */
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#include "archive.h"
#include "buf.h"
#include "chrono.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_sim.h"
#include "gnss_engine/ge_crinex.h"
#include "gz.h"
#include "engine.h"
#include "ginan.h"
#include "gnss_engine/ge_products.h"
#include "json.h"
#include "ppk.h"
#include "rinex_job.h"
#include "rover_ws.h"
#include "text.h"

#include "mh_common.h"

#define PI 3.14159265358979323846

static int frame_out(mh_buf *out, const uint8_t *p, size_t n)
{
	uint8_t f[GC_MAX_FRAME];
	size_t fl = 0;
	if (gc_encode_frame(p, n, f, sizeof f, &fl) != GC_OK)
		return -1;
	mh_buf_put(out, f, fl);
	return 0;
}

static char *unhex(const char *h)
{
	if (!strcmp(h, "-"))
		return strdup("");
	size_t n = strlen(h);
	char *s = malloc(n / 2 + 1);
	if (!s)
		return nullptr;
	for (size_t i = 0; i + 1 < n; i += 2) {
		unsigned v;
		if (sscanf(h + i, "%2x", &v) != 1) {
			free(s);
			return nullptr;
		}
		s[i / 2] = (char)v;
	}
	s[n / 2] = '\0';
	return s;
}

#define PLEIN_SUR 60 /* ciel « plein » : une époque simulée en entier sur 60 */
/* Élévation minimale du ciel « plein » : basse, pour avoir assez de satellites. */
#define MASQUE_PLEIN (-30.0)
/* Monde simulé (graine des satellites commune, récepteur propre). */
/* Monde simulé. Les éléments des satellites partent du début du monde (`ref`) : une base et un
 * rover simulés séparément voient le même ciel s'ils ont le même `ref` (et la même graine). */
static int world(ge_sim_world *w, double ref, double start, double secs, double step, uint64_t seed, uint64_t rcv,
		 double lat, double lon, double h, double radius, bool plein)
{
	ge_sim_config c;
	ge_sim_config_default(&c);
	c.start = ge_epoch_from_unix_utc(ref, nullptr);
	c.duration_s = start - ref + secs;
	c.interval_s = step;
	c.marker = (ge_geodetic){lat * PI / 180.0, lon * PI / 180.0, h};
	c.seed = seed;
	c.receiver_seed = rcv;
	c.clk_rcv_s = 1.0e-4 * (double)rcv;
	if (plein) {
		static const ge_sim_signals S[4] = {
		    {GC_GPS, {{1, 'C'}, {2, 'W'}, {2, 'L'}, {5, 'Q'}, {1, 'L'}}, 5},
		    {GC_GALILEO, {{1, 'C'}, {5, 'Q'}, {7, 'Q'}, {6, 'C'}, {8, 'Q'}}, 5},
		    {GC_GLONASS, {{1, 'C'}, {1, 'P'}, {2, 'C'}, {2, 'P'}}, 4},
		    {GC_BEIDOU, {{2, 'I'}, {7, 'I'}, {6, 'I'}, {5, 'P'}, {1, 'P'}}, 5},
		};
		for (size_t i = 0; i < 4; i++) {
			c.signals[i] = S[i];
			c.systems[i] = S[i].sys;
		}
		c.n_signals = c.n_systems = 4;
		c.elevation_mask_deg = MASQUE_PLEIN;
	}
	if (radius > 0) {
		c.motion.kind = GE_MOTION_CIRCLE;
		c.motion.radius_m = radius;
		c.motion.period_s = 60.0;
	}
	return ge_sim_world_new(w, &c) == GC_OK ? 0 : -1;
}

/* Avance une époque simulée de `dt` secondes d'après le Doppler de chaque signal, avec un peu de bruit
 * (les chiffres varient comme dans de vraies mesures) : bien plus rapide que de tout simuler. */
static void avancer(ge_epoch_obs *o, double dt, uint32_t *bruit)
{
	o->t = ge_epoch_add_secs(o->t, dt);
	for (size_t i = 0; i < o->n_sats; i++)
		for (size_t k = 0; k < o->sats[i].n_signals; k++) {
			ge_obs_signal *g = &o->sats[i].signals[k];
			double f;
			if (ge_sat_obs_frequency(&o->sats[i], g->sig.band, &f) != GC_OK)
				continue;
			*bruit = *bruit * 1664525u + 1013904223u;
			g->phase -= g->doppler * dt;
			g->code += ((double)(*bruit >> 16) / 65536.0 - 0.5) * 0.5 - g->doppler * dt * 299792458.0 / f;
		}
}

/* Une époque : 1005 toutes les 10, éphémérides valides autour de t toutes les 30, MSM7. */
static int epoch_bytes(ge_sim_world *w, ge_epoch t, uint64_t n, const double pos[3], mh_buf *out, bool drop,
		       ge_epoch_obs *garde)
{
	if (n % 60 == 0) {
		size_t added;
		if (ge_sim_extend_nav(w, t, &added) != GC_OK)
			return -1;
	}
	if (n % 10 == 0) {
		gc_station_position p = {.msg_type = 1005, .station_id = 7, .gps = true, .galileo = true, .glonass = true,
					 .x = pos[0], .y = pos[1], .z = pos[2]};
		uint8_t b[32];
		size_t bl;
		if (gc_encode_1005(&p, b, sizeof b, &bl) != GC_OK || frame_out(out, b, bl) != 0)
			return -1;
	}
	if (n % 30 == 0) {
		size_t total = 0;
		(void)ge_nav_store_sats(&w->nav, nullptr, 0, &total);
		gc_sat *sats = total ? malloc(total * sizeof *sats) : nullptr;
		size_t ns = sats ? ge_nav_store_sats(&w->nav, sats, total, &total) : 0;
		for (size_t i = 0; i < ns; i++) {
			const ge_ephemeris *e;
			for (size_t k = 0; (e = ge_nav_store_all(&w->nav, sats[i], k)); k++) {
				uint8_t b[GE_RTCM_MAX_PAYLOAD];
				size_t bl = 0;
				int rc = GC_NONE;
				if (!e->glonass && fabs(ge_epoch_diff(t, e->k.toe)) <= 4.0 * 3600.0)
					rc = ge_eph_to_rtcm(&e->k, b, sizeof b, &bl);
				else if (e->glonass && fabs(ge_epoch_diff(t, e->g.toe)) <= 2700.0)
					rc = ge_eph_to_rtcm_glonass(&e->g, b, sizeof b, &bl);
				if (rc == GC_OK && frame_out(out, b, bl) != 0) {
					free(sats);
					return -1;
				}
			}
		}
		free(sats);
	}
	ge_epoch_obs o;
	if (garde && n % PLEIN_SUR) {
		static uint32_t bruit = 1;
		o = *garde;
		*garde = (ge_epoch_obs){0};
		avancer(&o, ge_epoch_diff(t, o.t), &bruit);
	} else if (ge_sim_next_epoch(w, t, &o, nullptr) != GC_OK) {
		return -1;
	}
	if (!drop) {
		ge_payloads pl = {0};
		if (ge_encode_msm7(&o, 7, &pl) != GC_OK) {
			ge_epoch_obs_free(&o);
			return -1;
		}
		for (size_t i = 0; i < pl.n; i++)
			if (frame_out(out, pl.items[i].data, pl.items[i].len) != 0) {
				ge_payloads_free(&pl);
				ge_epoch_obs_free(&o);
				return -1;
			}
		ge_payloads_free(&pl);
	}
	if (garde) {
		ge_epoch_obs_free(garde);
		*garde = o;
	} else {
		ge_epoch_obs_free(&o);
	}
	return 0;
}

static int write_hour(const char *dir, const char *mp, int64_t hour, const mh_buf *b, bool gz)
{
	int64_t days = hour >= 0 ? hour / 86400 : (hour - 86399) / 86400;
	int64_t y, m, d;
	mh_civil_from_days(days, &y, &m, &d);
	char p[4096];
	snprintf(p, sizeof p, "%s/%s/%04lld%02lld%02lld", dir, mp, (long long)y, (long long)m, (long long)d);
	if (mh_mkdir_p(p) != 0)
		return -1;
	size_t l = strlen(p);
	snprintf(p + l, sizeof p - l, "/%02lld.rtcm3%s", (long long)((hour - days * 86400) / 3600), gz ? ".gz" : "");
	if (gz) {
		gzFile g = gzopen(p, "wb");
		if (!g)
			return -1;
		int w = b->len ? gzwrite(g, b->data, (unsigned)b->len) : 0;
		return (gzclose(g) == Z_OK && (size_t)w == b->len) ? 0 : -1;
	}
	FILE *f = fopen(p, "ab");
	if (!f)
		return -1;
	bool ok = fwrite(b->data ? b->data : "", 1, b->len, f) == b->len;
	return fclose(f) == 0 && ok ? 0 : -1;
}

static int cmd_archive(char **a)
{
	const char *dir = a[0], *mp = a[1];
	double start = strtod(a[2], nullptr), secs = strtod(a[3], nullptr), step = strtod(a[4], nullptr);
	uint64_t seed = strtoull(a[5], nullptr, 10), rcv = strtoull(a[6], nullptr, 10);
	double lat = strtod(a[7], nullptr), lon = strtod(a[8], nullptr), h = strtod(a[9], nullptr);
	double gz_before = strtod(a[10], nullptr);
	double ref = a[11] ? strtod(a[11], nullptr) : floor(start / 86400.0) * 86400.0;
	ge_sim_world w;
	bool plein = a[11] && a[12] && !strcmp(a[12], "plein");
	if (world(&w, ref, start, secs, step, seed, rcv, lat, lon, h, 0, plein) != 0)
		return 1;
	double pos[3];
	ge_geodetic_to_ecef((ge_geodetic){lat * PI / 180.0, lon * PI / 180.0, h}, pos);
	mh_buf b;
	mh_buf_init(&b, 0);
	ge_epoch_obs garde = {0};
	int64_t cur = -1;
	int rc = 0;
	uint64_t n = 0;
	for (double s = 0; s <= secs && rc == 0; s += step, n++) {
		double tu = start + s;
		int64_t hr = (int64_t)floor(tu / 3600.0) * 3600;
		if (hr != cur && cur >= 0) {
			rc = write_hour(dir, mp, cur, &b, (double)cur + 3600.0 <= gz_before);
			mh_buf_reset(&b);
		}
		cur = hr;
		ge_epoch t = ge_epoch_from_unix_utc(tu, nullptr);
		if (rc == 0)
			rc = epoch_bytes(&w, t, n, pos, &b, false, plein ? &garde : nullptr);
	}
	if (rc == 0 && cur >= 0)
		rc = write_hour(dir, mp, cur, &b, (double)cur + 3600.0 <= gz_before);
	ge_epoch_obs_free(&garde);
	mh_buf_free(&b);
	ge_sim_world_free(&w);
	return rc ? 1 : 0;
}

static int cmd_rover(char **a)
{
	const char *file = a[0];
	double start = strtod(a[1], nullptr), secs = strtod(a[2], nullptr), step = strtod(a[3], nullptr);
	uint64_t seed = strtoull(a[4], nullptr, 10), rcv = strtoull(a[5], nullptr, 10);
	double lat = strtod(a[6], nullptr), lon = strtod(a[7], nullptr), h = strtod(a[8], nullptr);
	double radius = strtod(a[9], nullptr);
	long drop = strtol(a[10], nullptr, 10);
	double ref = a[11] ? strtod(a[11], nullptr) : floor(start / 86400.0) * 86400.0;
	ge_sim_world w;
	if (world(&w, ref, start, secs, step, seed, rcv, lat, lon, h, radius, false) != 0)
		return 1;
	double pos[3];
	ge_geodetic_to_ecef((ge_geodetic){lat * PI / 180.0, lon * PI / 180.0, h}, pos);
	mh_buf b;
	mh_buf_init(&b, 0);
	int rc = 0;
	uint64_t n = 0;
	for (double s = 0; s <= secs && rc == 0; s += step, n++)
		rc = epoch_bytes(&w, ge_epoch_from_unix_utc(start + s, nullptr), n, pos, &b,
				 drop > 0 && n % (uint64_t)drop == (uint64_t)drop - 1, nullptr);
	FILE *f = rc == 0 ? fopen(file, "wb") : nullptr;
	if (!f || fwrite(b.data ? b.data : "", 1, b.len, f) != b.len)
		rc = 1;
	if (f && fclose(f) != 0)
		rc = 1;
	mh_buf_free(&b);
	ge_sim_world_free(&w);
	return rc ? 1 : 0;
}

static int cmd_rinex(char **a)
{
	const char *dir = a[0], *mp = a[1];
	char *sys = unhex(a[5]), *ant = unhex(a[7]), *recv = unhex(a[8]);
	if (!sys || !ant || !recv)
		return 2;
	mh_arch_request r = {.mountpoint = mp, .from_ms = strtoll(a[2], nullptr, 10), .to_ms = strtoll(a[3], nullptr, 10),
			     .interval_s = strtod(a[4], nullptr), .antenna_type = ant, .receiver_type = recv};
	for (char *s = sys; *s && r.nsystems < 8;) {
		size_t l = strcspn(s, ",");
		if (mh_rinex_sys_of(s, l, &r.systems[r.nsystems]))
			r.nsystems++;
		s += l + (s[l] == ',');
	}
	if (strcmp(a[6], "-") != 0) {
		r.has_xyz = sscanf(a[6], "%lf,%lf,%lf", &r.xyz[0], &r.xyz[1], &r.xyz[2]) == 3;
	}
	int64_t fs = r.from_ms >= 0 ? r.from_ms / 1000 : (r.from_ms - 999) / 1000;
	int64_t ts = r.to_ms >= 0 ? r.to_ms / 1000 : (r.to_ms - 999) / 1000;
	mh_arch_hour *files = nullptr;
	size_t nf = 0;
	char err[1024];
	mh_arch_product p;
	int rc = 0;
	if (mh_archive_hours(dir, mp, fs, ts, &files, &nf) != 0) {
		printf("err mémoire\n");
	} else if (mh_archive_build(files, nf, &r, &p, err, sizeof err) != 0) {
		printf("err %s\n", err);
	} else {
		char o[4096];
		snprintf(o, sizeof o, "%s.obs", a[9]);
		if (mh_write_file(o, p.obs, p.obs_len, err, sizeof err) != 0)
			rc = 1;
		snprintf(o, sizeof o, "%s.nav", a[9]);
		if (mh_write_file(o, p.nav, p.nav_len, err, sizeof err) != 0)
			rc = 1;
		printf("ok %zu %zu %zu %zu", p.epochs, p.expected, p.ephemerides, nf);
		for (size_t i = 0; i < p.ngaps; i++)
			printf(" %lld:%lld", (long long)p.gaps[i][0], (long long)p.gaps[i][1]);
		printf("\n");
		mh_arch_product_free(&p);
	}
	mh_archive_hours_free(files, nf);
	free(sys);
	free(ant);
	free(recv);
	return rc;
}

static int cmd_lire(char **a)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	char err[512];
	if (mh_archive_read_hour(a[0], &b, err, sizeof err) != 0) {
		printf("err %s\n", err);
	} else {
		printf("ok ");
		for (size_t i = 0; i < b.len; i++)
			printf("%02x", (unsigned char)b.data[i]);
		printf("\n");
	}
	mh_buf_free(&b);
	return 0;
}

static int cmd_gga(char **a)
{
	char *t = unhex(a[0]);
	if (!t) {
		printf("skip\n");
		return 0;
	}
	size_t n = strlen(a[0]) / 2;
	char out[124];
	size_t ol;
	if (!mh_utf8_valid(t, n))
		printf("skip\n");
	else if (mh_rws_accept_gga(t, n, out, &ol)) {
		printf("ok ");
		for (size_t i = 0; i < ol; i++)
			printf("%02x", (unsigned char)out[i]);
		printf("\n");
	} else {
		printf("none\n");
	}
	free(t);
	return 0;
}

/* Bloc de calcul de rover_ppk::run_job_inner (sans la base de données) : même chemin que le
 * hub C (routes_rover_ppk.c : mh_ppk_compute). */
static int cmd_ppk(char **a)
{
	mh_buf rover;
	mh_buf_init(&rover, 0);
	FILE *f = fopen(a[2], "rb");
	char tmp[65536];
	size_t k;
	while (f && (k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&rover, tmp, k);
	if (f)
		fclose(f);
	char *recv = unhex(a[7]);
	double pos[3] = {strtod(a[3], nullptr), strtod(a[4], nullptr), strtod(a[5], nullptr)};
	mh_ppk_job j = {
	    .archive_dir = a[0],
	    .mountpoint = a[1],
	    .rover = (const uint8_t *)rover.data,
	    .rover_len = rover.len,
	    .base_pos = {pos[0], pos[1], pos[2]},
	    .q = strtod(a[6], nullptr),
	    .base_receiver = recv ? recv : "",
	    .now_s = strtod(a[8], nullptr),
	    .deadline_mono_s = 0,
	};
	mh_ppk_result r;
	char err[1024];
	if (!f || !recv) {
		printf("skip\n");
	} else if (mh_ppk_compute(&j, &r, err, sizeof err) != 0) {
		printf("err %s\n", err);
	} else {
		char o[4096];
		snprintf(o, sizeof o, "%s.csv", a[9]);
		int rc = mh_write_file(o, r.csv.data ? r.csv.data : "", r.csv.len, err, sizeof err);
		json_t *v = mh_ppk_summary_json(&r.summary);
		mh_buf js;
		mh_buf_init(&js, 0);
		if (rc == 0 && v && mh_json_dump(v, &js) == 0 && !mh_buf_failed(&js))
			printf("ok %lld %lld %s\n", (long long)r.from_s, (long long)r.to_s, js.data);
		else
			printf("err écriture\n");
		json_decref(v);
		mh_buf_free(&js);
		mh_ppk_result_free(&r);
	}
	free(recv);
	mh_buf_free(&rover);
	return 0;
}

static char *slurp(const char *p, size_t *n)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	FILE *f = fopen(p, "rb");
	if (!f)
		return nullptr;
	char tmp[65536];
	size_t k;
	while ((k = fread(tmp, 1, sizeof tmp, f)) > 0)
		mh_buf_put(&b, tmp, k);
	fclose(f);
	mh_buf_putc(&b, 0);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	*n = b.len - 1;
	return b.data;
}

/* rinex_portal::gz */
static int cmd_gz(char **a)
{
	size_t n;
	char *t = slurp(a[0], &n);
	mh_buf g;
	mh_buf_init(&g, 0);
	char err[256];
	if (!t || !mh_utf8_valid(t, n))
		printf("skip\n");
	else if (mh_gzip_flate2(t, n, &g) != 0 || mh_write_file(a[1], g.data, g.len, err, sizeof err) != 0)
		printf("err écriture\n");
	else
		printf("ok %zu\n", g.len);
	mh_buf_free(&g);
	free(t);
	return 0;
}

/* gnss_engine::crinex::compress */
static int cmd_crx(char **a)
{
	size_t n;
	char *t = slurp(a[0], &n), *prog = unhex(a[1]), *date = unhex(a[2]);
	ge_string out = {0};
	ge_crx_error e = {0};
	char err[512];
	if (!t || !prog || !date || !mh_utf8_valid(t, n)) {
		printf("skip\n");
	} else if (ge_crx_compress(t, n, prog, strlen(prog), date, strlen(date), &out, &e) != GC_OK) {
		ge_crx_error_format(&e, err, sizeof err);
		printf("err %s\n", err);
	} else if (mh_write_file(a[3], out.s ? out.s : "", out.len, err, sizeof err) != 0) {
		printf("err écriture\n");
	} else {
		printf("ok %zu\n", out.len);
	}
	ge_string_free(&out);
	ge_crx_error_free(&e);
	free(t);
	free(prog);
	free(date);
	return 0;
}

/* gnss_engine::rinexqc::check_obs (champs du reçu du portail) */
static int cmd_qc(char **a)
{
	size_t n;
	char *t = slurp(a[0], &n);
	json_t *v = t && mh_utf8_valid(t, n) ? mh_rinex_conformity(t, n) : nullptr;
	mh_buf js;
	mh_buf_init(&js, 0);
	if (v && mh_json_dump(v, &js) == 0 && !mh_buf_failed(&js))
		printf("ok %s\n", js.data);
	else
		printf("skip\n");
	mh_buf_free(&js);
	json_decref(v);
	free(t);
	return 0;
}

/* Texte UTF-8 valide d'un paramètre hexadécimal ; nullptr sinon (« skip » de l'oracle). */
static char *utf8_arg(const char *h, size_t *n)
{
	char *t = unhex(h);
	*n = strlen(h) / 2;
	if (t && !mh_utf8_valid(t, *n)) {
		free(t);
		return nullptr;
	}
	return t;
}

static void put_json(json_t *v)
{
	mh_buf js;
	mh_buf_init(&js, 0);
	if (v && mh_json_dump(v, &js) == 0 && !mh_buf_failed(&js))
		printf("ok %s\n", js.data);
	else
		printf("skip\n");
	mh_buf_free(&js);
	json_decref(v);
}

/* antex CHEMIN : ppp::load_antex puis receiver_names */
static void cmd_antex(char **a)
{
	size_t n;
	char *p = utf8_arg(a[0], &n);
	char **names;
	size_t k;
	if (!p || memchr(p, 0, n) || mh_antex_load_names(p, &names, &k) != 0) {
		printf("skip\n");
		free(p);
		return;
	}
	json_t *v = json_array();
	for (size_t i = 0; v && i < k; i++)
		json_array_append_new(v, json_string(names[i]));
	put_json(v);
	mh_antex_names_free(names, k);
	free(p);
}

/* str LIGNE : ntrip::parse_str_line, engine::str_category */
static void cmd_str(char **a)
{
	size_t n;
	char *l = utf8_arg(a[0], &n);
	mh_strline s;
	if (!l) {
		printf("skip\n");
	} else if (!mh_srctab_parse_str_line(l, n, &s)) {
		printf("none\n");
	} else {
		static const int k[] = {1, 2, 3, 4, 6, 7, 8, 13, 15};
		json_t *v = json_array();
		for (size_t i = 0; v && i < sizeof k / sizeof k[0]; i++)
			json_array_append_new(v, json_stringn(s.f[k[i]], s.fl[k[i]]));
		if (v)
			json_array_append_new(v, json_string(mh_str_category(&s)));
		put_json(v);
	}
	free(l);
}

/* streams CORPS : flux classés de engine::ssr_sourcetable */
static void cmd_streams(char **a)
{
	size_t n;
	char *b = utf8_arg(a[0], &n);
	if (!b)
		printf("skip\n");
	else
		put_json(mh_srctab_streams(b, n));
	free(b);
}

/* « ~ » : None ; sinon texte UTF-8 (hexadécimal). Rend faux si illisible. */
static bool opt_arg(const char *h, char **out)
{
	*out = nullptr;
	if (!strcmp(h, "~"))
		return true;
	size_t n;
	*out = utf8_arg(h, &n);
	return *out && !memchr(*out, 0, n);
}

/* frame REF_FRAME BASE : ppp::frame_of */
static void cmd_frame(char **a)
{
	char *r, *b;
	bool ok = opt_arg(a[0], &r);
	ok = opt_arg(a[1], &b) && ok;
	if (!ok) {
		printf("skip\n");
	} else {
		if (r)
			setenv("REF_FRAME", r, 1);
		else
			unsetenv("REF_FRAME");
		printf("ok %s\n", mh_ppp_frame_of(b));
	}
	free(r);
	free(b);
}

/* reserved COMPTE HOTE LISTE : ssr::reserved_accounts, ssr::is_reserved_account */
static void cmd_reserved(char **a)
{
	size_t un, hn;
	char *u = utf8_arg(a[0], &un), *h = utf8_arg(a[1], &hn), *l;
	bool ok = opt_arg(a[2], &l) && u && h;
	if (!ok)
		printf("skip\n");
	else
		printf("ok %d\n", mh_ssr_is_reserved(u, un, h, hn, l ? l : "", l ? strlen(l) : 0) ? 1 : 0);
	free(u);
	free(h);
	free(l);
}

/* ---- ginan (ginan.h) ---- */

/* Octets en hexadécimal, « - » si vide. */
static void put_hz(const char *s, size_t n)
{
	if (!n)
		putchar('-');
	for (size_t i = 0; i < n; i++)
		printf("%02x", (unsigned char)s[i]);
}

/* Réel par ses 64 bits ; un NaN calculé s'écrit « nan » quel que soit son signe (seule tolérance,
 * c_port/REGLES.md § 4 : invisible dans stations.yaml et dans ginan_state). */
static void put_bits(double x)
{
	if (isnan(x)) {
		printf("nan");
		return;
	}
	uint64_t b;
	memcpy(&b, &x, sizeof b);
	printf("%016" PRIx64, b);
}

/* Paramètre JSON (texte UTF-8 en hexadécimal) : nullptr s'il ne se lit pas. */
static json_t *json_arg(const char *h)
{
	size_t n;
	char *t = utf8_arg(h, &n);
	json_t *j = t ? json_loadb(t, n, JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr) : nullptr;
	free(t);
	return j;
}

/* Texte d'un champ (sans octet nul) ; `nullable` : null → nullptr. Faux si illisible. */
static bool jstr(const json_t *o, const char *k, bool nullable, const char **out)
{
	json_t *v = json_object_get(o, k);
	*out = nullptr;
	if (nullable && json_is_null(v))
		return true;
	if (!json_is_string(v) || strlen(json_string_value(v)) != json_string_length(v))
		return false;
	*out = json_string_value(v);
	return true;
}

/* Réel par ses 64 bits (texte hexadécimal), null → absent. */
static bool jbits(const json_t *v, bool *has, double *x)
{
	*has = false;
	if (json_is_null(v))
		return true;
	if (!json_is_string(v))
		return false;
	char *end;
	errno = 0;
	unsigned long long b = strtoull(json_string_value(v), &end, 16);
	if (errno || *end || end == json_string_value(v))
		return false;
	uint64_t u = (uint64_t)b;
	memcpy(x, &u, sizeof *x);
	*has = true;
	return true;
}

static bool base_of(const json_t *v, mh_ginan_base *b)
{
	*b = (mh_ginan_base){0};
	static const char *const xyz[3] = {"ref_x", "ref_y", "ref_z"};
	bool ok = json_is_object(v) && jstr(v, "mountpoint", false, &b->mountpoint) &&
		  jstr(v, "origin", false, &b->origin) && jstr(v, "identifier", false, &b->identifier) &&
		  jstr(v, "ginan_id", true, &b->ginan_id) && jstr(v, "ref_frame", true, &b->ref_frame) &&
		  jstr(v, "ref_point", true, &b->ref_point) && jstr(v, "announced_antenna", true, &b->announced_antenna) &&
		  jstr(v, "antenna", true, &b->antenna) && jstr(v, "antenna_serial", true, &b->antenna_serial) &&
		  jstr(v, "receiver_type", true, &b->receiver_type) &&
		  jbits(json_object_get(v, "arp_height_m"), &b->has_arp_height, &b->arp_height_m);
	for (int k = 0; ok && k < 3; k++)
		ok = jbits(json_object_get(v, xyz[k]), &b->has_ref[k], &b->ref[k]);
	return ok;
}

/* ANTEX d'un seul fichier (read_to_string puis parse_antex) ; `*has` faux si absent ou illisible. */
static bool atx_of(const json_t *v, ge_antex *atx, bool *has)
{
	*has = false;
	if (json_is_null(v))
		return true;
	if (!json_is_string(v))
		return false;
	FILE *f = fopen(json_string_value(v), "rb");
	if (!f)
		return true;
	mh_buf t;
	mh_buf_init(&t, 0);
	char b[8192];
	size_t r;
	while ((r = fread(b, 1, sizeof b, f)) > 0)
		mh_buf_put(&t, b, r);
	bool err = ferror(f) != 0;
	fclose(f);
	if (!err && !mh_buf_failed(&t) && mh_utf8_valid(t.data ? t.data : "", t.len) &&
	    ge_parse_antex(t.data ? t.data : "", t.len, atx) == GC_OK)
		*has = true;
	mh_buf_free(&t);
	return true;
}

static bool env_of(const json_t *j)
{
	const char *r;
	if (!jstr(j, "ref_frame", true, &r))
		return false;
	if (r)
		setenv("REF_FRAME", r, 1);
	else
		unsetenv("REF_FRAME");
	return true;
}

static bool now_of(const json_t *j, double *now)
{
	bool has;
	return jbits(json_object_get(j, "now"), &has, now) && has;
}

static void put_station(const mh_ginan_station *st)
{
	put_hz(st->id, strlen(st->id));
	putchar(' ');
	put_hz(st->mountpoint, strlen(st->mountpoint));
	putchar(' ');
	put_hz(st->antenna_type, strlen(st->antenna_type));
	putchar(' ');
	if (st->receiver_type)
		put_hz(st->receiver_type, strlen(st->receiver_type));
	else
		putchar('~');
	for (int k = 0; k < 3; k++) {
		putchar(' ');
		put_bits(st->apriori_itrf2020[k]);
	}
}

/* ginan_pick JSON */
static void cmd_ginan_pick(char **a)
{
	json_t *j = json_arg(a[0]);
	const char *id, *mp;
	json_t *tk = json_object_get(j, "taken");
	if (!j || !jstr(j, "identifier", false, &id) || !jstr(j, "mountpoint", false, &mp) || !json_is_array(tk)) {
		printf("skip\n");
		json_decref(j);
		return;
	}
	size_t nt = 0, n = json_array_size(tk);
	const char **taken = calloc(n ? n : 1, sizeof *taken);
	for (size_t i = 0; taken && i < n; i++) {
		const json_t *x = json_array_get(tk, i);
		if (json_is_string(x) && strlen(json_string_value(x)) == json_string_length(x))
			taken[nt++] = json_string_value(x);
	}
	char out[5];
	if (!taken)
		printf("skip\n");
	else if (mh_ginan_pick_id(id, mp, taken, nt, out)) {
		printf("ok ");
		put_hz(out, strlen(out));
		putchar('\n');
	} else
		printf("none\n");
	free(taken);
	json_decref(j);
}

/* ginan_sinex TEXTE */
static void cmd_ginan_sinex(char **a)
{
	size_t n;
	char *t = utf8_arg(a[0], &n);
	char out[21];
	if (!t || memchr(t, 0, n))
		printf("skip\n");
	else if (mh_ginan_sinex_antenna(t, out)) {
		printf("ok ");
		put_hz(out, strlen(out));
		putchar('\n');
	} else
		printf("none\n");
	free(t);
}

/* ginan_station JSON */
static void cmd_ginan_station(char **a)
{
	json_t *j = json_arg(a[0]);
	ge_antex atx = {0};
	bool has_atx = false;
	double now;
	mh_ginan_base b;
	if (!j || !env_of(j) || !atx_of(json_object_get(j, "atx"), &atx, &has_atx) || !now_of(j, &now) ||
	    !base_of(json_object_get(j, "base"), &b)) {
		printf("skip\n");
	} else {
		ge_epoch t;
		char label[48];
		mh_ginan_apriori_epoch(now, &t, label);
		mh_ginan_station st;
		mh_buf why;
		mh_buf_init(&why, 0);
		int r = mh_ginan_station_of(&b, has_atx ? &atx : nullptr, t, &st, &why);
		if (r == 0) {
			printf("ok ");
			put_station(&st);
			putchar('\n');
			mh_ginan_station_free(&st);
		} else if (r == 1) {
			printf("err ");
			put_hz(why.data ? why.data : "", why.len);
			putchar('\n');
		} else
			printf("skip\n");
		mh_buf_free(&why);
	}
	if (has_atx)
		ge_antex_free(&atx);
	json_decref(j);
}

static bool settings_of(const json_t *v, mh_ginan_settings *s)
{
	*s = (mh_ginan_settings){0};
	json_t *ge = json_object_get(v, "ginan_enabled"), *en = json_object_get(v, "enabled"),
	       *ep = json_object_get(v, "eph_enabled"), *pi = json_object_get(v, "provider_id"),
	       *si = json_object_get(v, "solution_id");
	if (!json_is_boolean(ge) || !json_is_boolean(en) || !json_is_boolean(ep) || !json_is_integer(pi) ||
	    !json_is_integer(si))
		return false;
	json_int_t p = json_integer_value(pi), q = json_integer_value(si);
	if (p < INT32_MIN || p > INT32_MAX || q < INT32_MIN || q > INT32_MAX)
		return false;
	s->ginan_enabled = json_is_true(ge);
	s->enabled = json_is_true(en);
	s->eph_enabled = json_is_true(ep);
	s->provider_id = (int32_t)p;
	s->solution_id = (int32_t)q;
	return jstr(v, "ginan_mountpoint", false, &s->ginan_mountpoint) &&
	       jstr(v, "ginan_password", true, &s->ginan_password) &&
	       jstr(v, "ginan_orbit_mountpoint", true, &s->ginan_orbit_mountpoint) &&
	       jstr(v, "output_mountpoint", false, &s->output_mountpoint) &&
	       jstr(v, "eph_mountpoint", false, &s->eph_mountpoint);
}

/* ginan_rendu JSON : comme la boucle de ginan::sync, puis les deux fichiers. */
static void cmd_ginan_rendu(char **a)
{
	json_t *j = json_arg(a[0]);
	ge_antex atx = {0};
	bool has_atx = false, ok = false;
	double now;
	mh_ginan_settings s;
	const char *caster;
	json_t *bases = json_object_get(j, "bases");
	size_t nb = json_array_size(bases), ns = 0, nk = 0;
	mh_ginan_station *st = calloc(nb ? nb : 1, sizeof *st);
	mh_ginan_skipped *sk = calloc(nb ? nb : 1, sizeof *sk);
	mh_buf *why = calloc(nb ? nb : 1, sizeof *why);
	mh_buf y, sec;
	mh_buf_init(&y, 0);
	mh_buf_init(&sec, 0);
	if (!j || !st || !sk || !why || !json_is_array(bases) || !env_of(j) ||
	    !atx_of(json_object_get(j, "atx"), &atx, &has_atx) || !now_of(j, &now) ||
	    !settings_of(json_object_get(j, "settings"), &s) || !jstr(j, "caster", false, &caster))
		goto out;
	ge_epoch t;
	char label[48];
	mh_ginan_apriori_epoch(now, &t, label);
	for (size_t i = 0; i < nb; i++)
		mh_buf_init(&why[i], 0);
	for (size_t i = 0; i < nb; i++) {
		mh_ginan_base b;
		if (!base_of(json_array_get(bases, i), &b))
			goto out;
		int r = mh_ginan_station_of(&b, has_atx ? &atx : nullptr, t, &st[ns], &why[nk]);
		if (r < 0)
			goto out;
		if (r == 0)
			ns++;
		else {
			sk[nk].mountpoint = b.mountpoint;
			sk[nk].reason = why[nk].data ? why[nk].data : "";
			nk++;
		}
	}
	mh_ginan_render_stations(&s, caster, st, ns, sk, nk, label, &y);
	bool has_pw = s.ginan_password && *s.ginan_password;
	if (has_pw)
		mh_ginan_render_secret(s.ginan_password, &sec);
	if (mh_buf_failed(&y) || mh_buf_failed(&sec))
		goto out;
	size_t on = 0;
	const char *orbit = mh_ginan_orbit_mountpoint(&s, &on);
	int32_t p, q;
	mh_ginan_stream_ids(&s, &p, &q);
	printf("ok ");
	put_hz(label, strlen(label));
	putchar(' ');
	put_hz(y.data ? y.data : "", y.len);
	putchar(' ');
	if (has_pw)
		put_hz(sec.data ? sec.data : "", sec.len);
	else
		putchar('~');
	putchar(' ');
	if (orbit)
		put_hz(orbit, on);
	else
		putchar('~');
	printf(" %" PRId32 " %" PRId32 "\n", p, q);
	ok = true;
out:
	if (!ok)
		printf("skip\n");
	for (size_t i = 0; st && i < ns; i++)
		mh_ginan_station_free(&st[i]);
	for (size_t i = 0; why && i < nb; i++)
		mh_buf_free(&why[i]);
	free(st);
	free(sk);
	free(why);
	mh_buf_free(&y);
	mh_buf_free(&sec);
	if (has_atx)
		ge_antex_free(&atx);
	json_decref(j);
}

/* ginan_epoch BITS */
static void cmd_ginan_epoch(char **a)
{
	json_t *v = json_string(a[0]);
	bool has;
	double now;
	if (!v || !jbits(v, &has, &now) || !has) {
		printf("skip\n");
	} else {
		ge_epoch t;
		char label[48];
		mh_ginan_apriori_epoch(now, &t, label);
		printf("ok ");
		put_hz(label, strlen(label));
		printf(" %" PRId64 " ", t.sec);
		put_bits(t.frac);
		putchar('\n');
	}
	json_decref(v);
}

/* Instant [secondes, nanosecondes] comme Horodate::from_timestamp ; null → absent. */
static bool instant_of(const json_t *v, mh_ginan_instant *t)
{
	*t = (mh_ginan_instant){0};
	if (json_is_null(v))
		return true;
	json_t *s = json_array_get(v, 0), *n = json_array_get(v, 1);
	if (!json_is_integer(s) || !json_is_integer(n))
		return false;
	json_int_t secs = json_integer_value(s), ns = json_integer_value(n);
	if (ns < 0 || ns > 1999999999 || secs < -8334601228800 || secs > 8210266876799)
		return false;
	if (ns > 999999999) {
		if (((secs % 60) + 60) % 60 != 59)
			return false;
		ns = 999999999;
	}
	*t = (mh_ginan_instant){.has = true, .secs = secs, .nanos = (int32_t)ns};
	return true;
}

/* ginan_silent JSON */
static void cmd_ginan_silent(char **a)
{
	json_t *j = json_arg(a[0]);
	json_t *live = json_object_get(j, "live"), *n = json_object_get(j, "n");
	mh_ginan_instant ls, fw, now;
	if (!j || !json_is_boolean(live) || !json_is_integer(n) || json_integer_value(n) < 0 ||
	    !instant_of(json_object_get(j, "last_seen"), &ls) || !instant_of(json_object_get(j, "first_written"), &fw) ||
	    !instant_of(json_object_get(j, "now"), &now) || !now.has)
		printf("skip\n");
	else
		printf("ok %d\n", mh_ginan_silent(json_is_true(live), ls, fw, (size_t)json_integer_value(n), now) ? 1 : 0);
	json_decref(j);
}

/* ginan_write CHEMIN CONTENU MODE */
static void cmd_ginan_write(char **a)
{
	size_t pn, cn;
	char *path = utf8_arg(a[0], &pn), *content = utf8_arg(a[1], &cn);
	char *end;
	errno = 0;
	unsigned long mode = strtoul(a[2], &end, 8);
	if (!path || !content || memchr(path, 0, pn) || errno || *end || end == a[2] || mode > 0xFFFFFFFFul) {
		printf("skip\n");
	} else {
		int r = mh_ginan_write_if_changed(path, content, cn, (unsigned)mode);
		if (r >= 0) {
			printf("ok %d\n", r);
		} else {
			/* Display d'un std::io::Error du système */
			char e[256];
			int en = errno;
			snprintf(e, sizeof e, "%s (os error %d)", strerror(en), en);
			printf("err ");
			put_hz(e, strlen(e));
			putchar('\n');
		}
	}
	free(path);
	free(content);
}

/* Mode « oracle » : une commande par ligne sur l'entrée standard (même protocole que
 * oracle-gnss), une réponse par ligne. */
static int serve(void)
{
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		char *f[16];
		size_t nf = 0;
		for (char *p = line; nf < 16;) {
			f[nf++] = p;
			char *sp = strchr(p, ' ');
			if (!sp)
				break;
			*sp = '\0';
			p = sp + 1;
		}
		if (nf == 11 && !strcmp(f[0], "rinex"))
			cmd_rinex(f + 1);
		else if (nf == 2 && !strcmp(f[0], "lire"))
			cmd_lire(f + 1);
		else if (nf == 3 && !strcmp(f[0], "gz"))
			cmd_gz(f + 1);
		else if (nf == 5 && !strcmp(f[0], "crx"))
			cmd_crx(f + 1);
		else if (nf == 2 && !strcmp(f[0], "qc"))
			cmd_qc(f + 1);
		else if (nf == 11 && !strcmp(f[0], "ppk"))
			cmd_ppk(f + 1);
		else if (nf == 2 && !strcmp(f[0], "gga"))
			cmd_gga(f + 1);
		else if (nf == 2 && !strcmp(f[0], "antex"))
			cmd_antex(f + 1);
		else if (nf == 2 && !strcmp(f[0], "str"))
			cmd_str(f + 1);
		else if (nf == 2 && !strcmp(f[0], "streams"))
			cmd_streams(f + 1);
		else if (nf == 3 && !strcmp(f[0], "frame"))
			cmd_frame(f + 1);
		else if (nf == 4 && !strcmp(f[0], "reserved"))
			cmd_reserved(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_pick"))
			cmd_ginan_pick(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_sinex"))
			cmd_ginan_sinex(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_station"))
			cmd_ginan_station(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_rendu"))
			cmd_ginan_rendu(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_epoch"))
			cmd_ginan_epoch(f + 1);
		else if (nf == 2 && !strcmp(f[0], "ginan_silent"))
			cmd_ginan_silent(f + 1);
		else if (nf == 4 && !strcmp(f[0], "ginan_write"))
			cmd_ginan_write(f + 1);
		else
			printf("skip\n");
		fflush(stdout);
	}
	free(line);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 2 && !strcmp(argv[1], "oracle"))
		return serve();
	if (argc >= 13 && !strcmp(argv[1], "archive"))
		return cmd_archive(argv + 2);
	if (argc >= 13 && !strcmp(argv[1], "rover"))
		return cmd_rover(argv + 2);
	if (argc >= 12 && !strcmp(argv[1], "rinex"))
		return cmd_rinex(argv + 2);
	if (argc >= 3 && !strcmp(argv[1], "lire"))
		return cmd_lire(argv + 2);
	fprintf(stderr, "mh-gnss archive|rover|rinex|lire … (voir l'en-tête de tools/mh_gnss.c)\n");
	return 2;
}
