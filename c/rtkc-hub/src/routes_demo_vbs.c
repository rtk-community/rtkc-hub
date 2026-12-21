/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS fictif du mode démonstration (demo_vbs.h), PROPRE AU HUB C :
 *
 *   GET /api/v1/demo/vbs          personnel : vue complète du VBS fictif (état, couverture, sondes,
 *                                 bases, rovers servis), ou {"active": false} si le mode ne se montre pas ;
 *                                 ?tiles=false : sans les tuiles de la couverture (relecture légère)
 *   GET /api/v1/demo/vbs/decide   personnel : décision inventée pour ?lat=&lon=, ou 404 si le mode ne
 *                                 se montre pas
 *
 * Routes à part (et non un ajout aux réponses de /api/v1/vbs…) : la vraie route de décision appelle
 * vbsd, que le VBS fictif ne doit jamais toucher. Ces deux routes ne font que lire le réglage du mode ;
 * elles n'appellent pas vbsd, n'écrivent rien (ni base, ni /etc/vbs, ni configuration du caster, ni
 * sourcetable) et ne changent rien au VBS réel : son interrupteur reste GET/PUT /api/v1/vbs/settings.
 */
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "demo_vbs.h"
#include "json.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"

#include "mh_common.h"

/* routes_demo.c : 1 si le mode se montre à ce compte, 0 sinon, -2 base en échec. */
int mh_demo_montre(mh_db *db, const mh_user *u);

/* Compte connecté du personnel, et le mode montré : 1 ; 0 (réponse déjà écrite, ou mode caché :
 * *cache vrai) ; la connexion est rendue dans tous les cas. */
static int verifier(mh_ctx *c, bool *cache)
{
	*cache = false;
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
		if (m == -2)
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		else if (m == 0)
			*cache = true;
		else
			ok = 1;
	}
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
	return ok;
}

/* GET /api/v1/demo/vbs[?tiles=false] */
void mh_h_c_seul_demo_vbs(mh_ctx *c)
{
	mh_qfield q[1] = {{.name = "tiles", .type = MH_Q_BOOL}};
	int rq = mh_query(c, q, 1);
	bool tuiles = !q[0].present || q[0].b;
	mh_qfields_free(q, 1);
	if (rq != 0)
		return;
	bool cache;
	if (!verifier(c, &cache)) {
		if (cache) {
			json_t *j = json_pack("{s:b}", "active", 0);
			if (j)
				mh_resp_json(c, 200, j);
			else
				mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		}
		return;
	}
	json_t *j = nullptr;
	if (mh_demo_vbs_vue(&j, (int64_t)time(nullptr), tuiles) == 0)
		mh_resp_json(c, 200, j);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

/* GET /api/v1/demo/vbs/decide?lat=&lon= */
void mh_h_c_seul_demo_vbs_decide(mh_ctx *c)
{
	mh_qfield q[2] = {{.name = "lat", .type = MH_Q_F64}, {.name = "lon", .type = MH_Q_F64}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return;
	}
	bool cache;
	int ok = verifier(c, &cache);
	if (!ok) {
		if (cache)
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, "mode démonstration non montré", 0);
		mh_qfields_free(q, 2);
		return;
	}
	double lat = q[0].f, lon = q[1].f;
	if (!q[0].present || !q[1].present || !(lat >= -90.0 && lat <= 90.0) || !(lon >= -180.0 && lon <= 180.0)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "position invalide", 0);
		mh_qfields_free(q, 2);
		return;
	}
	mh_qfields_free(q, 2);
	json_t *j = nullptr;
	if (mh_demo_vbs_decision(&j, lat, lon) == 0)
		mh_resp_json(c, 200, j);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}
