/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lignes de base RTK des bases, accès à la base : port de crates/hub/src/rtk.rs (voir rtk_db.h).
 */
#include "rtk_db.h"

#include <inttypes.h>
#include <jansson.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "chrono.h"
#include "comptes.h"
#include "json.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_network.h"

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

/* ---- liaisons ---- */

int mh_rtk_targets(mh_db *db, mh_rtk_target **out, size_t *n, mh_buf *err)
{
	*out = nullptr;
	*n = 0;
	char min_m[32];
	snprintf(min_m, sizeof min_m, "%.1f", MH_RTK_MIN_M);
	const char *v[1] = {min_m};
	PGresult *r = mh_q(
		db,
		"SELECT b.mountpoint, b.origin, b.ref_x, b.ref_y, b.ref_z,\n"
		"                  r.mountpoint AS reference, r.ref_x AS reference_x, r.ref_y AS reference_y, r.ref_z "
		"AS reference_z,\n"
		"                  r.km AS baseline_km, r.rank,\n"
		"                  base_antenna(b.mountpoint, b.receiver) AS antenna, b.receiver->>'antenna_serial' AS "
		"antenna_serial,\n"
		"                  r.antenna AS reference_antenna, r.antenna_serial AS reference_antenna_serial,\n"
		"                  COALESCE(NULLIF(trim(b.receiver->>'receiver'), ''),\n"
		"                           (SELECT m.doc->'receiver'->>'model' FROM station_metadata m WHERE "
		"m.mountpoint = b.mountpoint)) AS receiver_model,\n"
		"                  r.receiver_model AS reference_receiver_model,\n"
		"                  b.ref_frame, r.ref_frame AS reference_ref_frame,\n"
		"                  b.receiver->>'antenna' AS announced_antenna, r.announced_antenna AS "
		"reference_announced_antenna,\n"
		"                  b.ref_point, r.ref_point AS reference_ref_point,\n"
		"                  b.arp_height_m, r.arp_height_m AS reference_arp_height_m,\n"
		"                  EXISTS (SELECT 1 FROM bases s WHERE s.mountpoint <> b.mountpoint AND s.state IN "
		"('active', 'degraded')\n"
		"                             AND s.last_seen_at > now() - interval '5 minutes'\n"
		"                             AND sqrt((s.ref_x - b.ref_x)^2 + (s.ref_y - b.ref_y)^2 + (s.ref_z - "
		"b.ref_z)^2) < $1::float8) AS same_site\n"
		"             FROM bases b\n"
		"             LEFT JOIN LATERAL (\n"
		"               SELECT c.mountpoint, c.ref_x, c.ref_y, c.ref_z, c.km, c.antenna, c.antenna_serial, "
		"c.receiver_model,\n"
		"                      c.ref_frame, c.announced_antenna, c.ref_point, c.arp_height_m,\n"
		"                      (row_number() OVER (ORDER BY c.imposed DESC, c.kept DESC, c.stuck, c.active DESC, "
		"c.km) - 1) AS rank\n"
		"                 FROM (SELECT c.mountpoint, c.ref_x, c.ref_y, c.ref_z, (c.state = 'active') AS active,\n"
		"                              EXISTS (SELECT 1 FROM base_rtk_links l\n"
		"                                       WHERE l.mountpoint = b.mountpoint AND l.reference = "
		"c.mountpoint\n"
		"                                         AND l.n_fixed >= 60 AND l.updated_at > now() - interval '2 "
		"minutes') AS kept,\n"
		"                              EXISTS (SELECT 1 FROM base_rtk_links l\n"
		"                                       WHERE l.mountpoint = b.mountpoint AND l.reference = "
		"c.mountpoint\n"
		"                                         AND l.n_epochs >= 300 AND l.n_fixed = 0 AND l.updated_at > "
		"now() - interval '1 hour') AS stuck,\n"
		"                              c.ref_frame, c.receiver->>'antenna' AS announced_antenna, c.ref_point, "
		"c.arp_height_m,\n"
		"                              base_antenna(c.mountpoint, c.receiver) AS antenna, "
		"c.receiver->>'antenna_serial' AS antenna_serial,\n"
		"                              COALESCE(NULLIF(trim(c.receiver->>'receiver'), ''),\n"
		"                                       (SELECT m.doc->'receiver'->>'model' FROM station_metadata m "
		"WHERE m.mountpoint = c.mountpoint)) AS receiver_model,\n"
		"                              (c.mountpoint = b.rtk_reference) AS imposed,\n"
		"                              sqrt((c.ref_x - b.ref_x)^2 + (c.ref_y - b.ref_y)^2 + (c.ref_z - "
		"b.ref_z)^2) / 1000.0 AS km\n"
		"                         FROM bases c\n"
		"                        WHERE c.mountpoint <> b.mountpoint AND c.state IN ('active', 'degraded') AND "
		"c.ref_x IS NOT NULL\n"
		"                          AND c.last_seen_at > now() - interval '5 minutes') c\n"
		"                WHERE c.imposed OR (c.km >= $1::float8 / 1000.0 AND c.km <= (SELECT rtk_max_km FROM "
		"ssr_config WHERE id = 1))\n"
		"                ORDER BY c.imposed DESC, c.kept DESC, c.stuck, c.active DESC, c.km\n"
		"                LIMIT (SELECT greatest(1, rtk_neighbours) FROM ssr_config WHERE id = 1)\n"
		"             ) r ON true\n"
		"            WHERE b.rtk_enabled AND b.state <> 'archived' ORDER BY b.mountpoint, r.rank",
		1, v, nullptr);
	if (!mh_db_ok(r)) {
		db_err(r, err);
		PQclear(r);
		return -1;
	}
	size_t nt = (size_t)PQntuples(r);
	mh_rtk_target *t = calloc(nt + 1, sizeof *t);
	if (!t) {
		mh_buf_puts(err, "mémoire");
		PQclear(r);
		return -1;
	}
	/* colonnes texte facultatives : indice de colonne et champ */
	static const int txt[] = {5, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22};
	for (size_t i = 0; i < nt; i++) {
		int k = (int)i;
		if (PQgetisnull(r, k, 0) || PQgetisnull(r, k, 1)) {
			mh_buf_puts(err, "error occurred while decoding column: unexpected null");
			goto fail;
		}
		mh_rtk_target *x = &t[i];
		x->mountpoint = dup_col(r, k, 0);
		x->origin = dup_col(r, k, 1);
		char **dst[] = {&x->reference,
				&x->antenna,
				&x->antenna_serial,
				&x->reference_antenna,
				&x->reference_antenna_serial,
				&x->receiver_model,
				&x->reference_receiver_model,
				&x->ref_frame,
				&x->reference_ref_frame,
				&x->announced_antenna,
				&x->reference_announced_antenna,
				&x->ref_point,
				&x->reference_ref_point};
		bool oom = !x->mountpoint || !x->origin;
		for (size_t c = 0; c < sizeof txt / sizeof txt[0]; c++) {
			*dst[c] = dup_col(r, k, txt[c]);
			if (!PQgetisnull(r, k, txt[c]) && !*dst[c])
				oom = true;
		}
		if (oom) {
			mh_buf_puts(err, "mémoire");
			goto fail;
		}
		for (int c = 0; c < 3; c++) {
			if ((x->has_ref[c] = !PQgetisnull(r, k, 2 + c)))
				x->ref[c] = strtod(PQgetvalue(r, k, 2 + c), nullptr);
			if ((x->has_reference_xyz[c] = !PQgetisnull(r, k, 6 + c)))
				x->reference_xyz[c] = strtod(PQgetvalue(r, k, 6 + c), nullptr);
		}
		if ((x->has_baseline_km = !PQgetisnull(r, k, 9)))
			x->baseline_km = strtod(PQgetvalue(r, k, 9), nullptr);
		if ((x->has_rank = !PQgetisnull(r, k, 10)))
			x->rank = strtoll(PQgetvalue(r, k, 10), nullptr, 10);
		if ((x->has_arp_height = !PQgetisnull(r, k, 23)))
			x->arp_height_m = strtod(PQgetvalue(r, k, 23), nullptr);
		if ((x->has_reference_arp_height = !PQgetisnull(r, k, 24)))
			x->reference_arp_height_m = strtod(PQgetvalue(r, k, 24), nullptr);
		x->same_site = !PQgetisnull(r, k, 25) && PQgetvalue(r, k, 25)[0] == 't';
	}
	PQclear(r);
	*out = t;
	*n = nt;
	return 0;
fail:
	PQclear(r);
	mh_rtk_targets_free(t, nt);
	return -1;
}

void mh_rtk_set_status(mh_db *db, const mh_rtk_target *t, const char *status, const char *detail)
{
	char km[32];
	const char *kmp = t->has_baseline_km ? f8(t->baseline_km, km) : nullptr;
	bool primary = mh_rtk_target_is_primary(t);
	if (t->reference) {
		const char *v[6] = {t->mountpoint, t->reference, primary ? "true" : "false", kmp, status, detail};
		PQclear(mh_q(db,
			     "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, detail, "
			     "updated_at)\n"
			     "             VALUES ($1, $2, $3, $4, $5, $6, now())\n"
			     "             ON CONFLICT (mountpoint, reference) DO UPDATE SET is_primary = $3, baseline_km "
			     "= $4, status = $5, detail = $6, updated_at = now()",
			     6, v, nullptr));
	}
	if (!t->reference || primary) {
		const char *v[5] = {t->mountpoint, t->reference, kmp, status, detail};
		PQclear(mh_q(db,
			     "INSERT INTO base_rtk_state (mountpoint, reference, baseline_km, status, detail, updated_at, "
			     "since)\n"
			     "             VALUES ($1, $2, $3, $4, $5, now(), now())\n"
			     "             ON CONFLICT (mountpoint) DO UPDATE SET reference = $2, baseline_km = $3, status "
			     "= $4, detail = $5, updated_at = now(),\n"
			     "               since = CASE WHEN base_rtk_state.status = $4 THEN base_rtk_state.since ELSE "
			     "now() END",
			     5, v, nullptr));
	}
}

int mh_rtk_store_solution(mh_db *db, const mh_rtk_target *t, const ge_ppp_solution *s, const double reference_used[3],
			  const mh_ppp_mean *mean, const mh_rtk_counters *c, bool log, mh_buf *err)
{
	const char *mp = t->mountpoint;
	const char *reference = t->reference ? t->reference : "";
	double km = t->has_baseline_km ? t->baseline_km : 0.0;
	double decl[3], d[3];
	bool has_d = mh_rtk_target_declared(t, decl);
	if (has_d)
		mh_ppp_offset_enu(s->pos, decl, d);
	const char *status = mh_ppp_status_of(s);
	/* Horodate::from_timestamp(t.to_unix_utc() as i64, 0) : None hors de chrono */
	int64_t sec = sat_i64(ge_epoch_to_unix_utc(s->t, nullptr));
	char at_chrono[64], at[64];
	const char *at_p = nullptr;
	if (mh_chrono_ser(sec, 0, at_chrono)) {
		if (!mh_chrono_pg(sec, 0, at)) {
			mh_buf_puts(err, "error returned from database: timestamp out of range");
			return -1;
		}
		at_p = at;
	}
	char b[24][32], n_sat[16], n_ep[24], n_fx[24];
	snprintf(n_sat, sizeof n_sat, "%" PRId32, wrap_i32(s->n_sat));
	snprintf(n_ep, sizeof n_ep, "%" PRId64, c->n_epochs);
	snprintf(n_fx, sizeof n_fx, "%" PRId64, c->n_fixed);
	bool primary = mh_rtk_target_is_primary(t);
	mh_buf detail;
	mh_buf_init(&detail, 0);
	bool has_detail = c->signals && *c->signals;
	if (has_detail)
		mh_buf_putf(&detail, "signaux communs : %s", c->signals);
	if (mh_buf_failed(&detail)) {
		mh_buf_puts(err, "mémoire");
		return -1;
	}
	const char *v[15] = {mp,
			     reference,
			     primary ? "true" : "false",
			     f8(km, b[0]),
			     status,
			     at_p,
			     has_d ? f8(d[0], b[1]) : nullptr,
			     has_d ? f8(d[1], b[2]) : nullptr,
			     has_d ? f8(d[2], b[3]) : nullptr,
			     f8(s->sigma_enu[2], b[4]),
			     n_sat,
			     s->fixed ? "true" : "false",
			     n_ep,
			     n_fx,
			     has_detail ? detail.data : nullptr};
	PGresult *r = mh_q(db,
			   "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, detail, "
			   "updated_at, at, de, dn, du,\n"
			   "            sigma_u, n_sat, fixed, n_epochs, n_fixed)\n"
			   "         VALUES ($1, $2, $3, $4, $5, $15, now(), $6, $7, $8, $9, $10, $11, $12, $13, $14)\n"
			   "         ON CONFLICT (mountpoint, reference) DO UPDATE SET is_primary = $3, baseline_km = $4, "
			   "status = $5, detail = $15,\n"
			   "           updated_at = now(), at = $6, de = $7, dn = $8, du = $9, sigma_u = $10, n_sat = $11, "
			   "fixed = $12, n_epochs = $13, n_fixed = $14",
			   15, v, nullptr);
	mh_buf_free(&detail);
	bool ok = mh_db_ok(r);
	if (!ok)
		db_err(r, err);
	PQclear(r);
	if (!ok)
		return -1;
	if (primary) {
		double m[3];
		bool has_m = mh_ppp_mean_value(mean, m);
		char mean_n[16];
		snprintf(mean_n, sizeof mean_n, "%" PRId32, wrap_i32((uint64_t)mean->n));
		mh_buf aj;
		mh_buf_init(&aj, 0);
		if (s->has_ar)
			mh_ar_summary_json(&s->ar, &aj);
		if (mh_buf_failed(&aj)) {
			mh_buf_free(&aj);
			mh_buf_puts(err, "mémoire");
			return -1;
		}
		const char *w[24] = {mp,
				     reference,
				     f8(km, b[5]),
				     status,
				     at_p,
				     f8(s->pos[0], b[6]),
				     f8(s->pos[1], b[7]),
				     f8(s->pos[2], b[8]),
				     has_d ? f8(d[0], b[9]) : nullptr,
				     has_d ? f8(d[1], b[10]) : nullptr,
				     has_d ? f8(d[2], b[11]) : nullptr,
				     f8(s->sigma_enu[0], b[12]),
				     f8(s->sigma_enu[1], b[13]),
				     f8(s->sigma_enu[2], b[14]),
				     n_sat,
				     s->fixed ? "true" : "false",
				     f8(s->ratio, b[15]),
				     n_ep,
				     n_fx,
				     has_m ? f8(m[0], b[16]) : nullptr,
				     has_m ? f8(m[1], b[17]) : nullptr,
				     has_m ? f8(m[2], b[18]) : nullptr,
				     mean_n,
				     s->has_ar ? aj.data : nullptr};
		r = mh_q(db,
			 "INSERT INTO base_rtk_state (mountpoint, reference, baseline_km, status, detail, updated_at, "
			 "since, at, x, y, z, de, dn, du,\n"
			 "                sigma_e, sigma_n, sigma_u, n_sat, fixed, ratio, n_epochs, n_fixed, mean_x, mean_y, "
			 "mean_z, mean_n, ar)\n"
			 "             VALUES ($1, $2, $3, $4, NULL, now(), now(), $5, $6, $7, $8, $9, $10, $11, $12, $13, "
			 "$14, $15, $16, $17, $18, $19, $20, $21, $22, $23, $24)\n"
			 "             ON CONFLICT (mountpoint) DO UPDATE SET reference = $2, baseline_km = $3, status = $4, "
			 "detail = NULL, updated_at = now(),\n"
			 "               since = CASE WHEN base_rtk_state.status = $4 THEN base_rtk_state.since ELSE now() "
			 "END,\n"
			 "               at = $5, x = $6, y = $7, z = $8, de = $9, dn = $10, du = $11, sigma_e = $12, "
			 "sigma_n = $13, sigma_u = $14,\n"
			 "               n_sat = $15, fixed = $16, ratio = $17, n_epochs = $18, n_fixed = $19, mean_x = "
			 "$20, mean_y = $21, mean_z = $22, mean_n = $23,\n"
			 "               ar = $24",
			 24, w, nullptr);
		mh_buf_free(&aj);
		ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok)
			return -1;
	}
	if (log) {
		const char *w[17] = {mp,
				     reference,
				     has_d ? f8(d[0], b[19]) : nullptr,
				     has_d ? f8(d[1], b[20]) : nullptr,
				     has_d ? f8(d[2], b[21]) : nullptr,
				     f8(s->sigma_enu[0], b[12]),
				     f8(s->sigma_enu[1], b[13]),
				     f8(s->sigma_enu[2], b[14]),
				     n_sat,
				     s->fixed ? "true" : "false",
				     f8(s->ratio, b[15]),
				     f8(s->pos[0], b[6]),
				     f8(s->pos[1], b[7]),
				     f8(s->pos[2], b[8]),
				     f8(reference_used[0], b[22]),
				     f8(reference_used[1], b[23]),
				     f8(reference_used[2], b[0])};
		r = mh_q(db,
			 "INSERT INTO base_rtk (mountpoint, reference, de, dn, du, sigma_e, sigma_n, sigma_u, n_sat, "
			 "fixed, ratio, x, y, z, ref_x, ref_y, ref_z)\n"
			 "             VALUES ($1, $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14, $15, $16, $17)",
			 17, w, nullptr);
		ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok)
			return -1;
	}
	return 0;
}

void mh_rtk_set_antennas(mh_db *db, const mh_rtk_target *t, const char *note)
{
	if (!t->reference)
		return;
	char km[32];
	const char *v[5] = {t->mountpoint, t->reference, mh_rtk_target_is_primary(t) ? "true" : "false",
			    t->has_baseline_km ? f8(t->baseline_km, km) : nullptr, note};
	PQclear(mh_q(db,
		     "INSERT INTO base_rtk_links (mountpoint, reference, is_primary, baseline_km, status, antennas)\n"
		     "             VALUES ($1, $2, $3, $4, 'waiting', $5)\n"
		     "             ON CONFLICT (mountpoint, reference) DO UPDATE SET antennas = $5",
		     5, v, nullptr));
}

/* Tableau PostgreSQL de textes (littéral « {"…","…"} »). */
static void pg_array(mh_buf *o, const char *const *v, size_t n, const char *sep)
{
	mh_buf_putc(o, '{');
	for (size_t i = 0; i < n; i++) {
		if (i)
			mh_buf_putc(o, ',');
		mh_buf_putc(o, '"');
		for (int part = 0; part < (sep ? 2 : 1); part++) {
			if (part)
				mh_buf_puts(o, sep);
			for (const char *c = v[sep ? 2 * i + (size_t)part : i]; *c; c++) {
				if (*c == '"' || *c == '\\')
					mh_buf_putc(o, '\\');
				mh_buf_putc(o, *c);
			}
		}
		mh_buf_putc(o, '"');
	}
	mh_buf_putc(o, '}');
}

void mh_rtk_prune_links(mh_db *db, const char *const *keep, size_t n)
{
	mh_buf a;
	mh_buf_init(&a, 0);
	pg_array(&a, keep, n, "\x01");
	if (!mh_buf_failed(&a)) {
		const char *v[1] = {a.data};
		PQclear(mh_q(db, "DELETE FROM base_rtk_links WHERE NOT (mountpoint || chr(1) || reference = ANY($1))", 1,
			     v, nullptr));
	}
	mh_buf_free(&a);
	PQclear(mh_q(db,
		     "DELETE FROM base_rtk_state WHERE mountpoint NOT IN (SELECT mountpoint FROM bases WHERE "
		     "rtk_enabled)",
		     0, nullptr, nullptr));
}

/* ---- mouvement rapide ---- */

static void put_f64_json(double v, mh_buf *o)
{
	if (isfinite(v))
		mh_json_put_f64(v, o);
	else
		mh_buf_puts(o, "null");
}

void mh_rtk_motion_detected(mh_db *db, mh_rtk_jumps *j, const char *base, const char *reference,
			    const double jump[3], int64_t now_ms)
{
	ge_culprit_kind c;
	const char **others;
	size_t n_others;
	if (mh_rtk_jumps_record(j, base, reference, jump, now_ms, &c, &others, &n_others) != 0)
		return;
	mh_buf who, msg, key, data;
	mh_buf_init(&who, 0);
	mh_buf_init(&msg, 0);
	mh_buf_init(&key, 0);
	mh_buf_init(&data, 0);
	mh_rtk_motion_message(c, base, reference, jump, &who, &msg);
	mh_buf_putf(&key, "rtk:motion:%s", who.data ? who.data : "");
	/* json! sans « preserve_order » : clés triées */
	mh_buf_puts(&data, "{\"culprit\":");
	mh_buf_puts(&data, c == GE_CULPRIT_BASE ? "\"base\"" : c == GE_CULPRIT_REFERENCE ? "\"reference\"" : "\"either\"");
	mh_buf_puts(&data, ",\"jump_enu_m\":[");
	for (int k = 0; k < 3; k++) {
		if (k)
			mh_buf_putc(&data, ',');
		put_f64_json(jump[k], &data);
	}
	mh_buf_puts(&data, "],\"link\":");
	mh_buf l;
	mh_buf_init(&l, 0);
	mh_buf_putf(&l, "%s <- %s", base, reference);
	if (!mh_buf_failed(&l))
		mh_json_put_str(l.data, l.len, &data);
	mh_buf_free(&l);
	mh_buf_putc(&data, '}');
	if (mh_buf_failed(&who) || mh_buf_failed(&msg) || mh_buf_failed(&key) || mh_buf_failed(&data))
		goto out;
	const char *level = c == GE_CULPRIT_EITHER ? "warning" : "critical";
	bool opened = mh_alert_raise_data(db, key.data, level, "gnss-ppp", who.data, msg.data, data.data);
	if (!opened && c != GE_CULPRIT_EITHER) {
		const char *v[3] = {key.data, msg.data, data.data};
		PQclear(mh_q(db,
			     "UPDATE alerts SET message = $2, data = $3, level = 'critical'\n"
			     "              WHERE key = $1 AND resolved_at IS NULL",
			     3, v, nullptr));
	}
	for (size_t i = 0; i < n_others; i++) {
		if (!strcmp(others[i], who.data))
			continue;
		mh_buf k2;
		mh_buf_init(&k2, 0);
		mh_buf_putf(&k2, "rtk:motion:%s", others[i]);
		if (!mh_buf_failed(&k2))
			(void)mh_alert_resolve(db, k2.data);
		mh_buf_free(&k2);
	}
out:
	free(others);
	mh_buf_free(&who);
	mh_buf_free(&msg);
	mh_buf_free(&key);
	mh_buf_free(&data);
}

void mh_rtk_motion_cleared(mh_db *db, const char *base, const char *reference)
{
	const char *w[2] = {base, reference};
	for (int i = 0; i < 2; i++) {
		mh_buf k;
		mh_buf_init(&k, 0);
		mh_buf_putf(&k, "rtk:motion:%s", w[i]);
		if (!mh_buf_failed(&k))
			(void)mh_alert_resolve(db, k.data);
		mh_buf_free(&k);
	}
}

/* ---- ajustement réseau ---- */

void mh_rtk_network_summary_free(mh_rtk_network_summary *s)
{
	for (size_t i = 0; i < s->n_moved; i++)
		free(s->moved[i]);
	for (size_t i = 0; i < s->n_ambiguous; i++)
		free(s->ambiguous[i]);
	free(s->moved);
	free(s->ambiguous);
	*s = (mh_rtk_network_summary){0};
}

static void str_list_json(char **v, size_t n, mh_buf *o)
{
	mh_buf_putc(o, '[');
	for (size_t i = 0; i < n; i++) {
		if (i)
			mh_buf_putc(o, ',');
		mh_json_put_str(v[i], strlen(v[i]), o);
	}
	mh_buf_putc(o, ']');
}

void mh_rtk_network_summary_json(const mh_rtk_network_summary *s, mh_buf *o)
{
	mh_buf_putf(o, "{\"stations\":%zu,\"links\":%zu,\"moved\":", s->stations, s->links);
	str_list_json(s->moved, s->n_moved, o);
	mh_buf_puts(o, ",\"ambiguous\":");
	str_list_json(s->ambiguous, s->n_ambiguous, o);
	mh_buf_putc(o, '}');
}

typedef struct {
	const char *mp, *ref; /* dans le résultat de la requête */
	double v[3];
} net_obs;

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Ordre du BTreeMap<(String, String), _> : base, puis référence. */
static int cmp_obs(const void *a, const void *b)
{
	const net_obs *x = a, *y = b;
	int c = strcmp(x->mp, y->mp);
	return c ? c : strcmp(x->ref, y->ref);
}

static ptrdiff_t find_name(const char *const *names, size_t n, const char *s)
{
	size_t lo = 0, hi = n;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		int c = strcmp(names[mid], s);
		if (!c)
			return (ptrdiff_t)mid;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	return -1;
}

static bool push_name(char ***v, size_t *n, const char *s)
{
	char *d = strdup(s);
	char **w = d ? realloc(*v, (*n + 1) * sizeof *w) : nullptr;
	if (!w) {
		free(d);
		return false;
	}
	w[(*n)++] = d;
	*v = w;
	return true;
}

int mh_rtk_run_network(mh_db *db, double warn_m, int64_t now_s, mh_rtk_network_summary *out, mh_buf *err)
{
	*out = (mh_rtk_network_summary){0};
	int rc = -1;
	char win[16];
	snprintf(win, sizeof win, "%d", MH_RTK_NETWORK_WINDOW_MIN);
	const char *v1[1] = {win};
	PGresult *rows = mh_q(db,
			      "SELECT mountpoint, reference, x, y, z, ref_x, ref_y, ref_z FROM base_rtk\n"
			      "          WHERE at > now() - make_interval(mins => $1) AND fixed AND sigma_u < 0.03\n"
			      "            AND x IS NOT NULL AND ref_x IS NOT NULL AND reference IS NOT NULL",
			      1, v1, nullptr);
	PGresult *dr = nullptr;
	const char **names = nullptr;
	net_obs *obs = nullptr;
	ge_link *links = nullptr;
	size_t nl = 0, *n_obs = nullptr;
	double *max_res = nullptr, *decl_net = nullptr, *own = nullptr;
	bool *has_decl = nullptr;
	ge_network_result res = {0};
	bool has_res = false;
	char **kept = nullptr;
	size_t n_kept = 0;
	mh_buf a;
	mh_buf_init(&a, 0);
	if (!mh_db_ok(rows)) {
		db_err(rows, err);
		goto out;
	}
	size_t nr = (size_t)PQntuples(rows);
	for (size_t i = 0; i < nr; i++)
		for (int c = 0; c < 8; c++)
			if (PQgetisnull(rows, (int)i, c)) {
				mh_buf_puts(err, "error occurred while decoding column: unexpected null");
				goto out;
			}
	/* noms triés, sans doublon */
	names = calloc(2 * nr + 1, sizeof *names);
	if (!names)
		goto oom;
	size_t nn = 0;
	for (size_t i = 0; i < nr; i++) {
		names[nn++] = PQgetvalue(rows, (int)i, 0);
		names[nn++] = PQgetvalue(rows, (int)i, 1);
	}
	qsort(names, nn, sizeof *names, cmp_str);
	size_t w = 0;
	for (size_t i = 0; i < nn; i++)
		if (!w || strcmp(names[w - 1], names[i]))
			names[w++] = names[i];
	nn = w;
	ge_epoch now = ge_epoch_from_unix_utc((double)now_s, nullptr);
	ge_ref_frame net_frame = mh_ppp_frame(nullptr);
	pg_array(&a, names, nn, nullptr);
	if (mh_buf_failed(&a))
		goto oom;
	const char *v2[1] = {a.data};
	dr = mh_q(db,
		  "SELECT mountpoint, ref_x, ref_y, ref_z, ref_frame FROM bases WHERE mountpoint = ANY($1) AND ref_x IS "
		  "NOT NULL",
		  1, v2, nullptr);
	if (!mh_db_ok(dr)) {
		db_err(dr, err);
		goto out;
	}
	has_decl = calloc(nn + 1, sizeof *has_decl);
	decl_net = calloc(3 * nn + 1, sizeof *decl_net);
	own = calloc(3 * nn + 1, sizeof *own);
	if (!has_decl || !decl_net || !own)
		goto oom;
	for (int i = 0; i < PQntuples(dr); i++) {
		for (int c = 0; c < 4; c++)
			if (PQgetisnull(dr, i, c)) {
				mh_buf_puts(err, "error occurred while decoding column: unexpected null");
				goto out;
			}
		ptrdiff_t k = find_name(names, nn, PQgetvalue(dr, i, 0));
		if (k < 0)
			continue;
		double p[3];
		for (int c = 0; c < 3; c++)
			p[c] = strtod(PQgetvalue(dr, i, 1 + c), nullptr);
		const char *f = PQgetisnull(dr, i, 4) ? nullptr : PQgetvalue(dr, i, 4);
		memcpy(&own[3 * k], p, sizeof p);
		mh_ppp_change_frame(p, mh_ppp_frame(f), net_frame, now, &decl_net[3 * k]);
		has_decl[k] = true;
	}
	/* index : noms déclarés, dans l'ordre */
	size_t *index = calloc(nn + 1, sizeof *index), ns = 0;
	size_t *station_name = calloc(nn + 1, sizeof *station_name);
	if (!index || !station_name) {
		free(index);
		free(station_name);
		goto oom;
	}
	for (size_t i = 0; i < nn; i++)
		if (has_decl[i]) {
			index[i] = ns;
			station_name[ns++] = i;
		}
	/* une observation par solution dont les deux stations sont déclarées */
	obs = calloc(nr + 1, sizeof *obs);
	n_obs = calloc(ns + 1, sizeof *n_obs);
	links = calloc(nr + 1, sizeof *links);
	max_res = calloc(ns + 1, sizeof *max_res);
	if (!obs || !n_obs || !links || !max_res) {
		free(index);
		free(station_name);
		goto oom;
	}
	size_t no = 0;
	for (size_t i = 0; i < nr; i++) {
		const char *mp = PQgetvalue(rows, (int)i, 0), *rf = PQgetvalue(rows, (int)i, 1);
		ptrdiff_t bi = find_name(names, nn, mp), ai = find_name(names, nn, rf);
		if (bi < 0 || ai < 0 || !has_decl[bi] || !has_decl[ai])
			continue;
		double x[6];
		for (int c = 0; c < 6; c++)
			x[c] = strtod(PQgetvalue(rows, (int)i, 2 + c), nullptr);
		const double *pb = &decl_net[3 * bi], *pa = &decl_net[3 * ai];
		obs[no++] = (net_obs){.mp = mp,
				      .ref = rf,
				      .v = {(x[0] - x[3]) - (pb[0] - pa[0]), (x[1] - x[4]) - (pb[1] - pa[1]),
					    (x[2] - x[5]) - (pb[2] - pa[2])}};
	}
	/* l'ordre des écarts d'une liaison ne change pas les médianes (tri total_cmp) */
	qsort(obs, no, sizeof *obs, cmp_obs);
	double *c3 = calloc(no + 1, sizeof *c3);
	if (!c3) {
		free(index);
		free(station_name);
		goto oom;
	}
	for (size_t s0 = 0; s0 < no;) {
		size_t e = s0;
		while (e < no && !cmp_obs(&obs[s0], &obs[e]))
			e++;
		size_t len = e - s0;
		if (len >= 3) {
			size_t ti = index[find_name(names, nn, obs[s0].mp)];
			size_t fi = index[find_name(names, nn, obs[s0].ref)];
			double l[3], mad = 0.0;
			for (int k = 0; k < 3; k++) {
				for (size_t q = 0; q < len; q++)
					c3[q] = obs[s0 + q].v[k];
				l[k] = ge_median(c3, len);
				for (size_t q = 0; q < len; q++)
					c3[q] = fabs(obs[s0 + q].v[k] - l[k]);
				mad = fmax(mad, 1.4826 * ge_median(c3, len));
			}
			n_obs[ti] += len;
			n_obs[fi] += len;
			links[nl++] = (ge_link){.from = fi, .to = ti, .l = {l[0], l[1], l[2]}, .sigma = mad};
		}
		s0 = e;
	}
	free(c3);
	ge_network_config cfg;
	ge_network_config_default(&cfg);
	if (ge_network_adjust(ns, links, nl, &cfg, &res) != 0) {
		free(index);
		free(station_name);
		goto oom;
	}
	has_res = true;
	out->links = nl;
	for (size_t i = 0; i < nl && i < res.n_link_residuals; i++) {
		max_res[links[i].to] = fmax(max_res[links[i].to], res.link_residuals[i]);
		max_res[links[i].from] = fmax(max_res[links[i].from], res.link_residuals[i]);
	}
	for (size_t i = 0; i < ns; i++) {
		const ge_station_result *st = &res.stations[i];
		if (st->n_links == 0)
			continue;
		const char *name = names[station_name[i]];
		const double *p = &own[3 * station_name[i]];
		ge_geodetic g = ge_geodetic_from_ecef(p);
		double enu[3];
		ge_geodetic_to_enu(&g, st->u, enu);
		bool off = hypot(enu[0], enu[1]) > warn_m || fabs(enu[2]) > warn_m;
		const char *verdict = off && st->identifiable && st->prior_weight < 0.5 ? "moved"
				      : off && !st->identifiable		      ? "ambiguous"
										      : "stable";
		bool okp = true;
		if (!strcmp(verdict, "moved"))
			okp = push_name(&out->moved, &out->n_moved, name);
		else if (!strcmp(verdict, "ambiguous"))
			okp = push_name(&out->ambiguous, &out->n_ambiguous, name);
		if (!okp) {
			free(index);
			free(station_name);
			goto oom;
		}
		char b[10][32], nlk[16], nob[16], cs[16];
		snprintf(nlk, sizeof nlk, "%" PRId32, wrap_i32(st->n_links));
		snprintf(nob, sizeof nob, "%" PRId32, wrap_i32(n_obs[i]));
		snprintf(cs, sizeof cs, "%" PRId32, wrap_i32(st->component_size));
		const char *v[14] = {name,
				     verdict,
				     f8(enu[0], b[0]),
				     f8(enu[1], b[1]),
				     f8(enu[2], b[2]),
				     f8(p[0] + st->u[0], b[3]),
				     f8(p[1] + st->u[1], b[4]),
				     f8(p[2] + st->u[2], b[5]),
				     f8(st->prior_weight, b[6]),
				     nlk,
				     nob,
				     cs,
				     st->identifiable ? "true" : "false",
				     f8(max_res[i], b[7])};
		PGresult *r = mh_q(db,
				   "INSERT INTO base_network (mountpoint, updated_at, verdict, de, dn, du, x, y, z, "
				   "prior_weight, n_links, n_obs, component_size, identifiable, max_link_residual)\n"
				   "             VALUES ($1, now(), $2, $3, $4, $5, $6, $7, $8, $9, $10, $11, $12, $13, $14)\n"
				   "             ON CONFLICT (mountpoint) DO UPDATE SET updated_at = now(), verdict = $2, de = "
				   "$3, dn = $4, du = $5, x = $6, y = $7, z = $8,\n"
				   "               prior_weight = $9, n_links = $10, n_obs = $11, component_size = $12, "
				   "identifiable = $13, max_link_residual = $14",
				   14, v, nullptr);
		bool ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok) {
			free(index);
			free(station_name);
			goto out;
		}
		const char *h[6] = {name, verdict, v[2], v[3], v[4], v[8]};
		r = mh_q(db,
			 "INSERT INTO base_network_history (mountpoint, verdict, de, dn, du, prior_weight)\n"
			 "             SELECT $1, $2, $3, $4, $5, $6\n"
			 "              WHERE NOT EXISTS (SELECT 1 FROM base_network_history WHERE mountpoint = $1 AND at > "
			 "now() - interval '10 minutes')",
			 6, h, nullptr);
		ok = mh_db_ok(r);
		if (!ok)
			db_err(r, err);
		PQclear(r);
		if (!ok || !push_name(&kept, &n_kept, name)) {
			if (ok)
				mh_buf_puts(err, "mémoire");
			free(index);
			free(station_name);
			goto out;
		}
	}
	free(index);
	free(station_name);
	out->stations = n_kept;
	mh_buf_reset(&a);
	pg_array(&a, (const char *const *)kept, n_kept, nullptr);
	if (mh_buf_failed(&a))
		goto oom;
	const char *v3[1] = {a.data};
	PGresult *r = mh_q(db, "DELETE FROM base_network WHERE NOT (mountpoint = ANY($1))", 1, v3, nullptr);
	bool ok = mh_db_ok(r);
	if (!ok)
		db_err(r, err);
	PQclear(r);
	rc = ok ? 0 : -1;
	goto out;
oom:
	mh_buf_puts(err, "mémoire");
out:
	if (rc != 0)
		mh_rtk_network_summary_free(out);
	for (size_t i = 0; i < n_kept; i++)
		free(kept[i]);
	free(kept);
	if (has_res)
		ge_network_result_free(&res);
	free(names);
	free(obs);
	free(links);
	free(n_obs);
	free(max_res);
	free(decl_net);
	free(own);
	free(has_decl);
	mh_buf_free(&a);
	PQclear(dr);
	PQclear(rows);
	return rc;
}
