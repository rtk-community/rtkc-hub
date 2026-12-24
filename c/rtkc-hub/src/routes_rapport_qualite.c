/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapports de qualité journaliers des bases, PROPRES AU HUB C et ÉTEINTS D'ORIGINE (routes « c_seul:: » ;
 * le hub Rust répond 404) : docs/hub-c/rapport-qualite-jour.md, règles dans rapport_qualite.h.
 *
 *   GET /api/v1/quality-reports?day=               compte connecté (propriétaire : ses bases) : réglage,
 *                                                  seuils, jours disponibles, verdict de chaque base ce
 *                                                  jour-là (par défaut, le dernier jour qui a un rapport)
 *   PUT /api/v1/quality-reports                    administrateur : {enabled}
 *   GET /api/v1/bases/{mp}/quality-reports?days=   compte connecté (propriétaire : ses bases) : rapports
 *                                                  complets d'une base, du plus récent au plus ancien
 *   GET /api/v1/quality-reports.csv?day=&mountpoint=   mêmes droits ; une ligne par base et par jour
 *
 * Lecture seule des rapports déjà écrits par mh-poller (rapport_qualite_db.c) : rien n'est calculé ici.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "conservation.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rapport_qualite_db.h"
#include "rover_type.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"

#include "gnss_engine/ge_sigqc.h"
#include "mh_common.h"

static mh_db *entree(mh_ctx *c, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (db && mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Paramètre « propriétaire » des requêtes : nul pour l'équipe du hub. */
static const char *proprio(const mh_user *u, char s[32])
{
	if (u->role != MH_ROLE_OWNER)
		return nullptr;
	mh_i64s(u->id, s);
	return s;
}

/* Réglage et règles en vigueur, en texte JSON (à libérer) ; nullptr et la réponse 500 écrite. */
static char *reglage_json(mh_ctx *c, mh_db *db)
{
	mh_rq_reglage g;
	bool illisible;
	char err[256];
	if (mh_db_rq_reglage(db, &g, &illisible, err, sizeof err) != 0) {
		mh_warn("rapports de qualité : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return nullptr;
	}
	const mh_config *cfg = &c->app->cfg;
	json_t *o = json_pack(
	    "{s:b, s:b, s:o, s:b, s:{s:f, s:f, s:f, s:f, s:f, s:f, s:f, s:i, s:i, s:f, s:i, s:i, s:f, s:i}}", "enabled",
	    g.enabled, "default_enabled", 0, "since", g.enabled ? json_string(g.depuis) : json_null(), "setting_unreadable",
	    illisible, "rules", "latency_ms", cfg->latency_warn_ms, "crc", MH_RQ_CRC_MAX, "score", MH_RQ_SCORE_MIN,
	    "announced_m", cfg->position_warn_m, "multipath_m", GE_MP_MAX_M, "slips_per_1000", GE_SLIPS_PER_1000_MAX,
	    "completeness", GE_COMPLETENESS_MIN, "consecutive_min", (int)MH_RQ_SUITE_MIN, "total_min", (int)MH_RQ_TOTAL_MIN,
	    "coverage", MH_RQ_COUVERTURE, "signal_hour_min", (int)MH_RQ_SIGNAL_MIN, "ppp_solutions_min",
	    (int)MH_RQ_SOLUTIONS_MIN, "ppp_share", MH_RQ_PART_MIN, "catch_up_days", (int)MH_RQ_RATTRAPAGE_J);
	char *t = o ? json_dumps(o, JSON_COMPACT) : nullptr;
	json_decref(o);
	if (!t)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	return t;
}

/* Paramètre day= : vrai si absent ou valide ; sinon la réponse 400 est écrite. */
static bool jour_permis(mh_ctx *c, const mh_qfield *q)
{
	if (!q->present || mh_rq_date_valide(q->s, q->len))
		return true;
	mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "day : date AAAA-MM-JJ", 0);
	return false;
}

/* GET /api/v1/quality-reports?day= */
void mh_h_c_seul_rapport_qualite_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "day", .type = MH_Q_STR}};
	char *base = nullptr;
	if (mh_query_deny(c, q, 1) != 0 || !jour_permis(c, &q[0]) || !(base = reglage_json(c, db)))
		goto out;
	char id[32];
	const char *v[3] = {proprio(&u, id), q[0].present ? q[0].s : nullptr, base};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
	mh_json_reply(
	    c,
	    mh_qt(db,
		  "WITH b AS (SELECT mountpoint, state <> 'archived' AND (qc_enabled OR origin = 'local') AS suivie,"
		  "                  state <> 'archived' AS presente, created_at FROM bases WHERE $1::bigint IS NULL OR owner_id = $1),"
		  " r AS (SELECT q.* FROM base_quality_daily q JOIN b USING (mountpoint)),"
		  " j AS (SELECT COALESCE($2::date, (SELECT max(day) FROM r)) AS day)"
		  " SELECT ($3::jsonb || jsonb_build_object('day', j.day,"
		  "  'days', (SELECT COALESCE(jsonb_agg(jsonb_build_object('day', x.day, 'passed', x.p, 'failed', x.f, 'unknown', x.n)"
		  "            ORDER BY x.day DESC), '[]') FROM (SELECT day, count(*) FILTER (WHERE verdict = 'passed') AS p,"
		  "            count(*) FILTER (WHERE verdict = 'failed') AS f, count(*) FILTER (WHERE verdict = 'unknown') AS n"
		  "            FROM r GROUP BY day) x),"
		  "  'not_followed', (SELECT count(*) FROM b WHERE presente AND NOT suivie),"
		  "  'without_report', (SELECT count(*) FROM b WHERE suivie AND j.day IS NOT NULL"
		  "     AND created_at < (j.day + 1)::timestamp AT TIME ZONE 'UTC'"
		  "     AND NOT EXISTS (SELECT 1 FROM r WHERE r.mountpoint = b.mountpoint AND r.day = j.day)),"
		  "  'items', (SELECT COALESCE(jsonb_agg(jsonb_build_object('mountpoint', r.mountpoint,"
		  "       'verdict', r.verdict, 'computed_at', r.computed_at, 'results',"
		  "       (SELECT jsonb_object_agg(k->>'id', k->>'result') FROM jsonb_array_elements(r.report->'criteria') k))"
		  "       ORDER BY CASE r.verdict WHEN 'failed' THEN 0 WHEN 'unknown' THEN 1 ELSE 2 END, r.mountpoint), '[]')"
		  "       FROM r JOIN b USING (mountpoint) WHERE r.day = j.day)))::text FROM j",
		  3, v, nullptr, t));
out:
	free(base);
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/quality-reports : {enabled} */
void mh_h_c_seul_rapport_qualite_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u);
	if (!db)
		return;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto out;
	enum { EN, NF };
	mh_field fl[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "QualityReportSettings", fl, NF) != 0)
		goto out;
	bool on = fl[EN].b;
	mh_fields_free(fl, NF);
	mh_rq_reglage g;
	bool illisible;
	char err[256];
	if (mh_db_rq_reglage(db, &g, &illisible, err, sizeof err) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	bool ok = true;
	/* Déjà dans cet état : rien à écrire (la date d'allumage reste la même). */
	if (g.enabled != on || illisible) {
		const char *v[2] = {MH_RQ_CLE, on ? "true" : "false"};
		PGresult *r = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled',"
				   " $2::boolean, 'since', to_char(now() AT TIME ZONE 'UTC', 'YYYY-MM-DD')), now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (ok && g.enabled != on) {
		char id[32];
		mh_i64s(u.id, id);
		const char *vj[5] = {id, on ? "quality_reports_on" : "quality_reports_off", MH_RQ_CLE, "",
				     on ? "{\"enabled\": true}" : "{\"enabled\": false}"};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, vj, nullptr, t);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (g.enabled != on)
		mh_info("rapports de qualité : %s dans le back-office", on ? "allumés" : "éteints");
	char *t = reglage_json(c, db);
	if (t)
		mh_resp_text(c, 200, "application/json", t, strlen(t));
	free(t);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/bases/{mp}/quality-reports?days= */
void mh_h_c_seul_rapport_qualite_base(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_nul_500(c, mp, mpl) || mh_query_deny(c, q, 1) != 0)
		goto out;
	int64_t jours = q[0].present ? q[0].i : 30;
	if (jours < 1 || jours > MH_CONSERVATION_MAX_JOURS) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "days : 1 à 182", 0);
		goto out;
	}
	/* Base absente ou d'un autre propriétaire : même réponse que la fiche de la base. */
	if (u.role == MH_ROLE_OWNER && mh_bases_check_owner(c, db, &u, mp, mpl) != 0)
		goto out;
	json_t *fiche;
	if (mh_bases_load(c, db, mp, mpl, &fiche) != 0)
		goto out;
	json_decref(fiche);
	char sj[32];
	mh_i64s(jours, sj);
	const char *v[2] = {mp, sj};
	mh_json_reply(c, mh_q(db,
			      "SELECT json_build_object('mountpoint', $1::text, 'items', COALESCE(json_agg(json_build_object("
			      " 'day', day, 'verdict', verdict, 'computed_at', computed_at, 'version', report->'version',"
			      " 'criteria', report->'criteria') ORDER BY day DESC), '[]'))::text"
			      " FROM (SELECT * FROM base_quality_daily WHERE mountpoint = $1 ORDER BY day DESC LIMIT $2::bigint) x",
			      2, v, nullptr));
out:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Champ texte, entier ou réel d'un critère. */
static void csv_valeur(mh_buf *b, const json_t *v)
{
	mh_buf_putc(b, ',');
	if (json_is_string(v))
		mh_csv_champ(json_string_value(v), json_string_length(v), b);
	else if (json_is_integer(v))
		mh_buf_putf(b, "%" JSON_INTEGER_FORMAT, json_integer_value(v));
	else if (json_is_real(v))
		mh_buf_putf(b, "%.4f", json_real_value(v));
}

/* GET /api/v1/quality-reports.csv?day=&mountpoint= : mots de l'API (passed, failed, unknown,
 * not_checked) ; pour chaque critère : résultat, raison, unités mauvaises, plus longue suite, pire
 * valeur, unités mesurées et attendues. */
void mh_h_c_seul_rapport_qualite_csv(mh_ctx *c)
{
	static const char *const CHAMPS[] = {"result", "reason", "bad", "longest", "worst", "worst_at", "measured", "expected"};
	mh_user u;
	mh_db *db = entree(c, &u);
	if (!db)
		return;
	mh_qfield q[2] = {{.name = "day", .type = MH_Q_STR}, {.name = "mountpoint", .type = MH_Q_STR}};
	mh_buf b;
	mh_buf_init(&b, 0);
	if (mh_query_deny(c, q, 2) != 0 || !jour_permis(c, &q[0]) || (q[1].present && mh_nul_500(c, q[1].s, q[1].len)))
		goto out;
	char id[32];
	const char *v[3] = {proprio(&u, id), q[0].present ? q[0].s : nullptr, q[1].present ? q[1].s : nullptr};
	static const unsigned t[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT};
	/* Une base sans jour : tous ses jours ; sinon le jour demandé, ou le dernier. */
	PGresult *r = mh_qt(db,
			    "WITH r AS (SELECT q.day, q.mountpoint, q.verdict, q.report->'criteria' AS c FROM base_quality_daily q"
			    " JOIN bases b USING (mountpoint) WHERE ($1::bigint IS NULL OR b.owner_id = $1)"
			    " AND ($3::text IS NULL OR q.mountpoint = $3))"
			    " SELECT day::text, mountpoint, verdict, c::text FROM r WHERE ($2::date IS NULL AND $3::text IS NOT NULL)"
			    " OR day = COALESCE($2::date, (SELECT max(day) FROM r)) ORDER BY day DESC, mountpoint",
			    3, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	mh_buf_puts(&b, "day_utc,mountpoint,verdict");
	for (int k = 0; k < MH_RQ_N; k++)
		for (size_t f = 0; f < sizeof CHAMPS / sizeof *CHAMPS; f++)
			mh_buf_putf(&b, ",%s_%s", mh_rq_critere_nom((mh_rq_critere)k), CHAMPS[f]);
	mh_buf_putc(&b, '\n');
	for (int i = 0; i < PQntuples(r); i++) {
		mh_buf_putf(&b, "%s,", PQgetvalue(r, i, 0));
		mh_csv_champ(PQgetvalue(r, i, 1), (size_t)PQgetlength(r, i, 1), &b);
		mh_buf_putf(&b, ",%s", PQgetvalue(r, i, 2));
		json_t *a = json_loadb(PQgetvalue(r, i, 3), (size_t)PQgetlength(r, i, 3), 0, nullptr);
		for (int k = 0; k < MH_RQ_N; k++) {
			const json_t *o = nullptr, *x;
			for (size_t n = 0; !o && (x = json_array_get(a, n)); n++) {
				const char *s = json_string_value(json_object_get(x, "id"));
				if (s && !strcmp(s, mh_rq_critere_nom((mh_rq_critere)k)))
					o = x;
			}
			for (size_t f = 0; f < sizeof CHAMPS / sizeof *CHAMPS; f++)
				csv_valeur(&b, json_object_get(o, CHAMPS[f]));
		}
		json_decref(a);
		mh_buf_putc(&b, '\n');
	}
	PQclear(r);
	if (mh_buf_failed(&b)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	mh_resp_text(c, 200, "text/csv; charset=utf-8", b.data, b.len);
	mh_resp_header(&c->resp, "content-disposition", "attachment; filename=\"rapports-qualite-bases.csv\"");
	mh_resp_header(&c->resp, "cache-control", "no-store");
out:
	mh_buf_free(&b);
	mh_qfields_free(q, 2);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
