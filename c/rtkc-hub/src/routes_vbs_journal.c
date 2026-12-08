/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durée du journal de vbsd, PROPRE AU HUB C (voir vbs_journal.h ; ROUTES_C_SEUL de
 * tools/routes_rust.py, le hub Rust répond 404). Écrit en salle blanche à partir de la fiche
 * d'interface de vbsd, sans lecture du code de vbsd ; vbsd n'est pas modifié.
 *
 *   GET /api/v1/vbs/journal/settings  personnel : réglage, fichier journal.conf, fichiers du journal
 *   PUT /api/v1/vbs/journal/settings  administrateur : {enabled, days (1 à 182, facultatif)}
 *
 * Réglage absent : désactivé (AGENTS.md § 5, RGPD par défaut : le journal contient la position des
 * rovers). L'administrateur peut l'activer, de 1 à 182 jours (7 proposés). Changer le réglage est
 * journalisé (journal de modération, avec le compte ; journal du hub, sans compte, avec le rappel
 * de l'indiquer dans la politique de confidentialité quand il est activé) et réécrit aussitôt
 * journal.conf : le conteneur de vbsd purge alors ce qui dépasse (dans les 30 s). Désactiver
 * efface tout le journal et n'écrit plus rien.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"
#include "routes_vbs_journal.h"
#include "vbs_journal.h"

#include "mh_common.h"

static const char *conf_dir(const mh_config *cfg)
{
	return cfg->vbs_config_dir ? cfg->vbs_config_dir : "/etc/vbs";
}

static const char *journal_dir(void)
{
	const char *d = getenv("VBS_JOURNAL_DIR");
	return d && *d ? d : "/var/log/vbsd";
}

/* Réglage en vigueur dans `r` : 1 enregistré ; 0 absent (défaut) ; -3 illisible (défaut) ; -2 base
 * en échec. */
static int etat(mh_db *db, mh_vbsj_reglage *r)
{
	r->enabled = false;
	r->days = MH_VBSJ_JOURS_PROPOSES; /* durée proposée quand on l'active */
	const char *v[1] = {MH_VBSJ_CLE};
	PGresult *q = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(q)) {
		out = 0;
		if (PQntuples(q) > 0 && !PQgetisnull(q, 0, 0)) {
			const char *s = PQgetvalue(q, 0, 0);
			mh_vbsj_reglage lu;
			if (mh_vbsj_reglage_lire(s, strlen(s), &lu)) {
				*r = lu;
				out = 1;
			} else {
				out = -3;
			}
		}
	}
	PQclear(q);
	return out;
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

static json_t *jour_txt(int d)
{
	if (!d)
		return json_null();
	char s[16];
	snprintf(s, sizeof s, "%04d-%02d-%02d", d / 10000, d / 100 % 100, d % 100);
	return json_string(s);
}

static const char RAPPEL[] = "Le journal de vbsd contient la position des rovers : s'il est activé, l'indiquer "
			     "dans la politique de confidentialité de l'installation.";

/*
 * {enabled, days, kept_days, origin, setting_unreadable, default_days (0 : désactivé), proposed_days,
 *  max_days, privacy_reminder, conf_file: {present, kept_days} | null, conf_file_reason, conf_in_sync,
 *  journal: {files, bytes, oldest, newest, beyond_setting} | null, journal_reason, purge_interval_s}
 */
static void repondre(mh_ctx *c, const mh_config *cfg, int m, const mh_vbsj_reglage *r)
{
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int jours = mh_vbsj_jours(r);
	json_t *conf = json_null(), *conf_why = json_null(), *sync = json_null();
	int cj = 0;
	int ce = mh_vbsj_conf_etat(conf_dir(cfg), &cj);
	if (ce == 1) {
		json_decref(conf);
		conf = json_pack("{s:b, s:i}", "present", 1, "kept_days", cj);
		json_decref(sync);
		sync = json_boolean(cj == jours);
	} else if (ce == 0) {
		json_decref(conf);
		conf = json_pack("{s:b, s:n}", "present", 0, "kept_days");
		json_decref(sync);
		/* fichier absent : le conteneur ne garde rien (désactivé) */
		sync = json_boolean(jours == MH_VBSJ_DEFAUT_JOURS);
		json_decref(conf_why);
		conf_why = json_string("journal.conf absent : le conteneur de vbsd ne garde pas son journal (désactivé)");
	} else {
		char w[300];
		snprintf(w, sizeof w, "journal.conf illisible : %s", strerror(errno));
		json_decref(conf_why);
		conf_why = json_string(w);
	}
	mh_vbsj_inventaire inv;
	json_t *jr = json_null(), *jr_why = json_null();
	if (mh_vbsj_inventaire_lire(journal_dir(), jours, (int64_t)time(nullptr), &inv) == 0) {
		json_decref(jr);
		jr = json_pack("{s:I, s:I, s:o, s:o, s:I}", "files", (json_int_t)inv.files, "bytes",
			       (json_int_t)inv.bytes, "oldest", jour_txt(inv.oldest), "newest", jour_txt(inv.newest),
			       "beyond_setting", (json_int_t)inv.beyond);
	} else {
		char w[300];
		snprintf(w, sizeof w,
			 "dossier du journal de vbsd illisible ici (%s) : volume non monté dans le back-office ou VBS "
			 "absent",
			 strerror(errno));
		json_decref(jr_why);
		jr_why = json_string(w);
	}
	json_t *doc = json_pack("{s:b, s:i, s:i, s:s, s:b, s:i, s:i, s:i, s:s, s:o, s:o, s:o, s:o, s:o, s:i}",
				"enabled", r->enabled, "days", r->days, "kept_days", jours, "origin",
				m == 1 ? "reglage" : "defaut", "setting_unreadable", m == -3, "default_days",
				(int)MH_VBSJ_DEFAUT_JOURS, "proposed_days", (int)MH_VBSJ_JOURS_PROPOSES, "max_days",
				(int)MH_VBSJ_MAX_JOURS, "privacy_reminder", RAPPEL, "conf_file", conf ? conf : json_null(),
				"conf_file_reason",
				conf_why, "conf_in_sync", sync, "journal", jr ? jr : json_null(), "journal_reason",
				jr_why, "purge_interval_s", 30);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/vbs/journal/settings */
void mh_h_c_seul_vbs_journal_reglage_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	mh_vbsj_reglage r;
	int m = etat(db, &r);
	repondre(c, &c->app->cfg, m, &r);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/vbs/journal/settings : {enabled, days}. days facultatif : la durée enregistrée (7 proposés
 * sans réglage) est gardée. */
void mh_h_c_seul_vbs_journal_reglage_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, DA, NF };
	mh_field f[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL},
			  [DA] = {.name = "days", .type = MH_T_OPT_I64}};
	if (mh_body_deny(c, "VbsJournalSettings", f, NF) != 0)
		goto out;
	mh_vbsj_reglage avant;
	int m = etat(db, &avant);
	if (m == -2) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (f[DA].present && (f[DA].i < 1 || f[DA].i > MH_VBSJ_MAX_JOURS)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée du journal de vbsd : de 1 à 182 jours", 0);
		goto done;
	}
	mh_vbsj_reglage apres = {.enabled = f[EN].b, .days = f[DA].present ? (int)f[DA].i : avant.days};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	char ds[16];
	snprintf(ds, sizeof ds, "%d", apres.days);
	const char *v[3] = {MH_VBSJ_CLE, apres.enabled ? "true" : "false", ds};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', "
			   "$2::boolean, 'days', $3::int), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int j0 = mh_vbsj_jours(&avant), j1 = mh_vbsj_jours(&apres);
	bool change = m != 1 || avant.enabled != apres.enabled || avant.days != apres.days;
	if (ok && change) {
		char id[32], det[160];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det,
			 "{\"enabled\": %s, \"days\": %d, \"kept_days\": %d, \"previous_kept_days\": %d, "
			 "\"previous_origin\": \"%s\"}",
			 apres.enabled ? "true" : "false", apres.days, j1, j0, m == 1 ? "reglage" : "defaut");
		const char *lv[5] = {id, "vbs_journal_settings", MH_VBSJ_CLE, "", det};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		PGresult *lr = mh_qt(db, SQL_MODERATION_LOG, 5, lv, nullptr, t);
		ok = mh_db_ok(lr);
		PQclear(lr);
	}
	/* Fichier écrit avant la validation : un réglage enregistré que le conteneur n'appliquerait pas
	 * serait pire qu'un refus. */
	char err[512] = "";
	int w = ok ? mh_vbsj_conf_ecrire(conf_dir(&c->app->cfg), j1, err, sizeof err) : 0;
	if (!ok || w < 0 || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		if (w > 0) {
			char e2[512];
			if (mh_vbsj_conf_ecrire(conf_dir(&c->app->cfg), j0, e2, sizeof e2) < 0)
				mh_warn("journal de vbsd : journal.conf non remis à %d jour(s) : %s", j0, e2);
		}
		if (w < 0)
			mh_warn("journal de vbsd : journal.conf non écrit : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (change) {
		if (j1 == 0)
			mh_info("journal de vbsd : désactivé dans le back-office ; le conteneur de vbsd efface ses "
				"fichiers dans les 30 s");
		else if (j0 == 0)
			mh_info("journal de vbsd : activé dans le back-office, gardé %d jour(s) ; rappel : il contient la "
				"position des rovers, à indiquer dans la politique de confidentialité de l'installation",
				j1);
		else
			mh_info("journal de vbsd : durée réglée à %d jour(s) dans le back-office (avant : %d) ; le "
				"conteneur de vbsd efface ce qui dépasse dans les 30 s",
				j1, j0);
	}
	mh_vbsj_reglage now;
	repondre(c, &c->app->cfg, etat(db, &now), &now);
done:
	mh_fields_free(f, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Démarrage du back-office : journal.conf remis d'accord avec le réglage enregistré (volume des
 * fichiers de vbsd recréé, fichier effacé à la main). Sans réglage (ou réglage illisible), le journal
 * est désactivé : un journal.conf qui dit autre chose est remis à 0 ; absent, il n'est pas créé (le
 * conteneur ne garde alors rien, et un hub sans VBS n'écrit rien). */
void mh_vbsj_sync_demarrage(mh_db *db, const mh_config *cfg)
{
	mh_vbsj_reglage r;
	int m = etat(db, &r);
	if (m == -2)
		return;
	int cj = 0;
	if (m != 1 && !(mh_vbsj_conf_etat(conf_dir(cfg), &cj) == 1 && cj != 0))
		return;
	char err[512];
	int w = mh_vbsj_conf_ecrire(conf_dir(cfg), mh_vbsj_jours(&r), err, sizeof err);
	if (w < 0)
		mh_warn("journal de vbsd : journal.conf non écrit au démarrage : %s", err);
	else if (w > 0)
		mh_info("journal de vbsd : journal.conf remis à %d jour(s) (%s)", mh_vbsj_jours(&r),
			m == 1 ? "réglage du back-office" : "désactivé par défaut");
}
