/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Assistant de la machine de secours (Système › Secours), PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Contrôles et vue : secours.c.
 *
 *   GET /api/v1/bascule/assistant   personnel : réponses, étapes, état de la copie des données,
 *                                   proposition de réglage du contrôleur
 *   PUT /api/v1/bascule/assistant   administrateur : {question: réponse | null, reviewed: bool}
 *
 * La vue montre aussi les essais de bascule que le contrôleur enregistre (transitions.json, lu
 * seulement).
 *
 * Lecture et réglage seulement : ces routes ne lancent ni bascule, ni isolement, ni essai, et
 * n'écrivent pas la configuration du contrôleur (deploy/failover) ni celle de l'outil de contrôle
 * (MH_BASCULE_DIR, routes_bascule.c). La bascule automatique reste coupée (AGENTS.md § 5) ; la
 * bascule réelle reste POST /host/redundancy/control, inchangé.
 *
 * Sans migration : table `settings`, clé « bascule:assistant ». Rien de personnel : adresses de
 * machines, choix et durée. Chaque changement est noté dans moderation_log (bascule_assistant),
 * purgé avec les identifiants ; le journal du hub ne porte que des numéros de compte.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "json.h"
#include "local_ctl.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "secours.h"

#include "mh_common.h"

#define CLE "bascule:assistant"

static int lire(mh_db *db, json_t **out)
{
	*out = nullptr;
	const char *v[1] = {CLE};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	int rc = 0;
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0)) {
		*out = json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
		if (!json_is_object(*out)) {
			json_decref(*out);
			*out = nullptr;
			rc = -1;
		}
	}
	PQclear(r);
	return rc;
}

static int ecrire(mh_db *db, const json_t *val)
{
	char *t = json_dumps(val, JSON_COMPACT | JSON_SORT_KEYS);
	if (!t)
		return -1;
	const char *v[2] = {CLE, t};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(t);
	return ok ? 0 : -1;
}

static void noter(mh_db *db, int64_t acteur)
{
	char as[32];
	mh_i64s(acteur, as);
	const char *v[1] = {as};
	PGresult *r = mh_q(db,
			   "INSERT INTO moderation_log (actor, action, target, details)"
			   " VALUES (NULLIF($1::bigint, 0), 'bascule_assistant', 'assistant', '{}'::jsonb)",
			   1, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("assistant du secours : changement non noté dans moderation_log");
	PQclear(r);
}

/* Essais de bascule enregistrés par le contrôleur : FAILOVER_TRANSITIONS_FILE, sinon
 * transitions.json à côté du rapport FAILOVER_STATUS_FILE (deploy/failover/reporting.py). Même
 * lecture stricte que le rapport : fichier ordinaire privé (0600, même propriétaire), 16 Kio au
 * plus, sans lien. */
static json_t *essais(void)
{
	const char *f = getenv("FAILOVER_TRANSITIONS_FILE"), *rapport = getenv("FAILOVER_STATUS_FILE");
	char chemin[4096];
	if (!f) {
		const char *fin = rapport ? strrchr(rapport, '/') : nullptr;
		if (!fin)
			return mh_secours_essais(nullptr, 0, "unconfigured");
		int k = snprintf(chemin, sizeof chemin, "%.*s/transitions.json", (int)(fin - rapport), rapport);
		if (k < 0 || (size_t)k >= sizeof chemin)
			return mh_secours_essais(nullptr, 0, "unavailable");
		f = chemin;
	}
	mh_buf raw;
	mh_buf_init(&raw, 16384);
	json_t *r = mh_read_private(f, &raw) != 0 ? mh_secours_essais(nullptr, 0, "unavailable")
						 : mh_secours_essais(raw.data ? raw.data : "", raw.len, nullptr);
	mh_buf_free(&raw);
	return r;
}

/* Vue complète : réponses gardées, état de la redondance (FAILOVER_STATUS_FILE) et essais de
 * bascule enregistrés par le contrôleur. */
static void repondre(mh_ctx *c, const json_t *stock)
{
	mh_buf b;
	mh_buf_init(&b, 65536);
	mh_redundancy_status(&b);
	json_t *red = mh_buf_failed(&b) || !b.data ? nullptr : json_loadb(b.data, b.len, 0, nullptr);
	mh_buf_free(&b);
	json_t *es = essais();
	json_t *vue = mh_secours_vue(stock, red, es);
	json_decref(es);
	json_decref(red);
	if (vue)
		mh_resp_json(c, 200, vue);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

static mh_db *entree(mh_ctx *c, bool admin, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, u, MH_ROLE_ADMIN) && mh_require_human(c, u) == 0 : mh_staff(c, u);
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* GET /api/v1/bascule/assistant */
void mh_h_c_seul_secours_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, &u);
	if (!db)
		return;
	json_t *stock = nullptr;
	if (lire(db, &stock) != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "réglage bascule:assistant illisible", 0);
	else
		repondre(c, stock);
	json_decref(stock);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/bascule/assistant */
void mh_h_c_seul_secours_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr, *stock = nullptr, *nouveau = nullptr;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	if (lire(db, &stock) != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "réglage bascule:assistant illisible : rien n’a été changé", 0);
		goto out;
	}
	char at[32];
	time_t t = time(nullptr);
	struct tm tm;
	if (!gmtime_r(&t, &tm) || strftime(at, sizeof at, "%Y-%m-%dT%H:%M:%SZ", &tm) == 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	const char *refus = mh_secours_appliquer(stock, corps, u.id, at, &nouveau);
	if (refus) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	if (!stock || !json_equal(stock, nouveau)) {
		if (ecrire(db, nouveau) != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		noter(db, u.id);
		mh_info("assistant du secours : réponses changées par le compte %" PRId64, u.id);
	}
	repondre(c, nouveau);
out:
	json_decref(corps);
	json_decref(stock);
	json_decref(nouveau);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}
