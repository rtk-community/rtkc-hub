/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des pages Rovers de Vigie, PROPRES AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le
 * hub Rust répond 404 ; décision du propriétaire du 16/12/2026). Fonctions pures : rover_donnees.h.
 *
 *   GET  /api/v1/rover/devices/details      propriétaire (compte du hub) des
 *                                            appareils visibles par l'appelant ; le nom du compte
 *                                            n'est montré qu'au personnel (opérateur,
 *                                            administrateur) et au compte lui-même, jamais à une
 *                                            application de flotte
 *   GET  /api/v1/rover-apps/details         description des applications (opérateur)
 *   PUT  /api/v1/rover-apps/{id}/description {description|null}  (opérateur, journalisé)
 *   GET  /api/v1/moderation/controls        état des contrôles automatiques des rovers (personnel)
 *   PUT  /api/v1/moderation/controls/{code} {enabled}  coupe ou rallume un contrôle (opérateur,
 *                                            journalisé ; coupé, ses signalements ouverts sont fermés)
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rover_controles.h"
#include "rover_devices.h"
#include "rover_donnees.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"

#include "mh_common.h"

#define SQL_RD_DEVICES                                                                                    \
	"SELECT d.id, d.owner_id, u.username FROM rover_devices d"                                           \
	" LEFT JOIN users u ON u.id = d.owner_id"                                                            \
	" WHERE ($1 OR d.owner_id = $2 OR d.app_id = $3) ORDER BY d.created_at DESC LIMIT 500"

/* GET /api/v1/rover/devices/details */
void mh_h_c_seul_rover_devices_details(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_manager m;
	if (mh_manager_auth(c, db, &m) != 0)
		goto out;
	bool all = !m.app && (m.user.role == MH_ROLE_OPERATOR || m.user.role == MH_ROLE_ADMIN);
	char owner[32] = "";
	if (!m.app)
		mh_i64s(m.user.id, owner);
	const char *v[3] = {all ? "true" : "false", m.app ? nullptr : owner, m.app ? m.app_id : nullptr};
	static const unsigned t[3] = {MH_OID_BOOL, MH_OID_INT8, MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RD_DEVICES, 3, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto out;
	}
	json_t *items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		/* Le nom du compte : au personnel, ou au compte lui-même ; jamais à une application. */
		bool voit = !m.app && !PQgetisnull(r, i, 2) && (all || (!PQgetisnull(r, i, 1) && mh_db_i64(r, i, 1) == m.user.id));
		json_t *o = json_pack("{s:s, s:o}", "id", PQgetvalue(r, i, 0), "owner",
				      voit ? json_string(PQgetvalue(r, i, 2)) : json_null());
		if (!o || json_array_append_new(items, o) != 0) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	if (!items)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		mh_station_reply(c, 200, json_pack("{s:o}", "devices", items));
out:
	mh_manager_free(&m);
	mh_db_release(c->app->db, db);
}

static bool operateur(mh_ctx *c, const mh_user *u)
{
	if (u->role == MH_ROLE_OPERATOR || u->role == MH_ROLE_ADMIN)
		return true;
	mh_station_error(c, 403, "forbidden", "réservé aux opérateurs", -1);
	return false;
}

/* GET /api/v1/rover-apps/details */
void mh_h_c_seul_rover_apps_details(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!operateur(c, &u))
		goto done;
	PGresult *r = mh_q(db, "SELECT id, description FROM rover_apps ORDER BY created_at DESC LIMIT 500", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto done;
	}
	json_t *items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		json_t *o = json_pack("{s:s, s:o}", "id", PQgetvalue(r, i, 0), "description",
				      PQgetisnull(r, i, 1) ? json_null() : json_string(PQgetvalue(r, i, 1)));
		if (!o || json_array_append_new(items, o) != 0) {
			json_decref(items);
			items = nullptr;
		}
	}
	PQclear(r);
	if (!items)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	else
		mh_station_reply(c, 200, json_pack("{s:o}", "apps", items));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-apps/{id}/description {"description": "…"} ou null (effacée) */
void mh_h_c_seul_rover_apps_description(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "description", .type = MH_T_OPT_STR}};
	mh_buf desc;
	mh_buf_init(&desc, 0);
	bool lu = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || !operateur(c, &u))
		goto done;
	if (memchr(id, 0, idl)) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_serde_struct(c->body, c->body_len, "AppDescription", f, 1, &err);
	mh_buf_free(&err);
	lu = true;
	if (rc != 0) {
		mh_station_error(c, 400, "invalid_body", "JSON attendu : {\"description\": \"…\"} ou {\"description\": null}", -1);
		goto done;
	}
	const char *raison = nullptr;
	int dr = f[0].present ? mh_rd_description(f[0].s, f[0].len, &desc, &raison) : 0;
	if (dr < 0) {
		mh_station_error(c, 400, "invalid_body", raison ? raison : "description refusée", -1);
		goto done;
	}
	const char *v[2] = {id, dr == 1 ? desc.data : nullptr};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
	if (mh_db_begin(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	PGresult *r = mh_qt(db, "UPDATE rover_apps SET description = $2 WHERE id = $1 RETURNING id", 2, v, nullptr, t);
	bool ok = mh_db_ok(r), trouve = ok && PQntuples(r) == 1;
	PQclear(r);
	if (trouve) {
		char uid[32];
		mh_i64s(u.id, uid);
		const char *vj[3] = {uid, id, dr == 1 ? "{\"description\": true}" : "{\"description\": false}"};
		static const unsigned tj[3] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, 'rover_app_description', $2, $3)",
			  3, vj, nullptr, tj);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || !trouve) {
		mh_db_rollback(db);
		if (!ok)
			mh_station_unavailable(c, nullptr);
		else
			mh_station_error(c, 404, "app_unknown", "application inconnue", -1);
		goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	mh_station_reply(c, 200, json_pack("{s:s, s:o}", "id", id, "description", dr == 1 ? json_string(desc.data) : json_null()));
done:
	mh_user_free(&u);
out:
	if (lu)
		mh_fields_free(f, 1);
	mh_buf_free(&desc);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/moderation/controls : {"controls": [{code, enabled, updated_at|null}]}, dans l'ordre de
 * la page ; un contrôle sans ligne en base est allumé (défaut). */
void mh_h_c_seul_moderation_controles(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_staff(c, &u))
		goto done;
	PGresult *r = mh_q(db, "SELECT code, enabled, to_char(updated_at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"') FROM rover_controls",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	json_t *a = json_array();
	for (int i = 0; a && i < MH_RC_N; i++) {
		bool on = true;
		const char *quand = nullptr;
		for (int k = 0; k < PQntuples(r); k++)
			if (!strcmp(PQgetvalue(r, k, 0), MH_RC_CODES[i])) {
				on = mh_db_bool(r, k, 1);
				quand = PQgetvalue(r, k, 2);
			}
		if (json_array_append_new(a, json_pack("{s:s, s:b, s:o}", "code", MH_RC_CODES[i], "enabled", on, "updated_at",
							quand ? json_string(quand) : json_null())) != 0) {
			json_decref(a);
			a = nullptr;
		}
	}
	PQclear(r);
	if (!a) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	mh_station_reply(c, 200, json_pack("{s:o}", "controls", a));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/moderation/controls/{code} {"enabled": true|false} */
void mh_h_c_seul_moderation_controle_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "enabled", .type = MH_T_BOOL}};
	bool lu = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t cl;
	const char *code = mh_bases_path(c, "code", &cl);
	if (!code || !operateur(c, &u))
		goto done;
	int k = mh_rc_indice(code, cl);
	if (k < 0) {
		mh_station_error(c, 404, "control_unknown", "contrôle inconnu", -1);
		goto done;
	}
	mh_buf err;
	mh_buf_init(&err, 0);
	int rc = mh_serde_struct(c->body, c->body_len, "RoverControl", f, 1, &err);
	mh_buf_free(&err);
	lu = true;
	if (rc != 0) {
		mh_station_error(c, 400, "invalid_body", "JSON attendu : {\"enabled\": true} ou {\"enabled\": false}", -1);
		goto done;
	}
	bool on = f[0].b;
	char uid[32];
	mh_i64s(u.id, uid);
	const char *v[3] = {MH_RC_CODES[k], on ? "true" : "false", uid};
	static const unsigned t[3] = {MH_OID_TEXT, MH_OID_BOOL, MH_OID_INT8};
	if (mh_db_begin(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	PGresult *r = mh_qt(db,
			    "INSERT INTO rover_controls (code, enabled, updated_at, updated_by) VALUES ($1, $2, now(), $3)"
			    " ON CONFLICT (code) DO UPDATE SET enabled = EXCLUDED.enabled, updated_at = now(), updated_by = EXCLUDED.updated_by",
			    3, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int64_t fermes = 0;
	if (ok && !on) {
		/* Contrôle coupé : ses signalements encore ouverts ne disent plus rien de vrai. */
		r = mh_qt(db, "UPDATE rover_flags SET closed_at = now() WHERE code = $1 AND closed_at IS NULL", 1, v, nullptr, t);
		ok = mh_db_ok(r);
		if (ok)
			fermes = strtoll(PQcmdTuples(r), nullptr, 10);
		PQclear(r);
	}
	if (ok) {
		char det[64];
		snprintf(det, sizeof det, "{\"enabled\": %s, \"closed\": %" PRId64 "}", on ? "true" : "false", fermes);
		const char *vj[4] = {uid, on ? "controle_on" : "controle_off", MH_RC_CODES[k], det};
		static const unsigned tj[4] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, $2, $3, $4)", 4, vj, nullptr, tj);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok) {
		mh_db_rollback(db);
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	if (mh_db_commit(db) != 0) {
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	mh_station_reply(c, 200, json_pack("{s:s, s:b, s:I}", "code", MH_RC_CODES[k], "enabled", on, "closed_flags", (json_int_t)fermes));
done:
	mh_user_free(&u);
out:
	if (lu)
		mh_fields_free(f, 1);
	mh_db_release(c->app->db, db);
}
