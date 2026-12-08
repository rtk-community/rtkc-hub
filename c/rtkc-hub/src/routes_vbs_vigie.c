/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage « Vigie du VBS », PROPRE AU HUB C (voir vbs_vigie.h ; routes « c_seul:: » de src/routes_table.c,
 * le hub Rust répond 404). Écrit en salle blanche à partir de la fiche d'interface de vbsd, sans
 * lecture du code de vbsd ; vbsd n'est pas modifié.
 *
 *   GET /api/v1/vbs/vigie/settings  personnel : réglage en vigueur
 *   PUT /api/v1/vbs/vigie/settings  administrateur : {enabled} ; éteindre vide le cache
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec
 * le compte).
 */
#include <stdio.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "vbs_vigie.h"

#include "mh_common.h"

/* Réglage en vigueur : 1 allumé ; 0 éteint ; -1 absent (éteint) ; -2 base en échec ; -3 illisible. */
static int etat(mh_db *db)
{
	const char *v[1] = {MH_VBSV_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			bool a = false;
			out = mh_vbsv_reglage_lire(s, strlen(s), &a) ? (a ? 1 : 0) : -3;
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

/* ------------------------------------------------------------------ réglage */

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, MH_VBSV_CLE, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* {enabled, origin, default_enabled, setting_unreadable, cache_entries, cache_max, cache_ttl_s} */
static void repondre(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:I, s:i, s:i}", "enabled", m == 1, "origin",
				m >= 0 ? "reglage" : "defaut", "default_enabled", 0, "setting_unreadable", m == -3,
				"cache_entries", (json_int_t)mh_vbsv_cache_count(), "cache_max", (int)MH_VBSV_CACHE_MAX,
				"cache_ttl_s", (int)MH_VBSV_TTL_S);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/vbs/vigie/settings */
void mh_h_c_seul_vbs_vigie_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, etat(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/vigie/settings : {enabled}. Éteindre vide le cache des décisions. */
void mh_h_c_seul_vbs_vigie_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "VbsVigieSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = etat(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_VBSV_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Effacé dès l'extinction, avant même la validation : rien ne doit survivre au réglage éteint. */
	size_t effaces = on ? 0 : mh_vbsv_cache_clear();
	char det[96];
	snprintf(det, sizeof det, "{\"enabled\": %s, \"erased_cache_entries\": %zu}", on ? "true" : "false", effaces);
	if (ok && (avant == 1) != on)
		ok = journal(db, &u, on ? "vbs_vigie_on" : "vbs_vigie_off", det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	/* Vidé encore une fois après la validation : une requête qui a lu l'ancien réglage (allumé) entre
	 * les deux trouve une époque changée et ne range rien (mh_vbsv_cache_put). */
	if (!on)
		(void)mh_vbsv_cache_clear();
	mh_info("vigie du VBS : réglage %s dans le back-office%s", on ? "allumé" : "éteint",
		on ? "" : ", décisions gardées en mémoire effacées");
	repondre(c, etat(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
