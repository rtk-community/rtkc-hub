/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Diagnostic d'une ligne de base (nulle ou courte) entre deux enregistrements RTCM 3 : par époque,
 * écart ENU de la solution publiée et du flottant à la position attendue, écarts-types, bilan de
 * la résolution des ambiguïtés, erreur des ambiguïtés flottantes en doubles différences. Port de
 * crates/gnss-engine/examples/diag_base_nulle.rs (outil de diagnostic du banc, jamais livré).
 *
 *   diag_base_nulle BASE.rtcm ROVER.rtcm x,y,z unix
 *
 * Variables : SYS, Q, N, DEBUT, AMB, T_REF, REPRISE, VRAI, MINARC, MAXVAR, RATIO, PMIN, RAPPORT,
 * CORR, SIGMA_CODE, ZTD_MIN (voir le Rust). Erreurs comme le `main` du Rust qui rend un
 * Box<dyn Error> : « Error: » suivi de l'erreur en Debug, code 1.
 *
 * Avec AMB, le Rust parcourt une HashMap (ordre tiré à chaque lancement) avant un tri stable par
 * élévation : à élévation égale (satellite absent de la solution : 0), son ordre change d'un
 * lancement à l'autre. Le C garde l'ordre des ambiguïtés du filtre.
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_ar.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_stream.h"
#include "gnss_engine/ge_time.h"
#include "http.h"
#include "ppp_cli.h"
#include "query.h"
#include "text.h"

#include "str_debug_table.h"

/* <str as Debug> sans les guillemets (texte UTF-8 valide). */
static void str_debug(const char *p, size_t n, mh_buf *out)
{
	const unsigned char *u = (const unsigned char *)p;
	for (size_t i = 0; i < n;) {
		unsigned char c = u[i];
		size_t w = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
		if (w > n - i)
			w = n - i;
		uint32_t cp = w == 1 ? c
			      : w == 2 ? (uint32_t)(c & 0x1F) << 6 | (u[i + 1] & 0x3F)
			      : w == 3 ? (uint32_t)(c & 0x0F) << 12 | (uint32_t)(u[i + 1] & 0x3F) << 6 | (u[i + 2] & 0x3F)
				       : (uint32_t)(c & 0x07) << 18 | (uint32_t)(u[i + 1] & 0x3F) << 12 |
						 (uint32_t)(u[i + 2] & 0x3F) << 6 | (u[i + 3] & 0x3F);
		const char *e = cp == 0 ? "\\0" : cp == '\t' ? "\\t" : cp == '\r' ? "\\r" : cp == '\n' ? "\\n"
			      : cp == '"' ? "\\\"" : cp == '\\' ? "\\\\" : nullptr;
		if (e) {
			mh_buf_puts(out, e);
		} else {
			size_t lo = 0, hi = sizeof STR_DEBUG_ESC / sizeof STR_DEBUG_ESC[0];
			while (lo < hi) {
				size_t mid = (lo + hi) / 2;
				if (STR_DEBUG_ESC[mid][1] < cp)
					lo = mid + 1;
				else
					hi = mid;
			}
			if (lo < sizeof STR_DEBUG_ESC / sizeof STR_DEBUG_ESC[0] && STR_DEBUG_ESC[lo][0] <= cp)
				mh_buf_putf(out, "\\u{%x}", (unsigned)cp);
			else
				mh_buf_put(out, p + i, w);
		}
		i += w;
	}
}

static void quoted(mh_buf *o, const char *s)
{
	mh_buf_putc(o, '"');
	str_debug(s, strlen(s), o);
	mh_buf_putc(o, '"');
}

static void liberer(void);

[[noreturn]] static void erreur_texte(const char *msg)
{
	mh_buf o;
	mh_buf_init(&o, 1 << 20);
	mh_buf_puts(&o, "Error: ");
	quoted(&o, msg);
	fprintf(stderr, "%.*s\n", (int)o.len, o.data ? o.data : "");
	mh_buf_free(&o);
	liberer();
	exit(1);
}

[[noreturn]] static void memoire(void)
{
	fprintf(stderr, "memory allocation failed\n");
	exit(1);
}

static const char *env_var(const char *k)
{
	const char *v = getenv(k);
	if (!v || !mh_utf8_valid(v, strlen(v)))
		return nullptr;
	return v;
}

static int env_f64(const char *k, double *out)
{
	const char *v = env_var(k);
	if (!v)
		return 0;
	const char *e = mh_parse_f64(v, strlen(v), out);
	if (e) {
		char m[512];
		snprintf(m, sizeof m, "%s : %s", k, e);
		erreur_texte(m);
	}
	return 1;
}

/* `s.parse::<f64>()?` : erreur en Debug. */
static double parse_f64_q(const char *s, size_t n)
{
	double v;
	const char *e = mh_parse_f64(s, n, &v);
	if (e) {
		fprintf(stderr, "Error: ParseFloatError { kind: %s }\n", n == 0 ? "Empty" : "Invalid");
		exit(1);
	}
	return v;
}

static void xyz(const char *s, double out[3])
{
	double v[3];
	size_t k = 0, n = strlen(s), a = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && s[i] != ',')
			continue;
		size_t ts, tl;
		mh_trim_unicode(s + a, i - a, &ts, &tl);
		double x = parse_f64_q(s + a + ts, tl);
		if (k < 3)
			v[k] = x;
		k++;
		a = i + 1;
	}
	if (k != 3)
		erreur_texte("position attendue : x,y,z");
	memcpy(out, v, sizeof v);
}

/* `v as usize` / `v as u32` : saturés, NaN à 0. */
static size_t as_usize(double v)
{
	if (!(v > 0.0))
		return 0;
	if (v >= 18446744073709551615.0)
		return SIZE_MAX;
	return (size_t)v;
}

static uint32_t as_u32(double v)
{
	if (!(v > 0.0))
		return 0;
	if (v >= 4294967295.0)
		return UINT32_MAX;
	return (uint32_t)v;
}

static int64_t as_i64(double v)
{
	if (isnan(v))
		return 0;
	if (v >= 9223372036854775807.0)
		return INT64_MAX;
	if (v <= -9223372036854775808.0)
		return INT64_MIN;
	return (int64_t)v;
}

/* format!("{:W.P}") et format!("{:+.P}") d'un f64 (NaN et infinis comme le Rust). */
static void fx(mh_buf *o, double v, int width, int prec, bool plus)
{
	char t[400];
	if (isnan(v))
		snprintf(t, sizeof t, "NaN");
	else if (isinf(v))
		snprintf(t, sizeof t, "%s", v > 0 ? (plus ? "+inf" : "inf") : "-inf");
	else
		snprintf(t, sizeof t, plus ? "%+.*f" : "%.*f", prec, v);
	mh_buf_putf(o, "%*s", width, t);
}

/* ---- decode ---------------------------------------------------------------------------------- */

typedef struct {
	ge_epoch_obs *v;
	size_t n, cap;
} epoques;

static void garder(ge_epoch_obs *e, epoques *ep, const char *keep)
{
	size_t w = 0;
	for (size_t i = 0; i < e->n_sats; i++) {
		if (strchr(keep, gc_sys_letter(e->sats[i].sat.sys)) && gc_sys_letter(e->sats[i].sat.sys))
			e->sats[w++] = e->sats[i];
		else
			ge_sat_obs_free(&e->sats[i]);
	}
	e->n_sats = w;
	if (ep->n == 0 || ge_epoch_diff(e->t, ep->v[ep->n - 1].t) > 1e-3) {
		if (ep->n == ep->cap) {
			size_t c = ep->cap ? ep->cap * 2 : 64;
			ge_epoch_obs *nv = realloc(ep->v, c * sizeof *nv);
			if (!nv)
				memoire();
			ep->v = nv;
			ep->cap = c;
		}
		ep->v[ep->n++] = *e;
	} else {
		ge_epoch_obs_free(e);
	}
}

/* Ressources de main : en Rust, `?` rend la main en libérant (drop) les valeurs vivantes ; le C
 * les libère de même avant de sortir. */
static struct {
	epoques *be, *re;
	ge_nav_store *nav;
} vivants;

static void liberer_epoques(epoques *ep)
{
	for (size_t x = 0; x < ep->n; x++)
		ge_epoch_obs_free(&ep->v[x]);
	free(ep->v);
	*ep = (epoques){0};
}

static void liberer(void)
{
	if (vivants.nav)
		ge_nav_store_free(vivants.nav);
	if (vivants.be)
		liberer_epoques(vivants.be);
	if (vivants.re)
		liberer_epoques(vivants.re);
	vivants.be = vivants.re = nullptr;
	vivants.nav = nullptr;
}

static void decode(const char *path, ge_epoch near, const char *keep, epoques *ep, ge_nav_store *nav)
{
	mh_buf b;
	char e[600];
	mh_buf_init(&b, SIZE_MAX / 2);
	if (mh_cli_read(path, &b, e, sizeof e) != 0) {
		char m[1200];
		snprintf(m, sizeof m, "%s : %s", path, e);
		mh_buf_free(&b);
		erreur_texte(m);
	}
	ge_feeder f;
	ge_feeder_replay(&f);
	ge_epoch now = near;
	const uint8_t *d = (const uint8_t *)(b.data ? b.data : "");
	for (size_t i = 0; i < b.len; i += 4096) {
		size_t n = b.len - i < 4096 ? b.len - i : 4096;
		ge_epoch_obs *got = nullptr;
		size_t ng = 0;
		if (ge_feeder_push(&f, d + i, n, now, &got, &ng) != GC_OK)
			memoire();
		for (size_t j = 0; j < ng; j++) {
			now = got[j].t;
			garder(&got[j], ep, keep);
		}
		free(got);
	}
	ge_epoch_obs x;
	while (ge_feeder_flush(&f, &x))
		garder(&x, ep, keep);
	*nav = f.nav;
	ge_nav_store_new(&f.nav);
	ge_feeder_free(&f);
	mh_buf_free(&b);
}

/* ---- ambiguïtés ------------------------------------------------------------------------------ */

typedef struct {
	gc_sat sat;
	uint8_t band;
	double v, var;
	uint32_t arc;
} amb;

typedef struct {
	amb *v;
	size_t n;
} ambs;

typedef struct {
	gc_sat sat;
	double el;
} elev;

typedef struct {
	char *text;
	ambs a;
	elev *el;
	size_t n_el;
} ligne;

typedef struct {
	size_t start, epochs, fixed, false_fixes;
	bool has_first;
	size_t first_fix;
	double worst_h, worst_u;
	double sum_enu[3];
	double worst_sigma_u;
} segment;

static bool meme_sat(gc_sat a, gc_sat b) { return a.sys == b.sys && a.prn == b.prn; }

/* HashMap::insert de (sat, bande) : la dernière valeur l'emporte, à la place de la première. */
static void amb_mettre(ambs *a, amb x)
{
	for (size_t i = 0; i < a->n; i++)
		if (meme_sat(a->v[i].sat, x.sat) && a->v[i].band == x.band) {
			a->v[i] = x;
			return;
		}
	a->v[a->n++] = x;
}

static const amb *amb_chercher(const ambs *a, gc_sat s, uint8_t band)
{
	for (size_t i = 0; i < a->n; i++)
		if (meme_sat(a->v[i].sat, s) && a->v[i].band == band)
			return &a->v[i];
	return nullptr;
}

static void ambs_lire(ge_ppp *p, ambs *out)
{
	ge_amb_info *infos = nullptr;
	ge_ppp_ambiguity *am = nullptr;
	size_t ni = 0, na = 0;
	if (ge_ppp_amb_infos(p, &infos, &ni) != GC_OK || ge_ppp_ambiguities(p, &am, &na) != GC_OK)
		memoire();
	out->v = na ? calloc(na, sizeof *out->v) : nullptr;
	if (na && !out->v)
		memoire();
	out->n = 0;
	for (size_t j = 0; j < na; j++) {
		const ge_amb_info *inf = nullptr;
		for (size_t i = 0; i < ni; i++)
			if (infos[i].idx == am[j].idx) {
				inf = &infos[i];
				break;
			}
		if (!inf)
			continue;
		size_t idx = am[j].idx;
		amb_mettre(out, (amb){.sat = am[j].sat,
				      .band = am[j].band,
				      .v = am[j].value,
				      .var = CP_AT(&p->p, idx, idx),
				      .arc = inf->arc_id});
	}
	free(infos);
	free(am);
}

typedef struct {
	gc_sat sat;
	double d, var, el;
	size_t ordre;
} membre;

static int64_t total_key(double d)
{
	int64_t x;
	memcpy(&x, &d, 8);
	return x ^ (int64_t)((uint64_t)(x >> 63) >> 1);
}

static int par_el(const void *a, const void *b)
{
	const membre *x = a, *y = b;
	int64_t kx = total_key(x->el), ky = total_key(y->el);
	if (kx != ky)
		return ky < kx ? -1 : 1;
	return x->ordre < y->ordre ? -1 : x->ordre > y->ordre;
}

static void option_usize(mh_buf *o, bool has, size_t v)
{
	if (has)
		mh_buf_putf(o, "Some(%zu)", v);
	else
		mh_buf_puts(o, "None");
}

static int par_usize(const void *a, const void *b)
{
	size_t x = *(const size_t *)a, y = *(const size_t *)b;
	return x < y ? -1 : x > y;
}

int main(int argc, char **argv)
{
	if (argc < 5)
		erreur_texte("usage : diag_base_nulle BASE.rtcm ROVER.rtcm x,y,z unix");
	double base_pos[3], truth[3];
	xyz(argv[3], base_pos);
	const char *vrai = env_var("VRAI");
	if (vrai)
		xyz(vrai, truth);
	else
		memcpy(truth, base_pos, sizeof truth);
	ge_epoch near = ge_epoch_from_unix_utc(parse_f64_q(argv[4], strlen(argv[4])), nullptr);
	const char *keep = env_var("SYS");
	if (!keep)
		keep = "GE";
	epoques be = {0}, re = {0};
	ge_nav_store nav, rnav;
	vivants.be = &be;
	vivants.re = &re;
	decode(argv[1], near, keep, &be, &nav);
	vivants.nav = &nav;
	decode(argv[2], near, keep, &re, &rnav);
	if (ge_nav_store_merge(&nav, &rnav) != GC_OK)
		memoire();
	ge_nav_store_free(&rnav);
	double v;
	bool has_n = env_f64("N", &v);
	size_t n_arg = has_n ? as_usize(v) : 0;
	size_t first = env_f64("DEBUT", &v) ? as_usize(v) : 0;
	size_t t_ref = env_f64("T_REF", &v) ? as_usize(v) : 1800;
	bool has_restart = env_f64("REPRISE", &v);
	size_t restart = 0;
	if (has_restart) {
		restart = as_usize(v);
		if (restart < 1)
			restart = 1;
	}
	size_t n_show = has_n ? n_arg : has_restart ? 0 : 120;
	bool show_amb = env_var("AMB") != nullptr;
	ge_geodetic geo = ge_geodetic_from_ecef(truth);

	/* config() */
	ge_baseline_config cfg;
	ge_baseline_config_default(&cfg);
	double q = env_f64("Q", &v) ? v : 0.0;
	if (q > 0.0)
		cfg.ppp.mode = (ge_pos_mode){.kind = GE_POS_KINEMATIC, .q = q};
	else
		cfg.ppp.mode = (ge_pos_mode){.kind = GE_POS_STATIC};
	cfg.ppp.systems[0] = GC_GPS;
	cfg.ppp.systems[1] = GC_GALILEO;
	cfg.ppp.n_systems = 2;
	if (env_f64("CORR", &v))
		cfg.ppp.noise_correlation_s = v;
	if (env_f64("SIGMA_CODE", &v))
		cfg.ppp.sigma_code = v;
	if (env_f64("ZTD_MIN", &v))
		cfg.ztd_min_m = v;
	if (cfg.ppp.has_ar) {
		ge_ar_config *ar = &cfg.ppp.ar;
		ar->min_arc_epochs = 10;
		ar->max_var_cycles2 = 1.0;
		if (env_f64("MINARC", &v))
			ar->min_arc_epochs = as_u32(v);
		if (env_f64("MAXVAR", &v))
			ar->max_var_cycles2 = v;
		if (env_f64("RATIO", &v))
			ar->ratio_threshold = v;
		if (env_f64("PMIN", &v))
			ar->min_success_rate = v;
		if (env_f64("RAPPORT", &v))
			ar->max_pos_var_ratio = v;
	}
	ge_baseline bl;
	if (ge_baseline_new(&bl, &cfg, base_pos) != GC_OK)
		memoire();

	ligne *lines = nullptr;
	size_t n_lines = 0;
	ambs ref = {0};
	bool has_ref = false;
	segment *segs = calloc(1, sizeof *segs);
	size_t n_segs = 1;
	if (!segs)
		memoire();
	size_t i = 0, k = 0, n_solved = 0;
	mh_buf t;
	mh_buf_init(&t, SIZE_MAX / 2);
	for (size_t ri = 0; ri < re.n; ri++) {
		const ge_epoch_obs *r = &re.v[ri];
		while (i < be.n && ge_epoch_diff(r->t, be.v[i].t) > 0.05)
			i++;
		if (i >= be.n)
			break;
		const ge_epoch_obs *b = &be.v[i];
		if (fabs(ge_epoch_diff(b->t, r->t)) > 0.05)
			continue;
		if (has_restart && k > 0 && k % restart == 0) {
			if (ge_baseline_reset(&bl) != GC_OK)
				memoire();
			segment *ns = realloc(segs, (n_segs + 1) * sizeof *segs);
			if (!ns)
				memoire();
			segs = ns;
			segs[n_segs++] = (segment){.start = k};
		}
		ge_ppp_solution s;
		ge_ppp_error perr;
		int pr = ge_baseline_process_pair(&bl, b, r, &nav, &s, &perr);
		if (pr != GC_OK && pr != GC_ERR_DOMAIN)
			memoire();
		ambs am = {0};
		if (show_amb)
			ambs_lire(&bl.ppp, &am);
		if (k == t_ref) {
			free(ref.v);
			ref.v = am.n ? malloc(am.n * sizeof *am.v) : nullptr;
			if (am.n && !ref.v)
				memoire();
			if (am.n)
				memcpy(ref.v, am.v, am.n * sizeof *am.v);
			ref.n = am.n;
			has_ref = true;
		}
		segment *seg = &segs[n_segs - 1];
		seg->epochs++;
		mh_buf_reset(&t);
		elev *el = nullptr;
		size_t n_el = 0;
		if (pr == GC_OK) {
			n_solved++;
			double dv[3] = {s.pos[0] - truth[0], s.pos[1] - truth[1], s.pos[2] - truth[2]}, e[3];
			ge_geodetic_to_enu(&geo, dv, e);
			double fl[3] = {NAN, NAN, NAN}, pp[3];
			if (ge_ppp_position(&bl.ppp, pp) == GC_OK) {
				double d2[3] = {pp[0] - truth[0], pp[1] - truth[1], pp[2] - truth[2]};
				ge_geodetic_to_enu(&geo, d2, fl);
			}
			double eh = hypot(e[0], e[1]), eu = fabs(e[2]);
			bool bad = s.fixed && (eh > 0.05 || eu > 0.10);
			if (s.fixed) {
				seg->fixed++;
				if (!seg->has_first) {
					seg->has_first = true;
					seg->first_fix = k - seg->start;
				}
				seg->worst_h = fmax(seg->worst_h, eh);
				seg->worst_u = fmax(seg->worst_u, eu);
				seg->worst_sigma_u = fmax(seg->worst_sigma_u, s.sigma_enu[2]);
				for (int a = 0; a < 3; a++)
					seg->sum_enu[a] += e[a];
			}
			seg->false_fixes += bad;
			double vfc, vfp;
			ge_ppp_variance_factors(&bl.ppp, &vfc, &vfp);
			ge_ar_summary arz = {0};
			const ge_ar_summary *ar = s.has_ar ? &s.ar : &arz;
			mh_buf_putf(&t, "%5zu %s %s E ", k, s.fixed ? "FIXE " : "float", bad ? "FAUX" : "    ");
			fx(&t, e[0] * 1e3, 8, 1, false);
			mh_buf_puts(&t, " N ");
			fx(&t, e[1] * 1e3, 8, 1, false);
			mh_buf_puts(&t, " U ");
			fx(&t, e[2] * 1e3, 8, 1, false);
			mh_buf_puts(&t, " mm σ ");
			fx(&t, s.sigma_enu[0] * 1e3, 6, 1, false);
			mh_buf_putc(&t, ' ');
			fx(&t, s.sigma_enu[1] * 1e3, 6, 1, false);
			mh_buf_putc(&t, ' ');
			fx(&t, s.sigma_enu[2] * 1e3, 6, 1, false);
			mh_buf_puts(&t, " | flottant ");
			fx(&t, fl[0] * 1e3, 8, 1, false);
			mh_buf_putc(&t, ' ');
			fx(&t, fl[1] * 1e3, 8, 1, false);
			mh_buf_putc(&t, ' ');
			fx(&t, fl[2] * 1e3, 8, 1, false);
			mh_buf_putf(&t, " | sats %2zu obs %3zu rej %2zu vf ", s.n_sat, s.n_obs, s.n_rejected);
			fx(&t, vfc, 0, 2, false);
			mh_buf_putc(&t, '/');
			fx(&t, vfp, 0, 2, false);
			mh_buf_putf(&t, " | cand %2zu fix %2zu P ", ar->n_candidates, ar->n_fixed);
			fx(&t, ar->success_rate, 0, 5, false);
			mh_buf_puts(&t, " ratio ");
			fx(&t, ar->ratio, 7, 1, false);
			mh_buf_puts(&t, " coh ");
			fx(&t, ar->consistency, 0, 2, false);
			mh_buf_puts(&t, " rés ");
			fx(&t, ar->max_resid_sigma, 0, 1, false);
			mh_buf_puts(&t, " var ");
			fx(&t, ar->pos_var_ratio, 0, 2, false);
			mh_buf_puts(&t, " excl [");
			for (size_t x = 0; x < ar->n_excluded; x++) {
				char sn[8], z[600];
				gc_sat_format(ar->excluded[x].sat, sn, sizeof sn);
				snprintf(z, sizeof z, "%s (%s)", sn, ar->excluded[x].why.s ? ar->excluded[x].why.s : "");
				if (x)
					mh_buf_puts(&t, ", ");
				quoted(&t, z);
			}
			mh_buf_puts(&t, "] ");
			if (s.has_ar && s.ar.has_refusal && s.ar.reason.s)
				mh_buf_puts(&t, s.ar.reason.s);
			el = s.n_sats ? calloc(s.n_sats, sizeof *el) : nullptr;
			if (s.n_sats && !el)
				memoire();
			for (size_t x = 0; x < s.n_sats; x++) {
				size_t y = 0;
				while (y < n_el && !meme_sat(el[y].sat, s.sats[x].sat))
					y++;
				el[y] = (elev){s.sats[x].sat, s.sats[x].el_deg};
				if (y == n_el)
					n_el++;
			}
			ge_ppp_solution_free(&s);
		} else {
			mh_buf_putf(&t, "%5zu erreur : %s", k, perr.msg);
		}
		if (mh_buf_failed(&t))
			memoire();
		if (k >= first && n_lines < n_show) {
			ligne *nl = realloc(lines, (n_lines + 1) * sizeof *lines);
			if (!nl)
				memoire();
			lines = nl;
			char *txt = malloc(t.len + 1);
			if (!txt)
				memoire();
			memcpy(txt, t.data ? t.data : "", t.len);
			txt[t.len] = 0;
			lines[n_lines++] = (ligne){.text = txt, .a = am, .el = el, .n_el = n_el};
		} else {
			free(am.v);
			free(el);
		}
		k++;
	}
	mh_buf o;
	mh_buf_init(&o, SIZE_MAX / 2);
	size_t tot_fixed = 0, tot_false = 0;
	for (size_t x = 0; x < n_segs; x++) {
		tot_fixed += segs[x].fixed;
		tot_false += segs[x].false_fixes;
	}
	ge_string codes = {0};
	if (ge_baseline_signal_codes(&bl, &codes) != GC_OK)
		memoire();
	mh_buf_putf(&o, "signaux : %s ; %zu paires, %zu résolues, %zu fixées, %zu fausses\n", codes.s ? codes.s : "", k,
		    n_solved, tot_fixed, tot_false);
	ge_string_free(&codes);
	{
		double n = (double)(tot_fixed > 1 ? tot_fixed : 1);
		double mean[3];
		for (int a = 0; a < 3; a++) {
			double sum = 0.0;
			for (size_t x = 0; x < n_segs; x++)
				sum += segs[x].sum_enu[a];
			mean[a] = sum / n * 1e3;
		}
		double wh = 0.0, wu = 0.0, ws = 0.0;
		for (size_t x = 0; x < n_segs; x++) {
			wh = fmax(wh, segs[x].worst_h);
			wu = fmax(wu, segs[x].worst_u);
			ws = fmax(ws, segs[x].worst_sigma_u);
		}
		mh_buf_puts(&o, "époques fixées : écart moyen E ");
		fx(&o, mean[0], 0, 1, false);
		mh_buf_puts(&o, " N ");
		fx(&o, mean[1], 0, 1, false);
		mh_buf_puts(&o, " U ");
		fx(&o, mean[2], 0, 1, false);
		mh_buf_puts(&o, " mm ; pire écart ");
		fx(&o, wh * 1e3, 0, 1, false);
		mh_buf_puts(&o, " mm en plan, ");
		fx(&o, wu * 1e3, 0, 1, false);
		mh_buf_puts(&o, " mm en hauteur ; pire σ haut ");
		fx(&o, ws * 1e3, 0, 1, false);
		mh_buf_puts(&o, " mm ; première fixation ");
		if (segs[0].has_first)
			mh_buf_putf(&o, "à %zu s\n", segs[0].first_fix);
		else
			mh_buf_puts(&o, "aucune\n");
	}
	if (has_restart) {
		size_t *ff = malloc(n_segs * sizeof *ff), nff = 0, sans = 0, avec_faux = 0;
		if (!ff)
			memoire();
		for (size_t x = 0; x < n_segs; x++) {
			const segment *sg = &segs[x];
			mh_buf_putf(&o, "tranche %5zu : %4zu époques, %4zu fixées, première fixation ", sg->start, sg->epochs,
				    sg->fixed);
			if (sg->has_first)
				mh_buf_putf(&o, "à %zu s", sg->first_fix);
			else
				mh_buf_puts(&o, "aucune");
			mh_buf_putf(&o, ", %zu fausses, pire écart fixé ", sg->false_fixes);
			fx(&o, sg->worst_h * 1e3, 0, 1, false);
			mh_buf_puts(&o, " mm en plan, ");
			fx(&o, sg->worst_u * 1e3, 0, 1, false);
			mh_buf_puts(&o, " mm en hauteur\n");
			if (sg->has_first)
				ff[nff++] = sg->first_fix;
			else
				sans++;
			if (sg->false_fixes > 0)
				avec_faux++;
		}
		qsort(ff, nff, sizeof *ff, par_usize);
		mh_buf_putf(&o,
			    "bilan : %zu tranches, %zu sans fixation, %zu avec fausse fixation ; première fixation "
			    "médiane ",
			    n_segs, sans, avec_faux);
		static const double P[2] = {0.5, 0.9};
		for (int pi = 0; pi < 2; pi++) {
			size_t at = as_usize(round(((double)nff - 1.0) * P[pi]));
			option_usize(&o, at < nff, at < nff ? ff[at] : 0);
			mh_buf_puts(&o, pi == 0 ? " s, 90 % " : " s, max ");
		}
		option_usize(&o, nff > 0, nff ? ff[nff - 1] : 0);
		mh_buf_puts(&o, " s\n");
		free(ff);
	}
	for (size_t li = 0; li < n_lines; li++) {
		const ligne *l = &lines[li];
		mh_buf_putf(&o, "%s\n", l->text);
		if (!(has_ref && show_amb))
			continue;
		/* groupes (constellation, bande) dans l'ordre (lettre, bande) */
		membre *g = l->a.n ? calloc(l->a.n, sizeof *g) : nullptr;
		bool *pris = l->a.n ? calloc(l->a.n, sizeof *pris) : nullptr;
		if (l->a.n && (!g || !pris))
			memoire();
		for (;;) {
			/* plus petite clé (lettre, bande) restante */
			size_t best = SIZE_MAX;
			for (size_t x = 0; x < l->a.n; x++) {
				const amb *ax = &l->a.v[x];
				const amb *rx = amb_chercher(&ref, ax->sat, ax->band);
				if (pris[x] || !rx || rx->arc != ax->arc)
					continue;
				if (best == SIZE_MAX)
					best = x;
				else {
					char lx = gc_sys_letter(ax->sat.sys), lb = gc_sys_letter(l->a.v[best].sat.sys);
					if (lx < lb || (lx == lb && ax->band < l->a.v[best].band))
						best = x;
				}
			}
			if (best == SIZE_MAX)
				break;
			gc_constellation ks = l->a.v[best].sat.sys;
			uint8_t kb = l->a.v[best].band;
			size_t ng = 0;
			for (size_t x = 0; x < l->a.n; x++) {
				const amb *ax = &l->a.v[x];
				const amb *rx = amb_chercher(&ref, ax->sat, ax->band);
				if (pris[x] || !rx || rx->arc != ax->arc || ax->sat.sys != ks || ax->band != kb)
					continue;
				pris[x] = true;
				double e = 0.0;
				for (size_t y = 0; y < l->n_el; y++)
					if (meme_sat(l->el[y].sat, ax->sat))
						e = l->el[y].el;
				g[ng] = (membre){.sat = ax->sat, .d = ax->v - rx->v, .var = ax->var, .el = e, .ordre = ng};
				ng++;
			}
			qsort(g, ng, sizeof *g, par_el);
			char pv_name[8];
			gc_sat_format(g[0].sat, pv_name, sizeof pv_name);
			double pv = g[0].d;
			mh_buf_putf(&o, "        %c%u pivot %s : ", gc_sys_letter(ks), (unsigned)kb, pv_name);
			for (size_t x = 1; x < ng; x++) {
				char sn[8];
				gc_sat_format(g[x].sat, sn, sizeof sn);
				double dd = g[x].d - pv;
				if (x > 1)
					mh_buf_puts(&o, " ; ");
				mh_buf_putf(&o, "%s ", sn);
				fx(&o, dd - round(dd), 0, 2, true);
				mh_buf_puts(&o, " (σ ");
				fx(&o, sqrt(g[x].var), 0, 2, false);
				mh_buf_putf(&o, ", entier %+lld)", (long long)as_i64(round(dd)));
			}
			mh_buf_putc(&o, '\n');
		}
		free(g);
		free(pris);
	}
	if (mh_buf_failed(&o))
		memoire();
	fwrite(o.data ? o.data : "", 1, o.len, stdout);
	mh_buf_free(&o);
	mh_buf_free(&t);
	for (size_t li = 0; li < n_lines; li++) {
		free(lines[li].text);
		free(lines[li].a.v);
		free(lines[li].el);
	}
	free(lines);
	free(ref.v);
	free(segs);
	ge_baseline_free(&bl);
	liberer();
	return fflush(stdout) ? 1 : 0;
}
