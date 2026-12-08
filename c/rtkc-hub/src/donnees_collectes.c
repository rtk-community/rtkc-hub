/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage des collectes de données des pages Vigie, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Écran : Système › Serveur › Conservation.
 *
 *   GET /api/v1/collectes          personnel : {collectes: [{name, title, detail, personal,
 *                                  enabled, since, retention_days}]}
 *   PUT /api/v1/collectes/{name}   administrateur : {enabled: bool} → 200 et la même liste ;
 *                                  éteindre efface ce que la collecte a gardé (`erased` : lignes)
 *
 * Journal : « collecte <nom> allumée / éteinte par le compte n° N », jamais le nom du compte.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "conservation_db.h"
#include "log.h"
#include "outils_routes.h"

#include "mh_common.h"

/* Liste rendue par GET et PUT ; `efface` : lignes effacées par le PUT (-1 : rien à dire). */
static void repondre(mh_ctx *c, mh_db *db, int64_t efface)
{
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *l = json_array();
	for (size_t i = 0; l && i < mh_collectes_nombre(); i++) {
		const mh_collecte_def *d = mh_collecte_n(i);
		bool actif;
		char depuis[32];
		if (mh_collecte_etat(db, d, &actif, depuis, err, sizeof err) != 0) {
			json_decref(l);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			return;
		}
		json_array_append_new(l, json_pack("{s:s,s:s,s:s,s:b,s:b,s:o,s:i}", "name", d->nom, "title", d->titre,
						   "detail", d->detail, "personal", d->personnelle, "enabled", actif,
						   "since", actif && depuis[0] ? json_string(depuis) : json_null(),
						   "retention_days", (int)cons.plafond));
	}
	json_t *doc = l ? json_pack("{s:o}", "collectes", l) : nullptr;
	if (doc && efface >= 0)
		json_object_set_new(doc, "erased", json_integer(efface));
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

/* GET /api/v1/collectes */
void mh_h_c_seul_collectes_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) == 0) {
		if (mh_staff(c, &u))
			repondre(c, db, -1);
		mh_user_free(&u);
	}
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/collectes/{name} : {enabled} */
void mh_h_c_seul_collectes_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	enum { ENABLED, NF };
	mh_field f[NF] = {[ENABLED] = {.name = "enabled", .type = MH_T_BOOL}};
	size_t nl = 0;
	const char *nom = mh_param_len(c, "name", &nl);
	const mh_collecte_def *d = nom && !c->params_bad ? mh_collecte_trouver(nom, nl) : nullptr;
	if (!mh_require(c, &u, MH_ROLE_ADMIN))
		goto done;
	if (!d) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, "collecte inconnue", 0);
		goto done;
	}
	if (mh_body(c, "CollecteSetting", f, NF) != 0)
		goto done;
	uint64_t effaces = 0;
	char err[256];
	if (mh_collecte_regler(db, d, f[ENABLED].b, u.id, &effaces, err, sizeof err) != 0) {
		mh_error("collecte %s : %s", d->nom, err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		if (f[ENABLED].b)
			mh_info("collecte %s allumée dans le back-office par le compte n° %" PRId64, d->nom, u.id);
		else
			mh_info("collecte %s éteinte dans le back-office par le compte n° %" PRId64 " : %" PRIu64
				" lignes effacées",
				d->nom, u.id, effaces);
		repondre(c, db, f[ENABLED].b ? -1 : (int64_t)effaces);
	}
	mh_fields_free(f, NF);
done:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
