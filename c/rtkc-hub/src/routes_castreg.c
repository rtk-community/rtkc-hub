/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/caster/settings : réglages du caster vus du hub, ports, fichiers écrits et heure de
 * la dernière régénération de la sourcetable. PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Mêmes droits que GET /api/v1/caster/status
 * (require_staff). Lecture seule : ces réglages sont des variables d'environnement (castreg.h) ;
 * régénérer la sourcetable reste POST /api/v1/caster/reload. Rien d'écrit, rien de gardé.
 */
#include <stdlib.h>

#include "castreg.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

/* Comme var() de config.c : une variable vide ou blanche vaut absente (défaut du hub). */
static const char *variable(const char *k)
{
	const char *v = getenv(k);
	for (const char *p = v; p && *p; p++)
		if (!(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == '\v' || *p == '\f'))
			return v;
	return nullptr;
}

void mh_h_c_seul_caster_settings(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	mh_db_release(c->app->db, db);
	if (!mh_staff(c, &u)) {
		mh_user_free(&u);
		return;
	}
	mh_user_free(&u);
	const mh_config *cfg = &c->app->cfg;
	mh_castreg_entree e = {
		.caster_host = cfg->caster_host,
		.caster_port = cfg->caster_port,
		.adm_port = cfg->caster_adm_port,
		.hashed_auth = cfg->caster_hashed_auth,
		.auth_env = variable("CASTER_AUTH_HASH"),
		.public_host = cfg->public_caster_host,
		.has_public_port = cfg->has_public_caster_port,
		.public_port = cfg->public_caster_port,
	};
	mh_castreg_fichiers(cfg->caster_config_dir, &e);
	json_t *v = mh_castreg_vue(&e);
	if (v)
		mh_resp_json(c, 200, v);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}
