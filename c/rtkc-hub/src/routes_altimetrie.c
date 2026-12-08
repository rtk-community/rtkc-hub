/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages de l'altimétrie, PROPRES AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust
 * répond 404). Écran : Système › Serveur › Conservation, carte « Modèles d'altitude ».
 *
 *   GET /api/v1/altimetry/settings   personnel : réglages, modèles et sources (fichiers présents),
 *                                    crédits des modèles actifs ; chemins pour l'administrateur
 *   PUT /api/v1/altimetry/settings   administrateur : champs à changer (altimetrie.h)
 *
 * Tout est éteint ou automatique par défaut ; rien n'est gardé hors du réglage (calcul à la
 * lecture). Chaque changement est journalisé : journal de modération (compte, avant et après)
 * et journal du hub (sans compte).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alti_hub.h"
#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

static mh_db *entree(mh_ctx *c, mh_user *u, mh_role min)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = min == MH_ROLE_VIEWER ? mh_staff(c, u) : mh_require(c, u, min);
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Hauteur des rovers allumée (mouvement et hauteur) : pour les crédits des sources du relief. */
static bool agl_allume(mh_db *db)
{
	PGresult *r = mh_q(db,
			   "SELECT count(*) FROM settings WHERE key IN ('rovers:mouvement', 'rovers:agl')"
			   " AND value->'enabled' = 'true'::jsonb",
			   0, nullptr, nullptr);
	bool on = mh_db_ok(r) && PQntuples(r) == 1 && !strcmp(PQgetvalue(r, 0, 0), "2");
	PQclear(r);
	return on;
}

static void repondre(mh_ctx *c, mh_db *db, const mh_user *u)
{
	mh_alt_reglages r, d;
	int etat = mh_alti_reglages(db, &r);
	if (etat == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	mh_alt_defaut(&d);
	json_t *doc = mh_alti_etat(c->app, &r, agl_allume(db), u->role >= MH_ROLE_ADMIN);
	json_t *reg = mh_alt_json(&r), *def = mh_alt_json(&d);
	bool ok = doc && reg && def && json_object_set_new(doc, "settings", reg) == 0;
	reg = nullptr;
	ok = ok && json_object_set_new(doc, "defaults", def) == 0;
	def = nullptr;
	ok = ok && json_object_set_new(doc, "origin", json_string(etat == 1 ? "reglage" : "defaut")) == 0;
	ok = ok && json_object_set_new(doc, "setting_unreadable", json_boolean(etat == -3)) == 0;
	ok = ok && json_object_set_new(doc, "kept_days", json_integer(0)) == 0;
	json_decref(reg);
	json_decref(def);
	if (ok)
		mh_resp_json(c, 200, doc);
	else {
		json_decref(doc);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	}
}

/* GET /api/v1/altimetry/settings */
void mh_h_c_seul_altimetrie_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_VIEWER);
	if (!db)
		return;
	repondre(c, db, &u);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/altimetry/settings : objet des champs à changer → 200 et le document de GET. */
void mh_h_c_seul_altimetrie_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, MH_ROLE_ADMIN);
	if (!db)
		return;
	json_t *body = nullptr;
	char *avant_txt = nullptr, *apres_txt = nullptr, *det = nullptr;
	if (mh_body_value(c, &body) != 0)
		goto out;
	mh_alt_reglages avant, apres;
	if (mh_alti_reglages(db, &avant) == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	apres = avant;
	char err[200];
	if (mh_alt_appliquer(body, &apres, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
		goto out;
	}
	json_t *ja = mh_alt_json(&avant), *jp = mh_alt_json(&apres);
	avant_txt = ja ? json_dumps(ja, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	apres_txt = jp ? json_dumps(jp, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	json_decref(ja);
	json_decref(jp);
	size_t nd = (avant_txt ? strlen(avant_txt) : 0) + (apres_txt ? strlen(apres_txt) : 0) + 32;
	det = avant_txt && apres_txt ? malloc(nd) : nullptr;
	if (!det || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	snprintf(det, nd, "{\"before\": %s, \"after\": %s}", avant_txt, apres_txt);
	const char *v[2] = {MH_ALTI_CLE, apres_txt};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    2, v, nullptr, t);
	bool ok = mh_db_ok(r);
	PQclear(r);
	bool change = !mh_alt_egal(&avant, &apres);
	if (ok && change) {
		char id[32];
		mh_i64s(u.id, id);
		const char *lv[5] = {id, "altimetrie_reglage", MH_ALTI_CLE, "", det};
		static const unsigned lt[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *l = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, lt);
		ok = mh_db_ok(l);
		PQclear(l);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (change) {
		mh_alti_vider();
		mh_info("altimétrie : réglage changé dans le back-office (géoïde des bases %s, modèle %s, relief %s,"
			" géoïde des récepteurs %s)",
			apres.geoide_actif ? "allumé" : "éteint",
			apres.geoide == MH_GD_AUTO ? "auto" : mh_gd_modeles[apres.geoide].id, mh_rel_infos[apres.relief].id,
			mh_rover_geoide_ids[apres.rover]);
	}
	repondre(c, db, &u);
out:
	free(avant_txt);
	free(apres_txt);
	free(det);
	json_decref(body);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
