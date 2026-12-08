/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Combinaison de flux SSR, accès à la base : port de crates/hub/src/ssr.rs (voir ssr_db.h).
 */
#include "ssr_db.h"

#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chrono.h"
#include "json.h"
#include "log.h"
#include "ppp.h"

#include "mh_common.h"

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

static void warn_db(const PGresult *r, const char *what)
{
	const char *m = r ? PQresultErrorField(r, PG_DIAG_MESSAGE_PRIMARY) : nullptr;
	mh_warn("%s : %s", what, m ? m : "base injoignable");
}

/* f64 en paramètre texte : relu exactement par float8in (NaN et infinis compris). */
static const char *f8(double v, char b[32])
{
	if (isnan(v))
		return "NaN";
	if (isinf(v))
		return v > 0 ? "Infinity" : "-Infinity";
	snprintf(b, 32, "%.17g", v);
	return b;
}

static char *dup_col(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? nullptr : strdup(PQgetvalue(r, i, c));
}

static bool col_true(const PGresult *r, int i, int c)
{
	return PQgetvalue(r, i, c)[0] == 't';
}

static double col_f(const PGresult *r, int i, int c)
{
	return strtod(PQgetvalue(r, i, c), nullptr);
}

static int32_t col_i32(const PGresult *r, int i, int c)
{
	return (int32_t)strtol(PQgetvalue(r, i, c), nullptr, 10);
}

/* ---- configuration et sources ---- */

int mh_ssr_config_load(mh_db *db, mh_ssr_config *c, mh_buf *err)
{
	*c = (mh_ssr_config){0};
	PGresult *r = mh_q(
		db,
		"SELECT enabled, output_mountpoint, output_password, update_interval_s, max_clock_dev_m, max_orbit_dev_m,\n"
		"                min_providers, phase_bias_from, provider_id, solution_id, ppp_mountpoint, ppp_interval_s,\n"
		"                ppp_log_interval_s, ppp_offset_warn_m, ppp_ar, atmo_enabled, ppp_iono_constraint,\n"
		"                eph_enabled, eph_mountpoint, ginan_enabled, ginan_mountpoint, ginan_orbit_mountpoint\n"
		"           FROM ssr_config WHERE id = 1",
		0, nullptr, nullptr);
	int rc = -1;
	if (!mh_db_ok(r)) {
		db_err(r, err);
		goto out;
	}
	if (PQntuples(r) < 1) {
		mh_buf_puts(err, "no rows returned by a query that expected to return at least one row");
		goto out;
	}
	/* colonnes Option : phase_bias_from (7), ppp_mountpoint (10), ginan_orbit_mountpoint (21) */
	for (int k = 0; k < 22; k++)
		if (k != 7 && k != 10 && k != 21 && PQgetisnull(r, 0, k)) {
			mh_buf_putf(err, "error occurred while decoding column %d: unexpected null", k);
			goto out;
		}
	c->enabled = col_true(r, 0, 0);
	c->output_mountpoint = strdup(PQgetvalue(r, 0, 1));
	c->output_password = strdup(PQgetvalue(r, 0, 2));
	c->update_interval_s = col_f(r, 0, 3);
	c->max_clock_dev_m = col_f(r, 0, 4);
	c->max_orbit_dev_m = col_f(r, 0, 5);
	c->min_providers = col_i32(r, 0, 6);
	c->phase_bias_from = dup_col(r, 0, 7);
	c->provider_id = col_i32(r, 0, 8);
	c->solution_id = col_i32(r, 0, 9);
	c->ppp_mountpoint = dup_col(r, 0, 10);
	c->ppp_interval_s = col_f(r, 0, 11);
	c->ppp_log_interval_s = col_f(r, 0, 12);
	c->ppp_offset_warn_m = col_f(r, 0, 13);
	c->ppp_ar = col_true(r, 0, 14);
	c->atmo_enabled = col_true(r, 0, 15);
	c->ppp_iono_constraint = col_true(r, 0, 16);
	c->eph_enabled = col_true(r, 0, 17);
	c->eph_mountpoint = strdup(PQgetvalue(r, 0, 18));
	c->ginan_enabled = col_true(r, 0, 19);
	c->ginan_mountpoint = strdup(PQgetvalue(r, 0, 20));
	c->ginan_orbit_mountpoint = dup_col(r, 0, 21);
	if (!c->output_mountpoint || !c->output_password || !c->eph_mountpoint || !c->ginan_mountpoint ||
	    (!PQgetisnull(r, 0, 7) && !c->phase_bias_from) || (!PQgetisnull(r, 0, 10) && !c->ppp_mountpoint) ||
	    (!PQgetisnull(r, 0, 21) && !c->ginan_orbit_mountpoint)) {
		mh_buf_puts(err, "mémoire");
		mh_ssr_config_free(c);
		goto out;
	}
	rc = 0;
out:
	PQclear(r);
	return rc;
}

void mh_ssr_sources_free(mh_ssr_source *s, size_t n)
{
	for (size_t i = 0; i < n; i++)
		mh_ssr_source_free(&s[i]);
	free(s);
}

int mh_ssr_sources_load(mh_db *db, bool enabled_only, mh_ssr_source **out, size_t *n, mh_buf *err)
{
	*out = nullptr;
	*n = 0;
	PGresult *r = enabled_only
			      ? mh_q(db,
				     "SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, "
				     "failover_group, priority, tls FROM ssr_sources WHERE enabled ORDER BY id",
				     0, nullptr, nullptr)
			      : mh_q(db,
				     "SELECT id, name, kind, host, port, mountpoint, auth_env, username, password, weight, enabled, "
				     "failover_group, priority, tls FROM ssr_sources ORDER BY id",
				     0, nullptr, nullptr);
	int rc = -1;
	if (!mh_db_ok(r)) {
		db_err(r, err);
		goto out;
	}
	int nr = PQntuples(r);
	mh_ssr_source *v = calloc((size_t)nr + 1, sizeof *v);
	if (!v) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	for (int i = 0; i < nr; i++) {
		/* colonnes Option : host (3), port (4), auth_env (6), username (7), password (8),
		 * failover_group (11) */
		for (int k = 0; k < 14; k++)
			if (k != 3 && k != 4 && k != 6 && k != 7 && k != 8 && k != 11 && PQgetisnull(r, i, k)) {
				mh_buf_putf(err, "error occurred while decoding column %d: unexpected null", k);
				mh_ssr_sources_free(v, (size_t)nr);
				goto out;
			}
		mh_ssr_source *s = &v[i];
		s->id = mh_db_i64(r, i, 0);
		s->name = strdup(PQgetvalue(r, i, 1));
		s->kind = strdup(PQgetvalue(r, i, 2));
		s->host = dup_col(r, i, 3);
		s->has_port = !PQgetisnull(r, i, 4);
		s->port = s->has_port ? col_i32(r, i, 4) : 0;
		s->mountpoint = strdup(PQgetvalue(r, i, 5));
		s->auth_env = dup_col(r, i, 6);
		s->username = dup_col(r, i, 7);
		s->password = dup_col(r, i, 8);
		s->weight = col_f(r, i, 9);
		s->enabled = col_true(r, i, 10);
		s->failover_group = dup_col(r, i, 11);
		s->priority = col_i32(r, i, 12);
		s->tls = col_true(r, i, 13);
		if (!s->name || !s->kind || !s->mountpoint || (!PQgetisnull(r, i, 3) && !s->host) ||
		    (!PQgetisnull(r, i, 6) && !s->auth_env) || (!PQgetisnull(r, i, 7) && !s->username) ||
		    (!PQgetisnull(r, i, 8) && !s->password) || (!PQgetisnull(r, i, 11) && !s->failover_group)) {
			mh_buf_puts(err, "mémoire");
			mh_ssr_sources_free(v, (size_t)nr);
			goto out;
		}
	}
	*out = v;
	*n = (size_t)nr;
	rc = 0;
out:
	PQclear(r);
	return rc;
}

/* ---- états des sources ---- */

void mh_ssr_stats_free(mh_ssr_stats *s)
{
	free(s->msg_counts);
	free(s->crs_announced);
	*s = (mh_ssr_stats){0};
}

int mh_ssr_stats_copy(const mh_ssr_stats *s, mh_ssr_stats *out)
{
	*out = *s;
	out->msg_counts = nullptr;
	out->crs_announced = nullptr;
	out->cap_msg_counts = s->n_msg_counts;
	if (s->n_msg_counts) {
		out->msg_counts = malloc(s->n_msg_counts * sizeof *out->msg_counts);
		if (!out->msg_counts) {
			*out = (mh_ssr_stats){0};
			return -1;
		}
		memcpy(out->msg_counts, s->msg_counts, s->n_msg_counts * sizeof *out->msg_counts);
	}
	if (s->crs_announced && !(out->crs_announced = strdup(s->crs_announced))) {
		mh_ssr_stats_free(out);
		return -1;
	}
	return 0;
}

int mh_ssr_stats_count(mh_ssr_stats *s, uint16_t type)
{
	size_t lo = 0, hi = s->n_msg_counts;
	while (lo < hi) {
		size_t m = lo + (hi - lo) / 2;
		if (s->msg_counts[m].type < type)
			lo = m + 1;
		else
			hi = m;
	}
	if (lo < s->n_msg_counts && s->msg_counts[lo].type == type) {
		s->msg_counts[lo].n++;
		return 0;
	}
	if (s->n_msg_counts == s->cap_msg_counts) {
		size_t cap = s->cap_msg_counts ? s->cap_msg_counts * 2 : 16;
		mh_ssr_msg_count *v = realloc(s->msg_counts, cap * sizeof *v);
		if (!v)
			return -1;
		s->msg_counts = v;
		s->cap_msg_counts = cap;
	}
	memmove(&s->msg_counts[lo + 1], &s->msg_counts[lo], (s->n_msg_counts - lo) * sizeof *s->msg_counts);
	s->msg_counts[lo] = (mh_ssr_msg_count){type, 1};
	s->n_msg_counts++;
	return 0;
}

void mh_ssr_set_source_status(mh_db *db, int64_t id, const char *status, const char *detail)
{
	char ib[24];
	snprintf(ib, sizeof ib, "%" PRId64, id);
	const char *v[3] = {ib, status, detail};
	PGresult *r = mh_q(db,
			   "INSERT INTO ssr_source_state (source_id, status, detail, updated_at, since)\n"
			   "         VALUES ($1, $2, $3, now(), now())\n"
			   "         ON CONFLICT (source_id) DO UPDATE SET\n"
			   "            status = EXCLUDED.status, detail = EXCLUDED.detail, updated_at = now(),\n"
			   "            since = CASE WHEN ssr_source_state.status = EXCLUDED.status THEN "
			   "ssr_source_state.since ELSE now() END",
			   3, v, nullptr);
	if (!mh_db_ok(r)) {
		char w[64];
		snprintf(w, sizeof w, "état de la source %" PRId64, id);
		warn_db(r, w);
	}
	PQclear(r);
}

/* Horodate::from_timestamp_millis en paramètre timestamptz (RFC 3339, UTC). */
/* Horodate::from_timestamp_millis (None hors des années de chrono), puis le texte que sqlx
 * enverrait à PostgreSQL. */
static bool ts_ms(int64_t ms, char out[64])
{
	int64_t sec = ms / 1000, r = ms % 1000;
	if (r < 0) {
		r += 1000;
		sec--;
	}
	char tmp[64];
	if (!mh_chrono_ser(sec, (int32_t)(r * 1000000), tmp))
		return false;
	return mh_chrono_pg(sec, (int32_t)(r * 1000000), out);
}

int mh_ssr_store_source_stats(mh_db *db, const mh_ssr_source *src, const char *status, const mh_ssr_stats *s,
			      mh_buf *err)
{
	char b[22][64];
	const char *v[22] = {0};
	snprintf(b[0], 64, "%" PRId64, src->id);
	v[0] = b[0];
	v[1] = status;
	v[2] = s->last_rx_ms > 0 && ts_ms(s->last_rx_ms, b[2]) ? b[2] : nullptr;
	snprintf(b[3], 64, "%" PRId64, (int64_t)s->bytes);
	snprintf(b[4], 64, "%" PRId64, (int64_t)s->frames);
	snprintf(b[5], 64, "%" PRId64, (int64_t)s->messages);
	v[3] = b[3];
	v[4] = b[4];
	v[5] = b[5];
	mh_buf mc;
	mh_buf_init(&mc, 0);
	mh_buf_putc(&mc, '{');
	for (size_t i = 0; i < s->n_msg_counts; i++)
		mh_buf_putf(&mc, "%s\"%u\":%" PRIu64, i ? "," : "", (unsigned)s->msg_counts[i].type, s->msg_counts[i].n);
	mh_buf_putc(&mc, '}');
	if (mh_buf_failed(&mc)) {
		mh_buf_free(&mc);
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	v[6] = mc.data;
	const size_t counts[6] = {s->n_sats, s->n_orbit, s->n_clock, s->n_code_bias, s->n_phase_bias, s->n_eph};
	for (int k = 0; k < 6; k++) {
		snprintf(b[7 + k], 64, "%" PRId32, (int32_t)(uint32_t)counts[k]);
		v[7 + k] = b[7 + k];
	}
	v[13] = s->has_age_orbit ? f8(s->age_orbit_s, b[13]) : nullptr;
	v[14] = s->has_age_clock ? f8(s->age_clock_s, b[14]) : nullptr;
	if (s->has_provider_id) {
		snprintf(b[15], 64, "%u", (unsigned)s->provider_id);
		v[15] = b[15];
	}
	if (s->has_solution_id) {
		snprintf(b[16], 64, "%u", (unsigned)s->solution_id);
		v[16] = b[16];
	}
	int ap = mh_ssr_auth_present(src);
	v[17] = ap < 0 ? nullptr : ap ? "true" : "false";
	v[18] = s->crs_announced;
	v[19] = s->crs_check;
	snprintf(b[20], 64, "%" PRId64, (int64_t)s->stale_rejected);
	snprintf(b[21], 64, "%" PRId64, (int64_t)s->older_ignored);
	v[20] = b[20];
	v[21] = b[21];
	PGresult *r = mh_q(
		db,
		"INSERT INTO ssr_source_state (source_id, status, detail, updated_at, since, last_rx_at, bytes, frames, "
		"messages,\n"
		"            msg_counts, n_sats, n_orbit, n_clock, n_code_bias, n_phase_bias, n_eph, age_orbit_s, age_clock_s, "
		"provider_id, solution_id,\n"
		"            auth_present, crs_announced, crs_check, stale_rejected, older_ignored)\n"
		"         VALUES ($1, $2, NULL, now(), now(), $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, "
		"$17, $18, $19, $20, $21, $22)\n"
		"         ON CONFLICT (source_id) DO UPDATE SET\n"
		"            status = EXCLUDED.status, detail = NULL, updated_at = now(),\n"
		"            since = CASE WHEN ssr_source_state.status = EXCLUDED.status THEN ssr_source_state.since ELSE "
		"now() END,\n"
		"            last_rx_at = EXCLUDED.last_rx_at, bytes = EXCLUDED.bytes, frames = EXCLUDED.frames, messages = "
		"EXCLUDED.messages,\n"
		"            msg_counts = EXCLUDED.msg_counts, n_sats = EXCLUDED.n_sats, n_orbit = EXCLUDED.n_orbit, n_clock = "
		"EXCLUDED.n_clock,\n"
		"            n_code_bias = EXCLUDED.n_code_bias, n_phase_bias = EXCLUDED.n_phase_bias, n_eph = "
		"EXCLUDED.n_eph,\n"
		"            age_orbit_s = EXCLUDED.age_orbit_s, age_clock_s = EXCLUDED.age_clock_s,\n"
		"            provider_id = EXCLUDED.provider_id, solution_id = EXCLUDED.solution_id, auth_present = "
		"EXCLUDED.auth_present,\n"
		"            crs_announced = EXCLUDED.crs_announced, crs_check = EXCLUDED.crs_check,\n"
		"            stale_rejected = EXCLUDED.stale_rejected, older_ignored = EXCLUDED.older_ignored",
		22, v, nullptr);
	mh_buf_free(&mc);
	int rc = mh_db_ok(r) ? 0 : db_err(r, err);
	PQclear(r);
	return rc;
}

/* ---- comparaisons au combiné ---- */

/* DAILY_LAST : dernière minute relevée par source. */
typedef struct {
	int64_t id, minute;
} daily_last;
static pthread_mutex_t daily_mu = PTHREAD_MUTEX_INITIALIZER;
static daily_last *daily;
static size_t n_daily, cap_daily;

void mh_ssr_daily_reset(void)
{
	pthread_mutex_lock(&daily_mu);
	free(daily);
	daily = nullptr;
	n_daily = cap_daily = 0;
	pthread_mutex_unlock(&daily_mu);
}

/* Vrai si la minute est nouvelle pour cette source (et la note). */
static bool daily_note(int64_t id, int64_t minute)
{
	bool fresh = true;
	pthread_mutex_lock(&daily_mu);
	size_t i = 0;
	while (i < n_daily && daily[i].id != id)
		i++;
	if (i < n_daily) {
		if (daily[i].minute == minute)
			fresh = false;
		else
			daily[i].minute = minute;
	} else {
		if (n_daily == cap_daily) {
			size_t cap = cap_daily ? cap_daily * 2 : 16;
			daily_last *v = realloc(daily, cap * sizeof *v);
			if (v) {
				daily = v;
				cap_daily = cap;
			}
		}
		/* mémoire épuisée : relevé écrit sans être noté (le Rust abandonnerait) */
		if (n_daily < cap_daily)
			daily[n_daily++] = (daily_last){id, minute};
	}
	pthread_mutex_unlock(&daily_mu);
	return fresh;
}

/* store_daily. */
static void store_daily(mh_db *db, int64_t id, const double rms[4], size_t n_compared, int64_t now_ms)
{
	if (n_compared == 0)
		return;
	for (int k = 0; k < 4; k++)
		if (!isfinite(rms[k]))
			return;
	/* Horodate::now().timestamp() / 60 : secondes entières (vers −∞), puis division entière */
	int64_t sec = now_ms / 1000 - (now_ms % 1000 < 0);
	if (!daily_note(id, sec / 60))
		return;
	char ib[24], ok[4], a[4][32], arr[160];
	snprintf(ib, sizeof ib, "%" PRId64, id);
	snprintf(ok, sizeof ok, "%d", mh_ssr_compare_ok(rms) ? 1 : 0);
	snprintf(arr, sizeof arr, "{%s,%s,%s,%s}", f8(rms[0], a[0]), f8(rms[1], a[1]), f8(rms[2], a[2]), f8(rms[3], a[3]));
	const char *v[3] = {ib, ok, arr};
	PGresult *r = mh_q(
		db,
		"INSERT INTO ssr_source_daily (source_id, day, samples, ok_samples, rms_sum, rms_max, updated_at)\n"
		"         VALUES ($1, (now() AT TIME ZONE 'UTC')::date, 1, $2, $3, $3, now())\n"
		"         ON CONFLICT (source_id, day) DO UPDATE SET\n"
		"            samples = ssr_source_daily.samples + 1,\n"
		"            ok_samples = ssr_source_daily.ok_samples + EXCLUDED.ok_samples,\n"
		"            rms_sum = ARRAY(SELECT a + b FROM unnest(ssr_source_daily.rms_sum, EXCLUDED.rms_sum) AS t(a, b)),\n"
		"            rms_max = ARRAY(SELECT greatest(a, b) FROM unnest(ssr_source_daily.rms_max, EXCLUDED.rms_max) AS "
		"t(a, b)),\n"
		"            updated_at = now()",
		3, v, nullptr);
	if (!mh_db_ok(r)) {
		char w[64];
		snprintf(w, sizeof w, "relevé quotidien de la source %" PRId64, id);
		warn_db(r, w);
	}
	PQclear(r);
}

static const char *sys_debug(gc_constellation s)
{
	static const char *const n[] = {"Gps", "Glonass", "Galileo", "Sbas", "Qzss", "Beidou", "Navic"};
	return s >= 0 && (int)s < 7 ? n[s] : "";
}

void mh_ssr_store_source_comparison(mh_db *db, int64_t id, const ge_sys_value *clock_offset, size_t n_off,
				    const double rms[4], size_t n_used, size_t n_rejected, size_t n_compared,
				    int64_t now_ms)
{
	store_daily(db, id, rms, n_compared, now_ms);
	mh_buf o, rj;
	mh_buf_init(&o, 0);
	mh_buf_init(&rj, 0);
	/* json!({"sys": …, "m": …}) : clés triées (Map de serde_json) */
	mh_buf_putc(&o, '[');
	for (size_t i = 0; i < n_off; i++) {
		mh_buf_puts(&o, i ? ",{\"m\":" : "{\"m\":");
		mh_json_put_f64(clock_offset[i].value, &o);
		mh_buf_puts(&o, ",\"sys\":");
		const char *sn = sys_debug(clock_offset[i].sys);
		mh_json_put_str(sn, strlen(sn), &o);
		mh_buf_putc(&o, '}');
	}
	mh_buf_putc(&o, ']');
	mh_buf_putc(&rj, '[');
	for (int k = 0; k < 4; k++) {
		if (k)
			mh_buf_putc(&rj, ',');
		mh_json_put_f64(rms[k], &rj);
	}
	mh_buf_putc(&rj, ']');
	if (mh_buf_failed(&o) || mh_buf_failed(&rj)) {
		mh_buf_free(&o);
		mh_buf_free(&rj);
		return;
	}
	char ib[24], ub[16], rb[16];
	snprintf(ib, sizeof ib, "%" PRId64, id);
	snprintf(ub, sizeof ub, "%" PRId32, (int32_t)(uint32_t)n_used);
	snprintf(rb, sizeof rb, "%" PRId32, (int32_t)(uint32_t)n_rejected);
	const char *v[5] = {ib, o.data, rj.data, ub, rb};
	PGresult *r = mh_q(db,
			   "UPDATE ssr_source_state SET clock_offset = $2, rms = $3, n_used = $4, n_rejected = $5 WHERE "
			   "source_id = $1",
			   5, v, nullptr);
	PQclear(r);
	mh_buf_free(&o);
	mh_buf_free(&rj);
}

/* ---- état du combiné ---- */

void mh_ssr_set_state(mh_db *db, const char *status, const char *detail, const mh_ssr_combined_state *st)
{
	char b[13][32];
	const char *v[13] = {status, detail, st ? "true" : "false"};
	if (st) {
		snprintf(b[3], 32, "%" PRId32, (int32_t)(uint32_t)st->n_sats);
		snprintf(b[4], 32, "%" PRId32, (int32_t)(uint32_t)st->n_providers);
		snprintf(b[5], 32, "%" PRId32, (int32_t)(uint32_t)st->n_eph);
		v[3] = b[3];
		v[4] = b[4];
		v[5] = b[5];
		v[6] = f8(st->spread_orbit_m, b[6]);
		v[7] = f8(st->spread_clock_m, b[7]);
		snprintf(b[8], 32, "%" PRId64, (int64_t)st->messages_sent);
		snprintf(b[9], 32, "%" PRId64, (int64_t)st->bytes_sent);
		snprintf(b[10], 32, "%u", (unsigned)st->iod_ssr);
		v[8] = b[8];
		v[9] = b[9];
		v[10] = b[10];
		v[11] = st->sats;
		v[12] = st->atmo;
	}
	PGresult *r = mh_q(
		db,
		"UPDATE ssr_state SET\n"
		"            since = CASE WHEN status = $1 THEN since ELSE now() END,\n"
		"            status = $1, detail = $2, updated_at = now(),\n"
		"            last_combined_at = CASE WHEN $3 THEN now() ELSE last_combined_at END,\n"
		"            n_sats = COALESCE($4, n_sats), n_providers = COALESCE($5, n_providers), n_eph = COALESCE($6, "
		"n_eph),\n"
		"            spread_orbit_m = COALESCE($7, spread_orbit_m), spread_clock_m = COALESCE($8, spread_clock_m),\n"
		"            messages_sent = COALESCE($9, messages_sent), bytes_sent = COALESCE($10, bytes_sent),\n"
		"            iod_ssr = COALESCE($11, iod_ssr), sats = COALESCE($12, sats), atmo = COALESCE($13, atmo)\n"
		"          WHERE id = 1",
		13, v, nullptr);
	if (!mh_db_ok(r))
		warn_db(r, "état SSR");
	PQclear(r);
}

/* ---- atmosphère des bases ---- */

/* f64 d'une valeur serde_json::Value (nombre quelconque). */
static bool num_of(const json_t *v, double *out)
{
	if (json_is_integer(v)) {
		*out = (double)json_integer_value(v);
		return true;
	}
	if (json_is_real(v)) {
		*out = json_real_value(v);
		return true;
	}
	return false;
}

/* Sys (#[serde(rename_all = "lowercase")]) : chaîne, ou objet {"variante": null}. */
static bool sys_of(const json_t *v, gc_constellation *out)
{
	static const char *const n[] = {"gps", "glonass", "galileo", "sbas", "qzss", "beidou", "navic"};
	const char *s = nullptr;
	if (json_is_string(v)) {
		s = json_string_value(v);
		if (strlen(s) != json_string_length(v))
			return false;
	} else if (json_is_object(v) && json_object_size(v) == 1) {
		const char *k;
		json_t *x;
		json_object_foreach((json_t *)v, k, x)
		{
			if (!json_is_null(x))
				return false;
			s = k;
		}
	}
	if (!s)
		return false;
	for (int i = 0; i < 7; i++)
		if (!strcmp(s, n[i])) {
			*out = (gc_constellation)i;
			return true;
		}
	return false;
}

/* u8 d'un nombre entier positif. */
static bool u8_of(const json_t *v, uint8_t *out)
{
	if (!json_is_integer(v))
		return false;
	json_int_t x = json_integer_value(v);
	if (x < 0 || x > 255)
		return false;
	*out = (uint8_t)x;
	return true;
}

/* Sat : objet {sys, prn} ou suite [sys, prn]. */
static bool sat_of(const json_t *v, gc_sat *out)
{
	const json_t *sys, *prn;
	if (json_is_object(v)) {
		sys = json_object_get(v, "sys");
		prn = json_object_get(v, "prn");
	} else if (json_is_array(v) && json_array_size(v) == 2) {
		sys = json_array_get(v, 0);
		prn = json_array_get(v, 1);
	} else {
		return false;
	}
	gc_constellation c;
	uint8_t p;
	if (!sys || !prn || !sys_of(sys, &c) || !u8_of(prn, &p))
		return false;
	out->sys = c;
	out->prn = p;
	return true;
}

static bool slant_of(const json_t *v, ge_slant_iono *out)
{
	static const char *const k[8] = {"sat", "az", "el", "lat_pp", "lon_pp", "mf", "stec_tecu", "sigma_tecu"};
	const json_t *f[8];
	if (json_is_object(v)) {
		for (int i = 0; i < 8; i++)
			f[i] = json_object_get(v, k[i]);
	} else if (json_is_array(v) && json_array_size(v) == 8) {
		for (size_t i = 0; i < 8; i++)
			f[i] = json_array_get(v, i);
	} else {
		return false;
	}
	for (int i = 0; i < 8; i++)
		if (!f[i])
			return false;
	return sat_of(f[0], &out->sat) && num_of(f[1], &out->az) && num_of(f[2], &out->el) &&
	       num_of(f[3], &out->lat_pp) && num_of(f[4], &out->lon_pp) && num_of(f[5], &out->mf) &&
	       num_of(f[6], &out->stec_tecu) && num_of(f[7], &out->sigma_tecu);
}

int mh_ssr_slants_parse(const char *s, size_t n, ge_slant_iono **out, size_t *count)
{
	*out = nullptr;
	*count = 0;
	json_t *j = mh_json_parse_serde(s, n);
	if (!json_is_array(j)) {
		json_decref(j);
		return 0;
	}
	size_t m = json_array_size(j);
	ge_slant_iono *v = calloc(m + 1, sizeof *v);
	if (!v) {
		json_decref(j);
		return -1;
	}
	for (size_t i = 0; i < m; i++)
		if (!slant_of(json_array_get(j, i), &v[i])) {
			/* une entrée illisible : unwrap_or_default, aucune */
			free(v);
			json_decref(j);
			return 0;
		}
	json_decref(j);
	if (!m) {
		free(v);
		return 0;
	}
	*out = v;
	*count = m;
	return 0;
}

/* `x as i64` de Rust (saturant, NaN → 0). */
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

int mh_ssr_fresh_station_atmo(mh_db *db, double max_age_s, ge_station_atmo **out, size_t *n, mh_buf *err)
{
	*out = nullptr;
	*n = 0;
	char b[32];
	const char *v[1] = {f8(max_age_s, b)};
	PGresult *r = mh_q(db,
			   "SELECT mountpoint, t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma, slants FROM base_atmo\n"
			   "          WHERE at > now() - make_interval(secs => $1) ORDER BY mountpoint",
			   1, v, nullptr);
	int rc = -1;
	if (!mh_db_ok(r)) {
		db_err(r, err);
		goto out;
	}
	int nr = PQntuples(r);
	ge_station_atmo *a = calloc((size_t)nr + 1, sizeof *a);
	if (!a) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	for (int i = 0; i < nr; i++) {
		ge_station_atmo *s = &a[i];
		const char *mp = PQgetvalue(r, i, 0);
		size_t ml = strlen(mp);
		if (ml && !(s->station.s = strndup(mp, ml)))
			goto nomem;
		s->station.len = ml;
		const double pi = 3.141592653589793;
		s->pos.lat = col_f(r, i, 2) * (pi / 180.0);
		s->pos.lon = col_f(r, i, 3) * (pi / 180.0);
		s->pos.h = col_f(r, i, 4);
		double t = col_f(r, i, 1);
		s->t = ge_epoch_new(sat_i64(floor(t)), t - trunc(t));
		s->zhd = col_f(r, i, 5);
		s->zwd = col_f(r, i, 6);
		s->zwd_sigma = col_f(r, i, 7);
		const char *sl = PQgetvalue(r, i, 8);
		if (mh_ssr_slants_parse(sl, strlen(sl), &s->slants, &s->n_slants) != 0)
			goto nomem;
	}
	*out = a;
	*n = (size_t)nr;
	rc = 0;
	goto out;
nomem:
	for (int i = 0; i < nr; i++)
		ge_station_atmo_free(&a[i]);
	free(a);
	mh_buf_puts(err, "mémoire");
out:
	PQclear(r);
	return rc;
}

void mh_ssr_set_active(mh_db *db, const int64_t *ids, size_t n)
{
	mh_buf a;
	mh_buf_init(&a, 0);
	mh_pg_i64_array(ids, n, &a);
	if (mh_buf_failed(&a)) {
		mh_buf_free(&a);
		return;
	}
	const char *v[1] = {a.data};
	const unsigned t[1] = {MH_OID_INT8_ARRAY};
	PGresult *r = mh_qt(db, "UPDATE ssr_source_state SET active = (source_id = ANY($1))", 1, v, nullptr, t);
	PQclear(r);
	mh_buf_free(&a);
}
