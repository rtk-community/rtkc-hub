/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Comptes des rovers gérés depuis le back-office (décision du propriétaire du 15/12/2026), PROPRES
 * AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404).
 *
 *   GET    /api/v1/rover-accounts        équipe : comptes (sans empreinte), bases réservées,
 *                                        réglage « tout réservé », `near_respects_rights` (NEAR
 *                                        suit la liste de chaque compte), totaux ; ?q=… (morceau de
 *                                        l'identifiant), ?state=active|suspended|expired,
 *                                        ?limit=1..100&offset=… et nombre filtré « matched »
 *   POST   /api/v1/rover-accounts        administrateur : {username, password?, max_sessions?,
 *                                        all_mounts?, mounts?, expires_at?} → 201 ; sans
 *                                        password, un mot de passe est tiré et rendu UNE fois
 *   GET    /api/v1/rover-accounts/{id}   équipe : le compte et son journal des changements
 *   PATCH  /api/v1/rover-accounts/{id}   administrateur : password?, generate_password?,
 *                                        max_sessions?, all_mounts?, mounts?, expires_at?
 *                                        (null : sans fin), suspended?
 *   DELETE /api/v1/rover-accounts/{id}   administrateur
 *   PUT    /api/v1/rover-access          administrateur : {reserve_all?, reserved?: [points]}
 *
 * Par défaut, accès ouvert comme sur Centipède (aucune base réservée, « tout réservé » éteint) :
 * les comptes ne servent qu'aux bases réservées. Chaque changement est écrit dans la même
 * transaction que son entrée au journal de modération (cible « rover_account:<id> » ou
 * « rover_access », jamais de mot de passe ni d'empreinte), puis les fichiers du caster sont
 * régénérés et le caster rechargé à chaud (castercfg.c) : un compte suspendu, expiré, supprimé ou
 * privé d'un droit perd aussitôt ses sessions ouvertes (contrat du caster, acces.md § 2.3).
 * Réponse : `caster_reloaded`, et `caster_error` si le caster n'a pas pu être rechargé (le
 * rechargement reste dû, refait à la minute par mh-poller).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "castercfg.h"
#include "chrono.h"
#include "comptes.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "query.h"
#include "quotas.h"
#include "routes_publiques.h"
#include "routes.h"
#include "routes_near.h"
#include "rovers_comptes.h"
#include "rovers_comptes_db.h"

#include "mh_common.h"

/* Vue d'un compte (jamais l'empreinte) et son état calculé. */
#define RC_VUE                                                                                              \
	"SELECT id, username, max_sessions, all_mounts, mounts, expires_at, suspended,\n"                   \
	"       CASE WHEN suspended THEN 'suspended'\n"                                                       \
	"            WHEN expires_at IS NOT NULL AND expires_at <= now() THEN 'expired'\n"                    \
	"            ELSE 'active' END AS state, created_at, updated_at\n"                                    \
	"  FROM rover_accounts"

/* Compte vérifié ; rend la connexion (à relâcher par l'appelant) et l'acteur, ou nul. */
static mh_db *entree(mh_ctx *c, bool admin, int64_t *acteur)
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
	*acteur = u.id;
	mh_user_free(&u);
	if (!ok) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* Fichiers du caster régénérés et caster rechargé : ajoute caster_reloaded (et caster_error). */
static void recharger(mh_ctx *c, mh_db *db, json_t *doc)
{
	char err[512] = "";
	int r = mh_caster_sync(db, &c->app->cfg, err, sizeof err);
	bool fait = mh_caster_repris(r, "rover_auth");
	if (fait && !mh_caster_rover_auth_ok()) {
		fait = false;
		snprintf(err, sizeof err, "rover.auth non régénéré (journal du hub)");
	}
	json_object_set_new(doc, "caster_reloaded", json_boolean(fait));
	if (!fait) {
		mh_warn("comptes des rovers : caster non rechargé : %s", err);
		json_object_set_new(doc, "caster_error", json_string(err[0] ? err : "erreur"));
	}
}

/* Liste de points de montage d'une requête : chacun valide, 500 au plus ; tableau PostgreSQL. */
static int droits(mh_ctx *c, const mh_field *f, mh_buf *arr)
{
	if (f->nsv > MH_RC_DROITS_MAX) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "500 points de montage au plus", 0);
		return -1;
	}
	for (size_t i = 0; i < f->nsv; i++)
		if (!mh_valid_mountpoint(f->sv[i], f->svl[i])) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "point de montage illisible (lettres, chiffres, « _ . - », 1 à 100)", 0);
			return -1;
		}
	mh_pg_text_array(f->sv, f->svl, f->nsv, arr);
	return mh_buf_failed(arr) ? -1 : 0;
}

/* Date de fin : dans le futur (une fin passée se fait par la suspension). */
static int date_fin(mh_ctx *c, const mh_field *f, char out[32])
{
	if ((time_t)f->i <= time(nullptr)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "date de fin déjà passée (suspendre le compte à la place)", 0);
		return -1;
	}
	snprintf(out, 32, "%lld", (long long)f->i);
	return 0;
}

static int sessions(mh_ctx *c, const mh_field *f, char out[16])
{
	if (f->i != -1 && (f->i < 1 || f->i > MH_RC_SESSIONS_MAX)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "sessions simultanées : -1 (sans limite) ou 1 à 1000", 0);
		return -1;
	}
	snprintf(out, 16, "%d", (int)f->i);
	return 0;
}

/* Erreur SQL d'une écriture : contrainte de droits (23514) ou doublon (23505) en clair. */
static void erreur_ecriture(mh_ctx *c, const PGresult *r)
{
	const char *st = mh_db_state(r);
	if (!strcmp(st, "23505"))
		mh_api_error(c, MH_E_CONFLICT, nullptr, "identifiant déjà pris", 0);
	else if (!strcmp(st, "23514"))
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "au moins un droit : toutes les bases, ou une liste", 0);
	else
		mh_db_error(c, r);
}

/* Écrit le journal (dans la transaction en cours) : 0 ou -1. */
static int journal(mh_db *db, int64_t acteur, const char *action, const char *cible, json_t *details)
{
	char a[32];
	mh_i64s(acteur, a);
	char *d = json_dumps(details, JSON_COMPACT | JSON_SORT_KEYS);
	const char *v[4] = {a, action, cible, d ? d : "{}"};
	PGresult *r = mh_q(db, "INSERT INTO moderation_log (actor, action, target, details) VALUES ($1, $2, $3, $4::jsonb)", 4,
			   v, nullptr);
	int rc = mh_db_ok(r) ? 0 : -1;
	PQclear(r);
	free(d);
	return rc;
}

/* {"account": vue du compte id} lu dans la base, ou nul. */
static json_t *compte(mh_db *db, const char *id)
{
	const char *v[1] = {id};
	PGresult *r = mh_q(db, "SELECT row_to_json(a)::text FROM (" RC_VUE " WHERE id = $1::bigint) a", 1, v, nullptr);
	json_t *j = mh_db_ok(r) && PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	return j;
}

/* GET /api/v1/rover-accounts */
void mh_h_c_seul_rover_accounts_list(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	enum { Q, ETAT, LIMITE, DEBUT, NQ };
	mh_qfield q[NQ] = {[Q] = {.name = "q", .type = MH_Q_STR}, [ETAT] = {.name = "state", .type = MH_Q_STR},
			  [LIMITE] = {.name = "limit", .type = MH_Q_I64}, [DEBUT] = {.name = "offset", .type = MH_Q_I64}};
	if (mh_query(c, q, NQ) != 0)
		goto out_q;
	if ((q[Q].present && mh_nul_500(c, q[Q].s, q[Q].len)) || (q[ETAT].present && mh_nul_500(c, q[ETAT].s, q[ETAT].len)))
		goto out_q;
	if (q[ETAT].present && strcmp(q[ETAT].s, "active") && strcmp(q[ETAT].s, "suspended") && strcmp(q[ETAT].s, "expired")) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "état : active, suspended ou expired", 0);
		goto out_q;
	}
	int tout = mh_rc_reserve_tout(db);
	if (tout < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out_q;
	}
	/* Sans pagination explicite, conserver la liste complète pour les clients existants. */
	char lim[32], off[32];
	int64_t l = q[LIMITE].present ? q[LIMITE].i : 50, o = q[DEBUT].present ? q[DEBUT].i : 0;
	mh_i64s(l < 1 ? 1 : l > 100 ? 100 : l, lim);
	mh_i64s(o < 0 ? 0 : o, off);
	/* NEAR suit-il la liste de chaque compte (caster.yaml en service) ? Illisible : null.
	 * near_only : NEAR dans la liste, mais aucune base locale ; réseau tout réservé, il ne reçoit rien. */
	int suit = mh_near_suit_droits(&c->app->cfg);
	const char *v[] = {q[Q].present ? q[Q].s : nullptr, q[ETAT].present ? q[ETAT].s : nullptr,
			   tout ? "true" : "false", q[LIMITE].present || q[DEBUT].present ? lim : nullptr, off,
			   suit < 0 ? nullptr : suit ? "true" : "false"};
	mh_json_reply(c, mh_q(db,
			      "WITH t AS (" RC_VUE "),\n"
			      "     f AS (SELECT * FROM t WHERE ($1::text IS NULL OR strpos(lower(username), lower($1)) > 0)\n"
			      "                             AND ($2::text IS NULL OR state = $2)),\n"
			      "     page AS (SELECT * FROM f ORDER BY username COLLATE \"C\" LIMIT $4 OFFSET $5)\n"
			      "SELECT json_build_object(\n"
			      "  'accounts', COALESCE((SELECT json_agg(p ORDER BY p.username COLLATE \"C\") FROM page p), '[]'::json),\n"
			      "  'matched', (SELECT count(*) FROM f),\n"
			      "  'reserve_all', $3::bool,\n"
			      "  'near_respects_rights', $6::bool,\n"
			      "  'reserved', COALESCE((SELECT json_agg(mountpoint ORDER BY mountpoint COLLATE \"C\")\n"
			      "                          FROM rover_reserved_mounts), '[]'::json),\n"
			      "  'summary', (SELECT json_build_object('total', count(*),\n"
			      "                 'active', count(*) FILTER (WHERE state = 'active'),\n"
			      "                 'suspended', count(*) FILTER (WHERE state = 'suspended'),\n"
			      "                 'expired', count(*) FILTER (WHERE state = 'expired'),\n"
			      "                 'near_only', count(*) FILTER (WHERE state = 'active' AND NOT all_mounts\n"
			      "                     AND mounts && ARRAY['NEAR','NEAR4'] AND NOT EXISTS (SELECT 1 FROM bases b\n"
			      "                         WHERE b.mountpoint = ANY(t.mounts) AND b.origin = 'local' AND b.state <> 'archived')))\n"
			      "              FROM t))",
			      6, v, nullptr));
out_q:
	mh_qfields_free(q, NQ);
	mh_db_release(c->app->db, db);
}

/* GET /api/v1/rover-accounts/{id} */
void mh_h_c_seul_rover_accounts_get(mh_ctx *c)
{
	int64_t acteur, id;
	if (mh_path_id(c, "id", &id) != 0)
		return;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	char ids[32];
	mh_i64s(id, ids);
	const char *v[1] = {ids};
	PGresult *r = mh_q(db,
			   "SELECT json_build_object('account', row_to_json(a),\n"
			   "  'log', COALESCE((SELECT json_agg(json_build_object('at', m.at, 'action', m.action,\n"
			   "                     'actor', u.username, 'details', m.details) ORDER BY m.at DESC, m.id DESC)\n"
			   "                     FROM (SELECT * FROM moderation_log WHERE target = 'rover_account:' || $1\n"
			   "                            ORDER BY at DESC, id DESC LIMIT 100) m\n"
			   "                     LEFT JOIN users u ON u.id = m.actor), '[]'::json))\n"
			   "  FROM (" RC_VUE " WHERE id = $1::bigint) a",
			   1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		mh_json_reply(c, r);
	}
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/rover-accounts */
void mh_h_c_seul_rover_accounts_create(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	enum { NOM, MDP, SESS, TOUS, DROITS, FIN, NF };
	mh_field f[NF] = {[NOM] = {.name = "username", .type = MH_T_STR},
			  [MDP] = {.name = "password", .type = MH_T_OPT_STR},
			  [SESS] = {.name = "max_sessions", .type = MH_T_OPT_I64},
			  [TOUS] = {.name = "all_mounts", .type = MH_T_OPT_BOOL},
			  [DROITS] = {.name = "mounts", .type = MH_T_OPT_STRVEC},
			  [FIN] = {.name = "expires_at", .type = MH_T_OPT_UTC}};
	char genere[MH_RC_MDP_GENERE + 1] = "", emp[MH_RC_EMPREINTE_MAX] = "", ses[16] = "1", fin[32];
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_body_deny(c, "RoverAccountCreate", f, NF) != 0)
		goto out;
	if (!mh_rc_nom_ok(f[NOM].s, f[NOM].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "identifiant : lettres, chiffres et « . _ @ + - », 1 à 64", 0);
		goto fields;
	}
	if (f[NOM].len == strlen(MH_RC_SERVICE) && !memcmp(f[NOM].s, MH_RC_SERVICE, f[NOM].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "identifiant réservé aux services internes du hub", 0);
		goto fields;
	}
	if (f[MDP].present && !mh_rc_mdp_ok(f[MDP].s, f[MDP].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mot de passe : 8 à 128 caractères, sans caractère de contrôle", 0);
		goto fields;
	}
	if ((f[SESS].present && sessions(c, &f[SESS], ses) != 0) || (f[FIN].present && date_fin(c, &f[FIN], fin) != 0))
		goto fields;
	if (f[DROITS].present ? droits(c, &f[DROITS], &arr) != 0 : (mh_buf_puts(&arr, "{}"), false))
		goto fields;
	if (!f[MDP].present && mh_rc_generer(genere) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto fields;
	}
	const char *clair = f[MDP].present ? f[MDP].s : genere;
	if (mh_rc_empreinte(clair, f[MDP].present ? f[MDP].len : strlen(genere), emp) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "empreinte impossible", 0);
		goto fields;
	}
	const char *v[6] = {f[NOM].s, emp, ses, f[TOUS].present && f[TOUS].b ? "true" : "false", arr.data,
			    f[FIN].present ? fin : nullptr};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	PGresult *r = mh_q(db,
			   "INSERT INTO rover_accounts (username, password_hash, max_sessions, all_mounts, mounts, expires_at)\n"
			   "VALUES ($1, $2, $3::int, $4::bool,\n"
			   "        ARRAY(SELECT DISTINCT m COLLATE \"C\" FROM unnest($5::text[]) m ORDER BY 1),\n"
			   "        to_timestamp($6::bigint)) RETURNING id",
			   6, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_rollback(db);
		erreur_ecriture(c, r);
		PQclear(r);
		goto fields;
	}
	char id[32];
	snprintf(id, sizeof id, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	char cible[64];
	snprintf(cible, sizeof cible, "rover_account:%s", id);
	json_t *det = json_pack("{s:s, s:b}", "username", f[NOM].s, "generated_password", !f[MDP].present);
	int jr = journal(db, acteur, "rover_account_create", cible, det);
	json_decref(det);
	if (jr != 0 || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	mh_info("comptes des rovers : compte %s créé", id);
	json_t *doc = json_object();
	json_t *a = compte(db, id);
	json_object_set_new(doc, "account", a ? a : json_null());
	if (!f[MDP].present)
		json_object_set_new(doc, "password", json_string(genere));
	recharger(c, db, doc);
	mh_no_store(c);
	mh_resp_json(c, 201, doc);
fields:
	mh_fields_free(f, NF);
out:
	mh_wipe(genere, sizeof genere);
	mh_wipe(emp, sizeof emp);
	mh_buf_free(&arr);
	mh_db_release(c->app->db, db);
}

/* PATCH /api/v1/rover-accounts/{id} */
void mh_h_c_seul_rover_accounts_update(mh_ctx *c)
{
	int64_t acteur, idn;
	if (mh_path_id(c, "id", &idn) != 0)
		return;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	enum { MDP, GEN, SESS, TOUS, DROITS, FIN, SUSP, NF };
	mh_field f[NF] = {[MDP] = {.name = "password", .type = MH_T_OPT_STR},
			  [GEN] = {.name = "generate_password", .type = MH_T_OPT_BOOL},
			  [SESS] = {.name = "max_sessions", .type = MH_T_OPT_I64},
			  [TOUS] = {.name = "all_mounts", .type = MH_T_OPT_BOOL},
			  [DROITS] = {.name = "mounts", .type = MH_T_OPT_STRVEC},
			  [FIN] = {.name = "expires_at", .type = MH_T_OPT_UTC},
			  [SUSP] = {.name = "suspended", .type = MH_T_OPT_BOOL}};
	char genere[MH_RC_MDP_GENERE + 1] = "", emp[MH_RC_EMPREINTE_MAX] = "", ses[16], fin[32], id[32];
	mh_i64s(idn, id);
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_body_deny(c, "RoverAccountUpdate", f, NF) != 0)
		goto out;
	bool gen = f[GEN].present && f[GEN].b;
	if (gen && f[MDP].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "password ou generate_password, pas les deux", 0);
		goto fields;
	}
	if (f[MDP].present && !mh_rc_mdp_ok(f[MDP].s, f[MDP].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mot de passe : 8 à 128 caractères, sans caractère de contrôle", 0);
		goto fields;
	}
	if ((f[SESS].present && sessions(c, &f[SESS], ses) != 0) || (f[FIN].present && date_fin(c, &f[FIN], fin) != 0) ||
	    (f[DROITS].present && droits(c, &f[DROITS], &arr) != 0))
		goto fields;
	if (gen && mh_rc_generer(genere) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto fields;
	}
	if ((f[MDP].present || gen) &&
	    mh_rc_empreinte(gen ? genere : f[MDP].s, gen ? strlen(genere) : f[MDP].len, emp) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "empreinte impossible", 0);
		goto fields;
	}
	/* Champs changés, pour le journal (noms seulement ; jamais le mot de passe). */
	json_t *champs = json_array();
	static const char *const NOMS[NF] = {"password", "password", "max_sessions", "all_mounts", "mounts", "expires_at", "suspended"};
	for (int k = 0; k < NF; k++)
		if ((f[k].present || (k == FIN && f[k].null)) && !(k == GEN && !gen) && !(k == GEN && f[MDP].present))
			json_array_append_new(champs, json_string(NOMS[k]));
	const char *v[10] = {id,
			     emp[0] ? emp : nullptr,
			     f[SESS].present ? ses : nullptr,
			     f[TOUS].present ? (f[TOUS].b ? "true" : "false") : nullptr,
			     f[DROITS].present ? "true" : "false",
			     f[DROITS].present ? arr.data : "{}",
			     f[FIN].present ? "set" : f[FIN].null ? "clear" : nullptr,
			     f[FIN].present ? fin : nullptr,
			     f[SUSP].present ? (f[SUSP].b ? "true" : "false") : nullptr,
			     nullptr};
	if (mh_db_begin(db) != 0) {
		json_decref(champs);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	PGresult *r = mh_q(db,
			   "UPDATE rover_accounts SET\n"
			   "  password_hash = COALESCE($2, password_hash),\n"
			   "  max_sessions = COALESCE($3::int, max_sessions),\n"
			   "  all_mounts = COALESCE($4::bool, all_mounts),\n"
			   "  mounts = CASE WHEN $5::bool\n"
			   "                THEN ARRAY(SELECT DISTINCT m COLLATE \"C\" FROM unnest($6::text[]) m ORDER BY 1)\n"
			   "                ELSE mounts END,\n"
			   "  expires_at = CASE $7::text WHEN 'set' THEN to_timestamp($8::bigint) WHEN 'clear' THEN NULL\n"
			   "                             ELSE expires_at END,\n"
			   "  suspended = COALESCE($9::bool, suspended),\n"
			   "  updated_at = now()\n"
			   "WHERE id = $1::bigint RETURNING username",
			   9, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		mh_db_rollback(db);
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			erreur_ecriture(c, r);
		PQclear(r);
		json_decref(champs);
		goto fields;
	}
	PQclear(r);
	char cible[64];
	snprintf(cible, sizeof cible, "rover_account:%s", id);
	const char *action = f[SUSP].present && json_array_size(champs) == 1
				     ? (f[SUSP].b ? "rover_account_suspend" : "rover_account_resume")
				     : "rover_account_update";
	json_t *det = json_pack("{s:o}", "fields", champs);
	if (det && f[SUSP].present)
		json_object_set_new(det, "suspended", json_boolean(f[SUSP].b));
	int jr = journal(db, acteur, action, cible, det);
	json_decref(det);
	if (jr != 0 || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	mh_info("comptes des rovers : compte %s modifié (%s)", id, action);
	json_t *doc = json_object();
	json_t *a = compte(db, id);
	json_object_set_new(doc, "account", a ? a : json_null());
	if (gen)
		json_object_set_new(doc, "password", json_string(genere));
	recharger(c, db, doc);
	mh_no_store(c);
	mh_resp_json(c, 200, doc);
fields:
	mh_fields_free(f, NF);
out:
	mh_wipe(genere, sizeof genere);
	mh_wipe(emp, sizeof emp);
	mh_buf_free(&arr);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/rover-accounts/{id} */
void mh_h_c_seul_rover_accounts_delete(mh_ctx *c)
{
	int64_t acteur, idn;
	if (mh_path_id(c, "id", &idn) != 0)
		return;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	char id[32], cible[64];
	mh_i64s(idn, id);
	snprintf(cible, sizeof cible, "rover_account:%s", id);
	const char *v[1] = {id};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	PGresult *r = mh_q(db, "DELETE FROM rover_accounts WHERE id = $1::bigint RETURNING username", 1, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) == 0) {
		mh_db_rollback(db);
		if (mh_db_ok(r))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	json_t *det = json_pack("{s:s}", "username", PQgetvalue(r, 0, 0));
	PQclear(r);
	int jr = journal(db, acteur, "rover_account_delete", cible, det);
	json_decref(det);
	if (jr != 0 || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("comptes des rovers : compte %s supprimé", id);
	json_t *doc = json_pack("{s:b}", "deleted", true);
	recharger(c, db, doc);
	mh_resp_json(c, 200, doc);
out:
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-access */
void mh_h_c_seul_rover_access_put(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	enum { TOUT, RES, NF };
	mh_field f[NF] = {[TOUT] = {.name = "reserve_all", .type = MH_T_OPT_BOOL},
			  [RES] = {.name = "reserved", .type = MH_T_OPT_STRVEC}};
	mh_buf arr;
	mh_buf_init(&arr, 0);
	if (mh_body_deny(c, "RoverAccess", f, NF) != 0)
		goto out;
	if (f[RES].present && droits(c, &f[RES], &arr) != 0)
		goto fields;
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	bool ok = true;
	PGresult *r;
	if (f[TOUT].present) {
		const char *v[2] = {MH_RC_REGLAGE, f[TOUT].b ? "true" : "false"};
		r = mh_q(db,
			 "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('reserve_all', $2::bool), now())\n"
			 "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			 2, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (ok && f[RES].present) {
		const char *v[1] = {arr.data};
		r = mh_q(db,
			 "WITH n AS (SELECT DISTINCT m FROM unnest($1::text[]) m),\n"
			 "     d AS (DELETE FROM rover_reserved_mounts WHERE mountpoint NOT IN (SELECT m FROM n))\n"
			 "INSERT INTO rover_reserved_mounts (mountpoint) SELECT m FROM n ON CONFLICT DO NOTHING",
			 1, v, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	json_t *det = json_object();
	if (f[TOUT].present)
		json_object_set_new(det, "reserve_all", json_boolean(f[TOUT].b));
	if (f[RES].present) {
		json_t *l = json_array();
		for (size_t i = 0; i < f[RES].nsv; i++)
			json_array_append_new(l, json_stringn(f[RES].sv[i], f[RES].svl[i]));
		json_object_set_new(det, "reserved", l);
	}
	if (ok && (f[TOUT].present || f[RES].present))
		ok = journal(db, acteur, "rover_access", "rover_access", det) == 0;
	json_decref(det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	int tout = mh_rc_reserve_tout(db);
	r = mh_q(db,
		 "SELECT COALESCE(json_agg(mountpoint ORDER BY mountpoint COLLATE \"C\"), '[]'::json)::text FROM rover_reserved_mounts",
		 0, nullptr, nullptr);
	json_t *doc = json_object();
	json_object_set_new(doc, "reserve_all", json_boolean(tout == 1));
	json_object_set_new(doc, "reserved",
			    mh_db_ok(r) && PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : json_array());
	PQclear(r);
	mh_info("comptes des rovers : accès réglé (tout réservé : %s)", tout == 1 ? "oui" : "non");
	recharger(c, db, doc);
	mh_resp_json(c, 200, doc);
fields:
	mh_fields_free(f, NF);
out:
	mh_buf_free(&arr);
	mh_db_release(c->app->db, db);
}

/* ---- Journal des connexions par compte (U2, propre au hub C) ----
 *   GET /api/v1/rover-accounts/{id}/connections  équipe : connexions du compte (base, début, dernière
 *                                                 vue, durée, octets envoyés, ouverte ou non)
 *   GET /api/v1/rover-access/journal              équipe : durée du journal
 *   PUT /api/v1/rover-access/journal              administrateur : {extended, days?} ; extended faux
 *                                                 efface aussitôt ce qui dépasse 7 jours
 * Ni adresse IP ni position : la table n'en a pas (migration 0151). */

#define RC_JOURNAL_VUE                                                                                       \
	"SELECT json_build_object('default_days', 7, 'max_days', 365,\n"                                      \
	"  'extended', COALESCE((SELECT jsonb_typeof(value->'extended') = 'boolean' AND (value->>'extended')::bool\n" \
	"                          FROM settings WHERE key = 'rovers:comptes:journal'), false),\n"            \
	"  'days', " MH_RC_SQL_JOURNAL_JOURS ",\n"                                                            \
	"  'rows', (SELECT count(*) FROM rover_account_connections))::text"

/* GET /api/v1/rover-accounts/{id}/connections */
void mh_h_c_seul_rover_accounts_connections(mh_ctx *c)
{
	int64_t acteur, idn;
	if (mh_path_id(c, "id", &idn) != 0)
		return;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	char id[32];
	mh_i64s(idn, id);
	const char *v[1] = {id};
	PGresult *r = mh_q(db,
			   "SELECT json_build_object('account_id', a.id, 'username', a.username,\n"
			   "  'retention_days', " MH_RC_SQL_JOURNAL_JOURS ",\n"
			   "  'connections', COALESCE((SELECT json_agg(json_build_object(\n"
			   "      'mountpoint', j.mountpoint, 'started_at', j.started_at, 'last_seen_at', j.last_seen_at,\n"
			   "      'duration_s', GREATEST(0, floor(extract(epoch FROM j.last_seen_at - j.started_at)))::bigint,\n"
			   "      'sent_bytes', j.sent_bytes,\n"
			   "      'open', s.id IS NOT NULL AND s.ended_at IS NULL) ORDER BY j.started_at DESC, j.session_id DESC)\n"
			   "    FROM (SELECT * FROM rover_account_connections WHERE account_id = a.id\n"
			   "           ORDER BY started_at DESC, session_id DESC LIMIT 500) j\n"
			   "    LEFT JOIN sessions s ON s.id = j.session_id), '[]'::json))\n"
			   "  FROM rover_accounts a WHERE a.id = $1::bigint",
			   1, v, nullptr);
	if (mh_db_ok(r) && PQntuples(r) == 0) {
		PQclear(r);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else {
		mh_json_reply(c, r);
	}
	mh_db_release(c->app->db, db);
}

static void journal_vue(mh_ctx *c, mh_db *db, json_t *plus)
{
	PGresult *r = mh_q(db, RC_JOURNAL_VUE, 0, nullptr, nullptr);
	json_t *doc = mh_db_ok(r) && PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	if (!doc) {
		json_decref(plus);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	if (plus)
		json_object_update(doc, plus);
	json_decref(plus);
	mh_resp_json(c, 200, doc);
}

/* GET /api/v1/rover-access/journal */
void mh_h_c_seul_rover_journal_get(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	journal_vue(c, db, nullptr);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-access/journal */
void mh_h_c_seul_rover_journal_put(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	enum { ETENDU, JOURS, NF };
	mh_field f[NF] = {[ETENDU] = {.name = "extended", .type = MH_T_BOOL},
			  [JOURS] = {.name = "days", .type = MH_T_OPT_I64}};
	if (mh_body_deny(c, "RoverJournal", f, NF) != 0)
		goto out;
	int jours = mh_rc_journal_jours(f[ETENDU].b, f[JOURS].present ? f[JOURS].i : 0);
	if (f[ETENDU].b && jours < 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée allongée : 8 à 365 jours", 0);
		goto fields;
	}
	if (!f[ETENDU].b && f[JOURS].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée seulement avec extended: true (sinon 7 jours)", 0);
		goto fields;
	}
	char sj[16], err[256];
	snprintf(sj, sizeof sj, "%d", f[ETENDU].b ? jours : 7);
	const char *v[3] = {MH_RC_REGLAGE_JOURNAL, f[ETENDU].b ? "true" : "false", sj};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at)\n"
			   "VALUES ($1, CASE WHEN $2::bool THEN jsonb_build_object('extended', true, 'days', $3::int)\n"
			   "                 ELSE jsonb_build_object('extended', false) END, now())\n"
			   "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Éteindre efface aussitôt ce qui dépasse la durée courte (et allonger ne recrée rien). */
	/* Totaux par jour (s'ils sont allumés) tirés du journal avant que la purge le raccourcisse. */
	ok = ok && mh_rc_usage_cumuler(db, err, sizeof err) >= 0;
	long effaces = ok ? mh_rc_journal_purger(db, err, sizeof err) : -1;
	json_t *det = json_pack("{s:b, s:i, s:I}", "extended", f[ETENDU].b, "days", f[ETENDU].b ? jours : 7,
				"erased", (json_int_t)(effaces > 0 ? effaces : 0));
	ok = ok && effaces >= 0 && journal(db, acteur, "rover_journal_settings", "rover_access", det) == 0;
	if (!ok || mh_db_commit(db) != 0) {
		json_decref(det);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	mh_info("comptes des rovers : journal des connexions %s (%s jours, %ld lignes effacées)",
		f[ETENDU].b ? "allongé" : "court", sj, effaces);
	json_t *plus = json_pack("{s:I}", "erased", (json_int_t)(effaces > 0 ? effaces : 0));
	json_decref(det);
	journal_vue(c, db, plus);
fields:
	mh_fields_free(f, NF);
out:
	mh_db_release(c->app->db, db);
}

/* ---- Usage par compte (U3, propre au hub C) ----
 *   GET /api/v1/rover-access/usage.csv?days=N   équipe : par jour (UTC, début de la session), compte
 *                                               et base : sessions, durée connectée (s), octets envoyés.
 * Tiré du journal des connexions (U2) pour les jours qu'il contient en entier ; au-delà, des totaux
 * par jour s'ils sont gardés (réglage éteint par défaut, voir plus bas), sinon rien. days : 1 à 730,
 * 7 par défaut. Champs de texte entre guillemets ; un texte qui commence par = + - @ (formule de
 * tableur) est précédé d'une apostrophe. */

static void csv_texte(mh_buf *b, const char *s)
{
	mh_buf_putc(b, '"');
	if (*s == '=' || *s == '+' || *s == '-' || *s == '@')
		mh_buf_putc(b, '\'');
	for (; *s; s++) {
		if (*s == '"')
			mh_buf_putc(b, '"');
		mh_buf_putc(b, *s == '\r' || *s == '\n' ? ' ' : *s);
	}
	mh_buf_putc(b, '"');
}

/* Administration des comptes par lot. Les lignes sont validées avant tout tirage
 * de mot de passe. La contrainte UNIQUE tranche encore si le catalogue a changé
 * depuis l'aperçu. La réponse de confirmation est la seule remise des accès. */
enum { MAX_IMPORT_ROVERS = 500 };

struct import_rover {
	char *nom, *sessions, *montages, *suspendu;
	bool tous;
	char fin[32], empreinte[MH_RC_EMPREINTE_MAX], secret[MH_RC_MDP_GENERE + 1];
};

/* Aucun des cinq champs n'admet de virgule ou de guillemet dans sa valeur.
 * Accepter les guillemets extérieurs des tableurs et de notre export. */
static const char *analyser_csv(struct import_rover *ligne, char *s, size_t taille)
{
	if (strlen(s) != taille || strpbrk(s, "\r\n"))
		return "columns";
	char *champs[5];
	for (int k = 0; k < 5; k++) {
		char *sep = strchr(s, ',');
		if ((k < 4) != (sep != nullptr))
			return "columns";
		if (sep)
			*sep = 0;
		size_t n = strlen(s);
		if (n >= 2 && *s == '"' && s[n - 1] == '"') {
			s[n - 1] = 0;
			s++;
		}
		if (strchr(s, '"'))
			return "columns";
		if (*s == '\'' && s[1] && strchr("=+-@", s[1]))
			s++; /* apostrophe de protection des tableurs */
		champs[k] = s;
		if (sep)
			s = sep + 1;
	}
	ligne->nom = champs[0];
	if (!mh_rc_nom_ok(ligne->nom, strlen(ligne->nom)) || !strcmp(ligne->nom, MH_RC_SERVICE))
		return "username";
	ligne->sessions = champs[1];
	if (strcmp(champs[1], "-1") && (!*champs[1] || strlen(champs[1]) > 4 ||
	    strspn(champs[1], "0123456789") != strlen(champs[1]) ||
	    strtol(champs[1], nullptr, 10) < 1 || strtol(champs[1], nullptr, 10) > MH_RC_SESSIONS_MAX))
		return "sessions";
	char *mp = champs[2];
	ligne->tous = !strcmp(mp, "*") || !strncmp(mp, "*|", 2);
	if (ligne->tous)
		mp += mp[1] ? 2 : 1;
	ligne->montages = mp;
	if (!ligne->tous || *mp || champs[2][1] == '|') {
		unsigned nb = 0;
		for (;;) {
			size_t n = strcspn(mp, "|");
			if (!mh_valid_mountpoint(mp, n) || ++nb > MH_RC_DROITS_MAX)
				return "mounts";
			if (!mp[n])
				break;
			mp += n + 1;
		}
	}
	if (*champs[3]) {
		int64_t secondes;
		int32_t nanos;
		if (mh_chrono_parse(champs[3], strlen(champs[3]), &secondes, &nanos) ||
		    secondes <= (int64_t)time(nullptr) || nanos != 0)
			return "expires";
		mh_i64s(secondes, ligne->fin);
	}
	ligne->suspendu = champs[4];
	return strcmp(champs[4], "true") && strcmp(champs[4], "false") ? "suspended" : nullptr;
}

static int sauver_import(mh_db *db, const struct import_rover *l, int64_t acteur)
{
	const char *v[] = {l->nom, l->empreinte, l->sessions, l->tous ? "true" : "false",
			   l->montages, l->fin[0] ? l->fin : nullptr, l->suspendu};
	PGresult *r = mh_q(db, "INSERT INTO rover_accounts(username,password_hash,max_sessions,all_mounts,"
			   "mounts,expires_at,suspended) VALUES ($1,$2,$3::int,$4::bool,"
			   "ARRAY(SELECT DISTINCT m COLLATE \"C\" FROM unnest(string_to_array($5,'|')) m ORDER BY 1),"
			   "to_timestamp($6::bigint),$7::bool) RETURNING id", 7, v, nullptr);
	if (!mh_db_ok(r) || PQntuples(r) != 1) {
		PQclear(r);
		return -1;
	}
	char cible[64];
	snprintf(cible, sizeof cible, "rover_account:%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	json_t *det = json_pack("{s:s,s:b,s:b}", "username", l->nom, "generated_password", true, "csv", true);
	int rc = det ? journal(db, acteur, "rover_account_create", cible, det) : -1;
	json_decref(det);
	return rc;
}

void mh_h_c_seul_rover_import(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	mh_no_store(c);
	mh_field f[2] = {{.name = "rows", .type = MH_T_STRVEC}, {.name = "apply", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "RoverImport", f, 2) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	size_t n = f[0].nsv;
	struct import_rover *lignes = nullptr;
	json_t *doc = json_pack("{s:[],s:[]}", "errors", "accounts");
	if (n < 1 || n > MAX_IMPORT_ROVERS) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "1 à 500 comptes par fichier", 0);
		goto fin;
	}
	lignes = calloc(n, sizeof *lignes);
	if (!lignes || !doc)
		goto erreur;
	json_t *erreurs = json_object_get(doc, "errors");
	/* Une seule lecture du catalogue, dans l'ordre des lignes du fichier.
	 * Le séparateur et le marqueur des lignes invalides sont interdits dans un nom. */
	const char *causes[MAX_IMPORT_ROVERS] = {};
	mh_buf noms;
	mh_buf_init(&noms, 0);
	for (size_t i = 0; i < n; i++) {
		causes[i] = analyser_csv(&lignes[i], f[0].sv[i], f[0].svl[i]);
		if (i)
			mh_buf_putc(&noms, '|');
		mh_buf_puts(&noms, causes[i] ? "?" : lignes[i].nom);
	}
	PGresult *r = nullptr;
	if (!mh_buf_failed(&noms))
		r = mh_q(db, "SELECT row_number() OVER (PARTITION BY nom ORDER BY numero)>1,"
			 "a.username IS NOT NULL FROM unnest(string_to_array($1,'|')) WITH ORDINALITY AS l(nom,numero)"
			 " LEFT JOIN rover_accounts a ON a.username=l.nom ORDER BY numero",
			 1, (const char *[]){noms.data}, nullptr);
	mh_buf_free(&noms);
	if (!r || !mh_db_ok(r) || PQntuples(r) != (int)n) {
		PQclear(r);
		goto erreur;
	}
	for (size_t i = 0; i < n; i++) {
		const char *cause = causes[i];
		if (!cause && mh_db_bool(r, (int)i, 0))
			cause = "duplicate";
		if (!cause && mh_db_bool(r, (int)i, 1))
			cause = "exists";
		if (cause && json_array_append_new(erreurs, json_pack("{s:i,s:s}", "line", (int)i + 2, "code", cause))) {
			PQclear(r);
			goto erreur;
		}
	}
	PQclear(r);
	if (!f[1].b) {
		if (json_object_set_new(doc, "valid", json_integer((json_int_t)(n - json_array_size(erreurs)))))
			goto erreur;
		mh_resp_json(c, 200, doc);
		doc = nullptr;
		goto fin;
	}
	if (json_array_size(erreurs)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "lot refusé, vérifier l’aperçu", 0);
		goto fin;
	}
	/* Préparer la remise et les empreintes hors transaction. */
	mh_db_release(c->app->db, db);
	db = nullptr;
	for (size_t i = 0; i < n; i++) {
		struct import_rover *l = &lignes[i];
		if (mh_rc_generer(l->secret) ||
		    mh_rc_empreinte(l->secret, MH_RC_MDP_GENERE, l->empreinte) ||
		    json_array_append_new(json_object_get(doc, "accounts"),
					  json_pack("{s:s,s:s}", "username", l->nom, "password", l->secret)))
			goto erreur;
	}
	db = mh_db_or_500(c);
	if (!db)
		goto fin;
	if (mh_db_begin(db))
		goto erreur;
	for (size_t i = 0; i < n; i++) {
		if (sauver_import(db, &lignes[i], acteur)) {
			mh_db_rollback(db);
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "lot annulé, relire les comptes", 0);
			goto fin;
		}
	}
	if (mh_db_commit(db))
		goto erreur;
	recharger(c, db, doc);
	mh_resp_json(c, 201, doc);
	doc = nullptr;
	goto fin;
erreur:
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
fin:
	json_decref(doc);
	if (lignes)
		mh_wipe(lignes, n * sizeof *lignes);
	free(lignes);
	mh_fields_free(f, 2);
	if (db)
		mh_db_release(c->app->db, db);
}

void mh_h_c_seul_rover_export(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	mh_no_store(c);
	PGresult *r = mh_q(db, "SELECT username,max_sessions,concat_ws('|',CASE WHEN all_mounts THEN '*' END,"
			   "nullif(array_to_string(mounts,'|'),'')),"
			   "coalesce(to_char(expires_at AT TIME ZONE 'UTC','YYYY-MM-DD\"T\"HH24:MI:SS\"Z\"'),''),"
			   "suspended::text FROM rover_accounts ORDER BY username COLLATE \"C\"", 0, nullptr, nullptr);
	mh_db_release(c->app->db, db);
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_puts(&b, "username,max_sessions,mounts,expires_at,suspended\r\n");
	if (mh_db_ok(r)) {
		for (int i = 0; i < PQntuples(r) && !mh_buf_failed(&b); i++) {
			for (int k = 0; k < 5; k++) {
				if (k)
					mh_buf_putc(&b, ',');
				csv_texte(&b, PQgetvalue(r, i, k));
			}
			mh_buf_puts(&b, "\r\n");
		}
	}
	if (!mh_db_ok(r) || mh_buf_failed(&b))
		mh_api_error(c, MH_E_INTERNAL, nullptr, "export indisponible", 0);
	else {
		mh_resp_text(c, 200, "text/csv; charset=utf-8", b.data, b.len);
		mh_resp_header(&c->resp, "content-disposition", "attachment; filename=\"comptes-rovers.csv\"");
	}
	PQclear(r);
	mh_buf_free(&b);
}

void mh_h_c_seul_rover_usage_csv(mh_ctx *c)
{
	mh_qfield q[1] = {{.name = "days", .type = MH_Q_I64}};
	if (mh_query_deny(c, q, 1) != 0) {
		mh_qfields_free(q, 1);
		return;
	}
	int64_t jours = q[0].present ? q[0].i : 7;
	mh_qfields_free(q, 1);
	if (jours < 1 || jours > MH_RC_USAGE_MAX) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "days : 1 à 730", 0);
		return;
	}
	int64_t acteur;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	char sj[32];
	mh_i64s(jours, sj);
	const char *v[1] = {sj};
	mh_buf csv;
	mh_buf_init(&csv, 0);
	PGresult *r = mh_q(db,
			   "WITH b AS (SELECT (now() AT TIME ZONE 'UTC')::date - ($1::int - 1) AS debut,\n"
			   "                  (now() AT TIME ZONE 'UTC')::date - (" MH_RC_SQL_JOURNAL_JOURS " - 1) AS complet),\n"
			   "     u AS (SELECT (j.started_at AT TIME ZONE 'UTC')::date AS jour, j.account_id,\n"
			   "                  COALESCE(j.mountpoint, '') AS base, count(*)::bigint AS n,\n"
			   "                  COALESCE(sum(GREATEST(0, floor(extract(epoch FROM j.last_seen_at - j.started_at)))), 0)::bigint AS d,\n"
			   "                  COALESCE(sum(j.sent_bytes), 0)::bigint AS o\n"
			   "             FROM rover_account_connections j, b\n"
			   "            WHERE (j.started_at AT TIME ZONE 'UTC')::date >= GREATEST(b.debut, b.complet)\n"
			   "            GROUP BY 1, 2, 3\n"
			   "           UNION ALL\n"
			   "           SELECT t.day, t.account_id, t.mountpoint, t.sessions, t.duration_s, t.sent_bytes\n"
			   "             FROM rover_account_usage_daily t, b WHERE t.day >= b.debut AND t.day < b.complet)\n"
			   "SELECT to_char(u.jour, 'YYYY-MM-DD'), a.username, u.base, u.n, u.d, u.o\n"
			   "  FROM u JOIN rover_accounts a ON a.id = u.account_id ORDER BY 1, 2, 3",
			   1, v, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	mh_buf_puts(&csv, "jour,compte,base,sessions,duree_s,octets_envoyes\n");
	for (int i = 0; i < PQntuples(r); i++) {
		mh_buf_puts(&csv, PQgetvalue(r, i, 0));
		mh_buf_putc(&csv, ',');
		csv_texte(&csv, PQgetvalue(r, i, 1));
		mh_buf_putc(&csv, ',');
		csv_texte(&csv, PQgetvalue(r, i, 2));
		mh_buf_putf(&csv, ",%s,%s,%s\n", PQgetvalue(r, i, 3), PQgetvalue(r, i, 4), PQgetvalue(r, i, 5));
	}
	PQclear(r);
	if (mh_buf_failed(&csv)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "mémoire", 0);
		goto out;
	}
	mh_resp_text(c, 200, "text/csv; charset=utf-8", csv.data, csv.len);
	mh_resp_header(&c->resp, "content-disposition", "attachment; filename=\"usage-comptes-rovers.csv\"");
out:
	mh_buf_free(&csv);
	mh_db_release(c->app->db, db);
}

/* ---- Totaux d'usage par jour (propres au hub C, décision du propriétaire du 15/12/2026) ----
 *   GET /api/v1/rover-access/usage-daily   équipe : {enabled, days, min_days, max_days, default_days,
 *                                          rows, oldest}
 *   PUT /api/v1/rover-access/usage-daily   administrateur : {enabled, days?} ; éteint par défaut
 *                                          (rien gardé), allumé de 30 à 730 jours (365 si absent) ;
 *                                          l'éteindre efface aussitôt tous les totaux.
 * Par compte, jour et base : sessions, durée, octets (migration 0152), tirés du journal par
 * mh-poller avant sa purge. Changement noté au journal de modération (« rover_usage_settings »). */

#define RC_USAGE_VUE                                                                                         \
	"SELECT json_build_object('min_days', 30, 'max_days', 730, 'default_days', 365,\n"                      \
	"  'enabled', " MH_RC_SQL_USAGE_JOURS " > 0, 'days', " MH_RC_SQL_USAGE_JOURS ",\n"                       \
	"  'rows', (SELECT count(*) FROM rover_account_usage_daily),\n"                                         \
	"  'oldest', (SELECT to_char(min(day), 'YYYY-MM-DD') FROM rover_account_usage_daily))::text"

static void usage_vue(mh_ctx *c, mh_db *db, json_t *plus)
{
	PGresult *r = mh_q(db, RC_USAGE_VUE, 0, nullptr, nullptr);
	json_t *doc = mh_db_ok(r) && PQntuples(r) == 1 ? json_loads(PQgetvalue(r, 0, 0), 0, nullptr) : nullptr;
	PQclear(r);
	if (!doc) {
		json_decref(plus);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	if (plus)
		json_object_update(doc, plus);
	json_decref(plus);
	mh_resp_json(c, 200, doc);
}

/* GET /api/v1/rover-access/usage-daily */
void mh_h_c_seul_rover_usage_daily_get(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	usage_vue(c, db, nullptr);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-access/usage-daily */
void mh_h_c_seul_rover_usage_daily_put(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	enum { ACTIF, JOURS, NF };
	mh_field f[NF] = {[ACTIF] = {.name = "enabled", .type = MH_T_BOOL},
			  [JOURS] = {.name = "days", .type = MH_T_OPT_I64}};
	if (mh_body_deny(c, "RoverUsageDaily", f, NF) != 0)
		goto out;
	if (!f[ACTIF].b && f[JOURS].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée seulement avec enabled: true (éteint : rien n'est gardé)", 0);
		goto fields;
	}
	int jours = f[JOURS].present && f[JOURS].i == 0 ? -1
								 : mh_rc_usage_jours(f[ACTIF].b, f[JOURS].present ? f[JOURS].i : 0);
	if (jours < 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "durée des totaux par jour : 30 à 730 jours", 0);
		goto fields;
	}
	char sj[16], err[256];
	snprintf(sj, sizeof sj, "%d", jours);
	const char *v[3] = {MH_RC_REGLAGE_USAGE, f[ACTIF].b ? "true" : "false", sj};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at)\n"
			   "VALUES ($1, CASE WHEN $2::bool THEN jsonb_build_object('enabled', true, 'days', $3::int)\n"
			   "                 ELSE jsonb_build_object('enabled', false) END, now())\n"
			   "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   3, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	/* Éteindre efface tout ; raccourcir efface ce qui dépasse ; allumer remplit aussitôt les jours
	 * entiers que le journal contient encore. */
	long effaces = ok ? mh_rc_usage_purger(db, err, sizeof err) : -1;
	long ecrits = effaces >= 0 ? mh_rc_usage_cumuler(db, err, sizeof err) : -1;
	json_t *det = json_pack("{s:b, s:i, s:I}", "enabled", f[ACTIF].b, "days", jours, "erased",
				(json_int_t)(effaces > 0 ? effaces : 0));
	ok = ok && effaces >= 0 && ecrits >= 0 && journal(db, acteur, "rover_usage_settings", "rover_access", det) == 0;
	if (!ok || mh_db_commit(db) != 0) {
		json_decref(det);
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	mh_info("comptes des rovers : totaux d'usage par jour %s (%s jours, %ld lignes effacées)",
		f[ACTIF].b ? "gardés" : "éteints", sj, effaces);
	json_t *plus = json_pack("{s:I}", "erased", (json_int_t)(effaces > 0 ? effaces : 0));
	json_decref(det);
	usage_vue(c, db, plus);
fields:
	mh_fields_free(f, NF);
out:
	mh_db_release(c->app->db, db);
}

/* ---- Espace libre-service du rover (U1, propre au hub C) ----
 * Éteint par défaut (réglage « rovers:comptes:libre_service », {"enabled": true} pour l'allumer,
 * administrateur seulement) ; éteint, les routes publiques répondent 404.
 *   GET  /api/v1/rover-access/self-service   équipe : état du réglage
 *   PUT  /api/v1/rover-access/self-service   administrateur : {enabled}
 *   POST /api/v1/rover-self/account          public : {username, password} → son compte (bases,
 *                                            sessions, fin, état) et ses connexions du journal
 *   POST /api/v1/rover-self/password         public : {username, password, new_password}
 * Identifiants dans le corps, jamais dans l'adresse. Essais limités : 10 par minute par adresse,
 * verrou progressif par adresse et par identifiant (compteurs du hub, en mémoire seulement) ;
 * identifiant inconnu ou mot de passe faux : même réponse 401 et même coût (empreinte leurre).
 * Rien n'est gardé de l'adresse du rover ; un changement de mot de passe est noté au journal de
 * modération sans acteur (compte seulement). */

#define MH_RC_REGLAGE_LIBRE "rovers:comptes:libre_service"
#define RC_LIBRE_SQL                                                                                        \
	"COALESCE((SELECT jsonb_typeof(value->'enabled') = 'boolean' AND (value->>'enabled')::bool\n"       \
	"          FROM settings WHERE key = '" MH_RC_REGLAGE_LIBRE "'), false)"

/* Empreinte d'un mot de passe que personne ne connaît, même coût qu'une vraie (20 000 tours). */
static const char RC_LEURRE[] = "$6$rounds=20000$LeurreSelFixe16c$On3TvOsnYlGeRIyEsIsCu/niCrlSudGwWQM.y8TrVlOF."
				"p2aHpXQ7JP8TcDgONhjw0GDoxR/fejYIQdPcKTjL1";

static void libre_vue(mh_ctx *c, mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT json_build_object('enabled', " RC_LIBRE_SQL ")::text", 0, nullptr, nullptr);
	mh_json_reply(c, r);
}

/* GET /api/v1/rover-access/self-service */
void mh_h_c_seul_rover_self_service_get(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, false, &acteur);
	if (!db)
		return;
	libre_vue(c, db);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/rover-access/self-service */
void mh_h_c_seul_rover_self_service_put(mh_ctx *c)
{
	int64_t acteur;
	mh_db *db = entree(c, true, &acteur);
	if (!db)
		return;
	mh_field f[1] = {{.name = "enabled", .type = MH_T_BOOL}};
	if (mh_body_deny(c, "RoverSelfService", f, 1) != 0)
		goto out;
	const char *v[2] = {MH_RC_REGLAGE_LIBRE, f[0].b ? "true" : "false"};
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('enabled', $2::bool), now())\n"
			   "ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	json_t *det = json_pack("{s:b}", "enabled", f[0].b);
	ok = ok && journal(db, acteur, "rover_self_service_settings", "rover_access", det) == 0;
	json_decref(det);
	if (!ok || mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto fields;
	}
	mh_info("comptes des rovers : espace libre-service %s", f[0].b ? "allumé" : "éteint");
	mh_publiques_oublier(); /* /rover dit si l'espace est ouvert : page recalculée à la visite suivante */
	libre_vue(c, db);
fields:
	mh_fields_free(f, 1);
out:
	mh_db_release(c->app->db, db);
}

/* Contrôles communs aux routes publiques : réglage allumé, limites d'essais, identifiants.
 * Rend la connexion (à relâcher) et l'identifiant du compte dans id, ou nul et la réponse écrite. */
static mh_db *rover_soi(mh_ctx *c, const mh_field *nom, const mh_field *mdp, char id[32])
{
	char ip[64], kip[96], kcompte[96], lk[96];
	mh_client_ip_text(c, ip);
	snprintf(kip, sizeof kip, "rover-soi-ip:%s", ip);
	snprintf(lk, sizeof lk, "rover-soi:%s", ip);
	/* L'identifiant n'entre dans la clé que s'il est bien formé (64 caractères au plus). */
	bool forme = mh_rc_nom_ok(nom->s, nom->len) && mdp->len <= MH_RC_MDP_MAX && !memchr(mdp->s, 0, mdp->len);
	snprintf(kcompte, sizeof kcompte, "rover-soi-compte:%.*s", forme ? (int)nom->len : 0, forme ? nom->s : "");
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	PGresult *r = mh_q(db, "SELECT " RC_LIBRE_SQL, 0, nullptr, nullptr);
	bool allume = mh_db_ok(r) && PQntuples(r) == 1 && PQgetvalue(r, 0, 0)[0] == 't';
	bool lu = mh_db_ok(r);
	PQclear(r);
	if (!lu || !allume) {
		mh_api_error(c, lu ? MH_E_NOT_FOUND : MH_E_INTERNAL, nullptr, nullptr, 0);
		goto non;
	}
	double now = mh_now_s();
	uint64_t wait = mh_limiter_check(mh_limiter(), lk, 10.0, now);
	if (!wait)
		wait = mh_lockout_locked(mh_logins(), kip, now);
	if (!wait && forme)
		wait = mh_lockout_locked(mh_logins(), kcompte, now);
	if (wait) {
		mh_api_error(c, MH_E_TOO_MANY, nullptr, nullptr, (long)wait);
		goto non;
	}
	const char *empreinte = RC_LEURRE;
	r = nullptr;
	if (forme) {
		const char *v[1] = {nom->s};
		r = mh_q(db, "SELECT id, password_hash FROM rover_accounts WHERE username = $1", 1, v, nullptr);
		if (!mh_db_ok(r)) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto non;
		}
		if (PQntuples(r) == 1)
			empreinte = PQgetvalue(r, 0, 1);
	}
	bool bon = mh_rc_verifier(forme ? mdp->s : "", forme ? mdp->len : 0, empreinte) && empreinte != RC_LEURRE;
	if (bon)
		snprintf(id, 32, "%s", PQgetvalue(r, 0, 0));
	PQclear(r);
	if (!bon) {
		(void)mh_lockout_fail(mh_logins(), kip, now);
		if (forme)
			(void)mh_lockout_fail(mh_logins(), kcompte, now);
		mh_api_error(c, MH_E_UNAUTHORIZED, nullptr, nullptr, 0);
		goto non;
	}
	mh_lockout_success(mh_logins(), kcompte);
	return db;
non:
	mh_db_release(c->app->db, db);
	return nullptr;
}

/* POST /api/v1/rover-self/account */
void mh_h_c_seul_rover_self_account(mh_ctx *c)
{
	enum { NOM, MDP, NF };
	mh_field f[NF] = {[NOM] = {.name = "username", .type = MH_T_STR}, [MDP] = {.name = "password", .type = MH_T_STR}};
	if (mh_body_deny(c, "RoverSelf", f, NF) != 0)
		return;
	char id[32];
	mh_db *db = rover_soi(c, &f[NOM], &f[MDP], id);
	if (db) {
		const char *v[1] = {id};
		PGresult *r = mh_q(db,
				   "SELECT json_build_object('account', (SELECT row_to_json(a) FROM (\n"
				   "    SELECT username, max_sessions, all_mounts, mounts, expires_at, state FROM (" RC_VUE ") x\n"
				   "     WHERE id = $1::bigint) a),\n"
				   "  'retention_days', " MH_RC_SQL_JOURNAL_JOURS ",\n"
				   "  'connections', COALESCE((SELECT json_agg(json_build_object(\n"
				   "      'mountpoint', j.mountpoint, 'started_at', j.started_at,\n"
				   "      'duration_s', GREATEST(0, floor(extract(epoch FROM j.last_seen_at - j.started_at)))::bigint,\n"
				   "      'sent_bytes', j.sent_bytes) ORDER BY j.started_at DESC, j.session_id DESC)\n"
				   "    FROM (SELECT * FROM rover_account_connections WHERE account_id = $1::bigint\n"
				   "           ORDER BY started_at DESC, session_id DESC LIMIT 100) j), '[]'::json))::text",
				   1, v, nullptr);
		mh_no_store(c);
		mh_json_reply(c, r);
		mh_db_release(c->app->db, db);
	}
	mh_fields_free(f, NF);
}

/* POST /api/v1/rover-self/password */
void mh_h_c_seul_rover_self_password(mh_ctx *c)
{
	enum { NOM, MDP, NOUVEAU, NF };
	mh_field f[NF] = {[NOM] = {.name = "username", .type = MH_T_STR},
			  [MDP] = {.name = "password", .type = MH_T_STR},
			  [NOUVEAU] = {.name = "new_password", .type = MH_T_STR}};
	char emp[MH_RC_EMPREINTE_MAX] = "", id[32];
	if (mh_body_deny(c, "RoverSelfPassword", f, NF) != 0)
		return;
	if (!mh_rc_mdp_ok(f[NOUVEAU].s, f[NOUVEAU].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mot de passe : 8 à 128 caractères, sans caractère de contrôle", 0);
		goto fields;
	}
	mh_db *db = rover_soi(c, &f[NOM], &f[MDP], id);
	if (!db)
		goto fields;
	if (mh_rc_empreinte(f[NOUVEAU].s, f[NOUVEAU].len, emp) != 0 || mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto rel;
	}
	const char *v[2] = {id, emp};
	/* Seulement un compte actif : suspendu ou expiré, c'est l'administrateur qui décide. */
	PGresult *r = mh_q(db,
			   "UPDATE rover_accounts SET password_hash = $2, updated_at = now()\n"
			   " WHERE id = $1::bigint AND NOT suspended AND (expires_at IS NULL OR expires_at > now())\n"
			   "RETURNING id",
			   2, v, nullptr);
	bool ok = mh_db_ok(r), change = ok && PQntuples(r) == 1;
	PQclear(r);
	if (ok && change) {
		char cible[64];
		snprintf(cible, sizeof cible, "rover_account:%s", id);
		const char *w[2] = {cible, "{\"fields\": [\"password\"], \"by\": \"account_holder\"}"};
		r = mh_q(db,
			 "INSERT INTO moderation_log (actor, action, target, details)\n"
			 "VALUES (NULL, 'rover_account_self_password', $1, $2::jsonb)",
			 2, w, nullptr);
		ok = mh_db_ok(r);
		PQclear(r);
	}
	if (!ok || !change) {
		mh_db_rollback(db);
		if (ok)
			mh_api_error(c, MH_E_FORBIDDEN, nullptr, nullptr, 0);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto rel;
	}
	if (mh_db_commit(db) != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto rel;
	}
	mh_info("comptes des rovers : compte %s, mot de passe changé par son titulaire", id);
	json_t *doc = json_pack("{s:b}", "changed", true);
	recharger(c, db, doc);
	mh_no_store(c);
	mh_resp_json(c, 200, doc);
rel:
	mh_db_release(c->app->db, db);
fields:
	mh_wipe(emp, sizeof emp);
	mh_fields_free(f, NF);
}
