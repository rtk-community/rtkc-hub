/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Couplage RTK + PPP des bases : port de crates/hub/src/hybrid.rs (voir hybrid.h).
 */
#include "hybrid.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrono.h"
#include "comptes.h"
#include "json.h"
#include "ppp.h"
#include "gnss_codec/gc_common.h"

#include "mh_common.h"

#define RING 1500
#define RING_S 600.0
#define GRACE_S 10.0
#define STATE_EVERY_MS 5000
#define LOG_EVERY_MS 30000

typedef struct {
	char *reference;
	ge_hy_branch b;
} rtk_entry;

struct mh_hybrid_slot {
	char *mp;
	ge_coupler coupler;
	rtk_entry *rtk;
	size_t n_rtk, cap_rtk;
	ge_hy_branch *ppp;
	size_t n_ppp, cap_ppp;
	bool has_newest, has_newest_rtk;
	ge_epoch newest, newest_rtk;
	bool has_last;
	ge_epoch last_t;
	char *last_ref;
	bool last_ok;
	ge_hy_output last_out;
	ge_hy_refusal last_refusal;
	mh_hybrid_counters counters;
	bool has_last_fused, has_inconsistent_since;
	int64_t last_fused_ms, inconsistent_since_ms;
	int64_t last_state_ms, last_log_ms;
};

/* Soustraction i64 de Rust en mode release (enroulée). */
static int64_t wsub(int64_t a, int64_t b)
{
	return (int64_t)((uint64_t)a - (uint64_t)b);
}

/* f64::total_cmp */
static int total_cmp(double a, double b)
{
	int64_t x, y;
	memcpy(&x, &a, sizeof x);
	memcpy(&y, &b, sizeof y);
	x ^= (int64_t)((uint64_t)(x >> 63) >> 1);
	y ^= (int64_t)((uint64_t)(y >> 63) >> 1);
	return x < y ? -1 : x > y;
}

static void slot_clear(mh_hybrid_slot *s)
{
	for (size_t i = 0; i < s->n_rtk; i++)
		free(s->rtk[i].reference);
	free(s->rtk);
	free(s->ppp);
	free(s->last_ref);
	free(s->mp);
}

/* Slot::new(frame) sur place ; mp gardé. */
static void slot_init(mh_hybrid_slot *s, char *mp, ge_ref_frame frame)
{
	*s = (mh_hybrid_slot){.mp = mp};
	ge_hy_policy p;
	ge_hy_policy_default(&p);
	p.frame = frame;
	p.point = GE_HY_POINT_ARP;
	ge_coupler_new(&s->coupler, &p);
}

void mh_hybrid_hub_free(mh_hybrid_hub *h)
{
	for (size_t i = 0; i < h->n; i++)
		slot_clear(&h->slots[i]);
	free(h->slots);
	*h = (mh_hybrid_hub){0};
}

ge_hy_branch mh_hybrid_branch(ge_hy_kind kind, const ge_ppp_solution *s, ge_ref_frame frame)
{
	bool partial = s->has_ar && s->ar.fixed && s->ar.n_fixed * 2 < s->ar.n_candidates;
	ge_hy_branch b = {.kind = kind,
			  .t = s->t,
			  .frame = frame,
			  .point = GE_HY_POINT_ARP,
			  .fixed = s->fixed,
			  .partial = partial,
			  .generation = 0};
	memcpy(b.pos, s->pos, sizeof b.pos);
	memcpy(b.cov, s->cov, sizeof b.cov);
	return b;
}

/* entry(mp).or_insert_with(Slot::new(frame)), puis remise à zéro si le repère change. */
static mh_hybrid_slot *slot_for(mh_hybrid_hub *h, const char *mp, ge_ref_frame frame)
{
	mh_hybrid_slot *s = nullptr;
	for (size_t i = 0; i < h->n && !s; i++)
		if (!strcmp(h->slots[i].mp, mp))
			s = &h->slots[i];
	if (!s) {
		if (h->n == h->cap) {
			size_t cap = h->cap ? 2 * h->cap : 8;
			mh_hybrid_slot *v = realloc(h->slots, cap * sizeof *v);
			if (!v)
				return nullptr;
			h->slots = v;
			h->cap = cap;
		}
		char *m = strdup(mp);
		if (!m)
			return nullptr;
		s = &h->slots[h->n++];
		slot_init(s, m, frame);
	}
	if (s->coupler.policy.frame != frame) {
		char *m = s->mp;
		s->mp = nullptr;
		slot_clear(s);
		slot_init(s, m, frame);
	}
	return s;
}

static void seen(mh_hybrid_slot *s, ge_epoch t)
{
	if (!s->has_newest || ge_epoch_diff(t, s->newest) > 0.0) {
		s->newest = t;
		s->has_newest = true;
	}
}

static void rtk_pop_front(mh_hybrid_slot *s)
{
	free(s->rtk[0].reference);
	memmove(s->rtk, s->rtk + 1, (s->n_rtk - 1) * sizeof *s->rtk);
	s->n_rtk--;
}

static int settle(mh_hybrid_slot *s, int64_t now_ms)
{
	double tol = s->coupler.policy.epoch_tol_s;
	while (s->n_ppp) {
		ge_epoch t = s->ppp[0].t;
		ptrdiff_t best = -1;
		double best_tr = 0;
		for (size_t i = 0; i < s->n_rtk; i++) {
			if (!(fabs(ge_epoch_diff(s->rtk[i].b.t, t)) <= tol))
				continue;
			const double(*c)[3] = s->rtk[i].b.cov;
			double tr = c[0][0] + c[1][1] + c[2][2];
			if (best < 0 || total_cmp(tr, best_tr) < 0) {
				best = (ptrdiff_t)i;
				best_tr = tr;
			}
		}
		bool rtk_passed = s->has_newest_rtk && ge_epoch_diff(s->newest_rtk, t) > tol;
		bool aged = s->has_newest && ge_epoch_diff(s->newest, t) >= GRACE_S;
		if (!rtk_passed && !aged)
			break;
		ge_hy_branch p = s->ppp[0];
		memmove(s->ppp, s->ppp + 1, (s->n_ppp - 1) * sizeof *s->ppp);
		s->n_ppp--;
		ge_hy_branch rb;
		char *rname = nullptr;
		if (best >= 0) {
			rb = s->rtk[best].b;
			rname = strdup(s->rtk[best].reference);
			if (!rname)
				return -1;
		}
		size_t w = 0;
		for (size_t i = 0; i < s->n_rtk; i++) {
			if (ge_epoch_diff(s->rtk[i].b.t, t) > tol)
				s->rtk[w++] = s->rtk[i];
			else
				free(s->rtk[i].reference);
		}
		s->n_rtk = w;
		ge_hy_output out = {0};
		ge_hy_refusal ref = {0};
		int rc = ge_coupler_step(&s->coupler, t, best >= 0 ? &rb : nullptr, &p, nullptr, &out, &ref);
		if (rc != GC_OK && rc != GC_ERR_DOMAIN) {
			free(rname);
			return -1;
		}
		bool ok = rc == GC_OK;
		if (ok && out.mode == GE_HY_FUSED) {
			s->counters.n_fused++;
			s->has_last_fused = true;
			s->last_fused_ms = now_ms;
			s->has_inconsistent_since = false;
		} else if (ok) {
			s->counters.n_single++;
		} else if (ref.kind == GE_HY_INCONSISTENT) {
			s->counters.n_inconsistent++;
			if (!s->has_inconsistent_since) {
				s->has_inconsistent_since = true;
				s->inconsistent_since_ms = now_ms;
			}
		} else {
			s->counters.n_refused++;
		}
		free(s->last_ref);
		s->has_last = true;
		s->last_t = t;
		s->last_ref = rname;
		s->last_ok = ok;
		s->last_out = out;
		s->last_refusal = ref;
	}
	return 0;
}

int mh_hybrid_on_rtk(mh_hybrid_hub *h, const char *mp, const char *reference, const ge_hy_branch *b, int64_t now_ms)
{
	mh_hybrid_slot *s = slot_for(h, mp, b->frame);
	if (!s)
		return -1;
	seen(s, b->t);
	if (!s->has_newest_rtk || ge_epoch_diff(b->t, s->newest_rtk) > 0.0) {
		s->newest_rtk = b->t;
		s->has_newest_rtk = true;
	}
	if (s->n_rtk == s->cap_rtk) {
		size_t cap = s->cap_rtk ? 2 * s->cap_rtk : 16;
		rtk_entry *v = realloc(s->rtk, cap * sizeof *v);
		if (!v)
			return -1;
		s->rtk = v;
		s->cap_rtk = cap;
	}
	char *r = strdup(reference);
	if (!r)
		return -1;
	s->rtk[s->n_rtk++] = (rtk_entry){.reference = r, .b = *b};
	while (s->n_rtk > RING)
		rtk_pop_front(s);
	while (s->n_rtk && ge_epoch_diff(s->newest_rtk, s->rtk[0].b.t) > RING_S)
		rtk_pop_front(s);
	return settle(s, now_ms);
}

void mh_hybrid_reset(mh_hybrid_hub *h, const char *mp)
{
	for (size_t i = 0; i < h->n; i++)
		if (!strcmp(h->slots[i].mp, mp)) {
			slot_clear(&h->slots[i]);
			h->slots[i] = h->slots[--h->n];
			return;
		}
}

int mh_hybrid_on_ppp(mh_hybrid_hub *h, const char *mp, const ge_hy_branch *b, int64_t now_ms, mh_hybrid_step *step)
{
	*step = (mh_hybrid_step){0};
	mh_hybrid_slot *s = slot_for(h, mp, b->frame);
	if (!s)
		return -1;
	if (!s->n_rtk && !s->has_last)
		return 0;
	seen(s, b->t);
	if (s->n_ppp == s->cap_ppp) {
		size_t cap = s->cap_ppp ? 2 * s->cap_ppp : 16;
		ge_hy_branch *v = realloc(s->ppp, cap * sizeof *v);
		if (!v)
			return -1;
		s->ppp = v;
		s->cap_ppp = cap;
	}
	s->ppp[s->n_ppp++] = *b;
	if (s->n_ppp > RING) {
		memmove(s->ppp, s->ppp + 1, (s->n_ppp - 1) * sizeof *s->ppp);
		s->n_ppp--;
	}
	if (settle(s, now_ms) != 0)
		return -1;
	if (!s->has_last)
		return 0;
	if (wsub(now_ms, s->last_state_ms) < STATE_EVERY_MS)
		return 0;
	s->last_state_ms = now_ms;
	bool log = wsub(now_ms, s->last_log_ms) >= LOG_EVERY_MS;
	if (log)
		s->last_log_ms = now_ms;
	step->mountpoint = strdup(mp);
	step->rtk_reference = s->last_ref ? strdup(s->last_ref) : nullptr;
	if (!step->mountpoint || (s->last_ref && !step->rtk_reference)) {
		mh_hybrid_step_free(step);
		return -1;
	}
	step->t = s->last_t;
	step->ok = s->last_ok;
	step->out = s->last_out;
	step->refusal = s->last_refusal;
	step->counters = s->counters;
	step->has_last_fused = s->has_last_fused;
	step->last_fused_ms = s->last_fused_ms;
	step->has_inconsistent_since = s->has_inconsistent_since;
	step->inconsistent_since_ms = s->inconsistent_since_ms;
	step->log = log;
	return 1;
}

void mh_hybrid_step_free(mh_hybrid_step *s)
{
	free(s->mountpoint);
	free(s->rtk_reference);
	s->mountpoint = s->rtk_reference = nullptr;
}

const char *mh_hybrid_step_mode(const mh_hybrid_step *s)
{
	if (s->ok)
		return s->out.mode == GE_HY_FUSED ? "fused" : s->out.mode == GE_HY_RTK_ONLY ? "rtk_only" : "ppp_only";
	return s->refusal.kind == GE_HY_INCONSISTENT ? "inconsistent" : "refused";
}

static void put_refusal(const ge_hy_refusal *r, mh_buf *o)
{
	char t[512];
	size_t n = ge_hy_refusal_format(r, t, sizeof t);
	mh_buf_put(o, t, n < sizeof t ? n : sizeof t - 1);
}

void mh_hybrid_step_detail(const mh_hybrid_step *s, mh_buf *o)
{
	if (!s->ok) {
		put_refusal(&s->refusal, o);
		return;
	}
	for (size_t i = 0; i < s->out.n_dropped; i++) {
		if (i)
			mh_buf_puts(o, " ; ");
		mh_buf_puts(o, s->out.dropped[i].kind == GE_HY_RTK ? "RTK" : "PPP");
		mh_buf_puts(o, " écarté : ");
		put_refusal(&s->out.dropped[i].why, o);
	}
}

/* ---- base de données ---- */

static int db_err(const PGresult *r, mh_buf *err)
{
	const char *m = r ? PQresultErrorMessage(r) : "";
	size_t n = strlen(m);
	while (n && (m[n - 1] == '\n' || m[n - 1] == ' '))
		n--;
	if (n)
		mh_buf_put(err, m, n);
	else
		mh_buf_puts(err, "erreur de la base");
	return -1;
}

static const char *f8(double v, char b[32])
{
	if (isnan(v))
		return "NaN";
	if (isinf(v))
		return v > 0 ? "Infinity" : "-Infinity";
	snprintf(b, 32, "%.17g", v);
	return b;
}

static int64_t sat_i64(double x)
{
	if (isnan(x))
		return 0;
	if (x >= 9223372036854775807.0)
		return INT64_MAX;
	if (x <= -9223372036854775808.0)
		return INT64_MIN;
	return (int64_t)x;
}

/* Horodate : texte PostgreSQL de (secs, nanos), nullptr (None) hors de chrono ; faux si chrono
 * l'accepte mais pas PostgreSQL (Err du Rust). */
static bool ts(int64_t secs, int32_t nanos, char out[64], const char **p)
{
	char c[64];
	*p = nullptr;
	if (!mh_chrono_ser(secs, nanos, c))
		return true;
	if (!mh_chrono_pg(secs, nanos, out))
		return false;
	*p = out;
	return true;
}

static bool ts_ms(bool has, int64_t ms, char out[64], const char **p)
{
	*p = nullptr;
	if (!has)
		return true;
	int64_t sec = ms / 1000, rem = ms % 1000;
	if (rem < 0) {
		rem += 1000;
		sec--;
	}
	return ts(sec, (int32_t)(rem * 1000000), out, p);
}

static void put_opt_f64(bool has, double v, mh_buf *o)
{
	if (has && isfinite(v))
		mh_json_put_f64(v, o);
	else
		mh_buf_puts(o, "null");
}

int mh_hybrid_store(mh_db *db, const mh_hybrid_step *s, const double *declared, int64_t now_ms, mh_buf *err)
{
	const char *mp = s->mountpoint;
	char at_b[64], lf_b[64], is_b[64];
	const char *at, *lf, *is;
	if (!ts(sat_i64(ge_epoch_to_unix_utc(s->t, nullptr)), 0, at_b, &at) ||
	    !ts_ms(s->has_last_fused, s->last_fused_ms, lf_b, &lf) ||
	    !ts_ms(s->has_inconsistent_since, s->inconsistent_since_ms, is_b, &is)) {
		mh_buf_puts(err, "error returned from database: timestamp out of range");
		return -1;
	}
	bool has_pos = s->ok;
	bool has_omega = s->ok && s->out.has_omega_rtk;
	double omega = s->out.omega_rtk;
	bool has_score = s->ok ? s->out.has_score : s->refusal.kind == GE_HY_INCONSISTENT;
	double score = s->ok ? s->out.score : s->refusal.a;
	bool has_thr = s->ok || s->refusal.kind == GE_HY_INCONSISTENT;
	double thr = s->ok ? s->out.threshold : s->refusal.b;
	double sh = 0, su = 0, d[3];
	if (has_pos && ge_sigma_hu(s->out.pos, s->out.cov, &sh, &su) != GC_OK) {
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	bool has_d = has_pos && declared;
	if (has_d)
		mh_ppp_offset_enu(s->out.pos, declared, d);
	const char *mode = mh_hybrid_step_mode(s);
	mh_buf detail;
	mh_buf_init(&detail, 0);
	mh_hybrid_step_detail(s, &detail);
	mh_buf_putc(&detail, '\0');
	if (mh_buf_failed(&detail)) {
		mh_buf_free(&detail);
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	char b[12][32], c[4][24];
	const mh_hybrid_counters *k = &s->counters;
	uint64_t cv[4] = {k->n_fused, k->n_single, k->n_inconsistent, k->n_refused};
	for (int i = 0; i < 4; i++)
		snprintf(c[i], sizeof c[i], "%" PRId64, (int64_t)cv[i]);
	const char *v[23] = {mp,
			     at,
			     mode,
			     detail.data,
			     has_pos ? s->out.frame : nullptr,
			     has_pos ? f8(s->out.pos[0], b[0]) : nullptr,
			     has_pos ? f8(s->out.pos[1], b[1]) : nullptr,
			     has_pos ? f8(s->out.pos[2], b[2]) : nullptr,
			     has_pos ? f8(sh, b[3]) : nullptr,
			     has_pos ? f8(su, b[4]) : nullptr,
			     has_omega ? f8(omega, b[5]) : nullptr,
			     has_score ? f8(score, b[6]) : nullptr,
			     has_thr ? f8(thr, b[7]) : nullptr,
			     s->rtk_reference,
			     has_d ? f8(d[0], b[8]) : nullptr,
			     has_d ? f8(d[1], b[9]) : nullptr,
			     has_d ? f8(d[2], b[10]) : nullptr,
			     c[0],
			     c[1],
			     c[2],
			     c[3],
			     lf,
			     is};
	PGresult *r = mh_q(
		db,
		"INSERT INTO base_hybrid_state (mountpoint, updated_at, at, mode, detail, frame, x, y, z, sigma_h, "
		"sigma_u,\n"
		"            omega_rtk, score, threshold, rtk_reference, de, dn, du, n_fused, n_single, n_inconsistent, "
		"n_refused,\n"
		"            last_fused_at, inconsistent_since)\n"
		"         VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17, $18, "
		"$19, $20, $21, $22, $23)\n"
		"         ON CONFLICT (mountpoint) DO UPDATE SET updated_at = now(), at = $2, mode = $3, detail = $4, frame = "
		"$5,\n"
		"            x = $6, y = $7, z = $8, sigma_h = $9, sigma_u = $10, omega_rtk = $11, score = $12, threshold = "
		"$13,\n"
		"            rtk_reference = $14, de = $15, dn = $16, du = $17, n_fused = $18, n_single = $19, "
		"n_inconsistent = $20,\n"
		"            n_refused = $21, last_fused_at = $22, inconsistent_since = $23",
		23, v, nullptr);
	bool ok = mh_db_ok(r);
	int rc = -1;
	if (!ok)
		db_err(r, err);
	PQclear(r);
	if (!ok)
		goto out;
	if (s->log) {
		const char *w[11] = {mp,	     at,	     mode,	   v[14], v[15], v[16],
				     v[8],	     v[9],	     v[11],	   v[10], detail.data};
		r = mh_q(db,
			 "INSERT INTO base_hybrid (mountpoint, at, mode, detail, de, dn, du, sigma_h, sigma_u, score, "
			 "omega_rtk)\n"
			 "             VALUES ($1, $2, $3, $11, $4, $5, $6, $7, $8, $9, $10)",
			 11, w, nullptr);
		ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok)
			goto out;
	}
	mh_buf key;
	mh_buf_init(&key, 0);
	mh_buf_putf(&key, "hybrid:inconsistent:%s", mp);
	if (mh_buf_failed(&key)) {
		mh_buf_free(&key);
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	if (s->has_inconsistent_since && (!s->has_last_fused || s->last_fused_ms < s->inconsistent_since_ms)) {
		int64_t age = wsub(now_ms, s->inconsistent_since_ms);
		if (age >= MH_HYBRID_INCONSISTENT_ALERT_MS) {
			mh_buf msg, data;
			mh_buf_init(&msg, 0);
			mh_buf_init(&data, 0);
			mh_buf_putf(&msg,
				    "RTK et PPP en désaccord depuis %" PRId64
				    " min (%s) : base déplacée, référence voisine ou produits SSR à vérifier",
				    age / 60000, detail.data);
			/* json! sans « preserve_order » : clés triées */
			mh_buf_puts(&data, "{\"rtk_reference\":");
			if (s->rtk_reference)
				mh_json_put_str(s->rtk_reference, strlen(s->rtk_reference), &data);
			else
				mh_buf_puts(&data, "null");
			mh_buf_puts(&data, ",\"score\":");
			put_opt_f64(has_score, score, &data);
			mh_buf_puts(&data, ",\"threshold\":");
			put_opt_f64(has_thr, thr, &data);
			mh_buf_putc(&data, '}');
			if (!mh_buf_failed(&msg) && !mh_buf_failed(&data))
				(void)mh_alert_raise_data(db, key.data, "warning", "gnss-ppp", mp, msg.data, data.data);
			mh_buf_free(&msg);
			mh_buf_free(&data);
		}
	} else {
		(void)mh_alert_resolve(db, key.data);
	}
	mh_buf_free(&key);
	rc = 0;
out:
	mh_buf_free(&detail);
	return rc;
}
