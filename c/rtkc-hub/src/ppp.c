/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PPP temps réel sur les bases, calculs : port de crates/hub/src/ppp.rs (voir ppp.h).
 */
#include "ppp.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "engine.h"
#include "json.h"
#include "text.h"

#include "mh_common.h"

/* ---- point de référence ---- */

bool mh_ref_point_parse(const char *s, size_t n, mh_ref_point *out)
{
	size_t a, l;
	mh_trim_unicode(s, n, &a, &l);
	char k[8];
	if (l >= sizeof k)
		return false;
	for (size_t i = 0; i < l; i++) {
		char c = s[a + i];
		k[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
	}
	k[l] = '\0';
	if (!strcmp(k, "arp"))
		*out = MH_RP_ARP;
	else if (!strcmp(k, "apc_l1") || !strcmp(k, "l1_pc"))
		*out = MH_RP_APC_L1;
	else if (!strcmp(k, "marker"))
		*out = MH_RP_MARKER;
	else
		return false;
	return true;
}

const char *mh_ref_point_name(mh_ref_point p)
{
	return p == MH_RP_APC_L1 ? "apc_l1" : p == MH_RP_MARKER ? "marker" : "arp";
}

const char *mh_ref_point_label(mh_ref_point p)
{
	return p == MH_RP_APC_L1 ? "centre de phase L1" : p == MH_RP_MARKER ? "repère au sol" : "ARP";
}

bool mh_survey_is_null_antenna(const char *a, size_t n)
{
	size_t pos = 0, ws, wl;
	if (!mh_next_word(a, n, &pos, &ws, &wl))
		return true;
	char w[16];
	if (wl >= sizeof w)
		return false;
	for (size_t i = 0; i < wl; i++) {
		char c = a[ws + i];
		w[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
	}
	w[wl] = '\0';
	return !strcmp(w, "ADVNULLANTENNA") || !strcmp(w, "NONE") || !strcmp(w, "UNKNOWN");
}

bool mh_ppp_is_null_antenna(const char *a)
{
	return mh_survey_is_null_antenna(a ? a : "", a ? strlen(a) : 0);
}

mh_ref_point mh_ppp_ref_point_of(const char *stored, const char *announced)
{
	mh_ref_point p;
	if (stored && mh_ref_point_parse(stored, strlen(stored), &p))
		return p;
	if (announced) {
		size_t a, l;
		mh_trim_unicode(announced, strlen(announced), &a, &l);
		if (l && mh_survey_is_null_antenna(announced + a, l))
			return MH_RP_APC_L1;
	}
	return MH_RP_ARP;
}

bool mh_ppp_arp_to_point_enu(mh_ref_point p, const ge_antenna_model *model, bool has_height, double arp_height_m,
			     double out[3])
{
	out[0] = out[1] = out[2] = 0.0;
	if (p == MH_RP_APC_L1) {
		const ge_ant_pco *pco = model ? ge_antenna_pco(model, (ge_ant_key){'G', 1}) : nullptr;
		if (!pco)
			return false;
		/* ANTEX : (Nord, Est, Haut). */
		out[0] = pco->v[1];
		out[1] = pco->v[0];
		out[2] = pco->v[2];
	} else if (p == MH_RP_MARKER) {
		if (!has_height)
			return false;
		out[2] = -arp_height_m;
	}
	return true;
}

void mh_ppp_shift_enu(const double pos[3], const double d[3], double out[3])
{
	ge_geodetic g = ge_geodetic_from_ecef(pos);
	double e[3], n[3], u[3];
	ge_geodetic_enu_axes(&g, e, n, u);
	for (int k = 0; k < 3; k++) {
		out[k] = pos[k];
		out[k] += e[k] * d[0] + n[k] * d[1] + u[k] * d[2];
	}
}

ge_ref_frame mh_ppp_frame(const char *base)
{
	return !strcmp(mh_ppp_frame_of(base), "ITRF2020") ? GE_FRAME_ITRF2020 : GE_FRAME_ETRF2000;
}

void mh_ppp_change_frame(const double p[3], ge_ref_frame from, ge_ref_frame to, ge_epoch t, double out[3])
{
	if (from == to) {
		memcpy(out, p, 3 * sizeof *out);
		return;
	}
	double i[3];
	ge_ref_frame_to_itrf2020(from, p, t, i);
	ge_ref_frame_from_itrf2020(to, i, t, out);
}

const char *mh_ppp_frame_mismatch(const double declared[3], const double in_frame[3], ge_ref_frame frame,
				  const double itrf[3], ge_epoch t)
{
	ge_ref_frame other = frame == GE_FRAME_ETRF2000 ? GE_FRAME_ITRF2020 : GE_FRAME_ETRF2000;
	double alt[3], d1[3], d2[3];
	ge_ref_frame_from_itrf2020(other, itrf, t, alt);
	ge_sub(alt, declared, d1);
	ge_sub(in_frame, declared, d2);
	return ge_norm(d1) < 0.10 && ge_norm(d2) > 0.30 ? ge_ref_frame_name(other) : nullptr;
}

void mh_ppp_reference_a(const double ref[3], const mh_ref_date *d, ge_epoch t, double out[3])
{
	double p[3];
	memcpy(p, ref, sizeof p);
	if (d->connue) {
		double ans = ge_decimal_year(t) - d->an;
		for (int k = 0; k < 3; k++)
			p[k] += d->v[k] * ans;
	}
	memcpy(out, p, sizeof p);
}

void mh_ppp_to_frame(ge_ppp_solution *s, ge_ref_frame frame)
{
	double p[3];
	ge_ref_frame_from_itrf2020(frame, s->pos, s->t, p);
	memcpy(s->pos, p, sizeof p);
}

/* ---- qualité d'une solution ---- */

static double sigma_h(const ge_ppp_solution *s)
{
	return sqrt(s->sigma_enu[0] * s->sigma_enu[0] + s->sigma_enu[1] * s->sigma_enu[1]);
}

bool mh_ppp_solid_fix(const ge_ppp_solution *s)
{
	double sh = sigma_h(s);
	return s->fixed && sh < 0.02 && s->sigma_enu[2] < 0.05;
}

const char *mh_ppp_status_of(const ge_ppp_solution *s)
{
	double sh = sigma_h(s);
	if (mh_ppp_solid_fix(s))
		return "fixed";
	return sh < 0.1 ? "float" : "converging";
}

void mh_ppp_offset_enu(const double pos[3], const double reference[3], double out[3])
{
	ge_geodetic g = ge_geodetic_from_ecef(reference);
	double d[3];
	ge_sub(pos, reference, d);
	ge_geodetic_to_enu(&g, d, out);
}

/* ---- moyenne et fil de l'eau ---- */

void mh_ppp_mean_push(mh_ppp_mean *m, const double p[3])
{
	for (int k = 0; k < 3; k++)
		m->sum[k] += p[k];
	m->n++;
}

bool mh_ppp_mean_value(const mh_ppp_mean *m, double out[3])
{
	if (m->n <= 0)
		return false;
	double n = (double)m->n;
	for (int k = 0; k < 3; k++)
		out[k] = m->sum[k] / n;
	return true;
}

#define LAG_REBASE_AFTER_S 30.0

bool mh_live_edge_late(mh_live_edge *e, double epoch_s, double now_s)
{
	double latency = now_s - epoch_s;
	/* f64::min : un NaN cède à l'autre valeur, comme fmin. */
	double base = e->has_latency ? fmin(e->latency_s, latency) : latency;
	e->has_latency = true;
	e->latency_s = base;
	e->lag_s = latency - base;
	if (e->lag_s <= MH_PPP_MAX_LAG_S) {
		e->has_late_since = false;
		return false;
	}
	if (!(e->has_late_since && e->lag_s > e->late_since_lag - 1.0)) {
		e->has_late_since = true;
		e->late_since_s = now_s;
		e->late_since_lag = e->lag_s;
	}
	if (e->has_late_since && now_s - e->late_since_s > LAG_REBASE_AFTER_S) {
		e->latency_s = latency;
		e->has_late_since = false;
		e->lag_s = 0.0;
		return false;
	}
	e->skipped++;
	return true;
}

/* ---- JSON (serde_json) ---- */

static void put_s(mh_buf *o, const char *s)
{
	if (s)
		mh_json_put_str(s, strlen(s), o);
	else
		mh_buf_puts(o, "null");
}

static void put_u(mh_buf *o, uint64_t v)
{
	mh_buf_putf(o, "%" PRIu64, v);
}

void mh_sat_json(gc_sat s, mh_buf *o)
{
	static const char *const sys[] = {"gps", "glonass", "galileo", "sbas", "qzss", "beidou", "navic"};
	mh_buf_puts(o, "{\"sys\":");
	put_s(o, s.sys >= 0 && s.sys < 7 ? sys[s.sys] : "");
	mh_buf_putf(o, ",\"prn\":%u}", (unsigned)s.prn);
}

void mh_ppp_feed_json(const mh_ppp_feed *f, mh_buf *o)
{
	mh_buf_puts(o, "{\"frames\":");
	put_u(o, f->frames);
	mh_buf_puts(o, ",\"ephemerides\":");
	put_u(o, f->ephemerides);
	mh_buf_puts(o, ",\"msm\":");
	put_u(o, f->msm);
	mh_buf_puts(o, ",\"epochs\":");
	put_u(o, f->epochs);
	mh_buf_puts(o, ",\"processed\":");
	put_u(o, f->processed);
	mh_buf_puts(o, ",\"errors\":");
	put_u(o, f->errors);
	mh_buf_puts(o, ",\"last_error\":");
	put_s(o, f->last_error);
	mh_buf_puts(o, ",\"ssr_sats\":");
	put_u(o, f->ssr_sats);
	mh_buf_puts(o, ",\"ssr_messages\":");
	put_u(o, f->ssr_messages);
	mh_buf_puts(o, ",\"provider\":");
	put_s(o, f->provider ? f->provider : "");
	mh_buf_puts(o, ",\"antenna_model\":");
	put_s(o, f->antenna_model);
	mh_buf_puts(o, ",\"point\":");
	put_s(o, f->point);
	mh_buf_puts(o, ",\"late\":");
	put_u(o, f->late);
	mh_buf_puts(o, ",\"lag_s\":");
	mh_json_put_f64(f->lag_s, o);
	mh_buf_putc(o, '}');
}

static void put_f(mh_buf *o, const char *k, double v)
{
	mh_buf_putf(o, ",\"%s\":", k);
	mh_json_put_f64(v, o);
}

static void put_n(mh_buf *o, const char *k, size_t v)
{
	mh_buf_putf(o, ",\"%s\":%zu", k, v);
}

static void refusal_json(const ge_ar_refusal *r, mh_buf *o)
{
	static const char *const kind[] = {"no_phase_bias",	"too_few_candidates", "numerical",
					   "search_incomplete", "single_candidate",   "success_rate",
					   "ratio",		"inconsistent",	      "residual",
					   "position_not_fixed", "position_imprecise", "hold_released"};
	mh_buf_puts(o, "{\"kind\":");
	put_s(o, (unsigned)r->kind < sizeof kind / sizeof *kind ? kind[r->kind] : "");
	switch (r->kind) {
	case GE_AR_TOO_FEW_CANDIDATES:
		put_n(o, "n", r->n);
		put_n(o, "min", r->min_n);
		break;
	case GE_AR_SUCCESS_RATE:
		put_f(o, "p", r->p);
		put_f(o, "min", r->min);
		put_n(o, "n", r->n);
		break;
	case GE_AR_RATIO:
		put_f(o, "ratio", r->ratio);
		put_f(o, "threshold", r->threshold);
		break;
	case GE_AR_INCONSISTENT:
		put_f(o, "distance", r->ratio);
		put_f(o, "threshold", r->threshold);
		put_n(o, "n", r->n);
		mh_buf_puts(o, ",\"sat\":");
		if (r->has_sat)
			mh_sat_json(r->sat, o);
		else
			mh_buf_puts(o, "null");
		break;
	case GE_AR_RESIDUAL:
		mh_buf_puts(o, ",\"sat\":");
		mh_sat_json(r->sat, o);
		mh_buf_putf(o, ",\"band\":%u", (unsigned)r->band);
		put_f(o, "sigma", r->sigma);
		break;
	case GE_AR_POSITION_NOT_FIXED:
		put_f(o, "ratio", r->ratio);
		put_f(o, "max", r->min);
		put_n(o, "n_fixed", r->n_fixed);
		put_n(o, "n", r->n);
		break;
	case GE_AR_POSITION_IMPRECISE:
		put_f(o, "sigma_h_m", r->sigma_h_m);
		put_f(o, "sigma_u_m", r->sigma_u_m);
		put_f(o, "max_h_m", r->max_h_m);
		put_f(o, "max_u_m", r->max_u_m);
		put_n(o, "n_fixed", r->n_fixed);
		put_n(o, "n", r->n);
		break;
	case GE_AR_HOLD_RELEASED:
		mh_buf_puts(o, ",\"sat\":");
		mh_sat_json(r->sat, o);
		mh_buf_putf(o, ",\"band\":%u,\"detail\":", (unsigned)r->band);
		put_s(o, r->detail);
		break;
	default:
		break;
	}
	mh_buf_putc(o, '}');
}

void mh_ar_summary_json(const ge_ar_summary *a, mh_buf *o)
{
	mh_buf_puts(o, a->fixed ? "{\"fixed\":true" : "{\"fixed\":false");
	put_f(o, "ratio", a->ratio);
	put_f(o, "success_rate", a->success_rate);
	put_n(o, "n_candidates", a->n_candidates);
	put_n(o, "n_fixed", a->n_fixed);
	put_n(o, "n_held", a->n_held);
	put_f(o, "max_resid_sigma", a->max_resid_sigma);
	put_f(o, "consistency", a->consistency);
	put_f(o, "pos_var_ratio", a->pos_var_ratio);
	mh_buf_puts(o, ",\"excluded\":[");
	for (size_t i = 0; i < a->n_excluded; i++) {
		mh_buf_puts(o, i ? ",[" : "[");
		mh_sat_json(a->excluded[i].sat, o);
		mh_buf_putc(o, ',');
		mh_json_put_str(a->excluded[i].why.s ? a->excluded[i].why.s : "", a->excluded[i].why.len, o);
		mh_buf_putc(o, ']');
	}
	mh_buf_puts(o, "],\"refusal\":");
	if (a->has_refusal)
		refusal_json(&a->refusal, o);
	else
		mh_buf_puts(o, "null");
	mh_buf_puts(o, ",\"reason\":");
	if (a->has_refusal)
		mh_json_put_str(a->reason.s ? a->reason.s : "", a->reason.len, o);
	else
		mh_buf_puts(o, "null");
	mh_buf_putc(o, '}');
}

void mh_slants_json(const ge_slant_iono *s, size_t n, mh_buf *o)
{
	mh_buf_putc(o, '[');
	for (size_t i = 0; i < n; i++) {
		mh_buf_puts(o, i ? ",{\"sat\":" : "{\"sat\":");
		mh_sat_json(s[i].sat, o);
		put_f(o, "az", s[i].az);
		put_f(o, "el", s[i].el);
		put_f(o, "lat_pp", s[i].lat_pp);
		put_f(o, "lon_pp", s[i].lon_pp);
		put_f(o, "mf", s[i].mf);
		put_f(o, "stec_tecu", s[i].stec_tecu);
		put_f(o, "sigma_tecu", s[i].sigma_tecu);
		mh_buf_putc(o, '}');
	}
	mh_buf_putc(o, ']');
}

void mh_fmt_fixed(mh_buf *o, double v, int prec, bool plus)
{
	if (isnan(v))
		mh_buf_puts(o, "NaN");
	else if (isinf(v))
		mh_buf_puts(o, v > 0 ? (plus ? "+inf" : "inf") : "-inf");
	else
		mh_buf_putf(o, plus ? "%+.*f" : "%.*f", prec, v);
}
