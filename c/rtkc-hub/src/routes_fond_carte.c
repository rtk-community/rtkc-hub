/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fond de carte OpenFreeMap des cartes de Vigie, PROPRE AU HUB C (voir fond_carte.h ; ROUTES_C_SEUL
 * de tools/routes_rust.py, le hub Rust répond 404). Réglage allumé d'origine, dans Système › Données ;
 * MH_FOND_CARTE_DEFAUT=0 : éteint tant que l'administrateur n'a rien réglé.
 *
 *   GET /api/v1/fond-carte/settings  tout compte connecté : {enabled, origin, default_enabled,
 *                                    setting_unreadable, host}
 *   PUT /api/v1/fond-carte/settings  administrateur : {enabled}
 *   GET /carte-fond/{*name}          tout compte connecté, réglage allumé : style, TileJSON, tuiles,
 *                                    glyphes, pictogrammes, par le cache du hub. Réglage éteint ou
 *                                    illisible : 404, sans aucune requête vers l'extérieur.
 *
 * Allumer ou éteindre est journalisé (journal du hub, sans compte ; journal de modération, avec le
 * compte).
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "fond_carte.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_bases.h"
#include "sql_rust.h"

#include "mh_common.h"

/* État sans réglage écrit : allumé, sauf si l'exploitant a mis MH_FOND_CARTE_DEFAUT=0. */
static bool origine(void)
{
	const char *v = getenv("MH_FOND_CARTE_DEFAUT");
	return !(v && !strcmp(v, "0"));
}

/* 1 allumé, 0 éteint (réglage écrit), -1 jamais réglé (voir origine()), -3 illisible (éteint), -2 erreur. */
static int etat(mh_db *db)
{
	const char *v[1] = {MH_FOND_CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *s = PQgetvalue(r, 0, 0);
			bool a = false;
			out = mh_fond_reglage_lire(s, strlen(s), &a) ? (a ? 1 : 0) : -3;
		}
	}
	PQclear(r);
	return out;
}

static bool allume(int m) { return m == 1 || (m == -1 && origine()); }

static bool journal(mh_db *db, const mh_user *u, const char *action, const char *details)
{
	char id[32];
	mh_i64s(u->id, id);
	const char *v[5] = {id, action, MH_FOND_CLE, "", details};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db, SQL_MODERATION_LOG, 5, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok;
}

/* Compte connecté (administrateur si `admin`) : la connexion à la base, ou nullptr (réponse écrite). */
static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (admin && !mh_require(c, u, MH_ROLE_ADMIN)) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static void repondre(mh_ctx *c, int m)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:b, s:s, s:b, s:b, s:s}", "enabled", allume(m), "origin", m >= 0 ? "reglage" : "defaut",
				"default_enabled", origine(), "setting_unreadable", m == -3, "host", "tiles.openfreemap.org");
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/fond-carte/settings */
void mh_h_c_seul_fond_carte_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, etat(db));
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/fond-carte/settings : {enabled}. */
void mh_h_c_seul_fond_carte_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "FondCarteSettings", f, NF) != 0)
		goto out;
	bool on = f[EN].b;
	int avant = etat(db);
	if (avant == -2 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_FOND_CLE, on ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok && allume(avant) != on)
		ok = journal(db, &u, on ? "fond_carte_on" : "fond_carte_off", on ? "{\"enabled\": true}" : "{\"enabled\": false}");
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (allume(avant) != on)
		mh_info("fond de carte OpenFreeMap : réglage %s dans Vigie%s", on ? "allumé" : "éteint",
			on ? " (le hub contactera tiles.openfreemap.org)" : "");
	repondre(c, etat(db));
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /carte-fond/{*name} */
void mh_h_c_seul_fond_carte(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	int m = etat(db);
	mh_user_free(&u);
	/* La connexion à la base est rendue avant toute requête vers l'extérieur (jusqu'à 15 s). */
	mh_db_release(c->app->db, db);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	if (!allume(m)) {
		c->resp.status = 404;
		return;
	}
	size_t n;
	const char *name = mh_bases_path(c, "name", &n);
	if (!name)
		return;
	if (c->req->query.p) {
		c->resp.status = 404;
		return;
	}
	mh_buf corps;
	mh_buf_init(&corps, MH_FOND_CORPS_MAX);
	const char *mime = "application/octet-stream";
	bool du_cache = false;
	mh_fond_res res = mh_fond_servir(mh_fond_cfg_service(), name, n, &corps, &mime, &du_cache);
	if (res == MH_FOND_OK) {
		mh_resp_text(c, 200, mime, corps.data ? corps.data : "", corps.len);
		/* Réservé au compte connecté : le navigateur le garde, aucun cache partagé. */
		mh_resp_header(&c->resp, "cache-control", "private, max-age=86400");
		mh_resp_header(&c->resp, "x-fond-carte", du_cache ? "cache" : "amont");
	} else if (res == MH_FOND_INJOIGNABLE) {
		c->resp.status = 502;
	} else {
		c->resp.status = 404;
	}
	mh_buf_free(&corps);
}
