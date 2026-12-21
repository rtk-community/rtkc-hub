/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Calculs GNSS fictifs du mode démonstration (demo_calculs.h), PROPRES AU HUB C :
 *
 *   GET /api/v1/demo/ssr     personnel : SSR fictif (forme de GET /api/v1/ssr et de
 *                            GET /api/v1/ssr/history, flux et alertes), ou {"active": false} si le mode
 *                            ne se montre pas à ce compte
 *   GET /api/v1/demo/ginan   personnel : Ginan et PPP des bases fictifs (forme de GET /api/v1/ssr et de
 *                            GET /api/v1/ppp, convergence), ou {"active": false}
 *
 * Routes à part (et non un ajout aux réponses de /api/v1/ssr ou /api/v1/ppp) : les vraies réponses
 * restent identiques, mode démonstration ou non. Ces routes ne font que lire le réglage du mode ;
 * elles n'appellent ni Ginan ni gnss-ssr, ne lisent aucun flux, ne téléchargent rien et n'écrivent rien
 * (ni base, ni configuration, ni caster, ni sourcetable).
 */
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "demo_calculs.h"
#include "json.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

/* routes_demo.c : 1 si le mode se montre à ce compte, 0 sinon, -2 base en échec. */
int mh_demo_montre(mh_db *db, const mh_user *u);

/* Personnel connecté et mode montré : 1. Sinon 0 : réponse déjà écrite (erreur, droits), ou mode
 * caché ({"active": false} écrit ici). La connexion est rendue dans tous les cas. */
static int verifier(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return 0;
	mh_user u;
	int ok = 0;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return 0;
	}
	if (mh_staff(c, &u)) {
		int m = mh_demo_montre(db, &u);
		if (m == -2) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		} else if (m == 0) {
			json_t *j = json_pack("{s:b}", "active", 0);
			if (j)
				mh_resp_json(c, 200, j);
			else
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		} else {
			ok = 1;
		}
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
	return ok;
}

static void repondre(mh_ctx *c, int (*vue)(json_t **, int64_t))
{
	if (!verifier(c))
		return;
	json_t *j = nullptr;
	if (vue(&j, (int64_t)time(nullptr)) == 0)
		mh_resp_json(c, 200, j);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

/* GET /api/v1/demo/ssr */
void mh_h_c_seul_demo_ssr(mh_ctx *c)
{
	repondre(c, mh_demo_ssr_vue);
}

/* GET /api/v1/demo/ginan */
void mh_h_c_seul_demo_ginan(mh_ctx *c)
{
	repondre(c, mh_demo_ginan_vue);
}
