/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page Vigie « Alertes › Seuils et escalade », PROPRE AU HUB C (routes « c_seul:: » ; le hub Rust
 * répond 404) : docs/hub-c/alertes-escalade.md.
 *
 *   GET /api/v1/alert-thresholds   personnel : seuils d'alerte réglés par l'environnement du hub
 *                                  (alertes_seuils.h), avec la variable, la valeur d'origine et la
 *                                  valeur en vigueur. Lecture seule.
 *   GET /api/v1/alert-escalation   personnel : réglage de l'escalade (éteinte d'origine), bornes, et
 *                                  les 10 dernières escalades. Les adresses ne sont rendues qu'à un
 *                                  administrateur ; les autres savent seulement si elles sont réglées.
 *   PUT /api/v1/alert-escalation   administrateur : {enabled, delay_min, critical_only, email, webhook}
 *
 * Un changement du réglage est journalisé (journal de modération, sans les adresses). mh-poller relit
 * le réglage à chaque passage (alertes_escalade_db.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "alertes_escalade.h"
#include "alertes_escalade_db.h"
#include "alertes_seuils.h"
#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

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

static const char *env(void *ctx, const char *k)
{
	(void)ctx;
	return getenv(k);
}

/* GET /api/v1/alert-thresholds */
void mh_h_c_seul_alertes_seuils(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	const mh_config *cfg = &c->app->cfg;
	mh_seuils_flux f = {cfg->silent_after_s, cfg->latency_warn_ms, cfg->position_warn_m};
	json_t *doc = mh_seuils_env_json(&f, env, nullptr);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* {enabled, default_enabled, delay_min, default_delay_min, min_delay_min, max_delay_min, critical_only,
 *  email_set, webhook_set, mail_ready, setting_unreadable, recent: [{alert_id, at, email, webhook}]}
 * et, pour un administrateur seulement, email et webhook. */
static void repondre(mh_ctx *c, mh_db *db, bool admin)
{
	mh_escalade e;
	bool illisible;
	char err[256];
	if (mh_db_escalade_reglage(db, &e, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	PGresult *r = mh_q(db,
			   "SELECT COALESCE(json_agg(json_build_object('alert_id', x.alert_id,"
			   " 'at', to_char(x.at AT TIME ZONE 'UTC', 'YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),"
			   " 'email', x.email, 'webhook', x.webhook) ORDER BY x.at DESC, x.alert_id DESC), '[]'::json)::text"
			   " FROM (SELECT alert_id, at, email, webhook FROM alert_escalations"
			   " ORDER BY at DESC, alert_id DESC LIMIT 10) x",
			   0, nullptr, nullptr);
	json_t *recent = mh_db_ok(r) && PQntuples(r) == 1
				 ? json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr)
				 : nullptr;
	PQclear(r);
	const mh_config *cfg = &c->app->cfg;
	json_t *doc = recent ? json_pack("{s:b, s:b, s:i, s:i, s:i, s:i, s:b, s:b, s:b, s:b, s:b, s:O}", "enabled",
					 e.enabled, "default_enabled", 0, "delay_min", (int)e.delai_min,
					 "default_delay_min", (int)MH_ESC_DELAI_DEFAUT, "min_delay_min",
					 (int)MH_ESC_DELAI_MIN, "max_delay_min", (int)MH_ESC_DELAI_MAX, "critical_only",
					 e.critiques_seules, "email_set", *e.courriel != 0, "webhook_set", *e.webhook != 0,
					 "mail_ready", cfg->smtp_url && cfg->smtp_from, "setting_unreadable", illisible,
					 "recent", recent)
			     : nullptr;
	json_decref(recent);
	if (doc && admin &&
	    (json_object_set_new(doc, "email", json_string(e.courriel)) != 0 ||
	     json_object_set_new(doc, "webhook", json_string(e.webhook)) != 0)) {
		json_decref(doc);
		doc = nullptr;
	}
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/alert-escalation */
void mh_h_c_seul_alertes_escalade_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, false);
	if (!db)
		return;
	repondre(c, db, u.role == MH_ROLE_ADMIN);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Copie un champ texte du corps, espaces des bouts retirés : faux s'il ne tient pas ou contient un
 * octet nul. */
static bool champ(const mh_field *f, char *out, size_t cap)
{
	if (!f->s || strlen(f->s) != f->len)
		return false;
	const char *a = f->s, *b = f->s + f->len;
	while (a < b && (*a == ' ' || *a == '\t' || *a == '\n' || *a == '\r'))
		a++;
	while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\n' || b[-1] == '\r'))
		b--;
	if ((size_t)(b - a) >= cap)
		return false;
	memcpy(out, a, (size_t)(b - a));
	out[b - a] = 0;
	return true;
}

/* PUT /api/v1/alert-escalation */
void mh_h_c_seul_alertes_escalade_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, &u, true);
	if (!db)
		return;
	enum { EN, DELAI, CRIT, MAIL, HOOK, NF };
	mh_field fl[NF] = {[EN] = {.name = "enabled", .type = MH_T_BOOL},
			   [DELAI] = {.name = "delay_min", .type = MH_T_I64},
			   [CRIT] = {.name = "critical_only", .type = MH_T_BOOL},
			   [MAIL] = {.name = "email", .type = MH_T_STR},
			   [HOOK] = {.name = "webhook", .type = MH_T_STR}};
	if (mh_body_deny(c, "AlertEscalationSettings", fl, NF) != 0)
		goto out;
	mh_escalade e, avant;
	mh_escalade_defaut(&e);
	e.enabled = fl[EN].b;
	e.critiques_seules = fl[CRIT].b;
	bool illisible;
	char err[256];
	mh_escalade_refus refus = MH_ESC_OK;
	if (fl[DELAI].i < MH_ESC_DELAI_MIN || fl[DELAI].i > MH_ESC_DELAI_MAX)
		refus = MH_ESC_REFUS_DELAI;
	else if (!champ(&fl[MAIL], e.courriel, sizeof e.courriel))
		refus = MH_ESC_REFUS_COURRIEL;
	else if (!champ(&fl[HOOK], e.webhook, sizeof e.webhook))
		refus = MH_ESC_REFUS_WEBHOOK;
	else {
		e.delai_min = (int32_t)fl[DELAI].i;
		refus = mh_escalade_valider(&e, mh_escalade_http_permis());
	}
	if (refus != MH_ESC_OK) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, mh_escalade_refus_texte(refus), 0);
		goto done;
	}
	json_t *val = mh_escalade_valeur(&e);
	mh_buf txt;
	mh_buf_init(&txt, 0);
	bool ok = val && mh_json_dump(val, &txt) == 0;
	json_decref(val);
	mh_buf_putc(&txt, 0);
	if (!ok || mh_buf_failed(&txt) || mh_db_escalade_reglage(db, &avant, &illisible, err, sizeof err) != 0 ||
	    mh_db_begin(db) != 0) {
		mh_buf_free(&txt);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	const char *v[2] = {MH_ESCALADE_CLE, txt.data};
	static const unsigned tv[2] = {MH_OID_TEXT, MH_OID_JSONB};
	PGresult *r = mh_qt(db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2, now())"
			    " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			    2, v, nullptr, tv);
	ok = mh_db_ok(r);
	PQclear(r);
	mh_buf_free(&txt);
	if (ok) {
		/* Journal de modération : l'état et le délai, jamais les adresses. */
		char id[32], det[160];
		mh_i64s(u.id, id);
		snprintf(det, sizeof det,
			 "{\"enabled\": %s, \"delay_min\": %d, \"critical_only\": %s, \"email_set\": %s, \"webhook_set\": %s}",
			 e.enabled ? "true" : "false", (int)e.delai_min, e.critiques_seules ? "true" : "false",
			 *e.courriel ? "true" : "false", *e.webhook ? "true" : "false");
		const char *vj[5] = {id,
				     e.enabled == avant.enabled ? "alert_escalation_set"
				     : e.enabled		? "alert_escalation_on"
								: "alert_escalation_off",
				     MH_ESCALADE_CLE, "", det};
		static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
		r = mh_qt(db, SQL_MODERATION_LOG, 5, vj, nullptr, t);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto done;
	}
	if (e.enabled != avant.enabled)
		mh_info("alertes : escalade %s dans le back-office", e.enabled ? "allumée" : "éteinte");
	repondre(c, db, true);
done:
	mh_fields_free(fl, NF);
out:
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
