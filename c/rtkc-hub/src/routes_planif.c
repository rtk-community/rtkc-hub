/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Actions de l'agent hôte planifiées dans une fenêtre de maintenance (mise à jour du hub la nuit,
 * nettoyage, redémarrage), PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust
 * répond 404). Règles : planif.c.
 *
 *   GET    /api/v1/host/scheduled        administrateur : réglage, actions planifiées et leur
 *                                        fenêtre, conditions (fenêtres, agent, signature)
 *   PUT    /api/v1/host/scheduled        administrateur humain : {"enabled": bool} (double
 *                                        vérification si MFA_POLICY=required pour activer) ;
 *                                        désactiver efface les actions planifiées
 *   POST   /api/v1/host/scheduled        administrateur humain, double vérification :
 *                                        {"action": hub-update|prune|reboot, "window_id": "f-…"}
 *   DELETE /api/v1/host/scheduled/{id}   administrateur : retire une action planifiée
 *
 * Transmission : mh_planif_livrer, appelée par POST /host/report (routes_host.c) au relevé de
 * l'agent ; réglage absent ou désactivé : une lecture de `settings`, rien d'autre.
 *
 * Désactivé par défaut. Sans migration : table `settings`, clé « hote:planification ». Chaque
 * changement, transmission et abandon est noté dans moderation_log (host_schedule_*), purgé avec
 * les identifiants (182 jours au plus) ; le journal du hub ne porte que des numéros de compte.
 */
#include <inttypes.h>
#include <openssl/rand.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "fenetres.h"
#include "json.h"
#include "log.h"
#include "maj_suivi.h"
#include "outils_routes.h"
#include "planif.h"
#include "routes.h"
#include "sql_rust.h"

#include "mh_common.h"

#define CLE "hote:planification"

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

/* Lecture pour changer : transaction ouverte et verrou propre au réglage, tenu jusqu'à fin() ;
 * deux changements (deux relevés de l'agent, ou un relevé et un administrateur) se suivent au lieu
 * de se croiser : une action ne peut pas être transmise deux fois ni revenir après sa transmission.
 * *tx dit si la transaction est ouverte (fin() la termine). */
static int lire_verrou(mh_db *db, json_t **out, bool *tx)
{
	*out = nullptr;
	*tx = false;
	if (mh_db_begin(db) != 0)
		return -1;
	*tx = true;
	PGresult *r = mh_q(db, "SELECT pg_advisory_xact_lock(hashtextextended('hote:planification', 0))", 0, nullptr,
			   nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	return ok ? lire(db, out) : -1;
}

/* Fin de la transaction de lire_verrou : validée (une instruction en erreur l'a déjà fait annuler
 * par PostgreSQL), annulée si la validation échoue. 0, ou -1 si rien n'a été validé. */
static int fin(mh_db *db, bool *tx)
{
	if (!*tx)
		return 0;
	*tx = false;
	if (mh_db_commit(db) == 0)
		return 0;
	mh_db_rollback(db);
	return -1;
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

/* `acteur` 0 : le hub lui-même (transmission, abandon). */
static void noter(mh_db *db, int64_t acteur, const char *action, const char *cible, const json_t *details)
{
	char as[32];
	mh_i64s(acteur, as);
	char *d = details ? json_dumps(details, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	const char *v[4] = {as, action, cible, d ? d : "{}"};
	PGresult *r = mh_q(db,
			   "INSERT INTO moderation_log (actor, action, target, details)"
			   " VALUES (NULLIF($1::bigint, 0), $2, $3, $4::jsonb)",
			   4, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("planification : %s non noté dans moderation_log", action);
	PQclear(r);
	free(d);
}

static bool heure_utc(char out[32])
{
	time_t t = time(nullptr);
	struct tm tm;
	return gmtime_r(&t, &tm) && strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm) > 0;
}

/* Relevé de l'agent : signature vérifiée, demande en attente. 0, ou -1. */
static int etat_hote(mh_db *db, bool *signature, bool *attente)
{
	PGresult *r = mh_q(db, "SELECT updates::text, request IS NOT NULL FROM host_state WHERE id = 1", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	*signature = false;
	*attente = false;
	if (PQntuples(r) == 1) {
		json_t *u = PQgetisnull(r, 0, 0) ? nullptr
						 : json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
		*signature = mh_planif_signature_ok(u);
		json_decref(u);
		*attente = mh_db_bool(r, 0, 1);
	}
	PQclear(r);
	return 0;
}

static mh_db *entree(mh_ctx *c, bool humain, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	if (!mh_require(c, u, MH_ROLE_ADMIN) || (humain && mh_require_human(c, u) != 0)) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static json_t *opt(const json_t *o, const char *k)
{
	json_t *v = json_object_get(o, k);
	return v ? json_deep_copy(v) : json_null();
}

/* Vue : réglage, conditions, actions avec leur fenêtre. */
static void repondre(mh_ctx *c, mh_db *db, const json_t *stock)
{
	bool signature = false, attente = false;
	mh_fenetres l = {0};
	char err[256] = "";
	const char *dir = c->app->cfg.maintenance_dir;
	bool fen_ok = dir && mh_fen_lire(dir, &l, err, sizeof err) == 0;
	if (etat_hote(db, &signature, &attente) != 0) {
		mh_fenetres_free(&l);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int64_t maintenant = (int64_t)time(nullptr);
	json_t *prevues = json_array();
	size_t i;
	const json_t *e;
	json_array_foreach(json_object_get(stock, "planned"), i, e) {
		const char *fid = json_string_value(json_object_get(e, "window"));
		const mh_fenetre *f = fen_ok && fid ? mh_fen_trouver(&l, fid) : nullptr;
		json_t *o = json_deep_copy(e);
		if (!o || json_object_set_new(o, "window_detail", f ? mh_fen_json(f, maintenant) : json_null()) != 0 ||
		    json_array_append_new(prevues, o) != 0) {
			json_decref(o);
			json_decref(prevues);
			prevues = nullptr;
			break;
		}
	}
	mh_fenetres_free(&l);
	json_t *v = prevues ? json_pack("{s:b, s:o, s:o, s:o, s:b, s:b, s:o, s:b, s:b, s:[s,s,s]}", "enabled",
					mh_planif_active(stock), "changed_at",
					opt(stock, "changed_at"), "changed_by",
					opt(stock, "changed_by"), "planned",
					prevues, "maintenance_open", dir != nullptr, "agent_configured",
					c->app->cfg.host_agent_token != nullptr, "maintenance_error",
					dir && !fen_ok ? json_string(err) : json_null(), "signed_update_verified", signature,
					"request_pending", attente, "actions", "hub-update", "prune", "reboot")
			    : nullptr;
	if (v)
		mh_resp_json(c, 200, v);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/host/scheduled */
void mh_h_c_seul_planif_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, &u);
	if (!db)
		return;
	json_t *stock = nullptr;
	if (lire(db, &stock) != 0)
		mh_api_error(c, MH_E_INTERNAL, nullptr, "réglage hote:planification illisible", 0);
	else
		repondre(c, db, stock);
	json_decref(stock);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/host/scheduled {enabled} */
void mh_h_c_seul_planif_regler(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr, *stock = nullptr, *n = nullptr;
	char at[32];
	bool tx = false;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	const json_t *e = json_object_get(corps, "enabled");
	if (!json_is_object(corps) || json_object_size(corps) != 1 || !json_is_boolean(e)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"enabled\": true ou false}", 0);
		goto out;
	}
	bool actif = json_is_true(e);
	if ((actif && mh_step_up(c, db, &u) != 0))
		goto out;
	if (lire_verrou(db, &stock, &tx) != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "réglage hote:planification illisible : rien n’a été changé", 0);
		goto out;
	}
	if (mh_planif_active(stock) == actif) {
		repondre(c, db, stock);
		goto out;
	}
	int effacees;
	if (!heure_utc(at) || (effacees = mh_planif_regler(stock, actif, u.id, at, &n)) < 0 || ecrire(db, n) != 0 ||
	    fin(db, &tx) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *d = json_pack("{s:i}", "erased", effacees);
	noter(db, u.id, actif ? "host_schedule_enabled" : "host_schedule_disabled", "planification", d);
	json_decref(d);
	mh_warn("planification des actions de l'hôte %s par le compte %" PRId64 "%s", actif ? "activée" : "désactivée",
		u.id, effacees > 0 ? " (actions planifiées effacées)" : "");
	repondre(c, db, n);
out:
	(void)fin(db, &tx);
	json_decref(corps);
	json_decref(stock);
	json_decref(n);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* POST /api/v1/host/scheduled {action, window_id} */
void mh_h_c_seul_planif_ajouter(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr, *stock = nullptr, *n = nullptr;
	mh_fenetres l = {0};
	bool tx = false;
	if (mh_body_value(c, &corps) != 0)
		goto out;
	const json_t *a = json_object_get(corps, "action"), *w = json_object_get(corps, "window_id");
	if (!json_is_object(corps) || json_object_size(corps) != 2 || !json_is_string(a) || !json_is_string(w)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "corps attendu : {\"action\": …, \"window_id\": \"f-…\"}", 0);
		goto out;
	}
	if (mh_step_up(c, db, &u) != 0)
		goto out;
	if (!c->app->cfg.maintenance_dir) {
		mh_api_error(c, MH_E_DISABLED, nullptr, "fenêtres de maintenance fermées sur ce hub (MH_MAINTENANCE_DIR)", 0);
		goto out;
	}
	if (!c->app->cfg.host_agent_token) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "agent serveur non configuré (HOST_AGENT_TOKEN)", 0);
		goto out;
	}
	char err[256] = "";
	bool signature = false, attente = false;
	if (mh_fen_lire(c->app->cfg.maintenance_dir, &l, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, err, 0);
		goto out;
	}
	if (lire_verrou(db, &stock, &tx) != 0 || etat_hote(db, &signature, &attente) != 0) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "réglage hote:planification illisible : rien n’a été changé", 0);
		goto out;
	}
	unsigned char r[4];
	char id[MH_PLANIF_ID_MAX], at[32];
	if (RAND_bytes(r, sizeof r) != 1 || !heure_utc(at)) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	snprintf(id, sizeof id, "p-%02x%02x%02x%02x", r[0], r[1], r[2], r[3]);
	const char *refus = mh_planif_ajouter(stock, json_string_value(a), json_string_length(a), json_string_value(w),
					      json_string_length(w), &l, (int64_t)time(nullptr), signature, u.id, at, id, &n);
	if (refus) {
		bool conflit = !strncmp(refus, "planification désactivée", 25) || !strncmp(refus, "cette action", 12) ||
			       !strncmp(refus, "mise à jour du hub", 18);
		mh_api_error(c, conflit ? MH_E_CONFLICT : MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	if (ecrire(db, n) != 0 || fin(db, &tx) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *d = json_pack("{s:s, s:s}", "action", json_string_value(a), "window", json_string_value(w));
	noter(db, u.id, "host_schedule_planned", id, d);
	json_decref(d);
	mh_warn("action de l'hôte %s planifiée (%s) par le compte %" PRId64, json_string_value(a), id, u.id);
	repondre(c, db, n);
out:
	(void)fin(db, &tx);
	mh_fenetres_free(&l);
	json_decref(corps);
	json_decref(stock);
	json_decref(n);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* DELETE /api/v1/host/scheduled/{id} */
void mh_h_c_seul_planif_retirer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, &u);
	if (!db)
		return;
	json_t *stock = nullptr, *n = nullptr;
	bool tx = false;
	size_t il;
	const char *id = mh_param_len(c, "id", &il);
	if (!id || il == 0 || il >= MH_PLANIF_ID_MAX) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	if (lire_verrou(db, &stock, &tx) != 0 || mh_planif_retirer(stock, id, il, &n) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	if (!n) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	if (ecrire(db, n) != 0 || fin(db, &tx) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char cible[MH_PLANIF_ID_MAX];
	memcpy(cible, id, il);
	cible[il] = '\0';
	noter(db, u.id, "host_schedule_removed", cible, nullptr);
	mh_info("action planifiée %s retirée par le compte %" PRId64, cible, u.id);
	repondre(c, db, n);
out:
	(void)fin(db, &tx);
	json_decref(stock);
	json_decref(n);
	mh_user_free(&u);
	mh_db_release(c->app->db, db);
}

/* Au relevé de l'agent (POST /host/report, après la mise à jour de host_state, avant la lecture
 * de la demande) : transmet l'action dont la fenêtre est en cours, abandonne celles dont la
 * fenêtre est passée ; rien pendant une mise à jour du hub. Les erreurs ne touchent pas la réponse
 * au relevé (journal seulement). */
void mh_planif_livrer(mh_ctx *c, mh_db *db)
{
	json_t *stock = nullptr, *livrer = nullptr, *abandons = nullptr, *n = nullptr;
	mh_fenetres l = {0};
	bool tx = false;
	/* Mise à jour du hub en cours : rien n'est transmis ni abandonné, la machine refuserait. */
	if (mh_maj_en_cours())
		return;
	/* Réglage coupé ou rien de planifié : une lecture, ni transaction ni verrou. */
	if (lire(db, &stock) != 0) {
		mh_warn("planification : réglage hote:planification illisible, rien transmis");
		return;
	}
	if (!mh_planif_active(stock) || json_array_size(json_object_get(stock, "planned")) == 0)
		goto out;
	json_decref(stock);
	/* Relu sous le verrou : un seul relevé à la fois décide et transmet. */
	if (lire_verrou(db, &stock, &tx) != 0) {
		mh_warn("planification : réglage hote:planification illisible, rien transmis");
		goto out;
	}
	if (!mh_planif_active(stock) || json_array_size(json_object_get(stock, "planned")) == 0)
		goto out;
	char err[256] = "";
	bool signature = false, attente = false;
	const char *dir = c->app->cfg.maintenance_dir;
	if (!dir || mh_fen_lire(dir, &l, err, sizeof err) != 0 || etat_hote(db, &signature, &attente) != 0) {
		mh_warn("planification : fenêtres ou état de l'hôte illisibles, rien transmis");
		goto out;
	}
	if (mh_planif_echeances(stock, &l, (int64_t)time(nullptr), signature, attente, &livrer, &abandons, &n) != 0) {
		mh_warn("planification : mémoire");
		goto out;
	}
	if (!n)
		goto out;
	/* Une seule fois : l'action sort du réglage et la demande est écrite pour l'agent dans la
	 * même transaction ; une erreur annule les deux (l'action reste planifiée). */
	if (ecrire(db, n) != 0) {
		mh_warn("planification : réglage non écrit, rien transmis");
		goto out;
	}
	const char *action = json_string_value(json_object_get(livrer, "action"));
	if (action) {
		const char *v[2] = {action, "planification"};
		static const unsigned t[2] = {MH_OID_TEXT, MH_OID_TEXT};
		PGresult *r = mh_qt(db, SQL_HOST_REQUEST, 2, v, nullptr, t);
		bool ok = mh_db_ok(r);
		PQclear(r);
		if (!ok) {
			mh_warn("planification : demande %s non écrite pour l'agent, réessayée au prochain relevé", action);
			goto out;
		}
	}
	if (fin(db, &tx) != 0) {
		mh_warn("planification : transaction non validée, rien transmis");
		goto out;
	}
	if (action) {
		const char *id = json_string_value(json_object_get(livrer, "id"));
		noter(db, 0, "host_schedule_delivered", id ? id : "?", livrer);
		mh_warn("action de l'hôte %s transmise à l'agent (planifiée, fenêtre en cours)", action);
	}
	size_t i;
	const json_t *e;
	json_array_foreach(abandons, i, e) {
		noter(db, 0, "host_schedule_missed", json_is_string(json_object_get(e, "id")) ? json_string_value(json_object_get(e, "id")) : "?", e);
		mh_warn("action planifiée abandonnée : fenêtre de maintenance finie, annulée ou disparue");
	}
out:
	if (tx) {
		/* Sortie avant la validation : rien de changé (aucune écriture, ou écriture annulée). */
		mh_db_rollback(db);
		tx = false;
	}
	mh_fenetres_free(&l);
	json_decref(stock);
	json_decref(livrer);
	json_decref(abandons);
	json_decref(n);
}
