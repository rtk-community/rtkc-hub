/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de la durée de conservation, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le
 * hub Rust répond 404). Écran : Système › Serveur › Conservation. Audit de conservation, écarts
 * G1, G2 et G10 ; décisions D1 et D3 du propriétaire du 08/12/2026.
 *
 *   GET /api/v1/conservation   personnel : plafond en vigueur et durées qui en découlent
 *   PUT /api/v1/conservation   administrateur : {days: 1 à 182}
 *
 * Le plafond dur de 182 jours ne peut que baisser. La purge (mh-poller, chaque heure ; mh-hubctl
 * purge) relit le réglage à chaque passage (conservation_db.c). Sans migration : table `settings`,
 * clé « conservation:jours », {"jours": N}. Alertes non résolues : 30 jours au moins, quel que soit le
 * réglage (décision du propriétaire du 10/12/2026). Aucun journal de ce fichier ne porte de compte.
 */
#include <inttypes.h>
#include <stdio.h>

#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

/* Document rendu par GET et PUT. */
static void repondre(mh_ctx *c, mh_db *db)
{
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack(
	    "{s:i, s:s, s:i, s:i, s:i, s:I, s:i, s:i, s:i, s:i, s:i, s:b, s:b, s:b}", "days", (int)cons.plafond, "origin",
	    reglage > 0 ? "reglage" : "defaut", "max_days", MH_CONSERVATION_MAX_JOURS, "default_days",
	    MH_CONSERVATION_MAX_JOURS, "recommended_days", MH_CONSERVATION_MAX_JOURS, "startup_retention_days",
	    (json_int_t)c->app->cfg.retention_days, "series_days", (int)cons.series, "long_days", (int)cons.longues,
	    "identifiers_days", (int)cons.plafond, "open_alerts_days", (int)cons.alertes_ouvertes,
	    "open_alerts_floor_days", MH_CONSERVATION_PLANCHER_ALERTES, "series_purged", cons.series > 0, "startup_retention_capped",
	    cons.r_ramenee, "setting_unreadable", illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Compte vérifié ; rend la connexion à la base (à relâcher par l'appelant) ou nul, réponse écrite. */
static mh_db *entree(mh_ctx *c, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, &u, MH_ROLE_ADMIN) : mh_staff(c, &u);
	mh_user_free(&u);
	if (!ok) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* GET /api/v1/conservation */
void mh_h_c_seul_conservation_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false);
	if (!db)
		return;
	repondre(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/conservation : {days} → 200 et le même document que GET. */
void mh_h_c_seul_conservation_regler(mh_ctx *c)
{
	mh_db *db = entree(c, true);
	if (!db)
		return;
	enum { DAYS, NF };
	mh_field f[NF] = {[DAYS] = {.name = "days", .type = MH_T_I64}};
	if (mh_body(c, "ConservationSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	if (!mh_conservation_jours_valides(f[DAYS].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "durée de conservation : de 1 à 182 jours (6 mois au plus, décision du propriétaire)", 0);
	} else {
		char jours[16];
		snprintf(jours, sizeof jours, "%" PRId64, f[DAYS].i);
		const char *v[2] = {MH_CONSERVATION_CLE, jours};
		PGresult *r = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at)"
				   " VALUES ($1, jsonb_build_object('jours', $2::int), now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (!ok) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		} else {
			/* Ni compte ni adresse : le journal dit seulement que le réglage a changé. */
			mh_info("conservation : durée réglée à %s jours dans le back-office", jours);
			repondre(c, db);
		}
	}
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}
