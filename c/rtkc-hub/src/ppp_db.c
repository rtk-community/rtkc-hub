/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * PPP temps réel sur les bases, accès à la base : port de crates/hub/src/ppp.rs (voir ppp_db.h).
 */
#include "ppp_db.h"

#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrono.h"
#include "comptes.h"
#include "json.h"
#include "text.h"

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

static char *dup_col(const PGresult *r, int i, int c)
{
	return PQgetisnull(r, i, c) ? nullptr : strdup(PQgetvalue(r, i, c));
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

static double deg(double rad)
{
	return rad * (180.0 / 3.141592653589793);
}

/* ---- réglages ---- */

void mh_ppp_settings_free(mh_ppp_settings *s)
{
	free(s->ssr_mountpoint);
	s->ssr_mountpoint = nullptr;
}

void mh_ppp_settings_json(const mh_ppp_settings *s, mh_buf *o)
{
	mh_buf_puts(o, "{\"ssr_mountpoint\":");
	mh_json_put_str(s->ssr_mountpoint ? s->ssr_mountpoint : "", s->ssr_mountpoint ? strlen(s->ssr_mountpoint) : 0,
			o);
	mh_buf_puts(o, ",\"interval_s\":");
	mh_json_put_f64(s->interval_s, o);
	mh_buf_puts(o, ",\"log_interval_s\":");
	mh_json_put_f64(s->log_interval_s, o);
	mh_buf_puts(o, ",\"offset_warn_m\":");
	mh_json_put_f64(s->offset_warn_m, o);
	mh_buf_putf(o, ",\"ar\":%s,\"atmo\":%s,\"iono_constraint\":%s,\"combined_enabled\":%s,\"rtk_max_km\":",
		    s->ar ? "true" : "false", s->atmo ? "true" : "false", s->iono_constraint ? "true" : "false",
		    s->combined_enabled ? "true" : "false");
	mh_json_put_f64(s->rtk_max_km, o);
	mh_buf_putf(o, ",\"rtk_neighbours\":%" PRId32 "}", s->rtk_neighbours);
}

int mh_ppp_settings_load(mh_db *db, mh_ppp_settings *s, mh_buf *err)
{
	*s = (mh_ppp_settings){0};
	PGresult *r = mh_q(db,
			   "SELECT enabled, output_mountpoint, ppp_mountpoint, ppp_interval_s, ppp_log_interval_s, "
			   "ppp_offset_warn_m, ppp_ar,\n"
			   "                atmo_enabled, ppp_iono_constraint, rtk_max_km, rtk_neighbours\n"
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
	for (int c = 0; c < 11; c++)
		if (c != 2 && PQgetisnull(r, 0, c)) {
			mh_buf_putf(err, "error occurred while decoding column %d: unexpected null", c);
			goto out;
		}
	const char *pm = PQgetisnull(r, 0, 2) ? nullptr : PQgetvalue(r, 0, 2);
	size_t a = 0, l = 0;
	if (pm)
		mh_trim_unicode(pm, strlen(pm), &a, &l);
	s->ssr_mountpoint = pm && l ? strndup(pm + a, l) : strdup(PQgetvalue(r, 0, 1));
	if (!s->ssr_mountpoint) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	s->interval_s = fmax(strtod(PQgetvalue(r, 0, 3), nullptr), 1.0);
	s->log_interval_s = fmax(strtod(PQgetvalue(r, 0, 4), nullptr), 5.0);
	s->offset_warn_m = fmax(strtod(PQgetvalue(r, 0, 5), nullptr), 0.001);
	s->ar = PQgetvalue(r, 0, 6)[0] == 't';
	s->atmo = PQgetvalue(r, 0, 7)[0] == 't';
	s->iono_constraint = PQgetvalue(r, 0, 8)[0] == 't';
	s->combined_enabled = PQgetvalue(r, 0, 0)[0] == 't';
	s->rtk_max_km = strtod(PQgetvalue(r, 0, 9), nullptr);
	s->rtk_neighbours = (int32_t)strtol(PQgetvalue(r, 0, 10), nullptr, 10);
	rc = 0;
out:
	PQclear(r);
	return rc;
}

/* ---- bases suivies ---- */

void mh_ppp_targets_free(mh_ppp_target *t, size_t n)
{
	if (!t)
		return;
	for (size_t i = 0; i < n; i++) {
		free(t[i].mountpoint);
		free(t[i].origin);
		free(t[i].antenna);
		free(t[i].antenna_serial);
		free(t[i].ref_frame);
		free(t[i].announced_antenna);
		free(t[i].ref_point);
		free(t[i].mean_settings);
	}
	free(t);
}

mh_ref_point mh_ppp_target_ref_point(const mh_ppp_target *t)
{
	return mh_ppp_ref_point_of(t->ref_point, t->announced_antenna);
}

bool mh_ppp_target_reference(const mh_ppp_target *t, double out[3])
{
	if (!t->has_ref[0] || !t->has_ref[1] || !t->has_ref[2])
		return false;
	memcpy(out, t->ref, 3 * sizeof *out);
	return true;
}

ge_ref_frame mh_ppp_target_frame(const mh_ppp_target *t)
{
	return mh_ppp_frame(t->ref_frame);
}

int mh_ppp_targets(mh_db *db, mh_ppp_target **out, size_t *n, mh_buf *err)
{
	*out = nullptr;
	*n = 0;
	PGresult *r = mh_q(db,
			   "SELECT mountpoint, origin, ref_x, ref_y, ref_z, base_antenna(mountpoint, receiver) AS antenna,\n"
			   "                receiver->>'antenna_serial' AS antenna_serial, ref_frame,\n"
			   "                receiver->>'antenna' AS announced_antenna, ref_point, arp_height_m,\n"
			   "                ppp_mean_settings(mountpoint)::text, ref_epoch, ref_vx, ref_vy, ref_vz\n"
			   "           FROM bases WHERE ppp_enabled AND state NOT IN ('archived') ORDER BY mountpoint",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err);
		PQclear(r);
		return -1;
	}
	size_t nt = (size_t)PQntuples(r);
	mh_ppp_target *t = calloc(nt + 1, sizeof *t);
	if (!t) {
		mh_buf_puts(err, "mémoire");
		PQclear(r);
		return -1;
	}
	for (size_t i = 0; i < nt; i++) {
		int k = (int)i;
		if (PQgetisnull(r, k, 0) || PQgetisnull(r, k, 1)) {
			mh_buf_puts(err, "error occurred while decoding column: unexpected null");
			goto fail;
		}
		mh_ppp_target *x = &t[i];
		x->mountpoint = dup_col(r, k, 0);
		x->origin = dup_col(r, k, 1);
		for (int c = 0; c < 3; c++)
			if ((x->has_ref[c] = !PQgetisnull(r, k, 2 + c)))
				x->ref[c] = strtod(PQgetvalue(r, k, 2 + c), nullptr);
		x->antenna = dup_col(r, k, 5);
		x->antenna_serial = dup_col(r, k, 6);
		x->ref_frame = dup_col(r, k, 7);
		x->announced_antenna = dup_col(r, k, 8);
		x->ref_point = dup_col(r, k, 9);
		if ((x->has_arp_height = !PQgetisnull(r, k, 10)))
			x->arp_height_m = strtod(PQgetvalue(r, k, 10), nullptr);
		x->mean_settings = dup_col(r, k, 11);
		if ((x->ref_date.connue = !PQgetisnull(r, k, 12) && !PQgetisnull(r, k, 13))) {
			x->ref_date.an = strtod(PQgetvalue(r, k, 12), nullptr);
			for (int c = 0; c < 3; c++)
				x->ref_date.v[c] = strtod(PQgetvalue(r, k, 13 + c), nullptr);
		}
		if (!x->mountpoint || !x->origin || (!PQgetisnull(r, k, 5) && !x->antenna) ||
		    (!PQgetisnull(r, k, 6) && !x->antenna_serial) || (!PQgetisnull(r, k, 7) && !x->ref_frame) ||
		    (!PQgetisnull(r, k, 8) && !x->announced_antenna) || (!PQgetisnull(r, k, 9) && !x->ref_point) ||
		    (!PQgetisnull(r, k, 11) && !x->mean_settings)) {
			mh_buf_puts(err, "mémoire");
			goto fail;
		}
	}
	PQclear(r);
	*out = t;
	*n = nt;
	return 0;
fail:
	PQclear(r);
	mh_ppp_targets_free(t, nt);
	return -1;
}

void mh_ppp_set_status(mh_db *db, const char *mp, const char *status, const char *detail)
{
	const char *v[3] = {mp, status, detail};
	PQclear(mh_q(db,
		     "INSERT INTO base_ppp_state (mountpoint, status, detail, updated_at, since)\n"
		     "         VALUES ($1, $2, $3, now(), now())\n"
		     "         ON CONFLICT (mountpoint) DO UPDATE SET\n"
		     "            status = EXCLUDED.status, detail = EXCLUDED.detail, updated_at = now(),\n"
		     "            since = CASE WHEN base_ppp_state.status = EXCLUDED.status THEN base_ppp_state.since "
		     "ELSE now() END",
		     3, v, nullptr));
}

/* ---- solutions ---- */

static json_t *jreal(double v)
{
	return isfinite(v) ? json_real(v) : json_null();
}

/* (x as i64) de Rust : saturant, 0 pour NaN. */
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

static int32_t wrap_i32(uint64_t v)
{
	return (int32_t)(uint32_t)(v & 0xffffffffu);
}

int mh_ppp_store_solution(mh_db *db, const char *mp, const ge_ppp_solution *s, const double *reference,
			  const mh_ppp_mean *mean, const char *mean_settings, const char *ssr_mountpoint, const double *ssr_age_s,
			  const mh_ppp_feed *feed, bool log, mh_buf *err)
{
	ge_geodetic geo = ge_ppp_solution_geodetic(s);
	double d[3];
	if (reference)
		mh_ppp_offset_enu(s->pos, reference, d);
	const char *status = mh_ppp_status_of(s);
	/* Horodate::from_timestamp_millis((t.to_unix_utc() * 1000.0) as i64) : None hors de chrono */
	int64_t ms = sat_i64(ge_epoch_to_unix_utc(s->t, nullptr) * 1000.0);
	int64_t sec = ms / 1000, rem = ms % 1000;
	if (rem < 0) {
		rem += 1000;
		sec--;
	}
	char at_chrono[64], at[64];
	const char *at_p = nullptr;
	if (mh_chrono_ser(sec, (int32_t)(rem * 1000000), at_chrono)) {
		if (!mh_chrono_pg(sec, (int32_t)(rem * 1000000), at)) {
			mh_buf_puts(err, "error returned from database: timestamp out of range");
			return -1;
		}
		at_p = at;
	}
	double m[3];
	bool has_m = mh_ppp_mean_value(mean, m);
	char b[32][32];
	char n_sat[16], n_obs[16], n_rej[16], epochs[24], mean_n[16];
	snprintf(n_sat, sizeof n_sat, "%" PRId32, wrap_i32(s->n_sat));
	snprintf(n_obs, sizeof n_obs, "%" PRId32, wrap_i32(s->n_obs));
	snprintf(n_rej, sizeof n_rej, "%" PRId32, wrap_i32(s->n_rejected));
	snprintf(epochs, sizeof epochs, "%" PRId64, (int64_t)s->epochs);
	snprintf(mean_n, sizeof mean_n, "%" PRId32, wrap_i32((uint64_t)mean->n));
	mh_buf fj, aj;
	mh_buf_init(&fj, 0);
	mh_buf_init(&aj, 0);
	mh_ppp_feed_json(feed, &fj);
	if (s->has_ar)
		mh_ar_summary_json(&s->ar, &aj);
	int rc = -1;
	if (mh_buf_failed(&fj) || mh_buf_failed(&aj)) {
		mh_buf_puts(err, "mémoire");
		goto out;
	}
	const char *v[33] = {
		mp,
		status,
		at_p,
		f8(s->pos[0], b[0]),
		f8(s->pos[1], b[1]),
		f8(s->pos[2], b[2]),
		f8(deg(geo.lat), b[3]),
		f8(deg(geo.lon), b[4]),
		f8(geo.h, b[5]),
		f8(s->sigma_enu[0], b[6]),
		f8(s->sigma_enu[1], b[7]),
		f8(s->sigma_enu[2], b[8]),
		reference ? f8(d[0], b[9]) : nullptr,
		reference ? f8(d[1], b[10]) : nullptr,
		reference ? f8(d[2], b[11]) : nullptr,
		n_sat,
		n_obs,
		n_rej,
		s->fixed ? "true" : "false",
		f8(s->ratio, b[12]),
		f8(s->rms_code, b[13]),
		f8(s->rms_phase, b[14]),
		f8(s->ztd_wet, b[15]),
		epochs,
		has_m ? f8(m[0], b[16]) : nullptr,
		has_m ? f8(m[1], b[17]) : nullptr,
		has_m ? f8(m[2], b[18]) : nullptr,
		mean_n,
		ssr_mountpoint,
		ssr_age_s ? f8(*ssr_age_s, b[19]) : nullptr,
		fj.data,
		s->has_ar ? aj.data : nullptr,
		mean_settings,
	};
	PGresult *r = mh_q(
		db,
		/* Propre au hub C : la moyenne et ses réglages changent ensemble, ou pas du tout. */
		"WITH oubli AS (DELETE FROM base_ppp_mean_settings WHERE mountpoint = $1 AND $33::jsonb IS NULL),\n"
		"     reglages AS (INSERT INTO base_ppp_mean_settings (mountpoint, settings)\n"
		"         SELECT $1, $33::jsonb WHERE $33::jsonb IS NOT NULL\n"
		"         ON CONFLICT (mountpoint) DO UPDATE SET settings = EXCLUDED.settings)\n"
		"INSERT INTO base_ppp_state (mountpoint, status, detail, updated_at, since, at, x, y, z, lat, lon, h,\n"
		"            sigma_e, sigma_n, sigma_u, de, dn, du, n_sat, n_obs, n_rejected, fixed, ratio, rms_code, "
		"rms_phase,\n"
		"            ztd_wet, epochs, mean_x, mean_y, mean_z, mean_n, ssr_mountpoint, ssr_age_s, feed, ar)\n"
		"         VALUES ($1, $2, NULL, now(), now(), $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, "
		"$17, $18,\n"
		"            $19, $20, $21, $22, $23, $24, $25, $26, $27, $28, $29, $30, $31, $32)\n"
		"         ON CONFLICT (mountpoint) DO UPDATE SET\n"
		"            status = EXCLUDED.status, detail = NULL, updated_at = now(),\n"
		"            since = CASE WHEN base_ppp_state.status = EXCLUDED.status THEN base_ppp_state.since ELSE now() "
		"END,\n"
		"            at = EXCLUDED.at, x = EXCLUDED.x, y = EXCLUDED.y, z = EXCLUDED.z, lat = EXCLUDED.lat, lon = "
		"EXCLUDED.lon,\n"
		"            h = EXCLUDED.h, sigma_e = EXCLUDED.sigma_e, sigma_n = EXCLUDED.sigma_n, sigma_u = "
		"EXCLUDED.sigma_u,\n"
		"            de = EXCLUDED.de, dn = EXCLUDED.dn, du = EXCLUDED.du, n_sat = EXCLUDED.n_sat, n_obs = "
		"EXCLUDED.n_obs,\n"
		"            n_rejected = EXCLUDED.n_rejected, fixed = EXCLUDED.fixed, ratio = EXCLUDED.ratio,\n"
		"            rms_code = EXCLUDED.rms_code, rms_phase = EXCLUDED.rms_phase, ztd_wet = EXCLUDED.ztd_wet,\n"
		"            epochs = EXCLUDED.epochs, mean_x = EXCLUDED.mean_x, mean_y = EXCLUDED.mean_y, mean_z = "
		"EXCLUDED.mean_z,\n"
		"            mean_n = EXCLUDED.mean_n, ssr_mountpoint = EXCLUDED.ssr_mountpoint, ssr_age_s = "
		"EXCLUDED.ssr_age_s,\n"
		"            feed = EXCLUDED.feed, ar = EXCLUDED.ar",
		33, v, nullptr);
	bool ok = mh_db_ok(r);
	if (!ok)
		db_err(r, err);
	PQclear(r);
	if (!ok)
		goto out;
	if (log) {
		const char *w[14] = {mp,
				     reference ? f8(d[0], b[20]) : nullptr,
				     reference ? f8(d[1], b[21]) : nullptr,
				     reference ? f8(d[2], b[22]) : nullptr,
				     f8(s->sigma_enu[0], b[23]),
				     f8(s->sigma_enu[1], b[24]),
				     f8(s->sigma_enu[2], b[25]),
				     n_sat,
				     s->fixed ? "true" : "false",
				     f8(s->ratio, b[26]),
				     f8(s->ztd_wet, b[27]),
				     f8(s->pos[0], b[28]),
				     f8(s->pos[1], b[29]),
				     f8(s->pos[2], b[30])};
		r = mh_q(db,
			 "INSERT INTO base_ppp (mountpoint, at, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, "
			 "ztd_wet, x, y, z)\n"
			 "             VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14)",
			 14, w, nullptr);
		ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok)
			goto out;
		json_t *ev = json_object();
		if (ev) {
			json_object_set_new(ev, "type", json_string("ppp_state"));
			json_object_set_new(ev, "mountpoint", json_string(mp));
			json_object_set_new(ev, "status", json_string(status));
			json_object_set_new(ev, "fixed", json_boolean(s->fixed));
			json_object_set_new(ev, "de", reference ? jreal(d[0]) : json_null());
			json_object_set_new(ev, "dn", reference ? jreal(d[1]) : json_null());
			json_object_set_new(ev, "du", reference ? jreal(d[2]) : json_null());
			json_object_set_new(ev, "sigma_enu",
					    json_pack("[o,o,o]", jreal(s->sigma_enu[0]), jreal(s->sigma_enu[1]),
						      jreal(s->sigma_enu[2])));
			json_object_set_new(ev, "n_sat", json_integer((json_int_t)s->n_sat));
			mh_notify_event(db, ev);
		}
	}
	rc = 0;
out:
	mh_buf_free(&fj);
	mh_buf_free(&aj);
	return rc;
}

void mh_ppp_check_offset(mh_db *db, const char *mp, const ge_ppp_solution *s, const double *reference, double warn_m,
			 const char *frame_hint)
{
	if (!reference || !mh_ppp_solid_fix(s))
		return;
	double d[3];
	mh_ppp_offset_enu(s->pos, reference, d);
	double dh = sqrt(d[0] * d[0] + d[1] * d[1]);
	bool off = dh > warn_m || fabs(d[2]) > warn_m;
	mh_buf key, msg, data;
	mh_buf_init(&key, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&data, 0);
	mh_buf_putf(&key, "ppp:offset:%s", mp);
	if (off) {
		mh_buf_puts(&msg, "position PPP à ");
		mh_fmt_fixed(&msg, dh, 3, false);
		mh_buf_puts(&msg, " m (horizontal) / ");
		mh_fmt_fixed(&msg, d[2], 3, true);
		mh_buf_puts(&msg, " m (vertical) de la référence");
		if (frame_hint)
			mh_buf_putf(&msg, " ; la référence semble exprimée en %s : vérifier le repère déclaré de la base",
				    frame_hint);
		mh_buf_puts(&data, "{\"de\":");
		mh_json_put_f64(d[0], &data);
		mh_buf_puts(&data, ",\"dn\":");
		mh_json_put_f64(d[1], &data);
		mh_buf_puts(&data, ",\"du\":");
		mh_json_put_f64(d[2], &data);
		mh_buf_puts(&data, ",\"sigma_enu\":[");
		for (int k = 0; k < 3; k++) {
			if (k)
				mh_buf_putc(&data, ',');
			mh_json_put_f64(s->sigma_enu[k], &data);
		}
		mh_buf_puts(&data, "],\"frame_hint\":");
		if (frame_hint)
			mh_json_put_str(frame_hint, strlen(frame_hint), &data);
		else
			mh_buf_puts(&data, "null");
		mh_buf_putc(&data, '}');
		if (!mh_buf_failed(&key) && !mh_buf_failed(&msg) && !mh_buf_failed(&data))
			(void)mh_alert_raise_data(db, key.data, "warning", "ppp", mp, msg.data, data.data);
	} else if (!mh_buf_failed(&key)) {
		(void)mh_alert_resolve(db, key.data);
	}
	mh_buf_free(&key);
	mh_buf_free(&msg);
	mh_buf_free(&data);
}

int mh_ppp_adopt_reference(mh_db *db, const char *mp, int64_t min_n, double pos[3], int64_t *n, mh_buf *err)
{
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT mean_x, mean_y, mean_z, mean_n FROM base_ppp_state WHERE mountpoint = $1", 1, v,
			   nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err);
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) < 1 || PQgetisnull(r, 0, 0) || PQgetisnull(r, 0, 1) || PQgetisnull(r, 0, 2) ||
	    PQgetisnull(r, 0, 3)) {
		PQclear(r);
		return 0;
	}
	for (int k = 0; k < 3; k++)
		pos[k] = strtod(PQgetvalue(r, 0, k), nullptr);
	*n = strtoll(PQgetvalue(r, 0, 3), nullptr, 10);
	PQclear(r);
	if (*n < min_n)
		return 0;
	char b[3][32];
	const char *w[4] = {mp, f8(pos[0], b[0]), f8(pos[1], b[1]), f8(pos[2], b[2])};
	r = mh_q(db,
		 "UPDATE bases SET ref_x = $2, ref_y = $3, ref_z = $4, ref_source = 'ppp', updated_at = now() WHERE "
		 "mountpoint = $1",
		 4, w, nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err);
		PQclear(r);
		return -1;
	}
	PQclear(r);
	PQclear(mh_q(db, "INSERT INTO base_positions (mountpoint, source, x, y, z) VALUES ($1, 'ppp', $2, $3, $4)", 4,
		     w, nullptr));
	return 1;
}

int mh_ppp_store_atmo(mh_db *db, const ge_station_atmo *a, mh_buf *err)
{
	int64_t w;
	double tow;
	ge_epoch_to_gps(a->t, &w, &tow);
	mh_buf sj;
	mh_buf_init(&sj, 0);
	mh_slants_json(a->slants, a->n_slants, &sj);
	if (mh_buf_failed(&sj)) {
		mh_buf_free(&sj);
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	char b[8][32];
	const char *v[9] = {a->station.s ? a->station.s : "",
			    f8((double)w * 604800.0 + tow, b[0]),
			    f8(deg(a->pos.lat), b[1]),
			    f8(deg(a->pos.lon), b[2]),
			    f8(a->pos.h, b[3]),
			    f8(a->zhd, b[4]),
			    f8(a->zwd, b[5]),
			    f8(a->zwd_sigma, b[6]),
			    sj.data};
	PGresult *r = mh_q(
		db,
		"INSERT INTO base_atmo (mountpoint, at, t_gps_s, lat, lon, h, zhd, zwd, zwd_sigma, slants)\n"
		"         VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9)\n"
		"         ON CONFLICT (mountpoint) DO UPDATE SET at = now(), t_gps_s = EXCLUDED.t_gps_s, lat = "
		"EXCLUDED.lat,\n"
		"            lon = EXCLUDED.lon, h = EXCLUDED.h, zhd = EXCLUDED.zhd, zwd = EXCLUDED.zwd, zwd_sigma = "
		"EXCLUDED.zwd_sigma,\n"
		"            slants = EXCLUDED.slants",
		9, v, nullptr);
	int rc = mh_db_ok(r) ? 0 : db_err(r, err);
	PQclear(r);
	mh_buf_free(&sj);
	return rc;
}
