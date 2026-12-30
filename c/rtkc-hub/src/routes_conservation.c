/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de la durée de conservation, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le
 * hub Rust répond 404). Écran : Système › Serveur › Conservation. Audit de conservation, écarts
 * G1, G2 et G10 ; décisions D1 et D3 du propriétaire du 08/12/2026.
 *
 *   GET /api/v1/conservation   personnel : plafond en vigueur et durées qui en découlent (et
 *                              base_positions_days, durée des positions journalières des bases) ;
 *                              ?recording=true : aussi bases_recording (routes_archive.c), pour que
 *                              la page Données ne fasse pas une demande de plus
 *   PUT /api/v1/conservation   administrateur : {days: 1 à 182}
 *   GET /api/v1/conservation/base-positions   personnel : positions journalières des bases
 *   PUT /api/v1/conservation/base-positions   administrateur : {days: 120 à 3 650}
 *
 * Positions journalières des bases (table base_position_daily, une médiane par base et par jour
 * UTC, pour mesurer leur mouvement) : décision du propriétaire du 16/12/2026 (« Oui 120 jours
 * minimum »), 1 095 jours (3 ans) par défaut, jamais moins de 120 jours (durée minimale du
 * protocole du mouvement), 3 650 au plus ; seule exception au plafond de 182 jours. Le changement
 * est noté au journal du hub (sans compte) et au journal de modération (avec le compte) ; la
 * durée raccourcie s'applique tout de suite (jours trop vieux retirés), et à chaque purge horaire.
 *   GET /api/v1/conservation       personnel : plafond en vigueur et durées qui en découlent
 *   PUT /api/v1/conservation       administrateur : {days: 1 à 182}
 *   GET /api/v1/stats/retention    personnel : durée gardée des statistiques (séries)
 *   PUT /api/v1/stats/retention    administrateur : {days: 7 à 182}, remplace RETENTION_DAYS
 *       (décision du propriétaire du 16/12/2026 : « 182 jours oui max réglable » ; page Vigie
 *       « Statistiques »). Changement inscrit au journal de modération (compte de l'administrateur,
 *       comme les autres réglages) ; le journal du programme ne porte que les durées.
 *
 * Le plafond dur de 182 jours ne peut que baisser. La purge (mh-poller, chaque heure ; mh-hubctl
 * purge) relit le réglage à chaque passage (conservation_db.c). Sans migration : table `settings`,
 * clé « conservation:jours », {"jours": N}. Alertes non résolues : 30 jours au moins, quel que soit le
 * réglage (décision du propriétaire du 10/12/2026). Aucun journal de ce fichier ne porte de compte.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "rinex_job.h"
#include "routes.h"
#include "routes_publiques.h"
#include "sql_rust.h"

#include "mh_common.h"

/* Document rendu par GET et PUT ; `mesures` : avec l'enregistrement des bases (bases_recording). */
static void repondre(mh_ctx *c, mh_db *db, bool mesures)
{
	mh_conservation cons;
	int32_t reglage;
	bool illisible;
	char err[256];
	int32_t jours_pos;
	bool pos_regle, pos_illisible;
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0 ||
	    mh_db_positions_bases(db, &jours_pos, &pos_regle, &pos_illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack(
	    "{s:i, s:s, s:i, s:i, s:i, s:I, s:i, s:i, s:i, s:i, s:i, s:b, s:b, s:b, s:i}", "days", (int)cons.plafond, "origin",
	    reglage > 0 ? "reglage" : "defaut", "max_days", MH_CONSERVATION_MAX_JOURS, "default_days",
	    MH_CONSERVATION_MAX_JOURS, "recommended_days", MH_CONSERVATION_MAX_JOURS, "startup_retention_days",
	    (json_int_t)c->app->cfg.retention_days, "series_days", (int)cons.series, "long_days", (int)cons.longues,
	    "identifiers_days", (int)cons.plafond, "open_alerts_days", (int)cons.alertes_ouvertes,
	    "open_alerts_floor_days", MH_CONSERVATION_PLANCHER_ALERTES, "series_purged", cons.series > 0, "startup_retention_capped",
	    cons.r_ramenee, "setting_unreadable", illisible, "base_positions_days", (int)jours_pos);
	if (doc && mesures) {
		json_t *m = mh_archive_reglage_doc(c, db);
		if (!m) { /* réponse d'erreur déjà écrite */
			json_decref(doc);
			return;
		}
		if (json_object_set_new(doc, "bases_recording", m) != 0) {
			json_decref(doc);
			doc = nullptr;
		}
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Compte vérifié ; rend la connexion à la base (à relâcher par l'appelant) ou nul, réponse écrite.
 * `id` (facultatif) : numéro du compte. */
static mh_db *entree(mh_ctx *c, bool admin, int64_t *id)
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
	if (id)
		*id = u.id;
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
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	mh_qfield q[1] = {{.name = "recording", .type = MH_Q_BOOL}};
	if (mh_query(c, q, 1) == 0)
		repondre(c, db, q[0].present && q[0].b);
	mh_qfields_free(q, 1);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/conservation : {days} → 200 et le même document que GET. */
void mh_h_c_seul_conservation_regler(mh_ctx *c)
{
	mh_db *db = entree(c, true, nullptr);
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
			mh_publiques_oublier(); /* durées citées par la page Vie privée publique */
			repondre(c, db, false);
		}
	}
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* ------------------------------------------- positions journalières des bases */

/* {days, origin, min_days, max_days, default_days, detail_days, days_kept, oldest_day,
 *  setting_unreadable} */
static void repondre_positions(mh_ctx *c, mh_db *db)
{
	mh_conservation cons;
	int32_t reglage, jours;
	bool illisible, regle, pos_illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0 ||
	    mh_db_positions_bases(db, &jours, &regle, &pos_illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	PGresult *r = mh_q(db, "SELECT count(*), min(day)::text FROM base_position_daily", 0, nullptr, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_int_t n = (json_int_t)strtoll(PQgetvalue(r, 0, 0), nullptr, 10);
	json_t *plus_vieux = PQgetisnull(r, 0, 1) ? json_null() : json_string(PQgetvalue(r, 0, 1));
	PQclear(r);
	json_t *doc = json_pack("{s:i, s:s, s:i, s:i, s:i, s:o, s:I, s:o, s:b}", "days", (int)jours, "origin",
				regle ? "reglage" : "defaut", "min_days", MH_POSITIONS_BASES_MIN_JOURS, "max_days",
				MH_POSITIONS_BASES_MAX_JOURS, "default_days", MH_POSITIONS_BASES_DEFAUT_JOURS, "detail_days",
				cons.series > 0 ? json_integer(cons.series) : json_null(), "days_kept", n, "oldest_day",
				plus_vieux, "setting_unreadable", pos_illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Document de la durée gardée des statistiques, rendu par GET et PUT /api/v1/stats/retention :
 * {days (en vigueur : min(R, plafond)), setting_days (ou null), origin (« reglage » ou
 * « environnement »), environment_days (RETENTION_DAYS), min_days, max_days, cap_days (plafond),
 * capped (le plafond raccourcit R), setting_unreadable}. */
static void repondre_stats(mh_ctx *c, mh_db *db)
{
	mh_conservation cons;
	int32_t reglage, series;
	bool illisible, series_illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0 ||
	    mh_db_conservation_series(db, &series, &series_illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *doc = json_pack("{s:i, s:o, s:s, s:I, s:i, s:i, s:i, s:b, s:b}", "days", (int)cons.series, "setting_days",
				series > 0 ? json_integer(series) : json_null(), "origin",
				series > 0 ? "reglage" : "environnement", "environment_days",
				(json_int_t)c->app->cfg.retention_days, "min_days", MH_CONSERVATION_SERIES_MIN_JOURS,
				"max_days", MH_CONSERVATION_MAX_JOURS, "cap_days", (int)cons.plafond, "capped",
				cons.r >= 1 && cons.series < cons.r, "setting_unreadable", series_illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/conservation/base-positions */
void mh_h_c_seul_conservation_positions_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	repondre_positions(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/conservation/base-positions : {days} → 200 et le même document que GET. */
void mh_h_c_seul_conservation_positions_regler(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	enum { DAYS, NF };
	mh_field f[NF] = {[DAYS] = {.name = "days", .type = MH_T_I64}};
	if (!mh_require(c, &u, MH_ROLE_ADMIN) || mh_body_deny(c, "BasePositionsRetention", f, NF) != 0)
		goto out;
	if (!mh_positions_bases_jours_valides(f[DAYS].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "positions journalières des bases : de 120 jours (durée minimale pour mesurer un mouvement)"
			     " à 3650 jours (10 ans)",
			     0);
		goto done;
	}
	int32_t avant;
	bool regle, ill;
	char err[256];
	if (mh_db_positions_bases(db, &avant, &regle, &ill, err, sizeof err) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char jours[16];
	snprintf(jours, sizeof jours, "%" PRId64, f[DAYS].i);
	const char *v[2] = {MH_POSITIONS_BASES_CLE, jours};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at)"
			   " VALUES ($1, jsonb_build_object('jours', $2::int), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	uint64_t retires = 0;
	ok = ok && mh_db_positions_bases_purger(db, (int32_t)f[DAYS].i, &retires, err, sizeof err) == 0;
	if (ok) {
		char id[32], det[128];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det, "{\"days\": %s, \"previous_days\": %" PRId32 ", \"erased_days\": %" PRIu64 "}",
			 jours, avant, retires);
		const char *vj[5] = {id, "base_positions_retention", MH_POSITIONS_BASES_CLE, "", det};
		static const unsigned tj[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_MODERATION_LOG, 5, vj, nullptr, tj);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	/* Ni compte ni adresse : le journal du hub dit seulement que le réglage a changé. */
	mh_info("conservation : positions journalières des bases gardées %s jours (avant %" PRId32
		" ; %" PRIu64 " jour(s) retiré(s))",
		jours, avant, retires);
	repondre_positions(c, db);
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/stats/retention */
void mh_h_c_seul_stats_conservation_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	repondre_stats(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/stats/retention : {days} de 7 à 182 → 200 et le même document que GET. Réduire la
 * durée efface ce qui dépasse à la purge suivante (mh-poller, chaque heure). */
void mh_h_c_seul_stats_conservation_regler(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = entree(c, true, &id);
	if (!db)
		return;
	enum { DAYS, NF };
	mh_field f[NF] = {[DAYS] = {.name = "days", .type = MH_T_I64}};
	if (mh_body_deny(c, "StatsRetentionSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	int32_t avant;
	bool illisible;
	char err[256];
	if (!mh_conservation_series_valides(f[DAYS].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "durée gardée des statistiques : de 7 à 182 jours (6 mois au plus, décision du propriétaire)",
			     0);
	} else if (mh_db_conservation_series(db, &avant, &illisible, err, sizeof err) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		char jours[16], ids[32], det[160];
		snprintf(jours, sizeof jours, "%" PRId64, f[DAYS].i);
		mh_i64s(id, ids);
		if (avant > 0)
			snprintf(det, sizeof det, "{\"days\": %" PRId64 ", \"previous_days\": %" PRId32 "}", f[DAYS].i, avant);
		else
			snprintf(det, sizeof det, "{\"days\": %" PRId64 ", \"previous_days\": null, \"environment_days\": %" PRId64 "}",
				 f[DAYS].i, c->app->cfg.retention_days);
		const char *v[2] = {MH_CONSERVATION_SERIES_CLE, jours};
		PGresult *r = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at)"
				   " VALUES ($1, jsonb_build_object('jours', $2::int), now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (ok && avant != (int32_t)f[DAYS].i) {
			const char *lv[5] = {ids, "stats_retention_settings", MH_CONSERVATION_SERIES_CLE, "", det};
			static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
			PGresult *lr = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, t);
			ok = mh_db_ok(lr);
			PQclear(lr);
		}
		if (!ok || mh_db_commit(db) != 0) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		} else {
			/* Ni compte ni adresse : le journal du programme dit seulement les durées. */
			if (avant > 0)
				mh_info("statistiques : durée gardée réglée à %s jours dans le back-office (avant : %" PRId32
					" jours) ; la purge suivante efface ce qui dépasse",
					jours, avant);
			else
				mh_info("statistiques : durée gardée réglée à %s jours dans le back-office (avant : "
					"RETENTION_DAYS=%" PRId64 ") ; la purge suivante efface ce qui dépasse",
					jours, c->app->cfg.retention_days);
			mh_publiques_oublier(); /* durées citées par la page Vie privée publique */
			repondre_stats(c, db);
		}
	}
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}
