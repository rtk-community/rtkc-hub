/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Page Comptes et droits, PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust
 * répond 404) :
 *
 *   GET  /api/v1/roles              tout compte : tableau des droits par rôle (roles.c)
 *   POST /api/v1/users/{id}/remind  administrateur humain : courriel rappelant d'activer la double
 *                                   vérification (« Lui rappeler »)
 *
 * Le rappel n'est envoyé qu'à un compte humain actif, sans double vérification, avec une adresse
 * de courriel, et au plus une fois par 24 h par compte. Rien de nouveau n'est collecté : l'envoi
 * est noté dans moderation_log (journal existant, purgé selon la conservation des identifiants),
 * le journal du hub ne porte que des numéros de compte.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "log.h"
#include "mail.h"
#include "outils_routes.h"
#include "roles.h"
#include "routes.h"
#include "text.h"

#include "mh_common.h"

/* GET /api/v1/roles */
void mh_h_c_seul_roles(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	mh_db_release(c->app->db, db);
	json_t *doc = mh_roles_json(mh_role_str(u.role));
	mh_user_free(&u);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
}

/* POST /api/v1/users/{id}/remind */
void mh_h_c_seul_users_remind(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_buf objet, corps;
	mh_buf_init(&objet, 0);
	mh_buf_init(&corps, 0);
	char *email = nullptr;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0 || !mh_require(c, &u, MH_ROLE_ADMIN) || mh_require_human(c, &u) != 0)
		goto done;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db,
			   "SELECT kind = 'human' AND NOT disabled, totp_secret IS NOT NULL, email,"
			   " EXISTS (SELECT 1 FROM moderation_log m WHERE m.action = 'mfa_reminder' AND m.target = $1::text"
			   "         AND m.at > now() - make_interval(secs => 86400))"
			   " FROM users WHERE id = $1::bigint",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) != 1 || !mh_db_bool(r, 0, 0)) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool totp = mh_db_bool(r, 0, 1), recent = mh_db_bool(r, 0, 3);
	if (!PQgetisnull(r, 0, 2) && PQgetlength(r, 0, 2) > 0)
		email = strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	if (totp) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "ce compte a déjà activé la double vérification", 0);
		goto done;
	}
	if (!email) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "ce compte n’a pas d’adresse de courriel", 0);
		goto done;
	}
	if (recent) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "un rappel a déjà été envoyé à ce compte il y a moins de 24 h", 0);
		goto done;
	}
	if (mh_rappel_mfa_courriel(c->app->cfg.totp_issuer, &objet, &corps) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	/* Réservation avant l'envoi, sous un verrou propre au compte visé : deux demandes simultanées
	 * ne peuvent pas envoyer deux courriels (la seconde attend la première, puis voit sa ligne).
	 * Envoi refusé ensuite : la ligne réservée est retirée. */
	char as[32];
	mh_i64s(u.id, as);
	const char *lv[2] = {as, ids};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "début de transaction refusé", 0);
		goto done;
	}
	PGresult *k = mh_q(db, "SELECT pg_advisory_xact_lock(hashtextextended('mfa_reminder:' || $1, 0))", 1, v,
			   nullptr);
	bool verrou = mh_db_ok(k);
	PQclear(k);
	PGresult *l = verrou ? mh_q(db,
				    "INSERT INTO moderation_log (actor, action, target, details)"
				    " SELECT NULLIF($1::bigint, 0), 'mfa_reminder', $2, '{}'::jsonb"
				    " WHERE NOT EXISTS (SELECT 1 FROM moderation_log m WHERE m.action = 'mfa_reminder'"
				    "   AND m.target = $2 AND m.at > now() - make_interval(secs => 86400))"
				    " RETURNING id, at",
				    2, lv, nullptr)
			     : nullptr;
	if (!mh_db_ok(l) || mh_db_commit(db) != 0) {
		PQclear(l);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "réservation du rappel refusée par la base", 0);
		goto done;
	}
	if (PQntuples(l) != 1) {
		PQclear(l);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "un rappel a déjà été envoyé à ce compte il y a moins de 24 h", 0);
		goto done;
	}
	char ligne[32] = "", at[64] = "";
	snprintf(ligne, sizeof ligne, "%s", PQgetvalue(l, 0, 0));
	bool noted = mh_pg_ts_rfc3339(PQgetvalue(l, 0, 1), true, at) == 0;
	PQclear(l);
	int rc = mh_mail_send(&c->app->cfg, email, objet.data, corps.data);
	if (rc != 0) {
		const char *dv[1] = {ligne};
		PGresult *d = mh_q(db, "DELETE FROM moderation_log WHERE id = $1::bigint AND action = 'mfa_reminder'", 1,
				   dv, nullptr);
		if (!mh_db_ok(d))
			mh_warn("rappel de double vérification : envoi refusé, ligne réservée non retirée");
		PQclear(d);
		if (rc == 1)
			mh_api_error(c, MH_E_CONFLICT, nullptr,
				     "le courriel n’est pas réglé sur ce hub (SMTP_URL et SMTP_FROM) : rien n’a été envoyé",
				     0);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, "le serveur de courriel a refusé l’envoi", 0);
		goto done;
	}
	/* Ni nom ni adresse dans le journal (décision D4) : des numéros de compte seulement. */
	mh_info("rappel de double vérification envoyé au compte %" PRId64 " (demandé par le compte %" PRId64 ")", id,
		u.id);
	mh_resp_json(c, 200, json_pack("{s:b, s:o}", "sent", 1, "at", noted ? json_string(at) : json_null()));
done:
	mh_user_free(&u);
out:
	free(email);
	mh_buf_free(&objet);
	mh_buf_free(&corps);
	mh_db_release(c->app->db, db);
}
