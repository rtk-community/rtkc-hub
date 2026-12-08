/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * POST /api/v1/bases/{mp}/notify-owner : « Prévenir le propriétaire » d'une base par courriel,
 * PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Données des
 * maquettes Vigie, chantier 14 (pages Bases et fiche d'une base).
 *
 *   équipe (opérateur ou administrateur) : {"message": "…"} (1 à 2000 octets, bases_avis.h)
 *   → 200 {"mountpoint", "status": "sent"|"failed", "at"}
 *
 * Désactivé par défaut (réglage « notify_owner » de « bases:vigie », bases_reglages.h) : 403
 * feature_disabled. Le courriel part par le courriel du hub (SMTP_URL, SMTP_FROM ; mail.c) vers
 * l'adresse du compte propriétaire de la base ; l'adresse n'est jamais rendue ni journalisée.
 * Chaque envoi est noté (base_owner_notices : base, date, compte de l'équipe, compte du
 * propriétaire, état ; pas le texte) et rendu par GET /api/v1/bases/{mp}/events ; un envoi par heure
 * au plus par base, et un par heure au plus par propriétaire quel que soit le nombre de ses bases
 * (429, avec le délai). Désactiver le réglage vide la table.
 */
#include <stdlib.h>
#include <string.h>

#include "bases_avis.h"
#include "bases_journal.h"
#include "comptes.h"
#include "db.h"
#include "log.h"
#include "mail.h"
#include "outils_routes.h"
#include "routes.h"
#include "routes_bases.h"

#include "mh_common.h"

void mh_h_c_seul_bases_notify_owner(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "message", .type = MH_T_STR}};
	char *email = nullptr;
	mh_buf objet, corps;
	mh_buf_init(&objet, 0);
	mh_buf_init(&corps, 0);
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OPERATOR))
		goto done;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body_deny(c, "NotifyOwner", f, 1) != 0)
		goto done;
	if (mh_nul_500(c, mp, mpl))
		goto fields;
	if (!mh_avis_message_ok(f[0].s, f[0].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "message vide, trop long (2000 octets au plus) ou avec des caractères de commande", 0);
		goto fields;
	}
	mh_bases_reglages reg;
	bool illisible;
	if (mh_bases_reglages_charger(db, &reg, &illisible) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	if (!reg.notify_owner) {
		mh_api_error(c, MH_E_DISABLED, nullptr,
			     "« Prévenir le propriétaire » est désactivé sur ce hub (Système › Serveur › Conservation)", 0);
		goto fields;
	}
	const char *v[3] = {mp, nullptr, nullptr};
	PGresult *r = mh_q(db,
			   "SELECT b.owner_id, u.email FROM bases b LEFT JOIN users u ON u.id = b.owner_id"
			   " WHERE b.mountpoint = $1",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto fields;
	}
	if (PQgetisnull(r, 0, 0) || PQgetisnull(r, 0, 1) || !strchr(PQgetvalue(r, 0, 1), '@')) {
		bool sans = PQgetisnull(r, 0, 0);
		PQclear(r);
		mh_api_error(c, MH_E_CONFLICT, nullptr,
			     sans ? "cette base n'a pas de propriétaire" : "le propriétaire n'a pas d'adresse de courriel", 0);
		goto fields;
	}
	char dest[32];
	mh_i64s(mh_db_i64(r, 0, 0), dest);
	email = strdup(PQgetvalue(r, 0, 1));
	PQclear(r);
	if (!email) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fields;
	}
	if (!c->app->cfg.smtp_url || !c->app->cfg.smtp_from) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "le courriel du hub n'est pas réglé (SMTP_URL, SMTP_FROM)", 0);
		goto fields;
	}
	/* Un envoi par heure et par base, et un par heure et par propriétaire quel que soit le nombre de
	 * ses bases : verrous sur le propriétaire puis sur la base (toujours dans cet ordre) le temps de
	 * compter et de noter. */
	char auteur[32], interv[32];
	mh_i64s(u.id, auteur);
	mh_i64s(MH_AVIS_INTERVALLE_MIN, interv);
	const char *w[3] = {mp, auteur, dest};
	const char *wl[3] = {mp, interv, dest};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto fields;
	}
	r = mh_q(db,
		 "WITH v1 AS (SELECT pg_advisory_xact_lock(hashtext('notify-owner:user:' || $3::text)) AS x),\n"
		 "     v2 AS (SELECT pg_advisory_xact_lock(hashtext('notify-owner:base:' || $1::text)) AS x FROM v1)\n"
		 "SELECT ceil(extract(epoch FROM max(at) + make_interval(mins => $2::int) - now()))::bigint\n"
		 "  FROM base_owner_notices, v2 WHERE (mountpoint = $1 OR recipient = $3::bigint) AND status <> 'failed'\n"
		 "   AND at > now() - make_interval(mins => $2::int)",
		 3, wl, nullptr);
	bool ok = mh_db_ok(r);
	long attente = ok && PQntuples(r) == 1 && !PQgetisnull(r, 0, 0) ? (long)mh_db_i64(r, 0, 0) : 0;
	if (!ok) {
		mh_db_rollback(db);
		mh_db_error(c, r);
		PQclear(r);
		goto fields;
	}
	PQclear(r);
	if (attente > 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, attente);
		goto fields;
	}
	int64_t id = 0;
	{
		r = mh_q(db,
			 "INSERT INTO base_owner_notices (mountpoint, sender, recipient, status)"
			 " VALUES ($1, $2, $3, 'pending') RETURNING id",
			 3, w, nullptr);
		ok = mh_db_ok(r) && PQntuples(r) == 1;
		if (ok)
			id = mh_db_i64(r, 0, 0);
		else {
			mh_db_rollback(db);
			mh_db_error(c, r);
			PQclear(r);
			goto fields;
		}
		PQclear(r);
	}
	if (mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto fields;
	}
	/* La connexion à la base n'est pas gardée pendant le dialogue SMTP. */
	mh_db_release(c->app->db, db);
	db = nullptr;
	bool envoye = mh_avis_courriel(mp, mpl, u.name, u.name_len, f[0].s, f[0].len, c->app->cfg.public_url,
				      &objet, &corps) == 0 &&
		      mh_mail_send(&c->app->cfg, email, objet.data, corps.data) == 0;
	if (envoye)
		mh_info("bases : propriétaire de %s prévenu par courriel par le compte n° %s", mp, auteur);
	else
		mh_warn("bases : courriel au propriétaire de %s non envoyé", mp);
	if (!(db = mh_db_or_500(c)))
		goto fields;
	char ids[32];
	mh_i64s(id, ids);
	const char *z[2] = {ids, envoye ? "sent" : "failed"};
	mh_json_reply(c, mh_q(db,
			      "UPDATE base_owner_notices SET status = $2 WHERE id = $1\n"
			      " RETURNING json_build_object('mountpoint', mountpoint, 'status', status, 'at', at)",
			      2, z, nullptr));
fields:
	mh_fields_free(f, 1);
done:
	mh_user_free(&u);
out:
	free(email);
	if (corps.data)
		mh_wipe(corps.data, corps.len);
	mh_buf_free(&objet);
	mh_buf_free(&corps);
	if (db)
		mh_db_release(c->app->db, db);
}
