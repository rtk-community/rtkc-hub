/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * mh-service-cli : ginan::sync du hub C sur une base PostgreSQL, pour la comparaison avec l'oracle
 * Rust (oracle-gnss, commande ginan_sync ; tools/compare_ginan_sync.py).
 *
 *   mh-service-cli oracle   une commande par ligne sur l'entrée standard :
 *     ginan_sync JSON      JSON (hexadécimal) : {url, dir, caster, atx, now, managed, ref_frame},
 *                          comme l'oracle ; réponse « ok RAPPORT » (serde_json du Report, en
 *                          hexadécimal) ou « err TEXTE » (hexadécimal).
 *     rtk_pair, rtk_message, rtk_db, hybrid JSON
 *                          rtk.rs et hybrid.rs, mêmes paramètres et mêmes réponses que l'oracle
 *                          (tools/compare_rtk.py) ; l'heure (now_ms) est donnée par la commande.
 *     ppp_calc, ppp_edge, ppp_mean, ppp_db JSON
 *                          ppp.rs (calculs, fil de l'eau, moyenne, accès à la base), mêmes
 *                          paramètres et mêmes réponses que l'oracle (tools/compare_ppp.py).
 *     ssr_calc, ssr_db, ssr_debut, ssr_phase JSON, ssr_fin -
 *                          ssr.rs et le service gnss-ssr (tools/mh_ssr_cli.c ; tools/compare_ssr.py).
 *     live_debut, live_phase JSON, live_fin -
 *                          le service gnss-ppp live et la boucle du levé en base, pas à pas à
 *                          horloge figée (tools/mh_live_cli.c ; tools/compare_gnss_ppp_live.py).
 */
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "ginan_db.h"
#include "ppp_db.h"
#include "rtk_db.h"
#include "hybrid.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_products.h"
#include "http.h"
#include "log.h"
#include "mh_live_cli.h"
#include "mh_ssr_cli.h"

#include "mh_common.h"

static void put_hz(const char *s, size_t n)
{
	if (!n)
		putchar('-');
	for (size_t i = 0; i < n; i++)
		printf("%02x", (unsigned char)s[i]);
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

/* Paramètre JSON (texte UTF-8 en hexadécimal ; « - » : vide) ; nullptr s'il ne se lit pas. */
static json_t *json_arg(const char *h)
{
	if (!strcmp(h, "-"))
		return nullptr;
	size_t n = strlen(h);
	if (n % 2)
		return nullptr;
	char *t = malloc(n / 2 + 1);
	if (!t)
		return nullptr;
	for (size_t i = 0; i < n / 2; i++) {
		int a = hexval(h[2 * i]), b = hexval(h[2 * i + 1]);
		if (a < 0 || b < 0) {
			free(t);
			return nullptr;
		}
		t[i] = (char)(a * 16 + b);
	}
	json_t *j = mh_utf8_valid(t, n / 2) ? json_loadb(t, n / 2, JSON_DECODE_ANY, nullptr) : nullptr;
	free(t);
	return j;
}

static bool jstr(const json_t *o, const char *k, bool nullable, const char **out)
{
	json_t *v = json_object_get(o, k);
	*out = nullptr;
	if (nullable && (!v || json_is_null(v)))
		return true;
	if (!json_is_string(v) || strlen(json_string_value(v)) != json_string_length(v))
		return false;
	*out = json_string_value(v);
	return true;
}

static bool atx_of(const json_t *v, ge_antex *atx, bool *has)
{
	*has = false;
	if (!v || json_is_null(v))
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

static bool now_of(const json_t *j, double *now)
{
	json_t *v = json_object_get(j, "now");
	if (!json_is_string(v))
		return false;
	char *end;
	errno = 0;
	unsigned long long b = strtoull(json_string_value(v), &end, 16);
	if (errno || *end || end == json_string_value(v))
		return false;
	uint64_t u = b;
	memcpy(now, &u, sizeof *now);
	return true;
}

static void cmd_sync(const char *arg)
{
	json_t *j = json_arg(arg);
	const char *url, *dir, *caster, *rf;
	json_t *m = j ? json_object_get(j, "managed") : nullptr;
	double now;
	if (!j || !jstr(j, "url", false, &url) || !jstr(j, "dir", true, &dir) || !jstr(j, "caster", false, &caster) ||
	    !jstr(j, "ref_frame", true, &rf) || !json_is_boolean(m) || !now_of(j, &now)) {
		printf("skip");
		json_decref(j);
		return;
	}
	if (rf)
		setenv("REF_FRAME", rf, 1);
	else
		unsetenv("REF_FRAME");
	ge_antex atx = {0};
	bool has_atx;
	if (!atx_of(json_object_get(j, "atx"), &atx, &has_atx)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_db *db = mh_db_connect_single(url);
	if (!db) {
		printf("err ");
		put_hz("connexion", 9);
	} else {
		mh_ginan_report r;
		mh_buf err, out;
		mh_buf_init(&err, 0);
		mh_buf_init(&out, 0);
		if (mh_ginan_sync(db, dir, caster, has_atx ? &atx : nullptr, now, json_is_true(m), &r, &err) == 0) {
			mh_ginan_report_json(&r, &out);
			if (mh_buf_failed(&out)) {
				printf("err ");
				put_hz("mémoire", strlen("mémoire"));
			} else {
				printf("ok ");
				put_hz(out.data ? out.data : "", out.len);
			}
			mh_ginan_report_free(&r);
		} else {
			printf("err ");
			put_hz(err.data ? err.data : "", err.len);
		}
		mh_buf_free(&err);
		mh_buf_free(&out);
		mh_db_close_single(db);
	}
	if (has_atx)
		ge_antex_free(&atx);
	json_decref(j);
}

/* ---- ppp ---- */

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

static void put_bits3(const double p[3])
{
	put_bits(p[0]);
	putchar(' ');
	put_bits(p[1]);
	putchar(' ');
	put_bits(p[2]);
}

/* Réel par ses 64 bits (texte hexadécimal). */
static bool jbits(const json_t *v, double *x)
{
	if (!json_is_string(v))
		return false;
	char *end;
	errno = 0;
	unsigned long long b = strtoull(json_string_value(v), &end, 16);
	if (errno || *end || end == json_string_value(v))
		return false;
	uint64_t u = b;
	memcpy(x, &u, sizeof *x);
	return true;
}

static bool jv3(const json_t *v, double out[3])
{
	if (!json_is_array(v) || json_array_size(v) < 3)
		return false;
	for (size_t k = 0; k < 3; k++)
		if (!jbits(json_array_get(v, k), &out[k]))
			return false;
	return true;
}

static bool ju64(const json_t *o, const char *k, uint64_t *out)
{
	json_t *v = json_object_get(o, k);
	if (!json_is_integer(v) || json_integer_value(v) < 0)
		return false;
	*out = (uint64_t)json_integer_value(v);
	return true;
}

/* Nombre JSON (entier ou réel) en f64, comme serde_json. */
static bool jnum(const json_t *o, const char *k, double *out)
{
	json_t *v = json_object_get(o, k);
	if (!json_is_number(v))
		return false;
	*out = json_number_value(v);
	return true;
}

static bool sys_of(const char *s, gc_constellation *out)
{
	static const char *const n[] = {"gps", "glonass", "galileo", "sbas", "qzss", "beidou", "navic"};
	for (int i = 0; i < 7; i++)
		if (!strcmp(s, n[i])) {
			*out = (gc_constellation)i;
			return true;
		}
	return false;
}

static bool sat_of(const json_t *v, gc_sat *out)
{
	const char *sy;
	uint64_t prn;
	if (!json_is_object(v) || !jstr(v, "sys", false, &sy) || !sys_of(sy, &out->sys) || !ju64(v, "prn", &prn) ||
	    prn > 255)
		return false;
	out->prn = (uint8_t)prn;
	return true;
}

static bool gstr(const char *s, ge_string *out)
{
	size_t n = strlen(s);
	out->len = n;
	out->s = nullptr;
	if (!n)
		return true;
	out->s = strdup(s);
	return out->s != nullptr;
}

static bool refusal_of(const json_t *v, ge_ar_refusal *r)
{
	static const char *const kinds[] = {"no_phase_bias",	  "too_few_candidates", "numerical",
					    "search_incomplete",  "single_candidate",	"success_rate",
					    "ratio",		  "inconsistent",	"residual",
					    "position_not_fixed", "position_imprecise", "hold_released"};
	const char *k;
	if (!jstr(v, "kind", false, &k))
		return false;
	int i = 0;
	while (i < 12 && strcmp(kinds[i], k))
		i++;
	if (i == 12)
		return false;
	*r = (ge_ar_refusal){.kind = (ge_ar_refusal_kind)i};
	uint64_t a = 0, b = 0;
	switch (r->kind) {
	case GE_AR_TOO_FEW_CANDIDATES:
		if (!ju64(v, "n", &a) || !ju64(v, "min", &b))
			return false;
		r->n = a;
		r->min_n = b;
		return true;
	case GE_AR_SUCCESS_RATE:
		if (!jnum(v, "p", &r->p) || !jnum(v, "min", &r->min) || !ju64(v, "n", &a))
			return false;
		r->n = a;
		return true;
	case GE_AR_RATIO:
		return jnum(v, "ratio", &r->ratio) && jnum(v, "threshold", &r->threshold);
	case GE_AR_INCONSISTENT: {
		if (!jnum(v, "distance", &r->ratio) || !jnum(v, "threshold", &r->threshold) || !ju64(v, "n", &a))
			return false;
		r->n = a;
		json_t *s = json_object_get(v, "sat");
		if (!s || json_is_null(s))
			return true;
		r->has_sat = true;
		return sat_of(s, &r->sat);
	}
	case GE_AR_RESIDUAL:
		if (!sat_of(json_object_get(v, "sat"), &r->sat) || !ju64(v, "band", &a) || a > 255 ||
		    !jnum(v, "sigma", &r->sigma))
			return false;
		r->has_sat = true;
		r->band = (uint8_t)a;
		return true;
	case GE_AR_POSITION_NOT_FIXED:
		if (!jnum(v, "ratio", &r->ratio) || !jnum(v, "max", &r->min) || !ju64(v, "n_fixed", &a) ||
		    !ju64(v, "n", &b))
			return false;
		r->n_fixed = a;
		r->n = b;
		return true;
	case GE_AR_POSITION_IMPRECISE:
		if (!jnum(v, "sigma_h_m", &r->sigma_h_m) || !jnum(v, "sigma_u_m", &r->sigma_u_m) ||
		    !jnum(v, "max_h_m", &r->max_h_m) || !jnum(v, "max_u_m", &r->max_u_m) || !ju64(v, "n_fixed", &a) ||
		    !ju64(v, "n", &b))
			return false;
		r->n_fixed = a;
		r->n = b;
		return true;
	case GE_AR_HOLD_RELEASED: {
		const char *d;
		if (!sat_of(json_object_get(v, "sat"), &r->sat) || !ju64(v, "band", &a) || a > 255 ||
		    !jstr(v, "detail", false, &d) || strlen(d) >= sizeof r->detail)
			return false;
		r->has_sat = true;
		r->band = (uint8_t)a;
		memcpy(r->detail, d, strlen(d) + 1);
		return true;
	}
	default:
		return true;
	}
}

static bool ar_of(const json_t *v, ge_ar_summary *a)
{
	uint64_t x;
	json_t *f = json_object_get(v, "fixed");
	if (!json_is_boolean(f))
		return false;
	a->fixed = json_is_true(f);
	if (!jnum(v, "ratio", &a->ratio) || !jnum(v, "success_rate", &a->success_rate) ||
	    !jnum(v, "max_resid_sigma", &a->max_resid_sigma) || !jnum(v, "consistency", &a->consistency) ||
	    !jnum(v, "pos_var_ratio", &a->pos_var_ratio))
		return false;
	if (!ju64(v, "n_candidates", &x))
		return false;
	a->n_candidates = x;
	if (!ju64(v, "n_fixed", &x))
		return false;
	a->n_fixed = x;
	if (!ju64(v, "n_held", &x))
		return false;
	a->n_held = x;
	json_t *ex = json_object_get(v, "excluded");
	size_t ne = json_array_size(ex);
	if (ne) {
		a->excluded = calloc(ne, sizeof *a->excluded);
		if (!a->excluded)
			return false;
	}
	for (size_t i = 0; i < ne; i++) {
		json_t *e = json_array_get(ex, i);
		const char *why = json_string_value(json_array_get(e, 1));
		if (!why || !sat_of(json_array_get(e, 0), &a->excluded[i].sat) || !gstr(why, &a->excluded[i].why))
			return false;
		a->n_excluded = i + 1;
	}
	json_t *rf = json_object_get(v, "refusal");
	if (rf && !json_is_null(rf)) {
		const char *reason;
		if (!refusal_of(rf, &a->refusal) || !jstr(v, "reason", false, &reason) || !gstr(reason, &a->reason))
			return false;
		a->has_refusal = true;
	}
	return true;
}

static bool sol_of(const json_t *v, ge_ppp_solution *s)
{
	double t;
	uint64_t n;
	*s = (ge_ppp_solution){0};
	json_t *fx = json_object_get(v, "fixed");
	if (!jbits(json_object_get(v, "t"), &t) || !jv3(json_object_get(v, "pos"), s->pos) ||
	    !jv3(json_object_get(v, "sigma"), s->sigma_enu) || !jbits(json_object_get(v, "ztd_wet"), &s->ztd_wet) ||
	    !jbits(json_object_get(v, "rms_code"), &s->rms_code) ||
	    !jbits(json_object_get(v, "rms_phase"), &s->rms_phase) || !jbits(json_object_get(v, "ratio"), &s->ratio) ||
	    !json_is_boolean(fx))
		return false;
	s->t = ge_epoch_from_unix_utc(t, nullptr);
	s->fixed = json_is_true(fx);
	if (!ju64(v, "n_sat", &n))
		return false;
	s->n_sat = n;
	if (!ju64(v, "n_obs", &n))
		return false;
	s->n_obs = n;
	if (!ju64(v, "n_rejected", &n))
		return false;
	s->n_rejected = n;
	if (!ju64(v, "epochs", &s->epochs))
		return false;
	json_t *ar = json_object_get(v, "ar");
	if (!json_is_null(ar)) {
		s->has_ar = true;
		if (!ar_of(ar, &s->ar))
			return false;
	}
	return true;
}

static bool feed_of(const json_t *v, mh_ppp_feed *f)
{
	return ju64(v, "frames", &f->frames) && ju64(v, "ephemerides", &f->ephemerides) && ju64(v, "msm", &f->msm) &&
	       ju64(v, "epochs", &f->epochs) && ju64(v, "processed", &f->processed) && ju64(v, "errors", &f->errors) &&
	       jstr(v, "last_error", true, &f->last_error) && ju64(v, "ssr_sats", &f->ssr_sats) &&
	       ju64(v, "ssr_messages", &f->ssr_messages) && jstr(v, "provider", false, &f->provider) &&
	       jstr(v, "antenna_model", true, &f->antenna_model) && jstr(v, "point", true, &f->point) &&
	       ju64(v, "late", &f->late) && jbits(json_object_get(v, "lag_s"), &f->lag_s);
}

static bool atmo_of(const json_t *v, ge_station_atmo *a)
{
	const char *st;
	double t;
	*a = (ge_station_atmo){0};
	if (!jstr(v, "station", false, &st) || !gstr(st, &a->station) || !jbits(json_object_get(v, "lat"), &a->pos.lat) ||
	    !jbits(json_object_get(v, "lon"), &a->pos.lon) || !jbits(json_object_get(v, "h"), &a->pos.h) ||
	    !jbits(json_object_get(v, "t"), &t) || !jbits(json_object_get(v, "zhd"), &a->zhd) ||
	    !jbits(json_object_get(v, "zwd"), &a->zwd) || !jbits(json_object_get(v, "zwd_sigma"), &a->zwd_sigma))
		return false;
	a->t = ge_epoch_from_unix_utc(t, nullptr);
	json_t *sl = json_object_get(v, "slants");
	size_t n = json_array_size(sl);
	if (n && !(a->slants = calloc(n, sizeof *a->slants)))
		return false;
	for (size_t i = 0; i < n; i++) {
		json_t *e = json_array_get(sl, i);
		ge_slant_iono *x = &a->slants[i];
		if (!sat_of(json_object_get(e, "sat"), &x->sat) || !jnum(e, "az", &x->az) || !jnum(e, "el", &x->el) ||
		    !jnum(e, "lat_pp", &x->lat_pp) || !jnum(e, "lon_pp", &x->lon_pp) || !jnum(e, "mf", &x->mf) ||
		    !jnum(e, "stec_tecu", &x->stec_tecu) || !jnum(e, "sigma_tecu", &x->sigma_tecu))
			return false;
		a->n_slants = i + 1;
	}
	return true;
}

static bool set_ref_frame(const json_t *j, const char *k)
{
	const char *rf;
	if (!jstr(j, k, true, &rf))
		return false;
	if (rf)
		setenv("REF_FRAME", rf, 1);
	else
		unsetenv("REF_FRAME");
	return true;
}

static void cmd_ppp_calc(const char *arg)
{
	json_t *j = json_arg(arg);
	const char *stored, *announced, *antenna, *serial, *from, *to;
	double pos[3], d[3], ref[3], declared[3], height = 0;
	json_t *hv = j ? json_object_get(j, "height") : nullptr;
	bool has_h = hv && !json_is_null(hv);
	ge_ppp_solution sol = {0};
	ge_antex atx = {0};
	bool has_atx = false;
	if (!j || !set_ref_frame(j, "env") || !jstr(j, "ref_point", true, &stored) ||
	    !jstr(j, "announced", true, &announced) || !atx_of(json_object_get(j, "atx"), &atx, &has_atx) ||
	    !jstr(j, "antenna", true, &antenna) || !jstr(j, "serial", true, &serial) || (has_h && !jbits(hv, &height)) ||
	    !jv3(json_object_get(j, "pos"), pos) || !jv3(json_object_get(j, "d"), d) ||
	    !jv3(json_object_get(j, "ref"), ref) || !jv3(json_object_get(j, "declared"), declared) ||
	    !jstr(j, "from", true, &from) || !jstr(j, "to", true, &to) || !sol_of(json_object_get(j, "sol"), &sol)) {
		printf("skip");
		goto out;
	}
	if (!antenna)
		antenna = "";
	if (!serial)
		serial = "";
	const ge_antenna_model *model =
		has_atx ? ge_antex_receiver(&atx, antenna, strlen(antenna), serial, strlen(serial)) : nullptr;
	mh_ref_point rp = mh_ppp_ref_point_of(stored, announced);
	ge_ref_frame ff = mh_ppp_frame(from), ft = mh_ppp_frame(to);
	double changed[3], itrf[3], dd[3], sh[3], off[3];
	mh_ppp_change_frame(pos, ff, ft, sol.t, changed);
	memcpy(itrf, sol.pos, sizeof itrf);
	bool solid = mh_ppp_solid_fix(&sol);
	const char *status = mh_ppp_status_of(&sol);
	mh_ppp_to_frame(&sol, ft);
	const char *mism = mh_ppp_frame_mismatch(declared, sol.pos, ft, itrf, sol.t);
	printf("ok %s ", mh_ref_point_name(rp));
	const char *lab = mh_ref_point_label(rp);
	put_hz(lab, strlen(lab));
	printf(" %d ", mh_ppp_is_null_antenna(announced) ? 1 : 0);
	if (mh_ppp_arp_to_point_enu(rp, model, has_h, height, dd))
		put_bits3(dd);
	else
		putchar('~');
	putchar(' ');
	mh_ppp_shift_enu(pos, d, sh);
	put_bits3(sh);
	putchar(' ');
	put_bits3(changed);
	printf(" %s ", ge_ref_frame_name(ft));
	put_bits3(sol.pos);
	printf(" %s %d %s ", mism ? mism : "~", solid ? 1 : 0, status);
	mh_ppp_offset_enu(pos, ref, off);
	put_bits3(off);
out:
	ge_ppp_solution_free(&sol);
	if (has_atx)
		ge_antex_free(&atx);
	json_decref(j);
}

static void cmd_ppp_edge(const char *arg)
{
	json_t *j = json_arg(arg);
	if (!json_is_array(j)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_live_edge e = {0};
	mh_buf o;
	mh_buf_init(&o, 0);
	bool ok = true;
	for (size_t i = 0; i < json_array_size(j); i++) {
		double a, b;
		json_t *x = json_array_get(j, i);
		if (!jbits(json_array_get(x, 0), &a) || !jbits(json_array_get(x, 1), &b)) {
			ok = false;
			break;
		}
		bool late = mh_live_edge_late(&e, a, b);
		if (i)
			mh_buf_putc(&o, ',');
		if (isnan(e.lag_s)) {
			mh_buf_putf(&o, "%d:nan", late ? 1 : 0);
		} else {
			uint64_t u;
			memcpy(&u, &e.lag_s, sizeof u);
			mh_buf_putf(&o, "%d:%016" PRIx64, late ? 1 : 0, u);
		}
	}
	if (!ok || mh_buf_failed(&o))
		printf("skip");
	else
		printf("ok %s %" PRIu64, o.data ? o.data : "", e.skipped);
	mh_buf_free(&o);
	json_decref(j);
}

static void cmd_ppp_mean(const char *arg)
{
	json_t *j = json_arg(arg);
	mh_ppp_mean m = {0};
	for (size_t i = 0; j && i < json_array_size(j); i++) {
		double p[3];
		if (!jv3(json_array_get(j, i), p)) {
			json_decref(j);
			printf("skip");
			return;
		}
		mh_ppp_mean_push(&m, p);
	}
	if (!json_is_array(j)) {
		printf("skip");
		json_decref(j);
		return;
	}
	double v[3];
	printf("ok ");
	if (mh_ppp_mean_value(&m, v))
		put_bits3(v);
	else
		putchar('~');
	printf(" %" PRId64, m.n);
	json_decref(j);
}

static void target_line(const mh_ppp_target *t, mh_buf *o)
{
	const char *s[11] = {t->mountpoint, t->origin, nullptr, nullptr, nullptr, t->antenna,
			     t->antenna_serial, t->ref_frame, t->announced_antenna, t->ref_point, nullptr};
	for (int i = 0; i < 11; i++) {
		if (i)
			mh_buf_putc(o, ' ');
		bool num = (i >= 2 && i <= 4) || i == 10;
		if (num) {
			bool has = i == 10 ? t->has_arp_height : t->has_ref[i - 2];
			double x = i == 10 ? t->arp_height_m : t->ref[i - 2];
			if (!has)
				mh_buf_putc(o, '~');
			else if (isnan(x))
				mh_buf_puts(o, "nan");
			else {
				uint64_t u;
				memcpy(&u, &x, sizeof u);
				mh_buf_putf(o, "%016" PRIx64, u);
			}
		} else if (!s[i]) {
			mh_buf_putc(o, '~');
		} else if (!*s[i]) {
			mh_buf_putc(o, '-');
		} else {
			for (const char *c = s[i]; *c; c++)
				mh_buf_putf(o, "%02x", (unsigned char)*c);
		}
	}
	double r[3];
	mh_buf_putf(o, " %s ", mh_ref_point_name(mh_ppp_target_ref_point(t)));
	if (mh_ppp_target_reference(t, r)) {
		for (int k = 0; k < 3; k++) {
			if (k)
				mh_buf_putc(o, ' ');
			if (isnan(r[k]))
				mh_buf_puts(o, "nan");
			else {
				uint64_t u;
				memcpy(&u, &r[k], sizeof u);
				mh_buf_putf(o, "%016" PRIx64, u);
			}
		}
	} else {
		mh_buf_putc(o, '~');
	}
	mh_buf_putf(o, " %s", ge_ref_frame_name(mh_ppp_target_frame(t)));
}

/* Une opération ; réponse dans `o` (« skip » si elle ne se lit pas). */
static void ppp_op(mh_db *db, const json_t *op, mh_buf *o)
{
	const char *kind, *mp = nullptr;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (!jstr(op, "op", false, &kind)) {
		mh_buf_puts(o, "skip");
		return;
	}
	(void)jstr(op, "mp", false, &mp);
	if (!strcmp(kind, "settings")) {
		mh_ppp_settings s;
		if (mh_ppp_settings_load(db, &s, &err) == 0) {
			mh_buf_puts(o, "ok ");
			mh_ppp_settings_json(&s, o);
			mh_ppp_settings_free(&s);
		} else {
			mh_buf_puts(o, "err");
		}
	} else if (!strcmp(kind, "targets")) {
		mh_ppp_target *t;
		size_t n;
		if (mh_ppp_targets(db, &t, &n, &err) == 0) {
			mh_buf_puts(o, "ok ");
			for (size_t i = 0; i < n; i++) {
				if (i)
					mh_buf_putc(o, ';');
				target_line(&t[i], o);
			}
			mh_ppp_targets_free(t, n);
		} else {
			mh_buf_puts(o, "err");
		}
	} else if (!strcmp(kind, "status")) {
		const char *st, *detail;
		if (!mp || !jstr(op, "status", false, &st) || !jstr(op, "detail", true, &detail))
			mh_buf_puts(o, "skip");
		else {
			mh_ppp_set_status(db, mp, st, detail);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(kind, "store") || !strcmp(kind, "offset")) {
		ge_ppp_solution s;
		double ref[3], age = 0, warn = 0;
		const char *ssr = nullptr, *hint = nullptr;
		mh_ppp_mean mean = {0};
		mh_ppp_feed feed = {0};
		json_t *rv = json_object_get(op, "reference"), *av = json_object_get(op, "age"),
		       *lg = json_object_get(op, "log"), *mv = json_object_get(op, "mean");
		bool has_ref = rv && !json_is_null(rv), store = !strcmp(kind, "store"), has_age = av && !json_is_null(av);
		bool ok = mp && sol_of(json_object_get(op, "sol"), &s) && (!has_ref || jv3(rv, ref));
		if (ok && store) {
			json_t *nv = json_object_get(mv, "n");
			ok = jv3(json_object_get(mv, "sum"), mean.sum) && json_is_integer(nv) &&
			     jstr(op, "ssr", false, &ssr) && (!has_age || jbits(av, &age)) &&
			     feed_of(json_object_get(op, "feed"), &feed) && json_is_boolean(lg);
			if (ok)
				mean.n = (int64_t)json_integer_value(nv);
		} else if (ok) {
			ok = jbits(json_object_get(op, "warn"), &warn) && jstr(op, "hint", true, &hint);
		}
		if (!ok)
			mh_buf_puts(o, "skip");
		else if (store)
			mh_buf_puts(o, mh_ppp_store_solution(db, mp, &s, has_ref ? ref : nullptr, &mean, nullptr, ssr,
							     has_age ? &age : nullptr, &feed, json_is_true(lg), &err) == 0
					       ? "ok"
					       : "err");
		else {
			mh_ppp_check_offset(db, mp, &s, has_ref ? ref : nullptr, warn, hint);
			mh_buf_puts(o, "ok");
		}
		ge_ppp_solution_free(&s);
	} else if (!strcmp(kind, "adopt")) {
		json_t *nv = json_object_get(op, "min_n");
		double p[3];
		int64_t n;
		if (!mp || !json_is_integer(nv)) {
			mh_buf_puts(o, "skip");
		} else {
			int r = mh_ppp_adopt_reference(db, mp, (int64_t)json_integer_value(nv), p, &n, &err);
			if (r < 0)
				mh_buf_puts(o, "err");
			else if (r == 0)
				mh_buf_puts(o, "none");
			else {
				mh_buf_puts(o, "ok");
				for (int k = 0; k < 3; k++) {
					if (isnan(p[k]))
						mh_buf_puts(o, " nan");
					else {
						uint64_t u;
						memcpy(&u, &p[k], sizeof u);
						mh_buf_putf(o, " %016" PRIx64, u);
					}
				}
				mh_buf_putf(o, " %" PRId64, n);
			}
		}
	} else if (!strcmp(kind, "atmo")) {
		ge_station_atmo a;
		if (!atmo_of(json_object_get(op, "atmo"), &a))
			mh_buf_puts(o, "skip");
		else
			mh_buf_puts(o, mh_ppp_store_atmo(db, &a, &err) == 0 ? "ok" : "err");
		ge_station_atmo_free(&a);
	} else {
		mh_buf_puts(o, "skip");
	}
	mh_buf_free(&err);
}

static void cmd_ppp_db(const char *arg)
{
	json_t *j = json_arg(arg);
	const char *url;
	json_t *ops = j ? json_object_get(j, "ops") : nullptr;
	if (!j || !set_ref_frame(j, "ref_frame") || !jstr(j, "url", false, &url) || !json_is_array(ops)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_db *db = mh_db_connect_single(url);
	if (!db) {
		printf("skip");
		json_decref(j);
		return;
	}
	printf("ok");
	for (size_t i = 0; i < json_array_size(ops); i++) {
		mh_buf o;
		mh_buf_init(&o, 0);
		ppp_op(db, json_array_get(ops, i), &o);
		putchar(' ');
		if (mh_buf_failed(&o))
			put_hz("skip", 4);
		else
			put_hz(o.data ? o.data : "", o.len);
		mh_buf_free(&o);
	}
	mh_db_close_single(db);
	json_decref(j);
}

/* ---- rtk et hybrid ---- */

static void buf_bits(mh_buf *o, double x)
{
	if (isnan(x)) {
		mh_buf_puts(o, "nan");
		return;
	}
	uint64_t u;
	memcpy(&u, &x, sizeof u);
	mh_buf_putf(o, "%016" PRIx64, u);
}

static void buf_hz(mh_buf *o, const char *s)
{
	if (!s || !*s) {
		mh_buf_putc(o, '-');
		return;
	}
	for (; *s; s++)
		mh_buf_putf(o, "%02x", (unsigned char)*s);
}

static void buf_opt_hz(mh_buf *o, const char *s)
{
	if (s)
		buf_hz(o, s);
	else
		mh_buf_putc(o, '~');
}

static void buf_opt_bits(mh_buf *o, bool has, double x)
{
	if (has)
		buf_bits(o, x);
	else
		mh_buf_putc(o, '~');
}

static bool ji64(const json_t *o, const char *k, int64_t *out)
{
	json_t *v = json_object_get(o, k);
	if (!json_is_integer(v))
		return false;
	*out = (int64_t)json_integer_value(v);
	return true;
}

/* f64_of de l'oracle : null (None) ou 64 bits. */
static bool jopt_bits(const json_t *v, bool *has, double *x)
{
	*has = false;
	if (!v || json_is_null(v))
		return true;
	*has = true;
	return jbits(v, x);
}

static void cmd_rtk_pair(const char *arg)
{
	json_t *j = json_arg(arg);
	int64_t sec;
	double frac;
	if (!j || !ji64(j, "sec", &sec) || !jbits(json_object_get(j, "frac"), &frac)) {
		printf("skip");
	} else {
		int64_t k;
		if (mh_rtk_pair_key((ge_epoch){.sec = sec, .frac = frac}, &k))
			printf("ok %" PRId64, k);
		else
			printf("none");
	}
	json_decref(j);
}

static void cmd_rtk_message(const char *arg)
{
	json_t *j = json_arg(arg);
	const char *c, *base, *ref;
	double jump[3];
	if (!j || !jstr(j, "culprit", false, &c) || !jstr(j, "base", false, &base) ||
	    !jstr(j, "reference", false, &ref) || !jv3(json_object_get(j, "jump"), jump)) {
		printf("skip");
		json_decref(j);
		return;
	}
	ge_culprit_kind k = !strcmp(c, "base") ? GE_CULPRIT_BASE : !strcmp(c, "reference") ? GE_CULPRIT_REFERENCE
											     : GE_CULPRIT_EITHER;
	mh_buf who, msg;
	mh_buf_init(&who, 0);
	mh_buf_init(&msg, 0);
	mh_rtk_motion_message(k, base, ref, jump, &who, &msg);
	printf("ok ");
	put_hz(who.data ? who.data : "", who.len);
	putchar(' ');
	put_hz(msg.data ? msg.data : "", msg.len);
	mh_buf_free(&who);
	mh_buf_free(&msg);
	json_decref(j);
}

/* rtk_target_of de l'oracle ; textes empruntés à `v`. */
static bool rtk_target_of(const json_t *v, mh_rtk_target *t)
{
	*t = (mh_rtk_target){0};
	const char *mp, *ref;
	json_t *rv = json_object_get(v, "ref"), *rk = json_object_get(v, "rank");
	if (!jstr(v, "mountpoint", false, &mp) || !jstr(v, "reference", true, &ref))
		return false;
	for (size_t k = 0; k < 3; k++)
		if (!jopt_bits(json_array_get(rv, k), &t->has_ref[k], &t->ref[k]))
			return false;
	if (!jopt_bits(json_object_get(v, "baseline_km"), &t->has_baseline_km, &t->baseline_km))
		return false;
	if (rk && !json_is_null(rk)) {
		if (!json_is_integer(rk))
			return false;
		t->has_rank = true;
		t->rank = (int64_t)json_integer_value(rk);
	}
	t->mountpoint = (char *)mp;
	t->origin = (char *)"local";
	t->reference = (char *)ref;
	return true;
}

static void rtk_target_line(const mh_rtk_target *t, mh_buf *o)
{
	buf_hz(o, t->mountpoint);
	mh_buf_putc(o, ' ');
	buf_hz(o, t->origin);
	for (int k = 0; k < 3; k++) {
		mh_buf_putc(o, ' ');
		buf_opt_bits(o, t->has_ref[k], t->ref[k]);
	}
	mh_buf_putc(o, ' ');
	buf_opt_hz(o, t->reference);
	for (int k = 0; k < 3; k++) {
		mh_buf_putc(o, ' ');
		buf_opt_bits(o, t->has_reference_xyz[k], t->reference_xyz[k]);
	}
	mh_buf_putc(o, ' ');
	buf_opt_bits(o, t->has_baseline_km, t->baseline_km);
	if (t->has_rank)
		mh_buf_putf(o, " %" PRId64, t->rank);
	else
		mh_buf_puts(o, " ~");
	const char *s[] = {t->antenna,
			   t->antenna_serial,
			   t->reference_antenna,
			   t->reference_antenna_serial,
			   t->receiver_model,
			   t->reference_receiver_model,
			   t->ref_frame,
			   t->reference_ref_frame,
			   t->announced_antenna,
			   t->reference_announced_antenna,
			   t->ref_point,
			   t->reference_ref_point};
	for (size_t k = 0; k < sizeof s / sizeof s[0]; k++) {
		mh_buf_putc(o, ' ');
		buf_opt_hz(o, s[k]);
	}
	mh_buf_putc(o, ' ');
	buf_opt_bits(o, t->has_arp_height, t->arp_height_m);
	mh_buf_putc(o, ' ');
	buf_opt_bits(o, t->has_reference_arp_height, t->reference_arp_height_m);
	mh_buf_putf(o, " %s %s %s %s ", ge_ref_frame_name(mh_rtk_target_frame(t)),
		    ge_ref_frame_name(mh_rtk_target_reference_frame(t)), mh_ref_point_name(mh_rtk_target_point(t)),
		    mh_ref_point_name(mh_rtk_target_reference_point(t)));
	double p[3];
	for (int w = 0; w < 2; w++) {
		if (w)
			mh_buf_putc(o, ' ');
		if (w ? mh_rtk_target_reference_pos(t, p) : mh_rtk_target_declared(t, p)) {
			for (int k = 0; k < 3; k++) {
				if (k)
					mh_buf_putc(o, ' ');
				buf_bits(o, p[k]);
			}
		} else {
			mh_buf_putc(o, '~');
		}
	}
	mh_buf_putf(o, " %d .", mh_rtk_target_is_primary(t) ? 1 : 0);
}

static mh_rtk_jumps g_jumps;

static void rtk_op(mh_db *db, const json_t *op, mh_buf *o)
{
	const char *kind;
	mh_buf err;
	mh_buf_init(&err, 0);
	if (!jstr(op, "op", false, &kind)) {
		mh_buf_puts(o, "skip");
		return;
	}
	mh_rtk_target t;
	if (!strcmp(kind, "targets")) {
		mh_rtk_target *v;
		size_t n;
		if (mh_rtk_targets(db, &v, &n, &err) == 0) {
			mh_buf_puts(o, "ok ");
			for (size_t i = 0; i < n; i++) {
				if (i)
					mh_buf_putc(o, ';');
				rtk_target_line(&v[i], o);
			}
			mh_rtk_targets_free(v, n);
		} else {
			mh_buf_puts(o, "err");
		}
	} else if (!strcmp(kind, "status")) {
		const char *st, *detail;
		if (!rtk_target_of(json_object_get(op, "target"), &t) || !jstr(op, "status", false, &st) ||
		    !jstr(op, "detail", true, &detail))
			mh_buf_puts(o, "skip");
		else {
			mh_rtk_set_status(db, &t, st, detail);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(kind, "store")) {
		mh_ppp_mean mean = {0};
		mh_rtk_counters c = {0};
		ge_ppp_solution s;
		double ru[3];
		json_t *mv = json_object_get(op, "mean"), *cv = json_object_get(op, "counters"),
		       *lg = json_object_get(op, "log");
		bool okp = rtk_target_of(json_object_get(op, "target"), &t) && jv3(json_object_get(mv, "sum"), mean.sum) &&
			   ji64(mv, "n", &mean.n) && ji64(cv, "n_epochs", &c.n_epochs) && ji64(cv, "n_fixed", &c.n_fixed) &&
			   jstr(cv, "signals", false, &c.signals);
		bool has_sol = okp && sol_of(json_object_get(op, "sol"), &s);
		if (!has_sol || !jv3(json_object_get(op, "reference_used"), ru) || !json_is_boolean(lg))
			mh_buf_puts(o, "skip");
		else
			mh_buf_puts(o, mh_rtk_store_solution(db, &t, &s, ru, &mean, &c, json_is_true(lg), &err) == 0
					       ? "ok"
					       : "err");
		if (has_sol)
			ge_ppp_solution_free(&s);
	} else if (!strcmp(kind, "antennas")) {
		const char *note;
		if (!rtk_target_of(json_object_get(op, "target"), &t) || !jstr(op, "note", false, &note))
			mh_buf_puts(o, "skip");
		else {
			mh_rtk_set_antennas(db, &t, note);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(kind, "prune")) {
		json_t *kv = json_object_get(op, "keep");
		size_t n = json_array_size(kv);
		const char **keep = calloc(2 * n + 1, sizeof *keep);
		bool okp = keep && json_is_array(kv);
		for (size_t i = 0; okp && i < n; i++) {
			json_t *e = json_array_get(kv, i);
			keep[2 * i] = json_string_value(json_array_get(e, 0));
			keep[2 * i + 1] = json_string_value(json_array_get(e, 1));
			okp = keep[2 * i] && keep[2 * i + 1];
		}
		if (!okp)
			mh_buf_puts(o, "skip");
		else {
			mh_rtk_prune_links(db, keep, n);
			mh_buf_puts(o, "ok");
		}
		free(keep);
	} else if (!strcmp(kind, "motion")) {
		const char *b, *r;
		double jump[3];
		int64_t now;
		if (!jstr(op, "base", false, &b) || !jstr(op, "reference", false, &r) ||
		    !jv3(json_object_get(op, "jump"), jump) || !ji64(op, "now_ms", &now))
			mh_buf_puts(o, "skip");
		else {
			mh_rtk_motion_detected(db, &g_jumps, b, r, jump, now);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(kind, "cleared")) {
		const char *b, *r;
		if (!jstr(op, "base", false, &b) || !jstr(op, "reference", false, &r))
			mh_buf_puts(o, "skip");
		else {
			mh_rtk_motion_cleared(db, b, r);
			mh_buf_puts(o, "ok");
		}
	} else if (!strcmp(kind, "network")) {
		double warn;
		int64_t now;
		mh_rtk_network_summary sm;
		if (!jbits(json_object_get(op, "warn"), &warn) || !ji64(op, "now_ms", &now))
			mh_buf_puts(o, "skip");
		else if (mh_rtk_run_network(db, warn, now >= 0 ? now / 1000 : -((-now + 999) / 1000), &sm, &err) == 0) {
			mh_buf_puts(o, "ok ");
			mh_rtk_network_summary_json(&sm, o);
			mh_rtk_network_summary_free(&sm);
		} else {
			mh_buf_puts(o, "err");
		}
	} else {
		mh_buf_puts(o, "skip");
	}
	mh_buf_free(&err);
}

static void db_command(const char *arg, const char *list, void (*op)(mh_db *, const json_t *, mh_buf *))
{
	json_t *j = json_arg(arg);
	const char *url;
	json_t *ops = j ? json_object_get(j, list) : nullptr;
	if (!j || !set_ref_frame(j, "ref_frame") || !jstr(j, "url", false, &url) || !json_is_array(ops)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_db *db = mh_db_connect_single(url);
	if (!db) {
		printf("skip");
		json_decref(j);
		return;
	}
	printf("ok");
	for (size_t i = 0; i < json_array_size(ops); i++) {
		mh_buf o;
		mh_buf_init(&o, 0);
		op(db, json_array_get(ops, i), &o);
		putchar(' ');
		if (mh_buf_failed(&o))
			put_hz("skip", 4);
		else
			put_hz(o.data ? o.data : "", o.len);
		mh_buf_free(&o);
	}
	mh_db_close_single(db);
	json_decref(j);
}

static void cmd_rtk_db(const char *arg)
{
	db_command(arg, "ops", rtk_op);
}

/* branch_of de l'oracle */
static bool branch_of(const json_t *v, ge_hy_branch *b)
{
	ge_ppp_solution s = {0};
	const char *kind, *frame;
	json_t *cv = json_object_get(v, "cov"), *fx = json_object_get(v, "fixed"), *ar = json_object_get(v, "ar");
	if (!ji64(v, "sec", &s.t.sec) || !jbits(json_object_get(v, "frac"), &s.t.frac) ||
	    !jv3(json_object_get(v, "pos"), s.pos) || !json_is_array(cv) || json_array_size(cv) < 9 ||
	    !json_is_boolean(fx) || !jstr(v, "kind", false, &kind) || !jstr(v, "frame", true, &frame))
		return false;
	for (size_t k = 0; k < 9; k++)
		if (!jbits(json_array_get(cv, k), &s.cov[k / 3][k % 3]))
			return false;
	s.fixed = json_is_true(fx);
	if (ar && !json_is_null(ar)) {
		json_t *af = json_object_get(ar, "fixed");
		uint64_t nf, nc;
		if (!json_is_boolean(af) || !ju64(ar, "n_fixed", &nf) || !ju64(ar, "n_candidates", &nc))
			return false;
		s.has_ar = true;
		s.ar.fixed = json_is_true(af);
		s.ar.n_fixed = nf;
		s.ar.n_candidates = nc;
	}
	*b = mh_hybrid_branch(!strcmp(kind, "rtk") ? GE_HY_RTK : GE_HY_PPP, &s, mh_ppp_frame(frame));
	return true;
}

static void step_line(const mh_hybrid_step *s, mh_buf *o)
{
	buf_hz(o, s->mountpoint);
	mh_buf_putf(o, " %s ", mh_hybrid_step_mode(s));
	mh_buf d;
	mh_buf_init(&d, 0);
	mh_hybrid_step_detail(s, &d);
	if (!mh_buf_failed(&d))
		mh_buf_putc(&d, '\0');
	buf_hz(o, mh_buf_failed(&d) || !d.data ? "" : d.data);
	mh_buf_free(&d);
	mh_buf_putf(o, " %" PRId64 " ", s->t.sec);
	buf_bits(o, s->t.frac);
	mh_buf_putc(o, ' ');
	buf_opt_hz(o, s->rtk_reference);
	mh_buf_putf(o, " %" PRIu64 " %" PRIu64 " %" PRIu64 " %" PRIu64, s->counters.n_fused, s->counters.n_single,
		    s->counters.n_inconsistent, s->counters.n_refused);
	if (s->has_last_fused)
		mh_buf_putf(o, " %" PRId64, s->last_fused_ms);
	else
		mh_buf_puts(o, " ~");
	if (s->has_inconsistent_since)
		mh_buf_putf(o, " %" PRId64, s->inconsistent_since_ms);
	else
		mh_buf_puts(o, " ~");
	mh_buf_putf(o, " %d ", s->log ? 1 : 0);
	if (!s->ok) {
		mh_buf_putc(o, '-');
		return;
	}
	for (int k = 0; k < 3; k++) {
		if (k)
			mh_buf_putc(o, ' ');
		buf_bits(o, s->out.pos[k]);
	}
	mh_buf_putc(o, ' ');
	for (int k = 0; k < 9; k++) {
		if (k)
			mh_buf_putc(o, ',');
		buf_bits(o, s->out.cov[k / 3][k % 3]);
	}
	mh_buf_putc(o, ' ');
	buf_opt_bits(o, s->out.has_omega_rtk, s->out.omega_rtk);
	mh_buf_putc(o, ' ');
	buf_opt_bits(o, s->out.has_score, s->out.score);
	mh_buf_putc(o, ' ');
	buf_bits(o, s->out.threshold);
	mh_buf_putf(o, " %s", s->out.frame);
}

static void cmd_hybrid(const char *arg)
{
	json_t *j = json_arg(arg);
	const char *url;
	json_t *ev = j ? json_object_get(j, "events") : nullptr;
	if (!j || !set_ref_frame(j, "ref_frame") || !jstr(j, "url", true, &url) || !json_is_array(ev)) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_db *db = nullptr;
	if (url && !(db = mh_db_connect_single(url))) {
		printf("skip");
		json_decref(j);
		return;
	}
	mh_hybrid_hub hub = {0};
	printf("ok");
	for (size_t i = 0; i < json_array_size(ev); i++) {
		json_t *e = json_array_get(ev, i);
		mh_buf o;
		mh_buf_init(&o, 0);
		const char *kind, *mp, *ref;
		int64_t now = 0;
		bool has_now = ji64(e, "now_ms", &now);
		ge_hy_branch b;
		if (!jstr(e, "op", false, &kind) || !jstr(e, "mp", false, &mp)) {
			mh_buf_puts(&o, "skip");
		} else if (!strcmp(kind, "rtk")) {
			if (!jstr(e, "reference", false, &ref) || !branch_of(json_object_get(e, "branch"), &b))
				mh_buf_puts(&o, "skip");
			else if (mh_hybrid_on_rtk(&hub, mp, ref, &b, now) == 0)
				mh_buf_puts(&o, "ok");
			else
				mh_buf_puts(&o, "skip");
		} else if (!strcmp(kind, "reset")) {
			mh_hybrid_reset(&hub, mp);
			mh_buf_puts(&o, "ok");
		} else if (!strcmp(kind, "ppp")) {
			mh_hybrid_step st;
			int r;
			json_t *sv = json_object_get(e, "store"), *dv = json_object_get(e, "declared");
			double decl[3];
			if (!branch_of(json_object_get(e, "branch"), &b) || !has_now) {
				mh_buf_puts(&o, "skip");
			} else if ((r = mh_hybrid_on_ppp(&hub, mp, &b, now, &st)) == 0) {
				mh_buf_puts(&o, "none");
			} else if (r < 0) {
				mh_buf_puts(&o, "skip");
			} else {
				mh_buf_puts(&o, "ok ");
				step_line(&st, &o);
				if (db && json_is_true(sv)) {
					bool has_d = dv && !json_is_null(dv);
					if (has_d && !jv3(dv, decl)) {
						mh_buf_reset(&o);
						mh_buf_puts(&o, "skip");
					} else {
						mh_buf err;
						mh_buf_init(&err, 0);
						mh_buf_puts(&o, mh_hybrid_store(db, &st, has_d ? decl : nullptr, now, &err) == 0
									? " stored"
									: " err");
						mh_buf_free(&err);
					}
				}
				mh_hybrid_step_free(&st);
			}
		} else {
			mh_buf_puts(&o, "skip");
		}
		putchar(' ');
		if (mh_buf_failed(&o))
			put_hz("skip", 4);
		else
			put_hz(o.data ? o.data : "", o.len);
		mh_buf_free(&o);
	}
	mh_hybrid_hub_free(&hub);
	if (db)
		mh_db_close_single(db);
	json_decref(j);
}

static bool is_cmd(const char *line, const char *sp, const char *name)
{
	return (size_t)(sp - line) == strlen(name) && !strncmp(line, name, strlen(name));
}

int main(int argc, char **argv)
{
	if (argc != 2 || strcmp(argv[1], "oracle") != 0) {
		fprintf(stderr, "usage : mh-service-cli oracle\n");
		return 2;
	}
	mh_log_init();
	char *line = nullptr;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) > 0) {
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
			line[--n] = '\0';
		char *sp = strchr(line, ' ');
		if (sp && is_cmd(line, sp, "ginan_sync"))
			cmd_sync(sp + 1);
		else if (sp && is_cmd(line, sp, "ppp_calc"))
			cmd_ppp_calc(sp + 1);
		else if (sp && is_cmd(line, sp, "ppp_edge"))
			cmd_ppp_edge(sp + 1);
		else if (sp && is_cmd(line, sp, "ppp_mean"))
			cmd_ppp_mean(sp + 1);
		else if (sp && is_cmd(line, sp, "rtk_pair"))
			cmd_rtk_pair(sp + 1);
		else if (sp && is_cmd(line, sp, "rtk_message"))
			cmd_rtk_message(sp + 1);
		else if (sp && is_cmd(line, sp, "rtk_db"))
			cmd_rtk_db(sp + 1);
		else if (sp && is_cmd(line, sp, "hybrid"))
			cmd_hybrid(sp + 1);
		else if (sp && is_cmd(line, sp, "ppp_db"))
			cmd_ppp_db(sp + 1);
		else if (sp && mh_ssr_cli(line, (size_t)(sp - line), sp + 1))
			;
		else if (sp && mh_live_cli(line, (size_t)(sp - line), sp + 1))
			;
		else
			printf("skip");
		putchar('\n');
		fflush(stdout);
	}
	free(line);
	mh_live_cli_end();
	mh_ssr_cli_end();
	mh_rtk_jumps_free(&g_jumps);
	return 0;
}
