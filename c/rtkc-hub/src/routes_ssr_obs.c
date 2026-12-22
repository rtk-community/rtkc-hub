/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Observation des corrections SSR, PROPRE AU HUB C (routes « c_seul:: » ; le hub Rust répond 404) :
 * docs/hub-c/ssr-observe.md, critères gelés dans docs/hub-c/ssr-observe-criteres.md.
 *
 *   GET /api/v1/ssr/ages            personnel : âges des corrections par constellation et par source
 *                                   (table ssr_source_ages, écrite par mh-ssr, src/ssr_ages.h)
 *   GET /api/v1/ssr/ages/settings   personnel : réglage en vigueur (éteint par défaut)
 *   PUT /api/v1/ssr/ages/settings   administrateur : {enabled} ; éteindre efface les âges gardés
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec le
 * compte). Réglage éteint : rien n'est écrit, GET /api/v1/ssr est celui du Rust.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "ssr_ages.h"

#include "mh_common.h"

/* Réglage `cle` : 1 allumé, 0 éteint, -1 absent (défaut : éteint), -3 illisible, -2 erreur. */
static int etat_reglage(mh_db *db, const char *cle)
{
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			bool a = false;
			out = mh_ssr_ages_reglage_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &a) ? (a ? 1 : 0)
														 : -3;
		}
	}
	PQclear(r);
	return out;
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

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *cle, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, cle, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* {enabled, origin, default_enabled, setting_unreadable} */
static void repondre_reglage(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b}", "enabled", m == 1, "origin", m >= 0 ? "reglage" : "defaut",
				"default_enabled", 0, "setting_unreadable", m == -3);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Réglages de l'observation : un par fonction, chacun avec son effacement (requête littérale). */
typedef enum { OBS_AGES } obs_fonction;
static const struct {
	const char *cle, *nom, *corps, *on, *off;
} OBS[] = {
	[OBS_AGES] = {MH_SSR_AGES_CLE, "âges des corrections SSR par constellation", "SsrAgesSettings", "ssr_ages_on",
		      "ssr_ages_off"},
};

static PGresult *effacer(mh_db *db, obs_fonction f)
{
	switch (f) {
	case OBS_AGES:
		return mh_q(db, "DELETE FROM ssr_source_ages", 0, nullptr, nullptr);
	}
	return nullptr;
}

static void reglage_lire(mh_ctx *c, obs_fonction f)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre_reglage(c, etat_reglage(db, OBS[f].cle));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

static void reglage_regler(mh_ctx *c, obs_fonction f)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field fl[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, OBS[f].corps, fl, NF) != 0)
		goto out;
	bool on = fl[EN].b;
	int avant = etat_reglage(db, OBS[f].cle);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {OBS[f].cle, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int64_t effaces = 0;
	if (ok && !on) {
		r = effacer(db, f);
		ok = mh_db_ok(r);
		if (ok)
			effaces = strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	char det[96];
	snprintf(det, sizeof det, "{\"enabled\": %s, \"erased_rows\": %" PRId64 "}", on ? "true" : "false", effaces);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? OBS[f].on : OBS[f].off, OBS[f].cle, det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if ((avant == 1) != on)
		mh_info("%s : réglage %s dans le back-office%s", OBS[f].nom, on ? "allumé" : "éteint",
			on ? "" : ", données gardées effacées");
	repondre_reglage(c, etat_reglage(db, OBS[f].cle));
done:
	mh_fields_free(fl, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/ssr/ages/settings */
void mh_h_c_seul_ssr_ages_reglage_lire(mh_ctx *c)
{
	reglage_lire(c, OBS_AGES);
}

/* PUT /api/v1/ssr/ages/settings : {enabled} ; éteindre vide ssr_source_ages. */
void mh_h_c_seul_ssr_ages_reglage_regler(mh_ctx *c)
{
	reglage_regler(c, OBS_AGES);
}

/* GET /api/v1/ssr/ages : {enabled, sources: [{source_id, name, mountpoint, updated_at, record_age_s,
 * ages}]} ; réglage éteint : sources vide. */
void mh_h_c_seul_ssr_ages(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	int m = etat_reglage(db, MH_SSR_AGES_CLE);
	json_t *src = nullptr;
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (m == 1) {
		src = mh_json_cell(
			c, mh_q(db,
				"SELECT COALESCE(json_agg(json_build_object('source_id', a.source_id, 'name', s.name, "
				"'mountpoint', s.mountpoint, 'updated_at', a.updated_at, 'record_age_s', "
				"round(extract(epoch FROM now() - a.updated_at)::numeric, 1), 'ages', a.ages) "
				"ORDER BY s.name, a.source_id), '[]'::json)\n"
				"  FROM ssr_source_ages a JOIN ssr_sources s ON s.id = a.source_id",
				0, nullptr, nullptr));
		if (!src)
			goto out;
	} else {
		src = json_array();
	}
	json_t *doc = json_pack("{s:b,s:o}", "enabled", m == 1, "sources", src);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
