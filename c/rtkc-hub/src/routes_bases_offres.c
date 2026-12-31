/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Proposer au propriétaire » une mise à jour de la Station d'une base, PROPRE AU HUB C
 * (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Fiche d'une base des pages
 * Vigie, décision D7 du propriétaire du 16/12/2026 (« coder le manque »).
 *
 *   GET  /api/v1/bases/{mp}/update-offers      équipe, ou propriétaire de la base : {"offers": […]}
 *   POST /api/v1/bases/{mp}/update-offers      équipe : {"release_id": n, "note": "…"?} → 200 offre
 *   GET  /api/v1/update-offers?state=…         équipe (toutes), propriétaire (ses bases) : {"offers"}
 *   POST /api/v1/update-offers/{id}/accept     propriétaire de la base : {"note": "…"?} → 200 offre
 *   POST /api/v1/update-offers/{id}/refuse     propriétaire de la base : {"note": "…"?} → 200 offre
 *   POST /api/v1/update-offers/{id}/cancel     équipe (retrait) → 200 offre
 *   GET  /api/v1/update-offers/summary         équipe : décompte par version publiée (page Système ›
 *        Mises à jour, barre « Refusée par le propriétaire ») :
 *        {"versions": [{"release_id", "version", "edition", "arch", "pending", "accepted", "refused",
 *        "cancelled"}]} ; chaque base compte une fois par version, dans l'état de sa DERNIÈRE
 *        proposition de cette version ; versions sans aucune proposition absentes ; tri par
 *        release_id décroissant.
 *
 * Droits (bases_offres.h) : un compte IA ne peut rien ; seul le compte propriétaire de la base
 * (bases.owner_id) accepte ou refuse. Une seule proposition en attente par base (409). Rien n'est
 * envoyé à une Station à la proposition : l'acceptation crée, dans la même transaction, un plan de
 * mise à jour ordinaire (update_rollouts, par le cœur de POST /api/v1/updates/rollouts,
 * mh_upd_rollout_creer) pour cette base seule, un lot tout de suite, fenêtre de 2 heures ; la
 * Station le prend ensuite comme tout plan (GET /api/v1/station/update). Si la base ne peut pas
 * recevoir la version (base distante, en pause, autre édition ou architecture), l'acceptation est
 * refusée et la proposition reste en attente. Chaque étape est notée au journal de modération
 * (moderation_log, cible : la base ; rendu par GET /api/v1/bases/{mp}/events), au journal des bases
 * s'il est activé, et une alerte d'information sur la base (clé « update-offer:<id> ») prévient le
 * propriétaire dans son accueil jusqu'à la réponse.
 */
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bases_journal.h"
#include "bases_offres.h"
#include "comptes.h"
#include "db.h"
#include "json.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "routes.h"
#include "routes_bases.h"
#include "routes_upd.h"
#include "publication.h"

#include "mh_common.h"

/* Une proposition en JSON (alias o, versions r, comptes pu et du). */
#define OFFRE_OBJ                                                                                          \
	"json_build_object('id', o.id, 'mountpoint', o.mountpoint, 'state', o.state,"                      \
	" 'release', json_build_object('id', r.id, 'version', r.version, 'edition', r.edition,"           \
	" 'arch', r.arch, 'notes', r.notes),"                                                              \
	" 'note', o.note, 'proposed_by', pu.username, 'proposed_at', o.proposed_at,"                       \
	" 'decided_by', du.username, 'decided_at', o.decided_at, 'decision_note', o.decision_note,"       \
	" 'rollout_id', o.rollout_id)"
#define OFFRE_FROM                                                                                         \
	" FROM base_update_offers o JOIN update_releases r ON r.id = o.release_id"                        \
	" LEFT JOIN users pu ON pu.id = o.proposed_by LEFT JOIN users du ON du.id = o.decided_by"

static const unsigned T_I8[1] = {MH_OID_INT8};

/* Réponse 200 : la proposition `id` relue. */
static void repondre_offre(mh_ctx *c, mh_db *db, int64_t id)
{
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	mh_json_reply(c, mh_qt(db, "SELECT " OFFRE_OBJ OFFRE_FROM " WHERE o.id = $1", 1, v, nullptr, T_I8));
}

/* Corps facultatif {"note": "…"} (accepter, refuser) : lu seulement s'il y a un type de contenu. */
static int corps_note(mh_ctx *c, mh_field *f)
{
	if (!mh_header_str(c, "content-type") && c->body_len == 0)
		return 0;
	return mh_body_deny(c, "OfferDecision", f, 1);
}

/* Note lue : *garder vrai si elle est gardée ; -1 et 400 écrit si elle est refusée. */
static int note_lue(mh_ctx *c, const mh_field *f, bool *garder)
{
	int n = f->present ? mh_offre_note(f->s, f->len) : 0;
	if (n < 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
			     "note trop longue (500 octets au plus) ou avec des caractères de commande", 0);
		return -1;
	}
	*garder = n == 1;
	return 0;
}

/* Écriture au journal de modération dans la transaction ouverte : -1 (ROLLBACK, erreur écrite). */
static int noter(mh_ctx *c, mh_db *db, const mh_user *u, const char *action, const char *mp, const char *raison,
		 json_t *details)
{
	mh_buf d;
	mh_buf_init(&d, 0);
	int rc = -1;
	if (!details || mh_json_dump(details, &d) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto fin;
	}
	char by[32];
	mh_i64s(u->id, by);
	const char *v[5] = {by, action, mp, raison, d.data};
	static const unsigned t[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_TEXT, MH_OID_TEXT, MH_OID_JSONB};
	rc = mh_tx_step(c, db,
			mh_qt(db,
			      "INSERT INTO moderation_log (actor, action, target, reason, details)"
			      " VALUES (NULLIF($1, 0), $2, $3, $4, $5)",
			      5, v, nullptr, t));
fin:
	json_decref(details);
	mh_buf_free(&d);
	return rc;
}

/* GET /api/v1/bases/{mp}/update-offers : propositions de la base, la plus récente d'abord (20). */
void mh_h_c_seul_bases_offres_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || !mh_require(c, &u, MH_ROLE_OWNER) || mh_bases_check_owner(c, db, &u, mp, mpl) != 0 ||
	    mh_nul_500(c, mp, mpl))
		goto done;
	const char *v[1] = {mp};
	PGresult *r = mh_q(db, "SELECT 1 FROM bases WHERE mountpoint = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	bool connue = PQntuples(r) == 1;
	PQclear(r);
	if (!connue) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	mh_json_reply(c, mh_q(db,
			      "SELECT json_build_object('mountpoint', $1::text, 'offers', COALESCE((SELECT json_agg(x.j ORDER BY x.at DESC, x.id DESC)"
			      " FROM (SELECT " OFFRE_OBJ " AS j, o.proposed_at AS at, o.id" OFFRE_FROM
			      " WHERE o.mountpoint = $1 ORDER BY o.proposed_at DESC, o.id DESC LIMIT 20) x), '[]'::json))",
			      1, v, nullptr));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/update-offers?state=pending|accepted|refused|cancelled|all (pending par défaut). */
void mh_h_c_seul_offres_lire(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_qfield q[1] = {{.name = "state", .type = MH_Q_STR}};
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (!mh_require(c, &u, MH_ROLE_OWNER) || mh_query(c, q, 1) != 0)
		goto done;
	const char *etat = q[0].present ? q[0].s : "pending";
	static const char *const ETATS[5] = {"pending", "accepted", "refused", "cancelled", "all"};
	bool connu = false;
	for (size_t k = 0; k < 5; k++)
		connu = connu || !strcmp(etat, ETATS[k]);
	if (!connu || (q[0].present && memchr(q[0].s, 0, q[0].len))) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "state : pending, accepted, refused, cancelled ou all", 0);
		goto done;
	}
	char owner[32];
	mh_i64s(u.id, owner);
	const char *v[2] = {etat, u.role == MH_ROLE_OWNER ? owner : nullptr};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	mh_json_reply(c, mh_qt(db,
			       "SELECT json_build_object('offers', COALESCE((SELECT json_agg(x.j ORDER BY x.at DESC, x.id DESC)"
			       " FROM (SELECT " OFFRE_OBJ " AS j, o.proposed_at AS at, o.id" OFFRE_FROM
			       " JOIN bases b ON b.mountpoint = o.mountpoint"
			       " WHERE ($1 = 'all' OR o.state = $1) AND ($2::bigint IS NULL OR b.owner_id = $2)"
			       " ORDER BY o.proposed_at DESC, o.id DESC LIMIT 200) x), '[]'::json))",
			       2, v, nullptr, t));
done:
	mh_qfields_free(q, 1);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/bases/{mp}/update-offers (équipe) */
void mh_h_c_seul_bases_offres_proposer(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[2] = {{.name = "release_id", .type = MH_T_I64}, {.name = "note", .type = MH_T_OPT_STR, .dflt = true}};
	bool lu = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	if (mh_offre_droit(MH_OFFRE_PROPOSER, u.role, u.agent, false, true) != MH_OFFRE_PERMIS) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	size_t mpl;
	const char *mp = mh_bases_path(c, "mp", &mpl);
	if (!mp || mh_body_deny(c, "NewOffer", f, 2) != 0)
		goto done;
	lu = true;
	bool garder;
	if (mh_nul_500(c, mp, mpl) || note_lue(c, &f[1], &garder) != 0)
		goto done;
	char rid[32];
	mh_i64s(f[0].i, rid);
	const char *v[2] = {mp, rid};
	static const unsigned t[2] = {MH_OID_TEXT, MH_OID_INT8};
	/* Base, propriétaire, version, et si la Station peut la recevoir (mêmes règles que les plans :
	 * base locale, active ou dégradée, même édition et architecture si elles sont connues). */
	PGresult *r = mh_qt(db,
			    "SELECT b.owner_id, b.origin = 'local' AND b.state IN ('active', 'degraded'),"
			    " r.version,r.edition,r.arch,r.size,r.sha256,r.manifest,v.edition,v.arch,v.version"
			    " FROM bases b LEFT JOIN update_releases r ON r.id=$2"
			    " LEFT JOIN station_versions v ON v.mountpoint=b.mountpoint WHERE b.mountpoint=$1",
			    2, v, nullptr, t);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto done;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool sans_proprio = PQgetisnull(r, 0, 0), recevable = !strcmp(PQgetvalue(r, 0, 1), "t"),
	     sans_version = PQgetisnull(r, 0, 2), officielle = !sans_version && mh_publication_row(r, 0, 7, 2);
	bool compatible = officielle && mh_publication_possible(mp, PQgetvalue(r, 0, 8), PQgetvalue(r, 0, 9),
							     PQgetvalue(r, 0, 10), PQgetvalue(r, 0, 2),
							     PQgetvalue(r, 0, 4), nullptr);
	char *version = sans_version ? nullptr : strdup(PQgetvalue(r, 0, 2));
	PQclear(r);
	if (sans_version) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "version publiée inconnue", 0);
		goto done;
	}
	if (!version) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	const char *refus = sans_proprio ? "cette base n'a pas de propriétaire"
			    : !recevable ? "la Station de cette base ne peut pas recevoir de mise à jour (base distante, en quarantaine, archivée ou à valider)"
			    : !officielle ? "signature officielle absente ou invalide"
			    : !compatible ? "Station non admissible. Vérifiez la liaison, le tunnel, l'édition, la version et l'architecture."
					  : nullptr;
	if (refus) {
		free(version);
		mh_api_error(c, MH_E_CONFLICT, nullptr, refus, 0);
		goto done;
	}
	if (mh_db_begin(db) != 0) {
		free(version);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	char by[32];
	mh_i64s(u.id, by);
	const char *vi[4] = {mp, rid, garder ? f[1].s : nullptr, by};
	static const unsigned ti[4] = {MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_INT8};
	r = mh_qt(db,
		  "INSERT INTO base_update_offers (mountpoint, release_id, note, proposed_by)"
		  " VALUES ($1, $2, $3, NULLIF($4, 0)) ON CONFLICT (mountpoint) WHERE state = 'pending' DO NOTHING RETURNING id",
		  4, vi, nullptr, ti);
	if (!mh_db_ok(r)) {
		free(version);
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		free(version);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "une proposition attend déjà la réponse du propriétaire de cette base", 0);
		goto done;
	}
	int64_t id = mh_db_i64(r, 0, 0);
	PQclear(r);
	mh_buf raison;
	mh_buf_init(&raison, 0);
	mh_buf_putf(&raison, "mise à jour %s proposée au propriétaire", version);
	int rc = -1;
	if (mh_buf_failed(&raison)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
	} else {
		rc = noter(c, db, &u, "update_offer_created", mp, raison.data,
			   json_pack("{s:I, s:I, s:s}", "offer", (json_int_t)id, "release_id", (json_int_t)f[0].i,
				     "version", version));
	}
	if (rc == 0 && mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		rc = -1;
	}
	if (rc == 0) {
		char cle[64];
		snprintf(cle, sizeof cle, "update-offer:%" PRId64, id);
		mh_buf msg;
		mh_buf_init(&msg, 0);
		mh_buf_putf(&msg, "mise à jour de la Station proposée : version %s, à accepter ou refuser", version);
		if (!mh_buf_failed(&msg))
			(void)!mh_alert_raise_mp(db, cle, "info", "maj", mp, msg.data);
		mh_buf_free(&msg);
		mh_base_journal_noter(db, mp, mpl, "update_offer_created", u.id, raison.data,
				      json_pack("{s:I, s:s}", "offer", (json_int_t)id, "version", version));
		mh_info("bases : mise à jour %s proposée au propriétaire de %s (proposition %" PRId64 ")", version, mp, id);
		repondre_offre(c, db, id);
	}
	mh_buf_free(&raison);
	free(version);
done:
	if (lu)
		mh_fields_free(f, 2);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}

/* Accepter, refuser ou retirer la proposition {id}. */
static void decider(mh_ctx *c, mh_offre_action a)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	mh_field f[1] = {{.name = "note", .type = MH_T_OPT_STR, .dflt = true}};
	char *mp = nullptr, *version = nullptr;
	mh_plan plan = {0};
	mh_buf nom, raison;
	mh_buf_init(&nom, 0);
	mh_buf_init(&raison, 0);
	bool lu = false, garder = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	int64_t id;
	if (mh_path_id(c, "id", &id) != 0)
		goto done;
	/* Un compte IA, un lecteur : refusés avant toute lecture. */
	if (u.agent || u.role < MH_ROLE_OWNER) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	if (a != MH_OFFRE_RETIRER) {
		if (corps_note(c, f) != 0)
			goto done;
		lu = true;
		if (note_lue(c, &f[0], &garder) != 0)
			goto done;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto done;
	}
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_qt(db,
			    "SELECT o.mountpoint, o.state = 'pending', b.owner_id, o.release_id, r.version"
			    " FROM base_update_offers o JOIN bases b ON b.mountpoint = o.mountpoint"
			    " JOIN update_releases r ON r.id = o.release_id WHERE o.id = $1 FOR UPDATE OF o",
			    1, v, nullptr, T_I8);
	if (!mh_db_ok(r)) {
		(void)!mh_tx_step(c, db, r);
		goto done;
	}
	if (PQntuples(r) != 1) {
		PQclear(r);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto done;
	}
	bool en_attente = !strcmp(PQgetvalue(r, 0, 1), "t");
	bool proprio = !PQgetisnull(r, 0, 2) && u.id != 0 && mh_db_i64(r, 0, 2) == u.id;
	int64_t release_id = mh_db_i64(r, 0, 3);
	mp = strdup(PQgetvalue(r, 0, 0));
	size_t mpl = (size_t)PQgetlength(r, 0, 0);
	version = strdup(PQgetvalue(r, 0, 4));
	size_t vl = (size_t)PQgetlength(r, 0, 4);
	PQclear(r);
	if (!mp || !version) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	mh_offre_verdict vd = mh_offre_droit(a, u.role, u.agent, proprio, en_attente);
	if (vd != MH_OFFRE_PERMIS) {
		mh_db_rollback(db);
		if (vd == MH_OFFRE_DEJA_TRAITEE)
			mh_api_error(c, MH_E_CONFLICT, nullptr, "proposition déjà traitée", 0);
		else
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	int64_t rollout = 0;
	if (a == MH_OFFRE_ACCEPTER) {
		if (mh_offre_plan((int64_t)time(nullptr), &plan) != 0 || mh_offre_nom(id, mp, mpl, version, vl, &nom) != 0) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
			goto done;
		}
		char *une[1] = {mp};
		size_t unel[1] = {mpl};
		mh_upd_demande d = {.release_id = release_id,
				    .name = nom.data,
				    .name_len = nom.len - 1,
				    .has_name = true,
				    .plan = &plan,
				    .mps = une,
				    .mpl = unel,
				    .nmps = 1};
		/* Erreur : transaction annulée par le cœur, la proposition reste en attente. */
		if (mh_upd_rollout_creer(c, db, &u, &d, true, &rollout) != 0)
			goto done;
	}
	static const char *const ETAT[4] = {"", "accepted", "refused", "cancelled"};
	static const char *const ACTION[4] = {"", "update_offer_accepted", "update_offer_refused", "update_offer_cancelled"};
	static const char *const QUOI[4] = {"", "acceptée par le propriétaire", "refusée par le propriétaire",
					    "retirée par l'équipe"};
	char by[32], ro[32];
	mh_i64s(u.id, by);
	mh_i64s(rollout, ro);
	const char *vu[5] = {ids, ETAT[a], by, garder ? f[0].s : nullptr, rollout ? ro : nullptr};
	static const unsigned tu[5] = {MH_OID_INT8, MH_OID_TEXT, MH_OID_INT8, MH_OID_TEXT, MH_OID_INT8};
	if (mh_tx_step(c, db,
		       mh_qt(db,
			     "UPDATE base_update_offers SET state = $2, decided_by = NULLIF($3, 0), decided_at = now(),"
			     " decision_note = $4, rollout_id = $5 WHERE id = $1 AND state = 'pending'",
			     5, vu, nullptr, tu)) != 0)
		goto done;
	mh_buf_putf(&raison, "mise à jour %s %s", version, QUOI[a]);
	if (mh_buf_failed(&raison)) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto done;
	}
	if (noter(c, db, &u, ACTION[a], mp, raison.data,
		  json_pack("{s:I, s:I, s:s, s:o}", "offer", (json_int_t)id, "release_id", (json_int_t)release_id, "version",
			    version, "rollout_id", rollout ? json_integer((json_int_t)rollout) : json_null())) != 0)
		goto done;
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto done;
	}
	char cle[64];
	snprintf(cle, sizeof cle, "update-offer:%" PRId64, id);
	(void)!mh_alert_resolve(db, cle);
	mh_base_journal_noter(db, mp, mpl, ACTION[a], u.id, raison.data,
			      json_pack("{s:I, s:s, s:o}", "offer", (json_int_t)id, "version", version, "rollout_id",
					rollout ? json_integer((json_int_t)rollout) : json_null()));
	mh_info("bases : proposition %" PRId64 " (%s, %s) %s", id, mp, version, QUOI[a]);
	repondre_offre(c, db, id);
done:
	if (lu)
		mh_fields_free(f, 1);
	mh_user_free(&u);
out:
	free(mp);
	free(version);
	mh_plan_free(&plan);
	mh_buf_free(&nom);
	mh_buf_free(&raison);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/update-offers/{id}/accept (propriétaire de la base) */
void mh_h_c_seul_offres_accepter(mh_ctx *c)
{
	decider(c, MH_OFFRE_ACCEPTER);
}

/* POST /api/v1/update-offers/{id}/refuse (propriétaire de la base) */
void mh_h_c_seul_offres_refuser(mh_ctx *c)
{
	decider(c, MH_OFFRE_REFUSER);
}

/* POST /api/v1/update-offers/{id}/cancel (équipe) */
void mh_h_c_seul_offres_retirer(mh_ctx *c)
{
	decider(c, MH_OFFRE_RETIRER);
}

/* GET /api/v1/update-offers/summary (équipe) : Stations par version et par réponse du propriétaire. */
void mh_h_c_seul_offres_bilan(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	mh_user u;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	/* Même règle que pour proposer : l'équipe (opérateur, admin), jamais un compte IA. */
	if (mh_offre_droit(MH_OFFRE_PROPOSER, u.role, u.agent, false, true) != MH_OFFRE_PERMIS) {
		mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		goto done;
	}
	mh_json_reply(c, mh_q(db,
			      "WITH d AS (SELECT DISTINCT ON (o.release_id, o.mountpoint) o.release_id, o.state"
			      " FROM base_update_offers o ORDER BY o.release_id, o.mountpoint, o.proposed_at DESC, o.id DESC)"
			      " SELECT json_build_object('versions', COALESCE((SELECT json_agg(json_build_object("
			      "'release_id', r.id, 'version', r.version, 'edition', r.edition, 'arch', r.arch,"
			      " 'pending', x.pending, 'accepted', x.accepted, 'refused', x.refused, 'cancelled', x.cancelled)"
			      " ORDER BY r.id DESC) FROM (SELECT release_id,"
			      " count(*) FILTER (WHERE state = 'pending') AS pending,"
			      " count(*) FILTER (WHERE state = 'accepted') AS accepted,"
			      " count(*) FILTER (WHERE state = 'refused') AS refused,"
			      " count(*) FILTER (WHERE state = 'cancelled') AS cancelled FROM d GROUP BY release_id) x"
			      " JOIN update_releases r ON r.id = x.release_id), '[]'::json))",
			      0, nullptr, nullptr));
done:
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
}
