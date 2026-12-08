/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Diagnostic : parties fractionnaires des simples différences d'ambiguïtés (entre satellites,
 * par constellation et par bande) au fil d'un PPP sur fichiers RINEX. Port de
 * crates/gnss-engine/examples/diag_ar.rs (outil de diagnostic du banc, jamais livré).
 *
 *   diag_ar OBS NAV SP3 CLK BIA ATX [pas]
 *
 * Variables : SYS=G ou SYS=E, BANDS2=1, TOL, MAXVAR, MINARC, ANT="TYPE RADOME", NOPB=1, NOAR=1
 * (voir le Rust). Erreurs comme le `main` du Rust qui rend un Box<dyn Error> : « Error: » suivi de
 * l'erreur en Debug (texte entre guillemets, ParseIntError { kind: … }), code 1 ; pas nul : la
 * panique du Rust (reste d'une division par zéro), code 101.
 */
#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "buf.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_ar.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_ppp.h"
#include "gnss_engine/ge_products.h"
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

/* Ressources de main : en Rust, `?` et la panique rendent la main en libérant (drop) les
 * valeurs vivantes ; le C les libère de même avant de sortir. */
static struct {
	ge_rinex_obs *obs;
	ge_nav_store *nav;
	ge_sp3 *sp3;
	ge_clock_file *clk;
	ge_bias_file *bia;
	ge_antex *atx;
	ge_antenna_model *own;
	ge_ppp *ppp;
	mh_buf *o;
	ge_string *e;
} vivants;

static void liberer(void)
{
	if (vivants.o)
		mh_buf_free(vivants.o);
	if (vivants.ppp)
		ge_ppp_free(vivants.ppp);
	if (vivants.own)
		ge_antenna_model_free(vivants.own);
	if (vivants.atx)
		ge_antex_free(vivants.atx);
	if (vivants.bia)
		ge_bias_file_free(vivants.bia);
	if (vivants.clk)
		ge_clock_file_free(vivants.clk);
	if (vivants.sp3)
		ge_sp3_free(vivants.sp3);
	if (vivants.nav)
		ge_nav_store_free(vivants.nav);
	if (vivants.obs)
		ge_rinex_obs_free(vivants.obs);
	if (vivants.e)
		ge_string_free(vivants.e);
	memset(&vivants, 0, sizeof vivants);
}

/* `main` du Rust qui rend Err(e) : « Error: {e:?} », code 1. */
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

/* std::env::var : absente ou pas de l'Unicode valide = Err. */
static const char *env_var(const char *k)
{
	const char *v = getenv(k);
	if (!v || !mh_utf8_valid(v, strlen(v)))
		return nullptr;
	return v;
}

/* env_f64 : réglage numérique facultatif ; 1 si présent (*out), 0 sinon. */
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

/* <usize as FromStr> : erreur en Debug (ParseIntError { kind: … }). */
static size_t parse_usize(const char *s)
{
	size_t n = strlen(s), i = 0;
	const char *kind = nullptr;
	if (n == 0)
		kind = "Empty";
	else if (s[0] == '+' || s[0] == '-') {
		if (n == 1)
			kind = "InvalidDigit";
		else if (s[0] == '-')
			kind = "InvalidDigit";
		i = 1;
	}
	uint64_t v = 0;
	for (; !kind && i < n; i++) {
		if (s[i] < '0' || s[i] > '9') {
			kind = "InvalidDigit";
			break;
		}
		if (v > (UINT64_MAX - (uint64_t)(s[i] - '0')) / 10) {
			kind = "PosOverflow";
			break;
		}
		v = v * 10 + (uint64_t)(s[i] - '0');
	}
	if (kind) {
		fprintf(stderr, "Error: ParseIntError { kind: %s }\n", kind);
		exit(1);
	}
	return (size_t)v;
}

/* rd(p) : fichier en UTF-8 « lossy » ; erreur « p : io ». */
static void rd(const char *p, mh_buf *t)
{
	char e[600];
	mh_buf_init(t, SIZE_MAX / 2);
	if (mh_cli_read_lossy(p, t, e, sizeof e) != 0) {
		char m[1200];
		snprintf(m, sizeof m, "%s : %s", p, e);
		mh_buf_free(t);
		erreur_texte(m);
	}
}

static const char *sys_debug(gc_constellation s)
{
	static const char *const N[] = {"Gps", "Glonass", "Galileo", "Sbas", "Qzss", "Beidou", "Navic"};
	return s >= 0 && s <= GC_NAVIC ? N[s] : "?";
}

[[noreturn]] static void memoire(void)
{
	fprintf(stderr, "memory allocation failed\n");
	exit(1);
}

typedef struct {
	char sys[16];
	uint8_t band;
	char sat[8];
	double v, el;
	bool ok;
	size_t ordre;
} membre;

/* BTreeMap<(String, u8), Vec<…>> : clé (nom Debug, bande), puis ordre d'insertion. */
static int par_cle(const void *a, const void *b)
{
	const membre *x = a, *y = b;
	int c = strcmp(x->sys, y->sys);
	if (c)
		return c;
	if (x->band != y->band)
		return x->band < y->band ? -1 : 1;
	return x->ordre < y->ordre ? -1 : x->ordre > y->ordre;
}

/* sort_by(|x, y| y.el.total_cmp(&x.el)) : tri stable, élévation décroissante. */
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

/* `v as u32` : saturé, NaN à 0. */
static uint32_t as_u32(double v)
{
	if (!(v > 0.0))
		return 0;
	if (v >= 4294967295.0)
		return UINT32_MAX;
	return (uint32_t)v;
}

/* format!("{:.P}") et format!("{:+.P}") (comme mh_fmt_fixed de src/ppp.c). */
static void fmt_fixed(mh_buf *o, double v, int prec, bool plus)
{
	if (isnan(v))
		mh_buf_puts(o, "NaN");
	else if (isinf(v))
		mh_buf_puts(o, v > 0 ? (plus ? "+inf" : "inf") : "-inf");
	else
		mh_buf_putf(o, plus ? "%+.*f" : "%.*f", prec, v);
}

static void fixe(mh_buf *o, double v, int p) { fmt_fixed(o, v, p, false); }

int main(int argc, char **argv)
{
	if (argc < 7)
		erreur_texte("usage : diag_ar OBS NAV SP3 CLK BIA ATX [pas]");
	size_t step = argc > 7 ? parse_usize(argv[7]) : 30;
	mh_buf t;
	ge_string e = {0};
	ge_rinex_obs obs = {0};
	vivants.e = &e;
	vivants.obs = &obs;
	rd(argv[1], &t);
	int r = ge_parse_rinex_obs(t.data ? t.data : "", t.len, &obs, &e);
	mh_buf_free(&t);
	if (r != GC_OK) {
		if (r != GC_ERR_DOMAIN)
			memoire();
		erreur_texte(e.s ? e.s : "");
	}
	ge_nav_store nav;
	ge_nav_store_new(&nav);
	vivants.nav = &nav;
	rd(argv[2], &t);
	size_t added = 0;
	r = ge_parse_rinex_nav(t.data ? t.data : "", t.len, &nav, &added, &e);
	mh_buf_free(&t);
	if (r != GC_OK) {
		if (r != GC_ERR_DOMAIN)
			memoire();
		erreur_texte(e.s ? e.s : "");
	}
	ge_sp3 sp3 = {0};
	vivants.sp3 = &sp3;
	rd(argv[3], &t);
	r = ge_parse_sp3(t.data ? t.data : "", t.len, &sp3, &e);
	mh_buf_free(&t);
	if (r != GC_OK) {
		if (r != GC_ERR_DOMAIN)
			memoire();
		erreur_texte(e.s ? e.s : "");
	}
	ge_clock_file clk = {0};
	vivants.clk = &clk;
	rd(argv[4], &t);
	r = ge_parse_clk(t.data ? t.data : "", t.len, &clk);
	mh_buf_free(&t);
	if (r != GC_OK)
		memoire();
	ge_bias_file bia = {0};
	vivants.bia = &bia;
	rd(argv[5], &t);
	r = ge_parse_bia(t.data ? t.data : "", t.len, &bia);
	mh_buf_free(&t);
	if (r != GC_OK)
		memoire();
	ge_antex atx = {0};
	vivants.atx = &atx;
	rd(argv[6], &t);
	r = ge_parse_antex(t.data ? t.data : "", t.len, &atx);
	mh_buf_free(&t);
	if (r != GC_OK)
		memoire();
	ge_precise_provider pp = {.sp3 = &sp3, .clk = &clk, .bia = &bia, .antex = &atx, .nav = &nav, .n_points = 10};
	ge_sat_provider prov = ge_precise_provider_as(&pp);

	ge_ppp_config cfg;
	ge_ppp_config_default(&cfg);
	const char *sys = env_var("SYS");
	if (sys && !strcmp(sys, "G")) {
		cfg.systems[0] = GC_GPS;
		cfg.n_systems = 1;
	} else if (sys && !strcmp(sys, "E")) {
		cfg.systems[0] = GC_GALILEO;
		cfg.n_systems = 1;
	} else {
		cfg.systems[0] = GC_GPS;
		cfg.systems[1] = GC_GALILEO;
		cfg.n_systems = 2;
	}
	cfg.elevation_mask_deg = 15.0;
	ge_antenna_model own = {0};
	const char *ant = env_var("ANT");
	if (ant) {
		cfg.rcv_antenna = ge_antex_receiver(&atx, ant, strlen(ant), "", 0);
	} else {
		r = ge_receiver_antenna(&atx, &obs.header, &own);
		if (r == GC_OK) {
			vivants.own = &own;
			cfg.rcv_antenna = &own;
		} else if (r == GC_NONE) {
			cfg.rcv_antenna = nullptr;
		} else {
			memoire();
		}
	}
	cfg.use_code_bias = true;
	cfg.use_phase_bias = env_var("NOPB") == nullptr;
	if (env_var("NOAR")) {
		cfg.has_ar = false;
	} else {
		ge_ar_config ar;
		ge_ar_config_default(&ar);
		double v;
		if (env_f64("TOL", &v))
			ar.consistency_tolerance_cycles = v;
		if (env_f64("MAXVAR", &v))
			ar.max_var_cycles2 = v;
		if (env_f64("MINARC", &v))
			ar.min_arc_epochs = as_u32(v);
		cfg.has_ar = true;
		cfg.ar = ar;
	}
	if (env_var("BANDS2")) {
		cfg.bands[0] = (ge_sys_bands){.sys = GC_GPS, .bands = {1, 2}, .n = 2};
		cfg.bands[1] = (ge_sys_bands){.sys = GC_GALILEO, .bands = {1, 5}, .n = 2};
		cfg.n_bands = 2;
	}
	ge_ppp ppp;
	if (ge_ppp_new(&ppp, &cfg) != GC_OK)
		memoire();
	vivants.ppp = &ppp;
	mh_buf o;
	mh_buf_init(&o, SIZE_MAX / 2);
	vivants.o = &o;
	for (size_t k = 0; k < obs.n_epochs; k++) {
		ge_ppp_solution s;
		ge_ppp_error perr;
		r = ge_ppp_process(&ppp, &obs.epochs[k], &prov, &s, &perr);
		if (r != GC_OK && r != GC_ERR_DOMAIN)
			memoire();
		if (step == 0) {
			fprintf(stderr,
				"\nthread 'main' (%ld) panicked at crates/gnss-engine/examples/diag_ar.rs:97:12:\n"
				"attempt to calculate the remainder with a divisor of zero\n"
				"note: run with `RUST_BACKTRACE=1` environment variable to display a backtrace\n",
				(long)getpid());
			fflush(stdout);
			if (r == GC_OK)
				ge_ppp_solution_free(&s);
			liberer();
			_exit(101);
		}
		if (k % step != step - 1) {
			if (r == GC_OK)
				ge_ppp_solution_free(&s);
			continue;
		}
		if (r != GC_OK) {
			printf("époque %zu : erreur\n", k);
			continue;
		}
		ge_amb_info *infos = nullptr;
		size_t ni = 0, na = 0;
		ge_ppp_ambiguity *ambs = nullptr;
		if (ge_ppp_amb_infos(&ppp, &infos, &ni) != GC_OK || ge_ppp_ambiguities(&ppp, &ambs, &na) != GC_OK)
			memoire();
		membre *g = ni ? calloc(ni, sizeof *g) : nullptr;
		if (ni && !g)
			memoire();
		size_t ng = 0;
		for (size_t i = 0; i < ni; i++) {
			const ge_ppp_ambiguity *x = nullptr;
			for (size_t j = 0; j < na; j++)
				if (ambs[j].idx == infos[i].idx) {
					x = &ambs[j];
					break;
				}
			if (!x)
				continue;
			membre *m = &g[ng];
			snprintf(m->sys, sizeof m->sys, "%s", sys_debug(infos[i].sat.sys));
			m->band = infos[i].band;
			gc_sat_format(infos[i].sat, m->sat, sizeof m->sat);
			m->v = x->value;
			m->el = infos[i].el_deg;
			m->ok = infos[i].bias_ok;
			m->ordre = ng++;
		}
		free(infos);
		free(ambs);
		mh_buf_reset(&o);
		mh_buf_putf(&o, "--- époque %zu fixed=%s ratio=", k, s.fixed ? "true" : "false");
		fixe(&o, s.ratio, 2);
		mh_buf_putf(&o, " n_sat=%zu pos=", s.n_sat);
		fixe(&o, s.pos[0], 4);
		mh_buf_putc(&o, ',');
		fixe(&o, s.pos[1], 4);
		mh_buf_putc(&o, ',');
		fixe(&o, s.pos[2], 4);
		mh_buf_putc(&o, '\n');
		static const gc_constellation DEUX[2] = {GC_GPS, GC_GALILEO};
		for (int q = 0; q < 2; q++) {
			double sum = 0.0;
			size_t n = 0;
			for (size_t i = 0; i < s.n_sats; i++) {
				const ge_sat_solution *x = &s.sats[i];
				if (x->sat.sys != DEUX[q] || x->rejected)
					continue;
				for (size_t j = 0; j < x->n_residuals; j++)
					if (x->residuals[j].has_phase) {
						sum += x->residuals[j].phase * x->residuals[j].phase;
						n++;
					}
			}
			if (n) {
				double rms = sqrt(sum / (double)n);
				mh_buf_putf(&o, "résidus phase %s : rms ", sys_debug(DEUX[q]));
				fixe(&o, rms * 1000.0, 1);
				mh_buf_putf(&o, " mm sur %zu\n", n);
			}
		}
		if (s.has_ar) {
			const ge_ar_summary *a = &s.ar;
			mh_buf_putf(&o, "AR cand=%zu fix=%zu sr=", a->n_candidates, a->n_fixed);
			fixe(&o, a->success_rate, 3);
			mh_buf_puts(&o, " cons=");
			fixe(&o, a->consistency, 2);
			mh_buf_puts(&o, " excl=[");
			for (size_t i = 0; i < a->n_excluded; i++) {
				char sn[8], z[600];
				gc_sat_format(a->excluded[i].sat, sn, sizeof sn);
				snprintf(z, sizeof z, "%s %s", sn, a->excluded[i].why.s ? a->excluded[i].why.s : "");
				if (i)
					mh_buf_puts(&o, ", ");
				quoted(&o, z);
			}
			mh_buf_puts(&o, "] raison=");
			if (a->has_refusal) {
				mh_buf_puts(&o, "Some(");
				quoted(&o, a->reason.s ? a->reason.s : "");
				mh_buf_putc(&o, ')');
			} else {
				mh_buf_puts(&o, "None");
			}
			mh_buf_putc(&o, '\n');
		}
		if (ng) {
			qsort(g, ng, sizeof *g, par_cle);
			for (size_t a = 0; a < ng;) {
				size_t b = a;
				while (b < ng && !strcmp(g[b].sys, g[a].sys) && g[b].band == g[a].band)
					b++;
				qsort(g + a, b - a, sizeof *g, par_el);
				mh_buf_putf(&o, "%s B%u réf %s : ", g[a].sys, (unsigned)g[a].band, g[a].sat);
				double rv = g[a].v;
				for (size_t i = a + 1; i < b; i++) {
					double d = g[i].v - rv;
					double f = d - round(d);
					if (i > a + 1)
						mh_buf_putc(&o, ' ');
					mh_buf_putf(&o, "%s%s", g[i].sat, g[i].ok ? "" : "*");
					fmt_fixed(&o, f, 2, true);
					mh_buf_putc(&o, '@');
					fixe(&o, g[i].el, 0);
				}
				mh_buf_putc(&o, '\n');
				a = b;
			}
		}
		free(g);
		ge_ppp_solution_free(&s);
		if (mh_buf_failed(&o))
			memoire();
		fwrite(o.data ? o.data : "", 1, o.len, stdout);
	}
	liberer();
	return fflush(stdout) ? 1 : 0;
}
