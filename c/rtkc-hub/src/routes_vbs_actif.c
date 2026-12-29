/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Interrupteur du VBS, PROPRE AU HUB C (le hub Rust répond 404) : le VBS s'allume et s'éteint d'un
 * clic dans Vigie (Réseau › VBS), sans toucher au serveur. Avant, il fallait écrire VBS_ENABLE=1 et
 * ajouter un profil Docker dans .env puis redémarrer.
 *
 *   GET /api/v1/vbs/settings  personnel : réglage, origine, valeur de départ (VBS_ENABLE), marqueur
 *   PUT /api/v1/vbs/settings  administrateur : {enabled}
 *
 * Réglage : table settings, clé MH_VBSA_CLE (vbs.h), valeur {"enabled": bool}, sur le modèle de
 * routes_vbs_journal.c. Sans réglage, la valeur de départ est celle de VBS_ENABLE (éteint par
 * défaut ; un hub où VBS_ENABLE=1 reste allumé). Changer le réglage est journalisé (journal de
 * modération, avec le compte ; journal du hub, sans compte), puis la configuration du caster est
 * régénérée aussitôt (ligne du point de montage VBS dans la sourcetable) avec les fichiers de vbsd
 * et le marqueur « actif.conf » que lit le conteneur de vbsd pour démarrer ou arrêter vbsd. Les
 * autres programmes (mh-poller, mh-qc) voient le changement en 10 s au plus (cache de vbs.c).
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include "castercfg.h"
#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "vbs.h"

#include "mh_common.h"

static const char *conf_dir(const mh_config *cfg)
{
	return cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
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
	if (!(admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u)) ||
	    (admin && !mh_vbs_exploitation(c, db, u))) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Marqueur du conteneur de vbsd : {present, active} ou null et la raison. */
static void marqueur(const mh_config *cfg, json_t **m, json_t **why)
{
	char p[4200];
	snprintf(p, sizeof p, "%s/%s", conf_dir(cfg), MH_VBSA_MARQUEUR);
	FILE *f = fopen(p, "re");
	if (!f) {
		char w[300];
		if (errno == ENOENT) {
			*m = json_pack("{s:b, s:n}", "present", 0, "active");
			snprintf(w, sizeof w, "%s absent : le conteneur de vbsd ne démarre pas vbsd", MH_VBSA_MARQUEUR);
		} else {
			*m = json_null();
			snprintf(w, sizeof w, "%s illisible : %s", MH_VBSA_MARQUEUR, strerror(errno));
		}
		*why = json_string(w);
		return;
	}
	char l[64] = "";
	bool lu = fgets(l, sizeof l, f) != nullptr;
	fclose(f);
	*m = json_pack("{s:b, s:b}", "present", 1, "active", lu && !strcmp(l, "actif=1\n"));
	*why = json_null();
}

/*
 * {enabled, origin ("reglage" | "defaut"), setting_unreadable, env_default (VBS_ENABLE), mountpoint,
 *  marker: {present, active} | null, marker_reason, propagation_s}
 */
static json_t *etat(mh_db *db, const mh_config *cfg)
{
	bool en = false;
	int m = mh_vbs_reglage_lire(db, &en);
	if (m == -2)
		return nullptr;
	if (m != 1)
		en = cfg->vbs_enabled;
	json_t *mk = nullptr, *why = nullptr;
	marqueur(cfg, &mk, &why);
	return json_pack("{s:b, s:s, s:b, s:b, s:s, s:o, s:o, s:i, s:b}", "enabled", en, "origin", m == 1 ? "reglage" : "defaut",
			 "setting_unreadable", m == -3, "env_default", cfg->vbs_enabled, "mountpoint",
			 cfg->vbs_mountpoint ? cfg->vbs_mountpoint : "VBS", "marker", mk ? mk : json_null(),
			 "marker_reason", why ? why : json_null(), "propagation_s", MH_VBSA_CACHE_MS / 1000,
			 "administration", cfg->vbs_admin);
}

/* GET /api/v1/vbs/settings */
void mh_h_c_seul_vbs_actif_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	json_t *doc = etat(db, &c->app->cfg);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/settings : {enabled}. Réponse : l'état (comme GET), plus « caster » : {synced,
 * error} (configuration du caster régénérée et rechargée ; sinon rechargée plus tard par mh-poller). */
void mh_h_c_seul_vbs_actif_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	const mh_config *cfg = &c->app->cfg;
	enum { EN, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "VbsSettings", f, NF) != 0)
		goto out;
	bool avant = false;
	int m = mh_vbs_reglage_lire(db, &avant);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (m != 1)
		avant = cfg->vbs_enabled;
	bool apres = f[EN].b;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_VBSA_CLE, apres ? "true" : "false"};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', "
			   "$2::boolean), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Journalisé quand l'état change, et la première fois qu'il est réglé (la base prend alors la
	 * main sur VBS_ENABLE). */
	bool change = m != 1 || avant != apres;
	if (ok && change) {
		char id[32], det[160];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det, "{\"enabled\": %s, \"previous\": %s, \"previous_origin\": \"%s\"}",
			 apres ? "true" : "false", avant ? "true" : "false", m == 1 ? "reglage" : "defaut");
		const char *lv[5] = {id, "vbs_settings", MH_VBSA_CLE, "", det};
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
	mh_vbs_actif_oublier();
	if (avant != apres)
		mh_info("VBS %s dans Vigie : configuration du caster et marqueur de vbsd régénérés",
			apres ? "allumé" : "éteint");
	/* Sourcetable (ligne du point de montage VBS), fichiers de vbsd et marqueur, puis rechargement
	 * du caster si un fichier a changé. Caster injoignable : le rechargement reste en attente et
	 * mh-poller le retente ; le réglage, lui, est enregistré. */
	char err[512] = "";
	int s = mh_caster_sync(db, cfg, err, sizeof err);
	if (s < 0)
		mh_warn("VBS : configuration du caster non rechargée tout de suite (mh-poller réessaiera) : %s", err);
	json_t *doc = etat(db, cfg);
	if (doc && json_object_set_new(doc, "caster",
				       json_pack("{s:b, s:o}", "synced", s >= 0, "error",
						 s < 0 ? json_string(err) : json_null())) != 0) {
		json_decref(doc);
		doc = nullptr;
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
