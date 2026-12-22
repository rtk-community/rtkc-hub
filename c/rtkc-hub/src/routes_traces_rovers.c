/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Traces des rovers (table gga_points), PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le
 * hub Rust répond 404). Écran : Système › Données, « Calculs sur les rovers ». Règle et durées :
 * conservation.h.
 *
 *   GET /api/v1/rovers/tracks/settings   personnel : durée en vigueur, son origine, points gardés
 *   PUT /api/v1/rovers/tracks/settings   administrateur : {enabled, hours?}
 *
 * Réglage de l'administrateur, DÉSACTIVÉ PAR DÉFAUT (aucune trace gardée). Allumé : chaque point GGA
 * (un par minute et par session) est gardé `hours` heures (1 à 8 784 ; 24 proposées, sinon la durée
 * déjà en vigueur). Éteint : {"heures": 0} est enregistré, mh-poller n'écrit plus aucun point et
 * tous les points gardés sont effacés tout de suite, dans la même transaction. Raccourcir la durée
 * efface aussi tout de suite ce qui dépasse. Le réglage enregistré l'emporte sur ROVER_TRACK_HOURS.
 * Chaque changement est inscrit au journal de modération (avec le compte) et au journal du hub
 * (sans compte, avec un rappel : une trace gardée est une donnée personnelle, à indiquer dans la
 * politique de confidentialité de l'installation). Les pages publiques Vie privée et Rover, qui
 * citent la durée, sont recalculées.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_publiques.h"
#include "sql_rust.h"

#include "mh_common.h"

static const char RAPPEL[] = "La trace des positions d'un rover est une donnée personnelle : si elle est gardée, "
			     "l'indiquer dans la politique de confidentialité de l'installation.";

static const char *origine_txt(mh_traces_origine o)
{
	return o == MH_TRACES_REGLAGE ? "reglage" : o == MH_TRACES_ENVIRONNEMENT ? "environnement" : "defaut";
}

static mh_db *entree(mh_ctx *c, mh_user *u, bool admin)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* {enabled, hours, origin, setting_unreadable, default_hours, proposed_hours, max_hours,
 *  environment_hours (ROVER_TRACK_HOURS lue, ou null), points_kept, privacy_reminder, erased} */
static void repondre(mh_ctx *c, mh_db *db, int64_t efface)
{
	int32_t h;
	mh_traces_origine o;
	bool ill;
	char err[256];
	if (mh_db_traces_rovers(db, &h, &o, &ill, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	PGresult *r = mh_q(db, "SELECT count(*) FROM gga_points", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_int_t n = (json_int_t)strtoll(PQgetvalue(r, 0, 0), nullptr, 10);
	PQclear(r);
	bool env_lue, env_ill;
	int32_t env = mh_traces_env(getenv(MH_TRACES_ENV), &env_lue, &env_ill);
	json_t *doc = json_pack("{s:b, s:i, s:s, s:b, s:i, s:i, s:i, s:o, s:I, s:s, s:I}", "enabled", h > 0, "hours", (int)h,
				"origin", origine_txt(o), "setting_unreadable", ill, "default_hours", 0, "proposed_hours",
				(int)MH_TRACES_PROPOSEES_HEURES, "max_hours", (int)MH_TRACES_MAX_HEURES, "environment_hours",
				env_lue && !env_ill ? json_integer(env) : json_null(), "points_kept", n, "privacy_reminder",
				RAPPEL, "erased", (json_int_t)efface);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/rovers/tracks/settings */
void mh_h_c_seul_traces_rovers_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, db, 0);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rovers/tracks/settings : {enabled, hours?}. hours (1 à 8 784) ne vaut que si enabled ;
 * absent : la durée en vigueur si elle n'est pas nulle, sinon 24. */
void mh_h_c_seul_traces_rovers_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, HO, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}, [HO] = {.name = "hours", .type = MH_T_OPT_I64}};
	if (mh_body_deny(c, "RoverTracksSettings", f, NF) != 0)
		goto out;
	int32_t avant;
	mh_traces_origine o_avant;
	bool ill_avant;
	char err[256];
	if (mh_db_traces_rovers(db, &avant, &o_avant, &ill_avant, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (f[EN].b && f[HO].present && (f[HO].i < 1 || f[HO].i > MH_TRACES_MAX_HEURES)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "traces des rovers : de 1 à 8784 heures (un an au plus) ; pour n'en garder aucune, éteindre le réglage",
			     0);
		goto done;
	}
	int32_t apres = !f[EN].b ? 0
			: f[HO].present ? (int32_t)f[HO].i
			: avant > 0	? avant
					: MH_TRACES_PROPOSEES_HEURES;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char hs[16];
	snprintf(hs, sizeof hs, "%" PRId32, apres);
	const char *v[2] = {MH_TRACES_CLE, hs};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('heures', $2::int), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Durée raccourcie ou réglage éteint : ce qui dépasse part tout de suite, pas à la purge horaire. */
	uint64_t efface = 0;
	ok = ok && mh_db_traces_rovers_purger(db, apres, &efface, err, sizeof err) == 0;
	bool change = o_avant != MH_TRACES_REGLAGE || ill_avant || avant != apres;
	if (ok && (change || efface > 0)) {
		char id[32], det[192];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det,
			 "{\"hours\": %" PRId32 ", \"previous_hours\": %" PRId32 ", \"previous_origin\": \"%s\", "
			 "\"erased_points\": %" PRIu64 "}",
			 apres, avant, origine_txt(o_avant), efface);
		const char *lv[5] = {id, apres > 0 ? "rover_tracks_on" : "rover_tracks_off", MH_TRACES_CLE, "", det};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *lr = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, t);
		ok = mh_db_ok(lr);
		PQclear(lr);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	/* Ni compte ni adresse : le journal du hub dit seulement le réglage et ce qui a été effacé. */
	if (apres == 0)
		mh_info("traces des rovers : aucune trace gardée (réglage du back-office, avant : %" PRId32
			" h) ; %" PRIu64 " point(s) effacé(s)",
			avant, efface);
	else
		mh_info("traces des rovers : gardées %" PRId32 " h (réglage du back-office, avant : %" PRId32
			" h) ; %" PRIu64 " point(s) effacé(s) ; rappel : une trace gardée est une donnée personnelle, "
			"à indiquer dans la politique de confidentialité de l'installation",
			apres, avant, efface);
	mh_publiques_oublier(); /* durée citée par les pages publiques Vie privée et Rover */
	repondre(c, db, (int64_t)efface);
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
