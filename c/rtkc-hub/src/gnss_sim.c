/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Commande `files` de gnss-sim : port de `files_config`, `sim_obs_header` et `files` de
 * crates/hub/src/bin/gnss_sim.rs. Écrit un jeu de post-traitement cohérent tiré du monde simulé
 * du moteur (ge_sim) : RINEX obs et nav datés du début de la simulation, SP3 et CLK de la vérité
 * (toutes les 300 s, une heure de marge de chaque côté), BIA des biais vrais, enregistrement RTCM
 * (éphémérides, SSR IGS vrais, MSM7) et truth.json. Mêmes octets que le Rust (make compare-gnss-sim).
 */
#include "gnss_sim.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "buf.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_ssr.h"
#include "gnss_engine/ge_combine.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_simnet.h"
#include "json.h"
#include "ppp_cli.h"
#include "query.h"
#include "text.h"

/* Vitesse de la lumière (gnss_engine::sat::C). */
#define SIM_C 299'792'458.0
/* std::f64::consts::PI ; to_radians et to_degrees de Rust multiplient par PI / 180 et 180 / PI. */
#define SIM_PI 3.14159265358979323846264338327950288

double mh_sim_arg_f64(int argc, char *const *argv, int i, double d)
{
	double v;
	if (i < argc && !mh_parse_f64(argv[i], strlen(argv[i]), &v))
		return v;
	return d;
}

uint64_t mh_sim_f64_as_u64(double x)
{
	if (isnan(x) || x <= 0.0)
		return 0;
	if (x >= 18446744073709551616.0)
		return UINT64_MAX;
	return (uint64_t)x;
}

/* str::parse::<u64>() avec les messages de ParseIntError. */
static int parse_u64(const char *s, size_t n, uint64_t *out, char *err, size_t el)
{
	size_t i = 0;
	if (n == 0) {
		snprintf(err, el, "cannot parse integer from empty string");
		return -1;
	}
	if (s[0] == '+' && n > 1)
		i = 1;
	uint64_t v = 0;
	for (; i < n; i++) {
		if (s[i] < '0' || s[i] > '9') {
			snprintf(err, el, "invalid digit found in string");
			return -1;
		}
		/* dépassement signalé dès qu'il arrive (from_str_radix), avant les caractères suivants */
		uint64_t d = (uint64_t)(s[i] - '0');
		if (v > (UINT64_MAX - d) / 10) {
			snprintf(err, el, "number too large to fit in target type");
			return -1;
		}
		v = v * 10 + d;
	}
	*out = v;
	return 0;
}

int mh_sim_files_config(double duration_s, double interval_s, uint64_t seed, int n_opt, char *const *opt,
			ge_sim_config *cfg, const char **marker, char *err, size_t el)
{
	ge_sim_config_default(cfg);
	cfg->duration_s = duration_s;
	cfg->interval_s = interval_s;
	cfg->seed = seed;
	*marker = "SIM0";
	for (int i = 0; i < n_opt; i++) {
		const char *o = opt[i], *eq = strchr(o, '=');
		if (!eq) {
			snprintf(err, el, "option attendue sous la forme clé=valeur : %s", o);
			return -1;
		}
		size_t kn = (size_t)(eq - o);
		const char *v = eq + 1;
		int ki = kn == 3 && !memcmp(o, "lat", 3)	? 0
			 : kn == 3 && !memcmp(o, "lon", 3)	? 1
			 : kn == 1 && o[0] == 'h'		? 2
			 : kn == 8 && !memcmp(o, "rcv_seed", 8) ? 3
			 : kn == 5 && !memcmp(o, "arp_h", 5)	? 4
			 : kn == 6 && !memcmp(o, "marker", 6)	? 5
								: -1;
		if (ki < 0) {
			snprintf(err, el, "option inconnue : %.*s (lat, lon, h, rcv_seed, marker, arp_h)", (int)kn, o);
			return -1;
		}
		if (ki == 5) {
			*marker = v;
			continue;
		}
		if (ki == 3) {
			if (parse_u64(v, strlen(v), &cfg->receiver_seed, err, el) < 0)
				return -1;
			continue;
		}
		double x;
		if (mh_parse_f64(v, strlen(v), &x) || !isfinite(x)) {
			snprintf(err, el, "%.*s : nombre attendu, reçu « %s »", (int)kn, o, v);
			return -1;
		}
		switch (ki) {
		case 0:
			cfg->marker.lat = x * (SIM_PI / 180.0);
			break;
		case 1:
			cfg->marker.lon = x * (SIM_PI / 180.0);
			break;
		case 2:
			cfg->marker.h = x;
			break;
		default:
			cfg->arp_offset_enu[0] = 0.0;
			cfg->arp_offset_enu[1] = 0.0;
			cfg->arp_offset_enu[2] = x;
			break;
		}
	}
	return 0;
}

static bool set_str(ge_string *s, const char *v)
{
	size_t n = strlen(v);
	s->s = nullptr;
	s->len = 0;
	if (!n)
		return true;
	s->s = malloc(n + 1);
	if (!s->s)
		return false;
	memcpy(s->s, v, n + 1);
	s->len = n;
	return true;
}

/* Signal::fmt de l'attribut (caractère Unicode) en UTF-8. */
static size_t put_utf8(char *o, uint32_t c)
{
	if (c < 0x80) {
		o[0] = (char)c;
		return 1;
	}
	if (c < 0x800) {
		o[0] = (char)(0xC0 | (c >> 6));
		o[1] = (char)(0x80 | (c & 0x3F));
		return 2;
	}
	if (c < 0x10000) {
		o[0] = (char)(0xE0 | (c >> 12));
		o[1] = (char)(0x80 | ((c >> 6) & 0x3F));
		o[2] = (char)(0x80 | (c & 0x3F));
		return 3;
	}
	o[0] = (char)(0xF0 | (c >> 18));
	o[1] = (char)(0x80 | ((c >> 12) & 0x3F));
	o[2] = (char)(0x80 | ((c >> 6) & 0x3F));
	o[3] = (char)(0x80 | (c & 0x3F));
	return 4;
}

/* `sim_obs_header(cfg, marker, truth)`. */
static int sim_obs_header(const ge_sim_config *cfg, const char *marker, const double truth[3],
			  ge_rinex_obs_header *h)
{
	memset(h, 0, sizeof *h);
	const double *arp = cfg->arp_offset_enu;
	if (!set_str(&h->marker, marker) || !set_str(&h->receiver_type, "RTKC GNSS-SIM"))
		return GC_ERR_NOMEM;
	h->antenna_delta_hen[0] = arp[2];
	h->antenna_delta_hen[1] = arp[0];
	h->antenna_delta_hen[2] = arp[1];
	h->has_interval = true;
	h->interval = cfg->interval_s;
	const double d[3] = {0.3, -0.2, 0.5};
	double off[3];
	ge_geodetic_from_enu(&cfg->marker, d, off);
	h->has_approx_xyz = true;
	ge_add(truth, off, h->approx_xyz);
	for (size_t i = 0; i < cfg->n_signals; i++) {
		const ge_sim_signals *s = &cfg->signals[i];
		int rc = ge_rinex_obs_header_add_sys(h, s->sys);
		for (size_t j = 0; rc == GC_OK && j < s->n; j++) {
			char t[8];
			size_t n = 2;
			t[1] = (char)('0' + s->sigs[j].band);
			n += put_utf8(t + 2, s->sigs[j].attr);
			t[0] = 'C';
			rc = ge_rinex_obs_header_add_type(h, s->sys, t, n);
			t[0] = 'L';
			if (rc == GC_OK)
				rc = ge_rinex_obs_header_add_type(h, s->sys, t, n);
		}
		if (rc != GC_OK)
			return rc;
	}
	return GC_OK;
}

/* Chemin de la partie parente (Path::parent) : longueur, ou -1 sans parent. */
static ssize_t parent_len(const char *p, size_t n)
{
	while (n > 1 && p[n - 1] == '/')
		n--;
	if (n == 1 && p[0] == '/')
		return -1;
	while (n > 0 && p[n - 1] != '/')
		n--;
	if (n == 0)
		return 0;
	while (n > 1 && p[n - 1] == '/')
		n--;
	return (ssize_t)n;
}

static bool is_dir(const char *p)
{
	struct stat st;
	return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

/* fs::create_dir_all : 0, ou -1 et le message de io::Error. */
static int create_dir_all(char *p, size_t n, char *err, size_t el)
{
	if (n == 0)
		return 0;
	char sauve = p[n];
	p[n] = 0;
	int rc = -1;
	if (mkdir(p, 0777) == 0) {
		rc = 0;
		goto out;
	}
	int e = errno;
	if (e != ENOENT) {
		if (is_dir(p))
			rc = 0;
		else
			mh_cli_ioerr(e, err, el);
		goto out;
	}
	ssize_t pl = parent_len(p, n);
	if (pl < 0) {
		snprintf(err, el, "failed to create whole tree");
		goto out;
	}
	if (create_dir_all(p, (size_t)pl, err, el) < 0)
		goto out;
	if (mkdir(p, 0777) == 0 || is_dir(p))
		rc = 0;
	else
		mh_cli_ioerr(errno, err, el);
out:
	p[n] = sauve;
	return rc;
}

/* d.join(name) puis fs::write. */
static int write_in(const char *dir, const char *name, const void *data, size_t n, char *err, size_t el)
{
	size_t dl = strlen(dir), nl = strlen(name);
	char *p = malloc(dl + nl + 2);
	if (!p) {
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	memcpy(p, dir, dl);
	size_t k = dl;
	if (dl > 0 && dir[dl - 1] != '/')
		p[k++] = '/';
	memcpy(p + k, name, nl + 1);
	int rc = mh_cli_write(p, data, n, err, el);
	free(p);
	return rc;
}

static int write_str(const char *dir, const char *name, ge_string *s, char *err, size_t el)
{
	int rc = write_in(dir, name, s->s ? s->s : "", s->len, err, el);
	ge_string_free(s);
	return rc;
}

static void put_frame(mh_buf *b, const uint8_t *p, size_t n)
{
	uint8_t f[GC_MAX_FRAME];
	size_t fl = 0;
	if (gc_encode_frame(p, n, f, sizeof f, &fl) == GC_OK)
		mh_buf_put(b, f, fl);
	else
		b->failed = true;
}

#define NOMEM()                                                         \
	do {                                                            \
		snprintf(err, el, "memory allocation failed");          \
		goto out;                                               \
	} while (0)

int mh_sim_files(const char *dir, double duration_s, double interval_s, uint64_t seed, int n_opt,
		 char *const *opt, char *err, size_t el)
{
	ge_sim_config cfg;
	const char *marker;
	if (mh_sim_files_config(duration_s, interval_s, seed, n_opt, opt, &cfg, &marker, err, el) < 0)
		return -1;
	int rc = -1;
	ge_sim_world w;
	bool w_ok = false;
	ge_epoch_obs *obs = nullptr;
	size_t n_obs = 0;
	ge_rinex_obs_header header = {0};
	gc_sat *sats = nullptr;
	size_t n_sats = 0;
	ge_sp3_epoch *sp3 = nullptr;
	ge_clk_epoch *clk = nullptr;
	size_t n_ep = 0;
	ge_osb_value *osb = nullptr;
	mh_buf rtcm;
	mh_buf_init(&rtcm, SIZE_MAX / 2);
	char *dcopy = nullptr;
	json_t *truth_j = nullptr;
	mh_buf tj;
	mh_buf_init(&tj, SIZE_MAX / 2);

	if (ge_sim_world_new(&w, &cfg) != GC_OK)
		NOMEM();
	w_ok = true;
	if (ge_sim_generate(&w, &obs, nullptr, &n_obs) != GC_OK)
		NOMEM();
	double truth[3];
	ge_sim_truth_position(&w, w.cfg.start, truth);
	if (sim_obs_header(&w.cfg, marker, truth, &header) != GC_OK)
		NOMEM();
	size_t dl = strlen(dir);
	dcopy = malloc(dl + 1);
	if (!dcopy)
		NOMEM();
	memcpy(dcopy, dir, dl + 1);
	if (create_dir_all(dcopy, dl, err, el) < 0)
		goto out;
	double created = ge_epoch_to_unix_utc(w.cfg.start, nullptr);
	ge_string s = {0};
	if (ge_write_rinex_obs_dated(&header, obs, n_obs, created, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "sim.obs", &s, err, el) < 0)
		goto out;
	if (ge_write_rinex_nav_dated(&w.nav, GE_RINEX_V304, created, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "sim.nav", &s, err, el) < 0)
		goto out;

	size_t total = 0;
	(void)ge_nav_store_sats(&w.nav, nullptr, 0, &total);
	sats = malloc((total ? total : 1) * sizeof *sats);
	if (!sats)
		NOMEM();
	n_sats = ge_nav_store_sats(&w.nav, sats, total, &total);

	ge_epoch t_end = ge_epoch_add_secs(w.cfg.start, duration_s);
	size_t cap_ep = 0;
	for (ge_epoch t = ge_epoch_add_secs(w.cfg.start, -3600.0); ge_epoch_diff(t, t_end) <= 3600.0;
	     t = ge_epoch_add_secs(t, 300.0)) {
		if (n_ep == cap_ep) {
			size_t nc = cap_ep ? cap_ep * 2 : 64;
			ge_sp3_epoch *a = realloc(sp3, nc * sizeof *a);
			if (!a)
				NOMEM();
			sp3 = a;
			ge_clk_epoch *b = realloc(clk, nc * sizeof *b);
			if (!b)
				NOMEM();
			clk = b;
			cap_ep = nc;
		}
		ge_sp3_sat_value *p = malloc((n_sats ? n_sats : 1) * sizeof *p);
		ge_clk_sat_value *c = malloc((n_sats ? n_sats : 1) * sizeof *c);
		if (!p || !c) {
			free(p);
			free(c);
			NOMEM();
		}
		size_t k = 0;
		for (size_t i = 0; i < n_sats; i++) {
			ge_sat_state st;
			if (ge_sim_truth_state(&w, sats[i], t, &st) != GC_OK)
				continue;
			double rel = -2.0 * ge_dot(st.pos, st.vel) / (SIM_C * SIM_C);
			p[k] = (ge_sp3_sat_value){.sat = sats[i], .has_clk = false};
			memcpy(p[k].pos, st.pos, sizeof st.pos);
			c[k] = (ge_clk_sat_value){.sat = sats[i], .bias = st.clk - rel};
			k++;
		}
		sp3[n_ep] = (ge_sp3_epoch){.t = t, .v = p, .n = k};
		clk[n_ep] = (ge_clk_epoch){.t = t, .v = c, .n = k};
		n_ep++;
	}
	if (ge_write_sp3(sp3, n_ep, 300.0, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "sim.sp3", &s, err, el) < 0)
		goto out;
	if (ge_write_clk(clk, n_ep, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "sim.clk", &s, err, el) < 0)
		goto out;

	size_t n_osb = 0, cap_osb = 0;
	for (size_t i = 0; i < n_sats; i++)
		for (size_t j = 0; j < w.cfg.n_signals; j++) {
			const ge_sim_signals *sg = &w.cfg.signals[j];
			if (sg->sys != sats[i].sys)
				continue;
			for (size_t q = 0; q < sg->n; q++) {
				if (n_osb + 2 > cap_osb) {
					size_t nc = cap_osb ? cap_osb * 2 : 256;
					ge_osb_value *a = realloc(osb, nc * sizeof *a);
					if (!a)
						NOMEM();
					osb = a;
					cap_osb = nc;
				}
				double bc, bp;
				ge_sim_truth_sat_bias(&w, sats[i], sg->sigs[q], &bc, &bp);
				osb[n_osb++] = (ge_osb_value){sats[i], sg->sigs[q], false, bc / SIM_C * 1e9};
				osb[n_osb++] = (ge_osb_value){sats[i], sg->sigs[q], true, bp / SIM_C * 1e9};
			}
		}
	if (ge_write_bia(osb, n_osb, ge_epoch_add_secs(w.cfg.start, -86'400.0), ge_epoch_add_secs(t_end, 86'400.0),
			 &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "sim.bia", &s, err, el) < 0)
		goto out;

	/* Enregistrement RTCM : éphémérides, puis à chaque époque les SSR vrais et les MSM7. */
	ge_combine_config ccfg;
	ge_combine_config_default(&ccfg);
	ccfg.update_interval_s = interval_s;
	for (size_t i = 0; i < n_sats; i++) {
		const ge_ephemeris *e;
		for (size_t k = 0; (e = ge_nav_store_all(&w.nav, sats[i], k)) != nullptr; k++) {
			if (e->glonass)
				continue;
			uint8_t pl[GE_EPH_RTCM_MAX_LEN];
			size_t plen = 0;
			if (ge_eph_to_rtcm(&e->k, pl, sizeof pl, &plen) == GC_OK)
				put_frame(&rtcm, pl, plen);
		}
	}
	for (size_t k = 0; k < n_obs; k++) {
		ge_ssr_messages msgs = {0};
		if (ge_sim_truth_ssr_messages(&w, obs[k].t, &ccfg, (uint8_t)((k / 10) % 15 + 1), &msgs) != GC_OK)
			NOMEM();
		for (size_t m = 0; m < msgs.n; m++) {
			gc_ssr_encoded enc = {0};
			if (gc_encode_ssr_igs_split(&msgs.v[m], &enc) != GC_OK) {
				ge_ssr_messages_free(&msgs);
				NOMEM();
			}
			size_t np = gc_ssr_encoded_n_problems(&enc);
			for (size_t q = 0; q < np; q++) {
				char t[512];
				gc_ssr_encode_error_format(gc_ssr_encoded_problem(&enc, q), t, sizeof t);
				fprintf(stderr, "SSR simulé écarté : %s\n", t);
			}
			size_t need = 0;
			for (size_t q = 0; q < enc.n_payloads; q++)
				need += enc.payload_lens[q] + 6;
			uint8_t *fr = malloc(need ? need : 1);
			size_t fl = 0;
			bool ok = fr && gc_ssr_encoded_frames(&enc, fr, need, &fl) == GC_OK;
			if (ok)
				mh_buf_put(&rtcm, fr, fl);
			free(fr);
			gc_ssr_encoded_free(&enc);
			if (!ok) {
				ge_ssr_messages_free(&msgs);
				NOMEM();
			}
		}
		ge_ssr_messages_free(&msgs);
		ge_payloads pls = {0};
		if (ge_encode_msm7(&obs[k], 7, &pls) != GC_OK)
			NOMEM();
		for (size_t q = 0; q < pls.n; q++)
			put_frame(&rtcm, pls.items[q].data, pls.items[q].len);
		ge_payloads_free(&pls);
	}
	if (mh_buf_failed(&rtcm))
		NOMEM();
	if (write_in(dir, "sim.rtcm", rtcm.data ? (const void *)rtcm.data : "", rtcm.len, err, el) < 0)
		goto out;

	ge_geodetic g = ge_geodetic_from_ecef(truth);
	truth_j = json_object();
	if (!truth_j || json_object_set_new(truth_j, "ecef", mh_cli_jv(truth, 3)) ||
	    json_object_set_new(truth_j, "lat", mh_cli_jf(g.lat * (180.0 / SIM_PI))) ||
	    json_object_set_new(truth_j, "lon", mh_cli_jf(g.lon * (180.0 / SIM_PI))) ||
	    json_object_set_new(truth_j, "h", mh_cli_jf(g.h)) ||
	    json_object_set_new(truth_j, "approx_xyz", mh_cli_jv(header.approx_xyz, 3)) ||
	    json_object_set_new(truth_j, "epochs", json_integer((json_int_t)n_obs)) || mh_json_dump_pretty(truth_j, &tj))
		NOMEM();
	if (write_in(dir, "truth.json", tj.data ? (const void *)tj.data : "", tj.len, err, el) < 0)
		goto out;
	fprintf(stderr,
		"files : %zu époques écrites dans %s (sim.obs, sim.nav, sim.sp3, sim.clk, sim.bia, sim.rtcm, "
		"truth.json)\n",
		n_obs, dir);
	rc = 0;
out:
	json_decref(truth_j);
	mh_buf_free(&tj);
	free(dcopy);
	mh_buf_free(&rtcm);
	free(osb);
	for (size_t i = 0; i < n_ep; i++) {
		free((void *)sp3[i].v);
		free((void *)clk[i].v);
	}
	free(sp3);
	free(clk);
	free(sats);
	ge_rinex_obs_header_free(&header);
	for (size_t i = 0; i < n_obs; i++)
		ge_epoch_obs_free(&obs[i]);
	free(obs);
	if (w_ok)
		ge_sim_world_free(&w);
	return rc;
}

/* ------------------------------------------------------------------ network */

/* `net_number(key, v)` : nombre fini lu après trim (Unicode). */
static int net_number(const char *key, size_t kn, const char *v, size_t vn, double *out, char *err, size_t el)
{
	size_t st, ln;
	mh_trim_unicode(v, vn, &st, &ln);
	double x;
	if (mh_parse_f64(v + st, ln, &x) || !isfinite(x)) {
		snprintf(err, el, "%.*s : nombre attendu, reçu « %.*s »", (int)kn, key, (int)vn, v);
		return -1;
	}
	*out = x;
	return 0;
}

#define NET_MAXN 8

/* `net_numbers(key, v, sep, counts)` : au plus NET_MAXN valeurs gardées (les comptes permis sont
 * plus petits ; au-delà, seul le nombre compte pour le message). */
static int net_numbers(const char *key, size_t kn, const char *v, size_t vn, char sep, const size_t *counts,
		       size_t nc, double *f, size_t *nf, char *err, size_t el)
{
	size_t n = 0, a = 0;
	for (size_t i = 0;; i++) {
		if (i == vn || v[i] == sep) {
			double x;
			if (net_number(key, kn, v + a, i - a, &x, err, el) < 0)
				return -1;
			if (n < NET_MAXN)
				f[n] = x;
			n++;
			a = i + 1;
			if (i == vn)
				break;
		}
	}
	for (size_t k = 0; k < nc; k++)
		if (counts[k] == n) {
			*nf = n;
			return 0;
		}
	snprintf(err, el, "%.*s : %zu valeurs reçues dans « %.*s »", (int)kn, key, n, (int)vn, v);
	return -1;
}

/* Morceaux de v séparés par `sep` (str::split) : au plus `cap` gardés, nombre total rendu. */
static size_t split(const char *v, size_t vn, char sep, const char **p, size_t *pl, size_t cap)
{
	size_t n = 0, a = 0;
	for (size_t i = 0;; i++)
		if (i == vn || v[i] == sep) {
			if (n < cap) {
				p[n] = v + a;
				pl[n] = i - a;
			}
			n++;
			a = i + 1;
			if (i == vn)
				break;
		}
	return n;
}

static bool eqs(const char *a, size_t n, const char *lit)
{
	return strlen(lit) == n && !memcmp(a, lit, n);
}

/* str::parse::<usize>() réussie. */
static bool parse_usize(const char *s, size_t n, size_t *out)
{
	uint64_t v;
	char e[64];
	if (parse_u64(s, n, &v, e, sizeof e) < 0 || v > SIZE_MAX)
		return false;
	*out = (size_t)v;
	return true;
}

/* `mh_sim_signals(letters)`. */
int mh_sim_signals(const char *v, size_t vn, ge_sim_config *w, char *err, size_t el)
{
	for (size_t i = 0; i < vn;) {
		unsigned char c = (unsigned char)v[i];
		char u = (char)(c >= 'a' && c <= 'z' ? c - 32 : c);
		if (c < 0x80 && strchr("GERC", u) && u) {
			i++;
			continue;
		}
		size_t l = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (i + l > vn)
			l = vn - i;
		snprintf(err, el, "constellation inconnue dans systems= : %.*s", (int)l, v + i);
		return -1;
	}
	static const struct {
		char c;
		gc_constellation sys;
		const char *sigs[4];
		size_t n;
	} ALL[4] = {
	    {'G', GC_GPS, {"1C", "2W", "2L", "5Q"}, 4},
	    {'E', GC_GALILEO, {"1C", "5Q", "7Q"}, 3},
	    {'R', GC_GLONASS, {"1C", "2C"}, 2},
	    {'C', GC_BEIDOU, {"2I", "6I", "7I"}, 3},
	};
	w->n_systems = 0;
	w->n_signals = 0;
	for (size_t k = 0; k < 4; k++) {
		bool in = false;
		for (size_t i = 0; i < vn; i++)
			if ((v[i] & ~0x20) == ALL[k].c)
				in = true;
		if (!in)
			continue;
		w->systems[w->n_systems++] = ALL[k].sys;
		ge_sim_signals *s = &w->signals[w->n_signals++];
		s->sys = ALL[k].sys;
		s->n = ALL[k].n;
		for (size_t j = 0; j < ALL[k].n; j++)
			s->sigs[j] = (gc_signal){(uint8_t)(ALL[k].sigs[j][0] - '0'), (uint32_t)ALL[k].sigs[j][1]};
	}
	return 0;
}

/* `net_receiver(key, spec, atm)`. */
static int net_receiver(const char *key, const char *spec, const ge_atmosphere *atm, ge_net_receiver *r, char *err,
			size_t el)
{
	size_t kn = strlen(key), sn = strlen(spec);
	bool rover = !strcmp(key, "rover");
	size_t sep = strcspn(spec, "@:");
	if (sep == sn) {
		snprintf(err, el, "%s=<NOM>:<est_km>,<nord_km>[,<h_m>] ou %s=<NOM>@<lat>,<lon>[,<h_m>]", key, key);
		return -1;
	}
	const char *name = spec;
	size_t nn = sep;
	bool nom_ok = nn > 0 && nn <= 9;
	for (size_t i = 0; nom_ok && i < nn; i++) {
		unsigned char c = (unsigned char)name[i];
		nom_ok = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
	}
	if (!nom_ok) {
		snprintf(err, el, "%s : nom « %.*s » refusé (1 à 9 lettres ou chiffres)", key, (int)nn, name);
		return -1;
	}
	const char *rest = spec + sep + 1;
	size_t rn = sn - sep - 1;
	size_t pmax = rn + 1;
	const char **p = malloc(pmax * sizeof *p);
	size_t *pl = malloc(pmax * sizeof *pl);
	if (!p || !pl) {
		free(p);
		free(pl);
		snprintf(err, el, "memory allocation failed");
		return -1;
	}
	size_t np = split(rest, rn, ':', p, pl, pmax);
	int rc = -1;
	double coords[NET_MAXN];
	size_t nco;
	static const size_t C23[] = {2, 3};
	if (net_numbers(key, kn, p[0], pl[0], ',', C23, 2, coords, &nco, err, el) < 0)
		goto out;
	double h = nco > 2 ? coords[2] : atm->origin.h;
	ge_geodetic marker;
	if (spec[sep] == '@') {
		if (fabs(coords[0]) > 90.0 || fabs(coords[1]) > 180.0) {
			snprintf(err, el, "%s %.*s : latitude ou longitude hors limites", key, (int)nn, name);
			goto out;
		}
		marker = (ge_geodetic){coords[0] * (SIM_PI / 180.0), coords[1] * (SIM_PI / 180.0), h};
	} else
		marker = ge_atmosphere_geodetic_at(atm, coords[0], coords[1], h);
	if (ge_net_receiver_base(name, nn, marker, r) != GC_OK) {
		snprintf(err, el, "memory allocation failed");
		goto out;
	}
	r->role = rover ? GE_ROLE_ROVER : GE_ROLE_BASE;
	const char **o = p + 1;
	const size_t *ol = pl + 1;
	size_t no = np - 1;
	size_t i = 0;
	while (i < no) {
		double a1, a2;
#define ARG(j, out)                                                                                          \
	do {                                                                                                 \
		if (i + (j) >= no) {                                                                         \
			snprintf(err, el, "%s %.*s : « %.*s » incomplet", key, (int)nn, name, (int)ol[i], o[i]); \
			goto fail;                                                                           \
		}                                                                                            \
		if (net_number(key, kn, o[i + (j)], ol[i + (j)], &(out), err, el) < 0)                       \
			goto fail;                                                                           \
	} while (0)
		if (ol[i] >= 6 && !memcmp(o[i], "arp_h=", 6)) {
			if (net_number("arp_h", 5, o[i] + 6, ol[i] - 6, &r->arp_h, err, el) < 0)
				goto fail;
			i += 1;
		} else if (rover && eqs(o[i], ol[i], "line")) {
			double len_km = 0.0;
			bool has_len = i + 3 < no && !mh_parse_f64(o[i + 3], ol[i + 3], &len_km);
			ARG(1, a1);
			ARG(2, a2);
			r->motion = (ge_motion){.kind = GE_MOTION_LINE,
						.speed_mps = a1,
						.azimuth = a2 * (SIM_PI / 180.0),
						.length_m = fmax(has_len ? len_km : 0.0, 0.0) * 1000.0};
			i += has_len ? 4 : 3;
		} else if (rover && eqs(o[i], ol[i], "circle")) {
			ARG(1, a1);
			ARG(2, a2);
			r->motion = (ge_motion){.kind = GE_MOTION_CIRCLE, .radius_m = a1, .period_s = a2};
			if (a2 <= 0.0) {
				snprintf(err, el, "%s %.*s : période du cercle nulle ou négative", key, (int)nn, name);
				goto fail;
			}
			i += 3;
		} else {
			snprintf(err, el, "%s %.*s : option inconnue « %.*s » (arp_h=<m>%s)", key, (int)nn, name,
				 (int)ol[i], o[i],
				 rover ? ", line:<m/s>:<azimut°>[:<km>], circle:<rayon_m>:<période_s>" : "");
			goto fail;
		}
#undef ARG
	}
	rc = 0;
	goto out;
fail:
	ge_net_receiver_free(r);
out:
	free(p);
	free(pl);
	return rc;
}

static void free_receivers(ge_net_receiver *r, size_t n)
{
	for (size_t i = 0; i < n; i++)
		ge_net_receiver_free(&r[i]);
	free(r);
}

/* Ajoute un récepteur (pris) au tableau. */
static int push_receiver(ge_net_receiver **rs, size_t *n, size_t *cap, ge_net_receiver *r)
{
	if (*n == *cap) {
		size_t nc = *cap ? *cap * 2 : 8;
		ge_net_receiver *a = realloc(*rs, nc * sizeof *a);
		if (!a) {
			ge_net_receiver_free(r);
			return -1;
		}
		*rs = a;
		*cap = nc;
	}
	(*rs)[(*n)++] = *r;
	return 0;
}

static int push_base(ge_net_receiver **rs, size_t *n, size_t *cap, size_t num, ge_geodetic g)
{
	char nom[32];
	int l = snprintf(nom, sizeof nom, "B%03zu", num);
	ge_net_receiver r;
	if (ge_net_receiver_base(nom, (size_t)l, g, &r) != GC_OK)
		return -1;
	return push_receiver(rs, n, cap, &r);
}

static const char NET_USAGE[] = "net=triangle:<côté_km> | grid:<nx>x<ny>:<pas_km> | sparse:<nx>x<ny>:<pas_km>";

int mh_sim_network_config(double duration_s, double interval_s, uint64_t seed, int n_opt, char *const *opt,
			  ge_simnet_config *cfg, ge_net_receiver **out_rs, char *err, size_t el)
{
	*out_rs = nullptr;
	if (!(duration_s > 0.0 && interval_s > 0.0 && isfinite(duration_s))) {
		snprintf(err, el, "durée et intervalle strictement positifs attendus");
		return -1;
	}
	ge_sim_config world;
	ge_sim_config_default(&world);
	world.duration_s = duration_s;
	world.interval_s = interval_s;
	world.seed = seed;
	for (int i = 0; i < n_opt; i++)
		if (!strchr(opt[i], '=')) {
			snprintf(err, el, "option attendue sous la forme clé=valeur : %s", opt[i]);
			return -1;
		}
	ge_geodetic center = world.marker;
	for (int i = 0; i < n_opt; i++) {
		const char *k = opt[i], *v = strchr(k, '=') + 1;
		size_t kn = (size_t)(v - 1 - k);
		double x;
		if (eqs(k, kn, "lat") || eqs(k, kn, "lon") || eqs(k, kn, "h")) {
			if (net_number(k, kn, v, strlen(v), &x, err, el) < 0)
				return -1;
			if (kn == 1)
				center.h = x;
			else if (k[1] == 'a')
				center.lat = x * (SIM_PI / 180.0);
			else
				center.lon = x * (SIM_PI / 180.0);
		}
	}
	if (fabs(center.lat) > 89.0 * (SIM_PI / 180.0)) {
		snprintf(err, el, "lat : un réseau au pôle n'a pas de coordonnées planes");
		return -1;
	}
	ge_simnet_config_new(cfg, center, &world);
	ge_net_receiver *rs = nullptr;
	size_t nr = 0, cr = 0, n_net = 0;
	double *pts = nullptr;
	for (int i = 0; i < n_opt; i++) {
		const char *k = opt[i], *v = strchr(k, '=') + 1;
		size_t kn = (size_t)(v - 1 - k), vn = strlen(v);
		ge_atmosphere *atm = &cfg->atmosphere;
		double f[NET_MAXN];
		size_t nf;
		if (eqs(k, kn, "lat") || eqs(k, kn, "lon") || eqs(k, kn, "h"))
			continue;
		if (eqs(k, kn, "systems")) {
			if (mh_sim_signals(v, vn, &cfg->world, err, el) < 0)
				goto fail;
		} else if (eqs(k, kn, "noise")) {
			static const size_t C[] = {1, 2};
			if (net_numbers(k, kn, v, vn, ':', C, 2, f, &nf, err, el) < 0)
				goto fail;
			if (nf == 1 && f[0] == 0.0) {
				cfg->world.noise_code = 0.0;
				cfg->world.noise_phase = 0.0;
			} else if (nf == 2 && f[0] >= 0.0 && f[1] >= 0.0) {
				cfg->world.noise_code = f[0];
				cfg->world.noise_phase = f[1];
			} else {
				snprintf(err, el, "noise=0 ou noise=<code_m>:<phase_m>");
				goto fail;
			}
		} else if (eqs(k, kn, "slips")) {
			double every;
			if (net_number(k, kn, v, vn, &every, err, el) < 0)
				goto fail;
			cfg->world.has_slip_every = every > 0.0;
			cfg->world.slip_every_s = every > 0.0 ? every : 0.0;
		} else if (eqs(k, kn, "orbit_errors")) {
			if (eqs(v, vn, "0"))
				cfg->world.ssr_offsets = false;
			else if (eqs(v, vn, "1"))
				cfg->world.ssr_offsets = true;
			else {
				snprintf(err, el, "orbit_errors=0 ou orbit_errors=1");
				goto fail;
			}
		} else if (eqs(k, kn, "iono")) {
			static const size_t C[] = {1, 3, 4};
			if (net_numbers(k, kn, v, vn, ':', C, 3, f, &nf, err, el) < 0)
				goto fail;
			atm->iono.vtec_tecu = f[0];
			if (nf >= 3) {
				atm->iono.grad_east = f[1];
				atm->iono.grad_north = f[2];
			}
			if (nf == 4)
				atm->iono.drift_tecu_h = f[3];
		} else if (eqs(k, kn, "iono_bump")) {
			const char *p[5];
			size_t pl[5];
			size_t np = split(v, vn, ':', p, pl, 5);
			if (np < 3 || np > 4) {
				snprintf(err, el, "iono_bump=<TECU>:<est_km>,<nord_km>:<rayon_km>[:<v_est>,<v_nord>]");
				goto fail;
			}
			static const size_t C2[] = {2};
			double centre[NET_MAXN], speed[NET_MAXN] = {0.0, 0.0}, radius, amp;
			if (net_numbers(k, kn, p[1], pl[1], ',', C2, 1, centre, &nf, err, el) < 0)
				goto fail;
			if (np == 4 && net_numbers(k, kn, p[3], pl[3], ',', C2, 1, speed, &nf, err, el) < 0)
				goto fail;
			if (net_number(k, kn, p[2], pl[2], &radius, err, el) < 0)
				goto fail;
			if (radius <= 0.0) {
				snprintf(err, el, "iono_bump : rayon strictement positif attendu");
				goto fail;
			}
			if (net_number(k, kn, p[0], pl[0], &amp, err, el) < 0)
				goto fail;
			atm->iono.has_bump = true;
			atm->iono.bump = (ge_iono_bump){amp, centre[0], centre[1], radius, speed[0], speed[1]};
		} else if (eqs(k, kn, "iono_wave")) {
			static const size_t C[] = {4};
			if (net_numbers(k, kn, v, vn, ':', C, 1, f, &nf, err, el) < 0)
				goto fail;
			if (f[1] <= 0.0 || f[2] <= 0.0) {
				snprintf(err, el, "iono_wave : longueur d'onde et période strictement positives");
				goto fail;
			}
			atm->iono.has_wave = true;
			atm->iono.wave = (ge_iono_wave){f[0], f[1], f[2] * 60.0, f[3]};
		} else if (eqs(k, kn, "iono_rays")) {
			if (eqs(v, vn, "shell"))
				atm->iono.rays = GE_IONO_RAYS_SHELL;
			else if (eqs(v, vn, "parallel"))
				atm->iono.rays = GE_IONO_RAYS_PARALLEL;
			else {
				snprintf(err, el, "iono_rays=shell ou iono_rays=parallel");
				goto fail;
			}
		} else if (eqs(k, kn, "tropo")) {
			static const size_t C[] = {1, 3, 5};
			if (net_numbers(k, kn, v, vn, ':', C, 3, f, &nf, err, el) < 0)
				goto fail;
			atm->tropo.zwd_m = f[0];
			if (nf >= 3) {
				atm->tropo.grad_east = f[1] / 1000.0;
				atm->tropo.grad_north = f[2] / 1000.0;
			}
			if (nf == 5) {
				atm->tropo.zwd_amplitude = f[3];
				atm->tropo.zwd_period_s = f[4];
			}
		} else if (eqs(k, kn, "tropo_p")) {
			static const size_t C[] = {1, 3};
			if (net_numbers(k, kn, v, vn, ':', C, 2, f, &nf, err, el) < 0)
				goto fail;
			atm->tropo.pressure_hpa = f[0];
			if (nf == 3) {
				atm->tropo.pressure_east = f[1];
				atm->tropo.pressure_north = f[2];
			}
		} else if (eqs(k, kn, "tropo_grad")) {
			static const size_t C[] = {2};
			if (net_numbers(k, kn, v, vn, ':', C, 1, f, &nf, err, el) < 0)
				goto fail;
			atm->tropo.gradient_north_m = f[0] / 1000.0;
			atm->tropo.gradient_east_m = f[1] / 1000.0;
		} else if (eqs(k, kn, "net")) {
			const char *p[4];
			size_t pl[4];
			size_t np = split(v, vn, ':', p, pl, 3);
			/* p.last() : le dernier morceau, même au-delà des trois gardés. */
			const char *last = v;
			for (size_t q = 0; q < vn; q++)
				if (v[q] == ':')
					last = v + q + 1;
			double km;
			if (net_number(k, kn, last, (size_t)(v + vn - last), &km, err, el) < 0)
				goto fail;
			if (km <= 0.0) {
				snprintf(err, el, "%s", NET_USAGE);
				goto fail;
			}
			size_t npts = 0;
			int grc;
			if (np == 2 && eqs(p[0], pl[0], "triangle"))
				grc = ge_simnet_triangle(km, &pts, &npts);
			else if (np == 3 && (eqs(p[0], pl[0], "grid") || eqs(p[0], pl[0], "sparse"))) {
				const char *x = memchr(p[1], 'x', pl[1]);
				size_t nx = 0, ny = 0;
				if (!x || !parse_usize(p[1], (size_t)(x - p[1]), &nx) ||
				    !parse_usize(x + 1, pl[1] - (size_t)(x - p[1]) - 1, &ny) || nx < 1 || nx > 30 ||
				    ny < 1 || ny > 30) {
					snprintf(err, el, "%s (au plus 30 x 30)", NET_USAGE);
					goto fail;
				}
				grc = p[0][0] == 'g' ? ge_simnet_grid(nx, ny, km, &pts, &npts)
						     : ge_simnet_sparse(nx, ny, km, seed, &pts, &npts);
			} else {
				snprintf(err, el, "%s", NET_USAGE);
				goto fail;
			}
			if (grc != GC_OK) {
				snprintf(err, el, "memory allocation failed");
				goto fail;
			}
			for (size_t q = 0; q < npts; q++) {
				n_net++;
				if (push_base(&rs, &nr, &cr, n_net,
					      ge_atmosphere_geodetic_at(&cfg->atmosphere, pts[2 * q], pts[2 * q + 1],
									center.h)) < 0) {
					snprintf(err, el, "memory allocation failed");
					goto fail;
				}
			}
			free(pts);
			pts = nullptr;
		} else if (eqs(k, kn, "base") || eqs(k, kn, "rover")) {
			char key[8];
			memcpy(key, k, kn);
			key[kn] = 0;
			ge_net_receiver r;
			if (net_receiver(key, v, &cfg->atmosphere, &r, err, el) < 0)
				goto fail;
			if (push_receiver(&rs, &nr, &cr, &r) < 0) {
				snprintf(err, el, "memory allocation failed");
				goto fail;
			}
		} else {
			snprintf(err, el,
				 "option inconnue : %.*s (lat, lon, h, net, base, rover, iono, iono_bump, iono_wave, "
				 "iono_rays, tropo, tropo_p, tropo_grad, orbit_errors, noise, slips, systems)",
				 (int)kn, k);
			goto fail;
		}
	}
	if (nr == 0) {
		size_t npts = 0;
		if (ge_simnet_triangle(50.0, &pts, &npts) != GC_OK)
			goto nomem;
		for (size_t q = 0; q < npts; q++)
			if (push_base(&rs, &nr, &cr, q + 1,
				      ge_atmosphere_geodetic_at(&cfg->atmosphere, pts[2 * q], pts[2 * q + 1], center.h)) <
			    0)
				goto nomem;
		ge_net_receiver r;
		if (ge_net_receiver_rover("ROV1", 4, ge_atmosphere_geodetic_at(&cfg->atmosphere, 3.0, -2.0, center.h),
					  (ge_motion){.kind = GE_MOTION_STATIC}, &r) != GC_OK ||
		    push_receiver(&rs, &nr, &cr, &r) < 0)
			goto nomem;
	}
	for (size_t i = 0; i < nr; i++)
		for (size_t j = 0; j < i; j++)
			if (rs[i].name.len == rs[j].name.len && !memcmp(rs[i].name.s, rs[j].name.s, rs[i].name.len)) {
				snprintf(err, el, "deux récepteurs s'appellent %.*s", (int)rs[i].name.len, rs[i].name.s);
				goto fail;
			}
	free(pts);
	cfg->receivers = rs;
	cfg->n_receivers = nr;
	*out_rs = rs;
	return 0;
nomem:
	snprintf(err, el, "memory allocation failed");
fail:
	free(pts);
	free_receivers(rs, nr);
	return -1;
}

void mh_sim_network_config_free(ge_net_receiver *rs, size_t n)
{
	free_receivers(rs, n);
}

static int cmp_f64_total(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	/* f64::total_cmp sur des distances (finies et positives ici, NaN en dernier). */
	if (isnan(x) || isnan(y))
		return isnan(x) - isnan(y);
	return (x > y) - (x < y);
}

int mh_sim_network(const char *dir, double duration_s, double interval_s, uint64_t seed, int n_opt,
		   char *const *opt, char *err, size_t el)
{
	ge_simnet_config cfg;
	ge_net_receiver *rs;
	if (mh_sim_network_config(duration_s, interval_s, seed, n_opt, opt, &cfg, &rs, err, el) < 0)
		return -1;
	int rc = -1;
	ge_network_run run = {0};
	bool run_ok = false;
	ge_network_truth truth = {0};
	bool truth_ok = false;
	char *dcopy = nullptr;
	double *dist = nullptr;
	mh_buf coord;
	mh_buf_init(&coord, SIZE_MAX / 2);
	if (ge_simnet_simulate(&cfg, &run) != GC_OK)
		NOMEM();
	run_ok = true;
	size_t dl = strlen(dir);
	dcopy = malloc(dl + 1);
	if (!dcopy)
		NOMEM();
	memcpy(dcopy, dir, dl + 1);
	if (create_dir_all(dcopy, dl, err, el) < 0)
		goto out;
	double created = ge_epoch_to_unix_utc(cfg.world.start, nullptr);
	if (ge_network_truth_from_run(&cfg, &run, &truth) != GC_OK)
		NOMEM();
	truth_ok = true;
	mh_buf_puts(&coord, "station,x,y,z\n");
	for (size_t k = 0; k < run.n_receivers; k++) {
		const ge_receiver_run *r = &run.receivers[k];
		ge_sim_config wcfg;
		if (ge_simnet_receiver_config(&cfg, k, &wcfg) != GC_OK) {
			snprintf(err, el, "récepteur %zu sans configuration", k);
			goto out;
		}
		double marker[3];
		ge_geodetic_to_ecef(r->receiver.marker, marker);
		const char *nom = r->receiver.name.s ? r->receiver.name.s : "";
		char fichier[64];
		snprintf(fichier, sizeof fichier, "%s.obs", nom);
		ge_rinex_obs_header header;
		ge_string s = {0};
		int hrc = sim_obs_header(&wcfg, nom, marker, &header);
		if (hrc == GC_OK)
			hrc = ge_write_rinex_obs_dated(&header, r->obs, r->n, created, &s);
		ge_rinex_obs_header_free(&header);
		if (hrc != GC_OK)
			NOMEM();
		if (write_str(dir, fichier, &s, err, el) < 0)
			goto out;
		if (r->receiver.motion.kind == GE_MOTION_STATIC)
		{
			char ligne[256];
			snprintf(ligne, sizeof ligne, "%s,%.4f,%.4f,%.4f\n", nom, marker[0], marker[1], marker[2]);
			mh_buf_puts(&coord, ligne);
		}
	}
	if (mh_buf_failed(&coord))
		NOMEM();
	ge_string s = {0};
	if (ge_write_rinex_nav_dated(&run.nav, GE_RINEX_V304, created, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, truth.nav.s ? truth.nav.s : "", &s, err, el) < 0)
		goto out;
	if (ge_network_truth_to_json(&truth, &s) != GC_OK)
		NOMEM();
	if (write_str(dir, "truth.json", &s, err, el) < 0)
		goto out;
	if (write_in(dir, "coordonnees.csv", coord.data ? (const void *)coord.data : "", coord.len, err, el) < 0)
		goto out;
	size_t nb = 0;
	for (size_t i = 0; i < cfg.n_receivers; i++)
		nb += cfg.receivers[i].role == GE_ROLE_BASE;
	dist = malloc((nb * nb / 2 + 1) * sizeof *dist);
	if (!dist)
		NOMEM();
	size_t nd = 0;
	for (size_t i = 0; i < cfg.n_receivers; i++) {
		if (cfg.receivers[i].role != GE_ROLE_BASE)
			continue;
		for (size_t j = i + 1; j < cfg.n_receivers; j++)
			if (cfg.receivers[j].role == GE_ROLE_BASE)
				dist[nd++] = ge_simnet_distance_km(&cfg.receivers[i].marker, &cfg.receivers[j].marker);
	}
	qsort(dist, nd, sizeof *dist, cmp_f64_total);
	char distances[128] = "";
	if (nd)
		snprintf(distances, sizeof distances, ", distances entre bases de %.1f à %.1f km", dist[0],
			 dist[nd - 1]);
	fprintf(stderr,
		"network : %zu bases et %zu rovers%s, %zu époques par récepteur, écrits dans %s (<NOM>.obs, "
		"brdc.nav, truth.json, coordonnees.csv)\n",
		nb, cfg.n_receivers - nb, distances, run.n_receivers ? run.receivers[0].n : 0, dir);
	for (size_t i = 0; i < truth.n_receivers; i++) {
		const ge_receiver_truth *t = &truth.receivers[i];
		fprintf(stderr, "  %-9.*s %-5s  est %8.3f km  nord %8.3f km  h %7.1f m%s\n", (int)t->name.len,
			t->name.s ? t->name.s : "", t->role == GE_ROLE_BASE ? "base" : "rover", t->east_km,
			t->north_km, t->h_m, t->moving ? "  (mobile)" : "");
	}
	rc = 0;
out:
	free(dist);
	mh_buf_free(&coord);
	free(dcopy);
	if (truth_ok)
		ge_network_truth_free(&truth);
	if (run_ok)
		ge_network_run_free(&run);
	mh_sim_network_config_free(rs, cfg.n_receivers);
	return rc;
}
