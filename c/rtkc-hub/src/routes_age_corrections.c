/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Âge des corrections vu par les rovers, PROPRE AU HUB C (voir age_corrections.h ; ROUTES_C_SEUL
 * de tools/routes_rust.py, le hub Rust répond 404). Réglage dans Système › Serveur › Conservation.
 *
 *   GET /api/v1/stats/corrections-age/settings  personnel : réglage en vigueur
 *   PUT /api/v1/stats/corrections-age/settings  administrateur : {enabled} ; éteindre vide l'historique
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec le
 * compte).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "age_corrections.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

int mh_agec_etat(mh_db *db)
{
	const char *v[1] = {MH_AGEC_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			bool a = false;
			out = mh_agec_reglage_lire(s, strlen(s), &a) ? (a ? 1 : 0) : -3;
		}
	}
	PQclear(r);
	return out;
}

/* Médiane (une décimale) et nombre de points des dernières 24 h : colonnes 0 et 1 de `r`. */
static int ajouter_mediane(PGresult *r, json_t *obj)
{
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return -1;
	}
	json_t *med = PQgetisnull(r, 0, 0) ? json_null() : json_real(strtod(PQgetvalue(r, 0, 0), nullptr));
	json_t *n = json_integer((json_int_t)strtoll(PQgetvalue(r, 0, 1), nullptr, 10));
	PQclear(r);
	int rc = json_object_set_new(obj, "corr_age_median_s", med) == 0 &&
			 json_object_set_new(obj, "corr_age_samples", n) == 0
		     ? 0
		     : -1;
	return rc;
}

#define SQL_AGEC_BASE_24H                                                                                    \
	"SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY diff_age)::numeric, 1)::float8, count(*)"      \
	" FROM gga_points WHERE mountpoint = $1 AND diff_age IS NOT NULL AND diff_age >= 0"                      \
	" AND at > now() - interval '24 hours'"
#define SQL_AGEC_BASE_JOURS                                                                                  \
	"SELECT COALESCE(json_agg(json_build_object('day', to_char(d.day, 'YYYY-MM-DD'), 'hours', d.hours,"      \
	" 'samples', d.samples, 'median_s', d.median_s) ORDER BY d.day), '[]'::json)::text FROM ("              \
	" SELECT (hour AT TIME ZONE 'UTC')::date AS day, count(*) AS hours, sum(samples) AS samples,"             \
	" round(percentile_cont(0.5) WITHIN GROUP (ORDER BY median_s)::numeric, 1)::float8 AS median_s"          \
	" FROM corr_age_hourly WHERE mountpoint = $1 AND hour > now() - make_interval(days => $2) GROUP BY 1) d"
#define SQL_AGEC_VBS_24H                                                                                     \
	"SELECT round(percentile_cont(0.5) WITHIN GROUP (ORDER BY g.diff_age)::numeric, 1)::float8, count(*)"    \
	" FROM gga_points g JOIN sessions s ON s.id = g.session_id"                                              \
	" WHERE s.kind = 'client' AND s.mountpoint = $1 AND g.diff_age IS NOT NULL AND g.diff_age >= 0"          \
	" AND g.at > now() - interval '24 hours'"

int mh_agec_completer_base(mh_db *db, const char *mp, const char *jours, json_t *obj)
{
	int m = mh_agec_etat(db);
	if (m == -2)
		return -1;
	if (m != 1)
		return 0;
	const char *v[2] = {mp, jours};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT4};
	if (ajouter_mediane(mh_qt(db, SQL_AGEC_BASE_24H, 1, v, nullptr, t), obj) != 0)
		return -1;
	PGresult *r = mh_qt(db, SQL_AGEC_BASE_JOURS, 2, v, nullptr, t);
	json_t *jj = nullptr;
	if (mh_db_ok(r) && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		jj = mh_json_parse_serde(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0));
	PQclear(r);
	return jj && json_object_set_new(obj, "corr_age_daily", jj) == 0 ? 0 : -1;
}

int mh_agec_completer_vbs(mh_db *db, const char *vbs, json_t *obj)
{
	int m = mh_agec_etat(db);
	if (m == -2)
		return -1;
	if (m != 1)
		return 0;
	const char *v[1] = {vbs};
	static const unsigned t[1] = {MH_OID_TEXT};
	return ajouter_mediane(mh_qt(db, SQL_AGEC_VBS_24H, 1, v, nullptr, t), obj);
}

/* ------------------------------------------------------------------ réglage */

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, MH_AGEC_CLE, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* {enabled, origin, default_enabled, setting_unreadable, retention_days, hours_kept} */
static void repondre(mh_ctx *c, mh_db *db, int m)
{
	mh_conservation cons;
	int32_t reg;
	bool ill;
	char err[256];
	if (m == -2 || mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reg, &ill, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	PGresult *r = mh_q(db, "SELECT count(*) FROM corr_age_hourly", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_int_t n = (json_int_t)strtoll(PQgetvalue(r, 0, 0), nullptr, 10);
	PQclear(r);
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:i, s:I}", "enabled", m == 1, "origin",
				m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable", m == -3,
				"retention_days", (int)cons.plafond, "hours_kept", n);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/stats/corrections-age/settings */
void mh_h_c_seul_age_corrections_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, db, mh_agec_etat(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/stats/corrections-age/settings : {enabled}. Éteindre vide corr_age_hourly. */
void mh_h_c_seul_age_corrections_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "CorrectionsAgeSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = mh_agec_etat(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_AGEC_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int64_t effaces = 0;
	if (ok && !on) {
		r = mh_q(db, "DELETE FROM corr_age_hourly", 0, nullptr, nullptr);
		ok = mh_db_ok(r);
		if (ok)
			effaces = strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	char det[96];
	snprintf(det, sizeof det, "{\"enabled\": %s, \"erased_hours\": %" PRId64 "}", on ? "true" : "false", effaces);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "corrections_age_on" : "corrections_age_off", det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	mh_info("âge des corrections vu par les rovers : réglage %s dans le back-office%s", on ? "allumé" : "éteint",
		on ? "" : ", historique effacé");
	repondre(c, db, mh_agec_etat(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
