/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Suivi du ciel et des signaux d'une base (crates/hub/src/sky.rs). Voir sky.h.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "json.h"
#include "sky.h"

#include "gnss_codec/gc_msm.h"
#include "gnss_codec/gc_sat.h"

#include "mh_common.h"

enum { MH_SKY_TYPES = 4096 };

#define GROW(p, n, cap, a)                                                     \
	do {                                                                   \
		if ((n) == (cap)) {                                            \
			size_t nc_ = (cap) ? (cap) * 2 : 16;                   \
			void *q_ = realloc((p), nc_ * sizeof *(p));            \
			if (!q_) {                                             \
				(a)->oom = true;                               \
				break;                                         \
			}                                                      \
			(p) = q_;                                              \
			(cap) = nc_;                                           \
		}                                                              \
	} while (0)

void mh_shared_nav_init(mh_shared_nav *s)
{
	pthread_mutex_init(&s->mu, nullptr);
	ge_nav_store_default(&s->nav);
}

void mh_shared_nav_free(mh_shared_nav *s)
{
	ge_nav_store_free(&s->nav);
	pthread_mutex_destroy(&s->mu);
}

int mh_sky_init(mh_sky *a, const double *station)
{
	memset(a, 0, sizeof *a);
	ge_feeder_new(&a->feeder);
	gc_framer_init(&a->framer);
	ge_signal_qc_init(&a->sigqc);
	a->type_times = calloc(MH_SKY_TYPES, sizeof *a->type_times);
	if (!a->type_times) {
		mh_sky_free(a);
		return -1;
	}
	mh_sky_set_station(a, station);
	return 0;
}

static void acc_free(mh_sky_acc *s)
{
	for (size_t k = 0; k < s->ncnr; k++)
		free(s->cnr[k].v);
	free(s->cnr);
	s->cnr = nullptr;
	s->ncnr = 0;
}

void mh_sky_free(mh_sky *a)
{
	ge_feeder_free(&a->feeder);
	gc_framer_free(&a->framer);
	ge_signal_qc_free(&a->sigqc);
	for (size_t i = 0; i < a->nsats; i++)
		acc_free(&a->sats[i]);
	free(a->sats);
	free(a->burst);
	free(a->burst_starts.t);
	for (size_t i = 0; i < a->nbursts; i++)
		free(a->bursts[i].key);
	free(a->bursts);
	if (a->type_times)
		for (size_t t = 0; t < MH_SKY_TYPES; t++)
			free(a->type_times[t].t);
	free(a->type_times);
	free(a->fracs);
	free(a->signals);
	memset(a, 0, sizeof *a);
}

void mh_sky_set_station(mh_sky *a, const double *p)
{
	/* ecef.filter(|p| p.iter().any(|v| *v != 0.0)) */
	a->has_station = p && (p[0] != 0.0 || p[1] != 0.0 || p[2] != 0.0);
	if (a->has_station) {
		memcpy(a->station, p, sizeof a->station);
		a->geo = ge_geodetic_from_ecef(p);
	}
}

void mh_sky_set_shared(mh_sky *a, mh_shared_nav *shared)
{
	a->shared = shared;
}

static void times_push(mh_sky *a, mh_sky_times *t, int64_t v)
{
	GROW(t->t, t->n, t->cap, a);
	if (t->n < t->cap)
		t->t[t->n++] = v;
}

/* close_burst : la salve en cours (types séparés par une espace) comptée. */
static void close_burst(mh_sky *a)
{
	if (!a->nburst)
		return;
	mh_buf kb;
	mh_buf_init(&kb, 0);
	for (size_t i = 0; i < a->nburst; i++)
		mh_buf_putf(&kb, i ? " %u" : "%u", a->burst[i]);
	if (mh_buf_failed(&kb) || !kb.data) {
		mh_buf_free(&kb);
		a->oom = true;
		a->nburst = 0;
		return;
	}
	size_t i = 0;
	while (i < a->nbursts && strcmp(a->bursts[i].key, kb.data))
		i++;
	if (i == a->nbursts) {
		GROW(a->bursts, a->nbursts, a->cap_bursts, a);
		if (a->nbursts < a->cap_bursts) {
			a->bursts[a->nbursts].key = mh_buf_steal(&kb, nullptr);
			a->bursts[a->nbursts++].n = 1;
		}
	} else {
		a->bursts[i].n++;
	}
	mh_buf_free(&kb);
	a->nburst = 0;
}

static mh_sky_acc *acc_of(mh_sky *a, gc_sat s)
{
	for (size_t i = 0; i < a->nsats; i++)
		if (a->sats[i].sat.sys == s.sys && a->sats[i].sat.prn == s.prn)
			return &a->sats[i];
	GROW(a->sats, a->nsats, a->cap_sats, a);
	if (a->nsats >= a->cap_sats)
		return nullptr;
	mh_sky_acc *x = &a->sats[a->nsats++];
	*x = (mh_sky_acc){.sat = s};
	return x;
}

static void signal_insert(mh_sky *a, const char *s)
{
	size_t k = 0;
	while (k < a->nsignals && strcmp(a->signals[k], s) < 0)
		k++;
	if (k < a->nsignals && !strcmp(a->signals[k], s))
		return;
	GROW(a->signals, a->nsignals, a->cap_signals, a);
	if (a->nsignals >= a->cap_signals)
		return;
	memmove(&a->signals[k + 1], &a->signals[k], (a->nsignals - k) * sizeof a->signals[0]);
	snprintf(a->signals[k], sizeof a->signals[0], "%s", s);
	a->nsignals++;
}

static void station_id_insert(mh_sky *a, uint16_t id)
{
	size_t k = 0;
	while (k < a->nstation_ids && a->station_ids[k] < id)
		k++;
	if (k < a->nstation_ids && a->station_ids[k] == id)
		return;
	if (a->nstation_ids >= sizeof a->station_ids / sizeof a->station_ids[0])
		return;
	memmove(&a->station_ids[k + 1], &a->station_ids[k], (a->nstation_ids - k) * sizeof a->station_ids[0]);
	a->station_ids[k] = id;
	a->nstation_ids++;
}

static void on_epoch(mh_sky *a, const ge_epoch_obs *e)
{
	/* Temps d'émission approché (≈ 75 ms avant réception) pour la géométrie. */
	ge_epoch t_tx = ge_epoch_add_secs(e->t, -0.075);
	GROW(a->fracs, a->nfracs, a->cap_fracs, a);
	if (a->nfracs < a->cap_fracs)
		a->fracs[a->nfracs++] = e->t.frac;
	if (ge_signal_qc_push(&a->sigqc, e) != GC_OK)
		a->oom = true;
	for (size_t i = 0; i < e->n_sats; i++) {
		const ge_sat_obs *so = &e->sats[i];
		mh_sky_acc *acc = acc_of(a, so->sat);
		if (!acc)
			continue;
		acc->n++;
		const char *sys = gc_constellation_code(so->sat.sys);
		for (size_t j = 0; j < so->n_signals; j++) {
			const ge_obs_signal *sig = &so->signals[j];
			char sg[16], full[24];
			gc_signal_format(sig->sig, sg, sizeof sg);
			snprintf(full, sizeof full, "%s%s", sys ? sys : "", sg);
			signal_insert(a, full);
			if (sig->has_phase) {
				a->phases++;
				if (sig->half_cycle)
					a->half_cycles++;
			}
			if (sig->has_cnr && sig->cnr > 0.0) {
				size_t k = 0;
				while (k < acc->ncnr && strcmp(acc->cnr[k].sig, sg))
					k++;
				if (k == acc->ncnr) {
					mh_sky_cnr *q = realloc(acc->cnr, (acc->ncnr + 1) * sizeof *q);
					if (!q) {
						a->oom = true;
						continue;
					}
					acc->cnr = q;
					acc->cnr[k] = (mh_sky_cnr){0};
					snprintf(acc->cnr[k].sig, sizeof acc->cnr[k].sig, "%s", sg);
					acc->ncnr++;
				}
				mh_sky_cnr *c = &acc->cnr[k];
				GROW(c->v, c->n, c->cap, a);
				if (c->n < c->cap)
					c->v[c->n++] = sig->cnr;
			}
			if (sig->slip)
				acc->slips++;
		}
		if (a->has_station) {
			bool have = false;
			double pos[3];
			const ge_ephemeris *eph = ge_nav_store_select(&a->feeder.nav, so->sat, t_tx);
			if (eph) {
				ge_sat_state st = ge_eph_state(eph, t_tx);
				memcpy(pos, st.pos, sizeof pos);
				have = true;
			} else if (a->shared) {
				pthread_mutex_lock(&a->shared->mu);
				const ge_ephemeris *g = ge_nav_store_select(&a->shared->nav, so->sat, t_tx);
				if (g) {
					ge_sat_state st = ge_eph_state(g, t_tx);
					memcpy(pos, st.pos, sizeof pos);
					have = true;
				}
				pthread_mutex_unlock(&a->shared->mu);
			}
			if (have) {
				double az, el;
				ge_azimuth_elevation(&a->geo, a->station, pos, &az, &el);
				/* to_degrees().rem_euclid(360.0) */
				double d = az * (180.0 / 3.14159265358979323846); /* f64::to_degrees */
				double r = fmod(d, 360.0);
				if (r < 0)
					r += 360.0;
				acc->has_az = true;
				acc->az = r;
				acc->el = el * (180.0 / 3.14159265358979323846);
			}
		}
	}
}

void mh_sky_push(mh_sky *a, const uint8_t *data, size_t n, int64_t now_ms)
{
	mh_sky_push_at(a, data, n, now_ms, now_ms);
}

void mh_sky_push_at(mh_sky *a, const uint8_t *data, size_t n, int64_t utc_ms, int64_t arrival_ms)
{
	if (a->window_start_ms == 0)
		a->window_start_ms = arrival_ms;
	/* Suite des messages : salves séparées par un silence > 150 ms. */
	if (gc_framer_push(&a->framer, data, n) != GC_OK)
		a->oom = true;
	gc_frame f;
	while (gc_framer_next_frame(&a->framer, &f) == GC_OK) {
		uint16_t t = gc_frame_msg_type(f.raw, f.len);
		if (a->last_frame_ms > 0 && arrival_ms - a->last_frame_ms > 150 && a->nburst)
			close_burst(a);
		if (!a->nburst)
			times_push(a, &a->burst_starts, arrival_ms);
		GROW(a->burst, a->nburst, a->cap_burst, a);
		if (a->nburst < a->cap_burst)
			a->burst[a->nburst++] = t;
		times_push(a, &a->type_times[t], arrival_ms);
		a->last_frame_ms = arrival_ms;
	}
	/* Observations : éphémérides et époques MSM. */
	ge_epoch now = ge_epoch_from_unix_utc((double)utc_ms / 1000.0, nullptr);
	ge_epoch_obs *eps = nullptr;
	size_t ne = 0;
	if (ge_feeder_push(&a->feeder, data, n, now, &eps, &ne) != GC_OK)
		a->oom = true;
	for (size_t i = 0; i < ne; i++) {
		station_id_insert(a, eps[i].station_id);
		if (!a->has_primary) {
			a->has_primary = true;
			a->primary_id = eps[i].station_id;
		}
		if (a->primary_id == eps[i].station_id)
			on_epoch(a, &eps[i]);
		ge_epoch_obs_free(&eps[i]);
	}
	free(eps);
	/* Nouvelles éphémérides du flux : versées au magasin commun. */
	if (a->shared) {
		size_t len = ge_nav_store_len(&a->feeder.nav);
		if (len != a->shared_sync_n) {
			a->shared_sync_n = len;
			size_t total = 0;
			(void)ge_nav_store_sats(&a->feeder.nav, nullptr, 0, &total);
			gc_sat *ss = calloc(total ? total : 1, sizeof *ss);
			if (!ss) {
				a->oom = true;
				return;
			}
			size_t ns = ge_nav_store_sats(&a->feeder.nav, ss, total, &total);
			pthread_mutex_lock(&a->shared->mu);
			for (size_t i = 0; i < ns; i++) {
				const ge_ephemeris *e;
				for (size_t k = 0; (e = ge_nav_store_all(&a->feeder.nav, ss[i], k)); k++) {
					bool added;
					if (ge_nav_store_insert(&a->shared->nav, e, &added) != GC_OK)
						a->oom = true;
				}
			}
			pthread_mutex_unlock(&a->shared->mu);
			free(ss);
		}
	}
}

void mh_sky_intervals(const int64_t *t, size_t n, bool *has, double *mean, double *jitter)
{
	*has = n >= 2;
	if (!*has)
		return;
	size_t m = n - 1;
	double s = 0.0;
	for (size_t i = 0; i < m; i++)
		s += (double)(t[i + 1] - t[i]) / 1000.0;
	double mu = s / (double)m, v = 0.0;
	for (size_t i = 0; i < m; i++) {
		double x = (double)(t[i + 1] - t[i]) / 1000.0 - mu;
		v += x * x;
	}
	v /= (double)m;
	*mean = round(mu * 1000.0) / 1000.0;
	*jitter = round(sqrt(v) * 1000.0) / 1000.0;
}

static int dbl_cmp(const void *x, const void *y)
{
	double a = *(const double *)x, b = *(const double *)y;
	return a < b ? -1 : a > b;
}

void mh_sky_epoch_grid(const double *f, size_t n, bool has_cadence, double cadence, bool *has, double *grid,
		       double *median, double *worst)
{
	*has = n > 0;
	if (!n)
		return;
	double g = 1.0;
	if (has_cadence && cadence < 0.9) {
		static const double c[4] = {0.1, 0.2, 0.25, 0.5};
		g = c[0];
		for (int k = 1; k < 4; k++) /* min_by : le premier à égalité */
			if (fabs(c[k] - cadence) < fabs(g - cadence))
				g = c[k];
	}
	double *s = malloc(n * sizeof *s);
	if (s) {
		memcpy(s, f, n * sizeof *s);
		qsort(s, n, sizeof *s, dbl_cmp);
		*median = round(s[n / 2] * 1000.0) / 1000.0;
		free(s);
	} else {
		*median = 0;
	}
	double w = 0.0;
	bool first = true;
	for (size_t i = 0; i < n; i++) { /* max_by : le dernier à égalité */
		double k = round(f[i] / g), d = f[i] - k * g;
		if (first || fabs(d) >= fabs(w)) {
			w = d;
			first = false;
		}
	}
	*grid = g;
	*worst = round(w * 1000.0) / 1000.0;
}

static void put_opt(json_t *o, const char *k, bool has, double v)
{
	json_object_set_new(o, k, has ? json_real(v) : json_null());
}

void mh_sky_window_free(mh_sky_window *w)
{
	for (size_t i = 0; i < w->n; i++) {
		free(w->s[i].cnr_key);
		free(w->s[i].cnr_val);
	}
	free(w->s);
	mh_buf_free(&w->sats_json);
	mh_buf_free(&w->suite_json);
	memset(w, 0, sizeof *w);
}

typedef struct {
	const mh_sky *a;
} elev_ctx;

static bool elevation_of(gc_sat s, void *ctx, double *out)
{
	const mh_sky *a = ((elev_ctx *)ctx)->a;
	for (size_t i = 0; i < a->nsats; i++)
		if (a->sats[i].sat.sys == s.sys && a->sats[i].sat.prn == s.prn && a->sats[i].has_az) {
			*out = a->sats[i].el;
			return true;
		}
	return false;
}

static int sat_name_cmp(const void *x, const void *y)
{
	const mh_sky_acc *a = x, *b = y;
	char p[16], q[16];
	gc_sat_format(a->sat, p, sizeof p);
	gc_sat_format(b->sat, q, sizeof q);
	return strcmp(p, q);
}

static int cnr_key_cmp(const void *x, const void *y)
{
	return strcmp(((const mh_sky_cnr *)x)->sig, ((const mh_sky_cnr *)y)->sig);
}

static json_t *sigqc_json(const ge_sigqc_window *q)
{
	json_t *o = json_object(), *m = json_object(), *ms = json_object();
	for (size_t i = 0; i < q->n_mp_rms_m; i++)
		json_object_set_new(m, q->mp_rms_m[i].key, json_real(q->mp_rms_m[i].value));
	for (size_t i = 0; i < q->n_mp_rms_sys_m; i++)
		json_object_set_new(ms, q->mp_rms_sys_m[i].key, json_real(q->mp_rms_sys_m[i].value));
	json_object_set_new(o, "mp_rms_m", m);
	json_object_set_new(o, "mp_rms_sys_m", ms);
	put_opt(o, "slips_per_1000", q->has_slips_per_1000, q->slips_per_1000);
	json_object_set_new(o, "slips", json_integer((json_int_t)q->slips));
	json_object_set_new(o, "phases", json_integer((json_int_t)q->phases));
	put_opt(o, "completeness", q->has_completeness, q->completeness);
	json_object_set_new(o, "epochs", json_integer(q->epochs));
	json_object_set_new(o, "observed", json_integer(q->observed));
	json_object_set_new(o, "expected", json_integer(q->expected));
	json_object_set_new(o, "igs_ok", q->has_igs_ok ? json_boolean(q->igs_ok) : json_null());
	return o;
}

int mh_sky_close_window(mh_sky *a, int64_t now_ms, mh_sky_window *w)
{
	memset(w, 0, sizeof *w);
	mh_buf_init(&w->sats_json, 0);
	mh_buf_init(&w->suite_json, 0);
	close_burst(a);
	/* (!sats.is_empty()).then(|| sigqc.close(élévations)) : sinon l'accumulateur continue */
	bool has_sigqc = a->nsats > 0;
	ge_sigqc_window q = {0};
	elev_ctx ec = {a};
	if (has_sigqc && ge_signal_qc_close(&a->sigqc, elevation_of, &ec, &q) != GC_OK)
		a->oom = true;
	/* satellites, triés par nom */
	if (a->nsats > 1)
		qsort(a->sats, a->nsats, sizeof *a->sats, sat_name_cmp);
	json_t *sats = json_array();
	w->s = calloc(a->nsats ? a->nsats : 1, sizeof *w->s);
	if (!sats || !w->s)
		a->oom = true;
	for (size_t i = 0; sats && w->s && i < a->nsats; i++) {
		mh_sky_acc *s = &a->sats[i];
		char name[16];
		gc_sat_format(s->sat, name, sizeof name);
		json_t *o = json_object(), *c = json_object();
		json_object_set_new(o, "sat", json_string(name));
		const char *sys = gc_constellation_code(s->sat.sys);
		json_object_set_new(o, "sys", json_string(sys ? sys : ""));
		put_opt(o, "az", s->has_az, round(s->az * 10.0) / 10.0);
		put_opt(o, "el", s->has_az, round(s->el * 10.0) / 10.0);
		if (s->ncnr > 1)
			qsort(s->cnr, s->ncnr, sizeof *s->cnr, cnr_key_cmp);
		mh_sat_snap *sn = &w->s[w->n++];
		snprintf(sn->sat, sizeof sn->sat, "%s", name);
		sn->cnr_key = calloc(s->ncnr ? s->ncnr : 1, sizeof *sn->cnr_key);
		sn->cnr_val = calloc(s->ncnr ? s->ncnr : 1, sizeof *sn->cnr_val);
		for (size_t k = 0; k < s->ncnr && sn->cnr_key && sn->cnr_val; k++) {
			qsort(s->cnr[k].v, s->cnr[k].n, sizeof(double), dbl_cmp); /* total_cmp (valeurs > 0) */
			double med = round(s->cnr[k].v[s->cnr[k].n / 2] * 10.0) / 10.0;
			json_object_set_new(c, s->cnr[k].sig, json_real(med));
			snprintf(sn->cnr_key[k], sizeof sn->cnr_key[0], "%s", s->cnr[k].sig);
			sn->cnr_val[k] = med;
			sn->ncnr++;
		}
		json_object_set_new(o, "cnr", c);
		json_object_set_new(o, "n", json_integer(s->n));
		json_object_set_new(o, "slips", json_integer(s->slips));
		json_array_append_new(sats, o);
	}
	/* suite */
	uint32_t total = 0, best = 0;
	const char *pattern = "";
	for (size_t i = 0; i < a->nbursts; i++) {
		total += a->bursts[i].n;
		if (a->bursts[i].n > best || (a->bursts[i].n == best && best && strcmp(a->bursts[i].key, pattern) < 0)) {
			best = a->bursts[i].n;
			pattern = a->bursts[i].key;
		}
	}
	bool has_cad;
	double cadence = 0, jitter = 0;
	mh_sky_intervals(a->burst_starts.t, a->burst_starts.n, &has_cad, &cadence, &jitter);
	int64_t span = now_ms - a->window_start_ms;
	double span_s = (double)(span < 1 ? 1 : span) / 1000.0;
	json_t *suite = json_object(), *types = json_object();
	for (unsigned t = 0; t < MH_SKY_TYPES; t++) {
		mh_sky_times *tt = &a->type_times[t];
		if (!tt->n)
			continue;
		json_t *ts = json_object();
		json_object_set_new(ts, "n", json_integer((json_int_t)tt->n));
		if (tt->n >= 2) {
			bool h;
			double m, j;
			mh_sky_intervals(tt->t, tt->n, &h, &m, &j);
			json_object_set_new(ts, "interval_s", json_real(m));
		} else {
			json_object_set_new(ts, "interval_s", json_real(span_s));
		}
		char k[8];
		snprintf(k, sizeof k, "%u", t);
		json_object_set_new(types, k, ts);
	}
	bool has_grid;
	double grid = 0, med = 0, worst = 0;
	mh_sky_epoch_grid(a->fracs, a->nfracs, has_cad, cadence, &has_grid, &grid, &med, &worst);
	json_object_set_new(suite, "pattern", json_string(pattern));
	json_object_set_new(suite, "pattern_share", json_real(total ? (double)best / (double)total : 0.0));
	json_object_set_new(suite, "bursts", json_integer(total));
	put_opt(suite, "cadence_s", has_cad, cadence);
	put_opt(suite, "jitter_s", has_cad, jitter);
	json_object_set_new(suite, "types", types);
	put_opt(suite, "epoch_grid_s", has_grid, grid);
	put_opt(suite, "epoch_fraction_s", has_grid, med);
	put_opt(suite, "epoch_off_grid_s", has_grid, worst);
	json_object_set_new(suite, "phases", json_integer(a->phases));
	json_object_set_new(suite, "half_cycles", json_integer(a->half_cycles));
	json_t *sg = json_array();
	for (size_t i = 0; i < a->nsignals; i++)
		json_array_append_new(sg, json_string(a->signals[i]));
	json_object_set_new(suite, "signals", sg);
	if (has_sigqc) /* skip_serializing_if = "Option::is_none" */
		json_object_set_new(suite, "sigqc", sigqc_json(&q));
	if (a->nstation_ids) { /* skip_serializing_if = "Vec::is_empty" */
		json_t *ids = json_array();
		for (size_t i = 0; i < a->nstation_ids; i++)
			json_array_append_new(ids, json_integer(a->station_ids[i]));
		json_object_set_new(suite, "station_ids", ids);
	}
	w->bursts = total;
	if (!sats || mh_json_dump(sats, &w->sats_json) != 0 || !suite || mh_json_dump(suite, &w->suite_json) != 0)
		a->oom = true;
	json_decref(sats);
	json_decref(suite);
	free(q.mp_rms_m);
	free(q.mp_rms_sys_m);
	/* remise à zéro */
	for (size_t i = 0; i < a->nsats; i++)
		acc_free(&a->sats[i]);
	a->nsats = 0;
	for (size_t i = 0; i < a->nbursts; i++)
		free(a->bursts[i].key);
	a->nbursts = 0;
	a->burst_starts.n = 0;
	for (unsigned t = 0; t < MH_SKY_TYPES; t++)
		a->type_times[t].n = 0;
	a->nfracs = 0;
	a->phases = 0;
	a->half_cycles = 0;
	a->nsignals = 0;
	a->nstation_ids = 0;
	a->window_start_ms = now_ms;
	bool bad = a->oom;
	a->oom = false;
	if (bad) {
		mh_sky_window_free(w);
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ doublons */

#define DUP_MIN_COMMON 30
#define DUP_MIN_EQUAL_RATIO 0.8
#define DUP_STREAK 3

void mh_sky_cnr_overlap(const mh_sat_snap *a, size_t na, const mh_sat_snap *b, size_t nb, size_t *common,
			size_t *equal)
{
	*common = *equal = 0;
	for (size_t i = 0; i < na; i++) {
		const mh_sat_snap *sb = nullptr;
		/* idx: HashMap<&str, &SatSnap> : la dernière entrée d'un même nom gagne */
		for (size_t j = 0; j < nb; j++)
			if (!strcmp(a[i].sat, b[j].sat))
				sb = &b[j];
		if (!sb)
			continue;
		for (size_t k = 0; k < a[i].ncnr; k++)
			for (size_t m = 0; m < sb->ncnr; m++)
				if (!strcmp(a[i].cnr_key[k], sb->cnr_key[m])) {
					(*common)++;
					if (round(a[i].cnr_val[k] * 10.0) == round(sb->cnr_val[m] * 10.0))
						(*equal)++;
					break;
				}
	}
}

bool mh_sky_coarse_cnr(const mh_sat_snap *a, size_t n)
{
	size_t k = 0;
	for (size_t i = 0; i < n; i++)
		for (size_t j = 0; j < a[i].ncnr; j++) {
			k++;
			double v = a[i].cnr_val[j];
			if (fabs(round(v * 2.0) - v * 2.0) > 1e-6)
				return false;
		}
	return k > 0;
}

bool mh_sky_looks_duplicated(size_t common, size_t equal, bool strict)
{
	if (strict)
		return common >= DUP_MIN_COMMON && equal == common;
	return common >= DUP_MIN_COMMON && (double)equal >= DUP_MIN_EQUAL_RATIO * (double)common;
}

struct mh_dup_entry {
	char *mp; /* chaînes du tas, sans limite de longueur (String du Rust) */
	int64_t at;
	char *fp;
	mh_sat_snap *sats;
	size_t n;
	char *group; /* nullptr : None */
	/* série en cours et alerte levée */
	char *streak_other; /* nullptr : pas de série */
	uint32_t streak;
	bool alerted;
};

void mh_dup_init(mh_dup_watch *w)
{
	memset(w, 0, sizeof *w);
}

static void snaps_free(mh_sat_snap *s, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		free(s[i].cnr_key);
		free(s[i].cnr_val);
	}
	free(s);
}

void mh_dup_free(mh_dup_watch *w)
{
	for (size_t i = 0; i < w->n; i++) {
		free(w->e[i].mp);
		free(w->e[i].fp);
		free(w->e[i].group);
		free(w->e[i].streak_other);
		snaps_free(w->e[i].sats, w->e[i].n);
	}
	free(w->e);
	memset(w, 0, sizeof *w);
}

static int str_ptr_cmp(const void *x, const void *y)
{
	return strcmp(*(const char *const *)x, *(const char *const *)y);
}

/* Liste triée des satellites, jointe par des virgules (à libérer). */
static char *fingerprint(const mh_sat_snap *s, size_t n)
{
	const char **v = calloc(n ? n : 1, sizeof *v);
	mh_buf b;
	mh_buf_init(&b, 0);
	if (!v)
		return nullptr;
	for (size_t i = 0; i < n; i++)
		v[i] = s[i].sat;
	qsort(v, n, sizeof *v, str_ptr_cmp);
	for (size_t i = 0; i < n; i++)
		mh_buf_putf(&b, "%s%s", i ? "," : "", v[i]);
	mh_buf_putc(&b, 0);
	free(v);
	if (mh_buf_failed(&b)) {
		mh_buf_free(&b);
		return nullptr;
	}
	return mh_buf_steal(&b, nullptr);
}

static mh_sat_snap *snaps_copy(const mh_sat_snap *s, size_t n)
{
	mh_sat_snap *c = calloc(n ? n : 1, sizeof *c);
	for (size_t i = 0; c && i < n; i++) {
		c[i] = s[i];
		c[i].cnr_key = calloc(s[i].ncnr ? s[i].ncnr : 1, sizeof *c[i].cnr_key);
		c[i].cnr_val = calloc(s[i].ncnr ? s[i].ncnr : 1, sizeof *c[i].cnr_val);
		if (!c[i].cnr_key || !c[i].cnr_val) {
			snaps_free(c, i + 1);
			return nullptr;
		}
		memcpy(c[i].cnr_key, s[i].cnr_key, s[i].ncnr * sizeof *c[i].cnr_key);
		memcpy(c[i].cnr_val, s[i].cnr_val, s[i].ncnr * sizeof *c[i].cnr_val);
	}
	return c;
}

int mh_dup_observe(mh_dup_watch *w, const char *mp, int64_t at_ms, const mh_sat_snap *sats, size_t n,
		   int64_t max_age_ms, const char *group, mh_dup_verdict *out)
{
	*out = (mh_dup_verdict){.kind = MH_DUP_DISTINCT};
	char *fp = fingerprint(sats, n);
	if (!fp)
		return -1;
	bool coarse = mh_sky_coarse_cnr(sats, n);
	const char *best = nullptr; /* mp d'une entrée : stable jusqu'à mh_dup_free */
	size_t bc = 0, be = 0;
	for (size_t i = 0; i < w->n; i++) {
		mh_dup_entry *o = &w->e[i];
		if (!o->fp || !strcmp(o->mp, mp) || strcmp(o->fp, fp) || llabs(at_ms - o->at) > max_age_ms)
			continue;
		bool same_antenna = group && o->group && !strcmp(group, o->group);
		bool strict = same_antenna || coarse || mh_sky_coarse_cnr(o->sats, o->n);
		size_t c, e;
		mh_sky_cnr_overlap(sats, n, o->sats, o->n, &c, &e);
		if (mh_sky_looks_duplicated(c, e, strict) && (!best || e > be)) {
			best = o->mp;
			bc = c;
			be = e;
		}
	}
	/* self.last.insert(mp, …) */
	mh_dup_entry *me = nullptr;
	for (size_t i = 0; i < w->n && !me; i++)
		if (!strcmp(w->e[i].mp, mp))
			me = &w->e[i];
	if (!me) {
		if (w->n == w->cap) {
			size_t nc = w->cap ? w->cap * 2 : 8;
			mh_dup_entry *q = realloc(w->e, nc * sizeof *q);
			if (!q) {
				free(fp);
				return -1;
			}
			w->e = q;
			w->cap = nc;
		}
		char *m = strdup(mp);
		if (!m) {
			free(fp);
			return -1;
		}
		me = &w->e[w->n++];
		memset(me, 0, sizeof *me);
		me->mp = m;
	}
	mh_sat_snap *copy = snaps_copy(sats, n);
	char *g = group ? strdup(group) : nullptr;
	if (!copy || (group && !g)) {
		if (copy)
			snaps_free(copy, n);
		free(g);
		free(fp);
		return -1;
	}
	free(me->fp);
	snaps_free(me->sats, me->n);
	me->fp = fp;
	me->sats = copy;
	me->n = n;
	me->at = at_ms;
	free(me->group);
	me->group = g;
	if (!best) {
		free(me->streak_other);
		me->streak_other = nullptr;
		if (me->alerted) {
			me->alerted = false;
			out->kind = MH_DUP_CLEARED;
		} else {
			out->kind = MH_DUP_DISTINCT;
		}
		return 0;
	}
	if (!me->streak_other || strcmp(me->streak_other, best)) {
		char *so = strdup(best);
		if (!so)
			return -1;
		free(me->streak_other);
		me->streak_other = so;
		me->streak = 0;
	}
	me->streak++;
	if (me->streak >= DUP_STREAK) {
		me->alerted = true;
		out->kind = MH_DUP_DUPLICATE;
		out->other = best;
		out->common = bc;
		out->equal = be;
	} else {
		out->kind = MH_DUP_PENDING;
	}
	return 0;
}
