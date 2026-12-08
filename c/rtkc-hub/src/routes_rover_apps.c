/*
 * Applications de flotte (crates/hub/src/api/rover_apps.rs : create, list, revoke) : jeton
 * d'application `ra1.<id12>.<secret32>` rendu une seule fois, empreinte argon2 en base.
 * Erreurs au format des stations (StationError), sauf l'extracteur AuthUser (ApiError).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rover_donnees.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"
#include "text.h"

#include "rover_gw.h"

#include "mh_common.h"

/* rover_apps::operator */
static bool operator_(mh_ctx *c, const mh_user *u)
{
	if (u->role == MH_ROLE_OPERATOR || u->role == MH_ROLE_ADMIN)
		return true;
	mh_station_error(c, 403, "forbidden", "réservé aux opérateurs", -1);
	return false;
}


/* POST /api/v1/rover-apps : nouvelle application ; le jeton n'est rendu qu'ici. */
void mh_h_rover_apps_create(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	/* « description » : propre au hub C (rover_donnees.h ; le Rust l'ignore). */
	mh_field f[4] = {{.name = "name", .type = MH_T_STR},
			 {.name = "quota_per_min", .type = MH_T_OPT_I32},
			 {.name = "max_devices", .type = MH_T_OPT_I32},
			 {.name = "description", .type = MH_T_OPT_STR}};
	mh_buf err, name, desc;
	mh_buf_init(&err, 0);
	mh_buf_init(&name, 0);
	mh_buf_init(&desc, 0);
	char id[13], secret[33], hash[MH_PHC_MAX];
	secret[0] = '\0';
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!operator_(c, &u))
		goto done;
	/* serde_json::from_slice : toute erreur donne le même message. Les trois champs du Rust
	 * d'abord (forme liste [nom, quota, max] comprise, comme serde) ; « description », propre au
	 * C, seulement dans la forme objet : une liste de trois éléments reste acceptée (banc
	 * rover_apps, requête 29). */
	size_t deb = 0;
	while (deb < c->body_len &&
	       (c->body[deb] == ' ' || c->body[deb] == '\t' || c->body[deb] == '\r' || c->body[deb] == '\n'))
		deb++;
	if (mh_serde_struct(c->body, c->body_len, "NewApp", f, 3, &err) != 0 ||
	    (deb < c->body_len && c->body[deb] == '{' &&
	     mh_serde_struct(c->body, c->body_len, "NewApp", &f[3], 1, &err) != 0)) {
		mh_station_error(c, 400, "invalid_body",
				 "JSON attendu : {\"name\": \"…\", \"quota_per_min\": 60, \"max_devices\": 500}", -1);
		goto done;
	}
	/* chars().filter(!is_control).take(64).collect().trim() */
	mh_strip_control(f[0].s, f[0].len, 64, &name);
	size_t a = 0, n = 0;
	if (name.data)
		mh_trim_unicode(name.data, name.len, &a, &n);
	if (mh_buf_failed(&name)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (n == 0) {
		mh_station_error(c, 400, "invalid_body", "nom de l'application requis (64 caractères au plus)", -1);
		goto done;
	}
	int64_t quota = f[1].present ? f[1].i : 60, max = f[2].present ? f[2].i : 500;
	if (quota < 1 || quota > 600 || max < 1 || max > 10000) {
		mh_station_error(c, 400, "invalid_body", "quota_per_min de 1 à 600, max_devices de 1 à 10 000", -1);
		goto done;
	}
	const char *raison = nullptr;
	int dr = f[3].present ? mh_rd_description(f[3].s, f[3].len, &desc, &raison) : 0;
	if (dr < 0) {
		mh_station_error(c, 400, "invalid_body", raison ? raison : "description refusée", -1);
		goto done;
	}
	if (mh_random_token(id, 12) != 0 || mh_random_token(secret, 32) != 0 ||
	    mh_password_hash(secret, 32, hash) != 0) {
		mh_station_error(c, 503, "unavailable", "réessayer", -1);
		goto done;
	}
	char *nm = strndup(name.data + a, n), uid[32], qs[32], ms[32];
	if (!nm) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_i64s(u.id, uid);
	mh_i64s(quota, qs);
	mh_i64s(max, ms);
	const char *v[7] = {id, nm, uid, hash, qs, ms, dr == 1 ? desc.data : nullptr};
	static const unsigned t[7] = {MH_OID_TEXT, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_INT4, MH_OID_INT4, MH_OID_TEXT};
	PGresult *r = dr == 1 ? mh_qt(db,
				      "INSERT INTO rover_apps (id, name, created_by, token_hash, quota_per_min, max_devices,"
				      " description) VALUES ($1, $2, $3, $4, $5, $6, $7)",
				      7, v, nullptr, t)
			      : mh_qt(db, SQL_RA_INSERT, 6, v, nullptr, t);
	if (!mh_db_ok(r)) {
		free(nm);
		mh_station_unavailable(c, r);
		goto done;
	}
	PQclear(r);
	mh_info("application de flotte créée (%s)", id);
	char tok[64];
	snprintf(tok, sizeof tok, "ra1.%s.%s", id, secret);
	json_t *rep = json_pack("{s:s, s:s, s:s, s:I, s:I, s:s}", "id", id, "name", nm, "token", tok, "quota_per_min",
				(json_int_t)quota, "max_devices", (json_int_t)max, "note",
				"jeton rendu une seule fois ; il ne sert qu'à gérer les appareils de l'application");
	if (rep && dr == 1 && json_object_set_new(rep, "description", json_string(desc.data)) != 0) {
		json_decref(rep);
		rep = nullptr;
	}
	mh_station_reply(c, 201, rep);
	mh_wipe(tok, sizeof tok);
	free(nm);
done:
	mh_user_free(&u);
out:
	mh_wipe(secret, sizeof secret);
	mh_fields_free(f, 4);
	mh_buf_free(&err);
	mh_buf_free(&name);
	mh_buf_free(&desc);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover-apps : applications, sans secret. */
void mh_h_rover_apps_list(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!operator_(c, &u))
		goto done;
	PGresult *r = mh_q(db, SQL_RA_LIST, 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto done;
	}
	json_t *items = json_array();
	for (int i = 0; items && i < PQntuples(r); i++) {
		json_t *ca = mh_utc3_cell(r, i, 4), *lu = mh_utc3_cell(r, i, 5), *ra = mh_utc3_cell(r, i, 6);
		if (!ca || !lu || !ra) {
			json_decref(ca);
			json_decref(lu);
			json_decref(ra);
			json_decref(items);
			items = nullptr;
			break;
		}
		json_t *o = json_pack("{s:s, s:s, s:I, s:I, s:I, s:o?, s:o?, s:o?}", "id", PQgetvalue(r, i, 0), "name",
				      PQgetvalue(r, i, 1), "quota_per_min", (json_int_t)mh_db_i64(r, i, 2),
				      "max_devices", (json_int_t)mh_db_i64(r, i, 3), "active_devices",
				      (json_int_t)mh_db_i64(r, i, 7), "created_at_utc", ca, "last_used_at_utc", lu,
				      "revoked_at_utc", ra);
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

/* DELETE /api/v1/rover-apps/{id}[?with_devices=true] */
void mh_h_rover_apps_revoke(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "with_devices", .type = MH_Q_BOOL}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t idl;
	const char *id = mh_bases_path(c, "id", &idl);
	if (!id || mh_query(c, q, 1) != 0 || !operator_(c, &u))
		goto done;
	if (memchr(id, 0, idl)) { /* texte lié avec un octet nul : PostgreSQL le refuse */
		mh_station_unavailable(c, nullptr);
		goto done;
	}
	const char *v[1] = {id};
	static const unsigned t[1] = {MH_OID_TEXT};
	PGresult *r = mh_qt(db, SQL_RA_REVOKE, 1, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_station_unavailable(c, r);
		goto done;
	}
	bool found = strcmp(PQcmdTuples(r), "0") != 0;
	PQclear(r);
	if (!found) {
		mh_station_error(c, 404, "app_unknown", "application inconnue ou déjà révoquée", -1);
		goto done;
	}
	int64_t devices = 0;
	if (q[0].present && q[0].b) {
		r = mh_qt(db, SQL_RA_REVOKE_DEVICES, 1, v, nullptr, t);
		if (!mh_db_ok(r)) {
			mh_station_unavailable(c, r);
			goto done;
		}
		devices = PQntuples(r);
		for (int i = 0; i < PQntuples(r); i++)
			mh_gw_forget_device(PQgetvalue(r, i, 0));
		PQclear(r);
	}
	mh_info("application de flotte révoquée (%" PRId64 " appareils)", devices);
	mh_station_reply(c, 200,
			 json_pack("{s:s%, s:b, s:I}", "id", id, idl, "revoked", 1, "devices_revoked",
				   (json_int_t)devices));
done:
	mh_user_free(&u);
out:
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}
