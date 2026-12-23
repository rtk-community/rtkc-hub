/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Surveillance des bases, réglage « ne peut pas juger », PROPRE AU HUB C (routes « c_seul:: » ; le
 * hub Rust répond 404) : docs/hub-c/surveillance-incertaine.md, règles dans watch.h.
 *
 *   GET /api/v1/watch/uncertainty   personnel : réglage en vigueur (éteint par défaut) et les deux
 *                                   seuils employés (ceux de la règle « antenne déplacée »)
 *   PUT /api/v1/watch/uncertainty   administrateur : {enabled}
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec le
 * compte). Le réglage est lu par mh-poller à chaque passage de la surveillance (watch_db.c) : le
 * verdict de chaque base suit au passage suivant. Réglage éteint : diagnostic du hub Rust.
 */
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
#include "watch.h"

#include "mh_common.h"

/* 1 allumé, 0 éteint, -1 absent (défaut : éteint), -3 illisible (éteint), -2 erreur. */
static int etat_reglage(mh_db *db)
{
	const char *v[1] = {MH_WATCH_INCERTAIN_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			bool a = false;
			out = mh_watch_incertain_lire(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), &a) ? (a ? 1 : 0)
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

/* {enabled, origin, default_enabled, setting_unreadable, min_solutions, min_share} */
static void repondre(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:i, s:f}", "enabled", m == 1, "origin",
				m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable", m == -3,
				"min_solutions", (int)MH_WI_SOLUTIONS_MIN, "min_share", MH_WI_PART_MIN);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/watch/uncertainty */
void mh_h_c_seul_watch_incertain_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, etat_reglage(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/watch/uncertainty : {enabled} */
void mh_h_c_seul_watch_incertain_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field fl[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "WatchUncertaintySettings", fl, NF) != 0)
		goto out;
	bool on = fl[EN].b;
	int avant = etat_reglage(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_WATCH_INCERTAIN_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && (avant == 1) != on) {
		char id[32];
		mh_i64s(u.id, id);
		const char *vj[5] = {id, on ? "watch_uncertainty_on" : "watch_uncertainty_off", MH_WATCH_INCERTAIN_CLE, "",
				     on ? "{\"enabled\": true}" : "{\"enabled\": false}"};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_MODERATION_LOG, 5, vj, nullptr, t);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if ((avant == 1) != on)
		mh_info("surveillance : réglage « ne peut pas juger » %s dans le back-office", on ? "allumé" : "éteint");
	repondre(c, etat_reglage(db));
done:
	mh_fields_free(fl, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
