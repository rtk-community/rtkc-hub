/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte, PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Voir alertes_envois.h.
 *
 *   GET /api/v1/alert-deliveries            personnel : envois des alertes en cours et de celles
 *       résolues depuis 8 jours (page Vigie « Alertes », « Prévenu par ») :
 *       [{alert_id, channel, owner, resolution, ok, at}], du plus ancien au plus récent
 *   GET /api/v1/alert-deliveries/settings   personnel : durée gardée
 *   PUT /api/v1/alert-deliveries/settings   administrateur : {days: 1 à 182}
 *
 * Le changement de durée est inscrit au journal de modération (compte de l'administrateur, comme
 * les autres réglages) ; le journal du programme ne porte que les durées. Réduire la durée efface ce
 * qui dépasse à la purge suivante (mh-poller, chaque heure).
 */
#include <time.h>
#include <pthread.h>
#include <inttypes.h>
#include <stdio.h>

#include "alertes_envois_db.h"
#include "comptes.h"
#include "conservation_db.h"
#include "db.h"
#include "log.h"
#include "notify.h"
#include "mail.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

#define SQL_ENVOIS_LISTE                                                                           \
	"SELECT COALESCE(json_agg(json_build_object('alert_id', d.alert_id, 'channel', d.channel,"     \
	" 'owner', d.owner, 'resolution', d.resolution, 'ok', d.ok, 'at', d.at) ORDER BY d.at, d.id),"  \
	" '[]'::json) FROM (SELECT d.* FROM alert_deliveries d JOIN alerts a ON a.id = d.alert_id"      \
	" WHERE a.resolved_at IS NULL OR a.resolved_at > now() - interval '8 days'"                     \
	" ORDER BY d.at DESC, d.id DESC LIMIT 10000) d"

/* Compte vérifié ; rend la connexion à la base (à relâcher par l'appelant) ou nul, réponse écrite. */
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

/* Un courriel d'essai par administrateur et par minute. Tenu en mémoire : une relance du hub remet à zéro. */
enum { ESSAI_ECART_S = 60, ESSAI_COMPTES = 32 };

static long essai_attente(int64_t id)
{
	static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
	static struct {
		int64_t id;
		time_t a;
	} vus[ESSAI_COMPTES];
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	long attente = 0;
	size_t libre = 0;
	pthread_mutex_lock(&mu);
	for (size_t k = 0; k < ESSAI_COMPTES; k++) {
		if (vus[k].id == id && vus[k].a) {
			libre = k;
			if (t.tv_sec - vus[k].a < ESSAI_ECART_S)
				attente = (long)(ESSAI_ECART_S - (t.tv_sec - vus[k].a));
			break;
		}
		if (vus[k].a < vus[libre].a)
			libre = k;
	}
	if (!attente) {
		vus[libre].id = id;
		vus[libre].a = t.tv_sec ? t.tv_sec : 1;
	}
	pthread_mutex_unlock(&mu);
	return attente;
}

/* Le destinataire ne vient jamais du navigateur. La connexion à la base est rendue
 * avant de contacter le serveur de courriel. */
void mh_h_c_seul_alertes_essai_courriel(mh_ctx *c)
{
	int64_t id;
	mh_db *db = entree(c, true, &id);
	if (!db)
		return;
	json_t *corps = nullptr;
	if (mh_body_value(c, &corps) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	bool vide = json_is_object(corps) && !json_object_size(corps);
	json_decref(corps);
	const mh_config *cfg = &c->app->cfg;
	if (!vide || !cfg->smtp_url || !cfg->smtp_from) {
		mh_db_release(c->app->db, db);
		mh_resp_json(c, 400, json_pack("{s:s}", "code", !vide ? "empty_object_expected" : "smtp_unset"));
		return;
	}
	char texte[32];
	mh_i64s(id, texte);
	const char *v[1] = {texte};
	PGresult *r = mh_q(db, "SELECT email FROM users WHERE id=$1 AND " MH_DEST_ADMIN, 1, v, nullptr);
	mh_db_release(c->app->db, db);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
	} else if (!PQntuples(r)) {
		mh_resp_json(c, 400, json_pack("{s:s}", "code", "email_unset"));
	} else {
		mh_mail_refus refus;
		long attente = essai_attente(id);
		if (attente) {
			char apres[32];
			snprintf(apres, sizeof apres, "%ld", attente);
			mh_resp_header(&c->resp, "retry-after", apres);
			mh_resp_json(c, 429, json_pack("{s:s, s:I}", "code", "rate_limited", "retry_after_s", (json_int_t)attente));
			PQclear(r);
			return;
		}
		int rc = mh_mail_alerte(cfg, PQgetvalue(r, 0, 0), "Hub de RTK Community · Essai des alertes",
					"Vous avez demandé cet essai depuis la page Alertes du hub. "
					"Ce courriel confirme que le message vous est parvenu.", &refus);
		if (rc == 0)
			mh_resp_json(c, 200, json_pack("{s:b}", "ok", 1));
		else
			mh_resp_json(c, 502, json_pack("{s:s}", "code", refus == MH_MAIL_REFUS_IDENTIFICATION ? "smtp_auth" : "smtp_failed"));
	}
	PQclear(r);
}

/* GET /api/v1/alert-deliveries */
void mh_h_c_seul_alertes_envois(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	mh_json_reply(c, mh_q(db, SQL_ENVOIS_LISTE, 0, nullptr, nullptr));
	mh_db_release(c->app->db, db);
}

/* {days (en vigueur), setting_days (ou null), origin (« reglage » ou « defaut »), default_days,
 * min_days, max_days, cap_days (plafond de conservation), capped, setting_unreadable}. */
static void repondre(mh_ctx *c, mh_db *db)
{
	mh_conservation cons;
	int32_t plafond_reglage, reglage;
	bool ill1, illisible;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &plafond_reglage, &ill1, err, sizeof err) != 0 ||
	    mh_db_envois_reglage(db, &reglage, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int32_t jours = mh_envois_jours(reglage, cons.plafond);
	json_t *doc = json_pack("{s:i, s:o, s:s, s:i, s:i, s:i, s:i, s:b, s:b}", "days", (int)jours, "setting_days",
				reglage > 0 ? json_integer(reglage) : json_null(), "origin", reglage > 0 ? "reglage" : "defaut",
				"default_days", MH_ENVOIS_DEFAUT_JOURS, "min_days", MH_ENVOIS_MIN_JOURS, "max_days",
				MH_ENVOIS_MAX_JOURS, "cap_days", (int)cons.plafond, "capped",
				jours < (reglage > 0 ? reglage : MH_ENVOIS_DEFAUT_JOURS), "setting_unreadable", illisible);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/alert-deliveries/settings */
void mh_h_c_seul_alertes_envois_reglage_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false, nullptr);
	if (!db)
		return;
	repondre(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/alert-deliveries/settings : {days} de 1 à 182 → 200 et le même document que GET. */
void mh_h_c_seul_alertes_envois_reglage_regler(mh_ctx *c)
{
	int64_t id = 0;
	mh_db *db = entree(c, true, &id);
	if (!db)
		return;
	enum { DAYS, NF };
	mh_field f[NF] = {[DAYS] = {.name = "days", .type = MH_T_I64}};
	if (mh_body_deny(c, "AlertDeliveriesSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	int32_t avant;
	bool illisible;
	char err[256];
	if (!mh_envois_jours_valides(f[DAYS].i)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "historique des envois d'alerte : de 1 à 182 jours (6 mois au plus, décision du propriétaire)",
			     0);
	} else if (mh_db_envois_reglage(db, &avant, &illisible, err, sizeof err) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		char jours[16], ids[32], det[96];
		snprintf(jours, sizeof jours, "%" PRId64, f[DAYS].i);
		mh_i64s(id, ids);
		if (avant > 0)
			snprintf(det, sizeof det, "{\"days\": %" PRId64 ", \"previous_days\": %" PRId32 "}", f[DAYS].i, avant);
		else
			snprintf(det, sizeof det, "{\"days\": %" PRId64 ", \"previous_days\": null}", f[DAYS].i);
		const char *v[2] = {MH_ENVOIS_CLE, jours};
		PGresult *r = mh_q(db,
				   "INSERT INTO settings (key, value, updated_at)"
				   " VALUES ($1, jsonb_build_object('jours', $2::int), now())"
				   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
				   2, v, nullptr);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (ok && avant != (int32_t)f[DAYS].i) {
			const char *lv[5] = {ids, "alert_deliveries_settings", MH_ENVOIS_CLE, "", det};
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
			mh_info("historique des envois d'alerte : durée réglée à %s jours dans le back-office (avant : %s) ; "
				"la purge suivante efface ce qui dépasse",
				jours, avant > 0 ? "réglage" : "90 jours par défaut");
			repondre(c, db);
		}
	}
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}
