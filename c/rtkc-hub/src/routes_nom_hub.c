/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Nom du hub, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404) :
 *
 *   GET /api/v1/branding/name   sans connexion (la page de connexion l'affiche) :
 *                               {"name": nom affiché, "default": nom par défaut}
 *   PUT /api/v1/branding/name   administrateur : {"name": "…"} ; vide → nom par défaut
 *
 * Réglage « hub:name » de la table settings (aucune migration). Cœur : src/nom_hub.c.
 */
#include <stdlib.h>
#include <string.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "nom_hub.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_nom_hub.h"
#include "routes_publiques.h"

#include "mh_common.h"

void mh_h_c_seul_nom_hub_lire(mh_ctx *c);
void mh_h_c_seul_nom_hub_regler(mh_ctx *c);

/* Nom gardé, revérifié à la lecture (une valeur posée à la main dans la base et refusée par
 * mh_nom_hub_nettoyer donne le nom par défaut). Rend une chaîne allouée, nul si la base refuse. */
char *mh_nom_hub_garde(mh_app *app)
{
	mh_db *db = mh_db_acquire(app->db, 10000);
	if (!db)
		return nullptr;
	const char *v[1] = {MH_NOM_HUB_CLE};
	PGresult *r = mh_q(db, "SELECT value FROM settings WHERE key = $1", 1, v, nullptr);
	char *out = nullptr;
	if (!mh_db_ok(r))
		goto fin;
	if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
		json_t *j = json_loads(PQgetvalue(r, 0, 0), JSON_DECODE_ANY, nullptr);
		if (j && json_is_string(j) &&
		    mh_nom_hub_nettoyer(json_string_value(j), json_string_length(j), &out) != MH_NOM_OK)
			out = nullptr;
		json_decref(j);
	}
	if (!out)
		out = strdup(MH_NOM_HUB_DEFAUT);
fin:
	PQclear(r);
	mh_db_release(app->db, db);
	return out;
}

/* GET /api/v1/branding/name */
void mh_h_c_seul_nom_hub_lire(mh_ctx *c)
{
	char *n = mh_nom_hub_garde(c->app);
	if (!n) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "lecture du nom du hub", 0);
		return;
	}
	mh_resp_json(c, 200, json_pack("{s:s, s:s}", "name", n, "default", MH_NOM_HUB_DEFAUT));
	free(n);
}

/* PUT /api/v1/branding/name (administrateur) */
void mh_h_c_seul_nom_hub_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "name", .type = MH_T_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto sortie;
	if (mh_body_deny(c, "HubName", f, 1) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN))
		goto fin;
	char *nom = nullptr;
	mh_nom_res res = mh_nom_hub_nettoyer(f[0].s, f[0].len, &nom);
	if (res == MH_NOM_MEMOIRE) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	if (res != MH_NOM_OK && res != MH_NOM_VIDE) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_nom_hub_raison(res), 0);
		goto fin;
	}
	PGresult *r;
	if (res == MH_NOM_VIDE) {
		const char *v[1] = {MH_NOM_HUB_CLE};
		r = mh_q(db, "DELETE FROM settings WHERE key = $1", 1, v, nullptr);
	} else {
		json_t *js = json_string(nom);
		mh_buf d;
		mh_buf_init(&d, 0);
		if (!js || mh_json_dump(js, &d) != 0) {
			json_decref(js);
			mh_buf_free(&d);
			free(nom);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto fin;
		}
		json_decref(js);
		const char *v[2] = {MH_NOM_HUB_CLE, d.data};
		static const unsigned ty[2] = {MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db,
			  "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())\n"
			  "             ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			  2, v, nullptr, ty);
		mh_buf_free(&d);
	}
	free(nom);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fin;
	}
	PQclear(r);
	mh_publiques_oublier(); /* le nom du hub paraît dans l'en-tête des pages publiques */
	mh_log(MH_LOG_INFO, "nom du hub %s par le compte %lld", res == MH_NOM_VIDE ? "remis par défaut" : "changé",
	       (long long)u.id);
	mh_db_release(c->app->db, db);
	db = nullptr;
	mh_h_c_seul_nom_hub_lire(c);
fin:
	mh_fields_free(f, 1);
	mh_user_free(&u);
sortie:
	if (db)
		mh_db_release(c->app->db, db);
}
