/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données du groupe Système de la Vigie que le hub Rust n'a pas, PROPRES AU HUB C (décision du
 * propriétaire du 16/12 ; ROUTES_C_SEUL de tools/routes_rust.py, le hub Rust répond 404) :
 *
 *   GET  /api/v1/account-invitations              administrateur : invitations (sans empreinte de jeton)
 *   POST /api/v1/account-invitations              administrateur humain : {username, role, days?} ; le
 *                                         jeton est rendu UNE fois, seule son empreinte est gardée
 *   POST /api/v1/account-invitations/{id}/revoke  administrateur humain
 *   POST /api/v1/account-invitations/accept       sans compte : {token, password} ; crée le compte
 *   GET  /api/v1/users/last-seen          administrateur : jour de la dernière venue de chaque
 *                                         compte (UTC, arrondi au jour)
 *   GET  /api/v1/host/outage              personnel : durée de coupure mesurée de la dernière
 *                                         mise à jour du hub
 *
 * Dernière venue : rien de nouveau n'est gardé. Le jour vient des sessions du navigateur que le
 * hub garde déjà (user_sessions.last_seen), purgées au plafond de conservation (watch_db.c) ; la
 * réponse l'arrondit au jour. Un compte sans session gardée : inconnu.
 *
 * Coupure : mesurée sur les relevés de l'agent de la machine (host_metrics) autour de la dernière
 * mise à jour du hub faite (host_state.last_action, action « hub-update ») ; voir coupure.h. La
 * dernière mesure est gardée (settings, clé « maj:coupure ») pour survivre à une autre action de
 * la machine ; elle ne porte rien de personnel.
 *
 * Invitations : table `settings`, clé « comptes:invitations » (invitations.h). Chaque création,
 * révocation et acceptation est notée dans moderation_log (purgé avec les identifiants) ; le
 * journal du hub ne porte que des numéros de compte.
 */
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "conservation_db.h"
#include "host.h"
#include "coupure.h"
#include "invitations.h"
#include "json.h"
#include "log.h"
#include "mh_auth.h"
#include "outils_routes.h"
#include "versions_etiquette.h"
#include "routes.h"
#include "text.h"

#include "mh_common.h"

#define CLE_COUPURE "maj:coupure"
#define INTERVALLE_AGENT_S 30.0

/* ---- settings ---- */

static int lire_cle(mh_db *db, const char *cle, bool verrou, json_t **out)
{
	*out = nullptr;
	const char *v[1] = {cle};
	PGresult *r = verrou ? mh_q(db, "SELECT value::text FROM settings WHERE key = $1 FOR UPDATE", 1, v, nullptr)
			     : mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	if (!mh_db_ok(r)) {
		PQclear(r);
		return -1;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		*out = json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
	PQclear(r);
	return 0;
}

static int ecrire_cle(mh_db *db, const char *cle, const json_t *val)
{
	char *t = json_dumps(val, JSON_COMPACT | JSON_SORT_KEYS);
	if (!t)
		return -1;
	const char *v[2] = {cle, t};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, $2::jsonb, now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	free(t);
	return ok ? 0 : -1;
}

static void noter(mh_db *db, int64_t acteur, const char *action, const char *cible)
{
	char as[32];
	mh_i64s(acteur, as);
	const char *v[3] = {as, action, cible};
	PGresult *r = mh_q(db,
			   "INSERT INTO moderation_log (actor, action, target, details)"
			   " VALUES (NULLIF($1::bigint, 0), $2, $3, '{}'::jsonb)",
			   3, v, nullptr);
	if (!mh_db_ok(r))
		mh_warn("invitations : action non notée dans moderation_log");
	PQclear(r);
}

static mh_db *entree(mh_ctx *c, bool admin, bool humain, mh_user *u)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return nullptr;
	if (mh_auth_user(c, db, u) != 0) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	bool ok = admin ? mh_require(c, u, MH_ROLE_ADMIN) : mh_staff(c, u);
	if (ok && humain)
		ok = mh_require_human(c, u) == 0;
	if (!ok) {
		mh_user_free(u);
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

static void sortie(mh_ctx *c, mh_db *db, mh_user *u)
{
	mh_user_free(u);
	mh_db_release(c->app->db, db);
}

/* ---- invitations ---- */

static void repondre_liste(mh_ctx *c, const json_t *liste, int64_t now)
{
	json_t *vue = mh_inv_vue(liste, now);
	if (!vue) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:i, s:i, s:i, s:i}", "items", vue, "days_default", MH_INV_JOURS_DEFAUT, "days_max",
			       MH_INV_JOURS_MAX, "kept_days_after_end", (int)(MH_INV_GARDE_S / 86400), "token_length",
			       MH_INV_JETON_LEN));
}

/* Liste purgée ; écrite si la purge a effacé quelque chose. -1 : erreur écrite. */
static int liste_courante(mh_ctx *c, mh_db *db, bool verrou, int64_t now, json_t **liste)
{
	json_t *stock = nullptr;
	*liste = nullptr;
	if (lire_cle(db, MH_INV_CLE, verrou, &stock) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return -1;
	}
	*liste = mh_inv_liste(stock);
	json_decref(stock);
	if (!*liste) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return -1;
	}
	if (mh_inv_purger(*liste, now) > 0) {
		json_t *s = mh_inv_stock(*liste);
		int rc = s ? ecrire_cle(db, MH_INV_CLE, s) : -1;
		json_decref(s);
		if (rc != 0) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			json_decref(*liste);
			*liste = nullptr;
			return -1;
		}
	}
	return 0;
}

/* GET /api/v1/account-invitations */
void mh_h_c_seul_invitations_lire(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, false, &u);
	if (!db)
		return;
	int64_t now = (int64_t)time(nullptr);
	json_t *liste = nullptr;
	if (liste_courante(c, db, false, now, &liste) == 0) {
		repondre_liste(c, liste, now);
		mh_no_store(c);
	}
	json_decref(liste);
	sortie(c, db, &u);
}

/* POST /api/v1/account-invitations */
void mh_h_c_seul_invitations_creer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, true, &u);
	if (!db)
		return;
	json_t *corps = nullptr, *liste = nullptr;
	char jeton[MH_INV_JETON_LEN + 1] = "", id[MH_INV_ID_LEN + 1] = "", empreinte[65] = "";
	if (mh_body_value(c, &corps) != 0)
		goto out;
	if (mh_step_up(c, db, &u) != 0)
		goto out;
	if (mh_random_token(jeton, MH_INV_JETON_LEN) != 0 || mh_random_token(id, MH_INV_ID_LEN) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "aléa indisponible", 0);
		goto out;
	}
	mh_sha256_hex(jeton, MH_INV_JETON_LEN, empreinte);
	int64_t now = (int64_t)time(nullptr);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	if (liste_courante(c, db, true, now, &liste) != 0) {
		mh_db_rollback(db);
		goto out;
	}
	json_t *ajoute = nullptr;
	const char *refus = mh_inv_creer(liste, corps, u.id, now, empreinte, id, &ajoute);
	if (refus) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	/* identifiant déjà pris par un compte : refusé tout de suite (409, comme la création) */
	const char *nv[1] = {json_string_value(json_object_get(ajoute, "username"))};
	PGresult *r = mh_q(db, "SELECT 1 FROM users WHERE username = $1", 1, nv, nullptr);
	bool rok = mh_db_ok(r);
	bool pris = rok && PQntuples(r) > 0;
	PQclear(r);
	if (!rok || pris) {
		mh_db_rollback(db);
		if (pris)
			mh_api_error(c, MH_E_CONFLICT, nullptr, "cet identifiant est déjà un compte du hub", 0);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	json_t *s = mh_inv_stock(liste);
	int rc = s ? ecrire_cle(db, MH_INV_CLE, s) : -1;
	json_decref(s);
	if (rc != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	noter(db, u.id, "invitation_created", id);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	mh_info("invitation %s créée par le compte %" PRId64, id, u.id);
	json_t *vue = mh_inv_vue(liste, now);
	json_t *une = nullptr;
	size_t i;
	json_t *e;
	json_array_foreach(vue, i, e)
	{
		const json_t *eid = json_object_get(e, "id");
		if (!une && json_is_string(eid) && !strcmp(json_string_value(eid), id))
			une = json_incref(e);
	}
	json_decref(vue);
	char chemin[128];
	snprintf(chemin, sizeof chemin, "/vigie/invitation.html#jeton=%s", jeton);
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:s, s:s}", "invitation", une ? une : json_null(), "token", jeton, "path", chemin));
	mh_no_store(c);
	mh_wipe(chemin, sizeof chemin);
out:
	mh_wipe(jeton, sizeof jeton);
	json_decref(corps);
	json_decref(liste);
	sortie(c, db, &u);
}

/* POST /api/v1/account-invitations/{id}/revoke */
void mh_h_c_seul_invitations_revoquer(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, true, &u);
	if (!db)
		return;
	json_t *liste = nullptr;
	size_t il = 0;
	const char *id = mh_param_len(c, "id", &il);
	if (!id || !mh_inv_forme(id, il, MH_INV_ID_LEN)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	int64_t now = (int64_t)time(nullptr);
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	if (liste_courante(c, db, true, now, &liste) != 0) {
		mh_db_rollback(db);
		goto out;
	}
	const char *refus = mh_inv_revoquer(liste, id, il, now);
	if (refus) {
		mh_db_rollback(db);
		if (!strcmp(refus, "invitation inconnue"))
			mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		else
			mh_api_error(c, MH_E_CONFLICT, nullptr, refus, 0);
		goto out;
	}
	json_t *s = mh_inv_stock(liste);
	int rc = s ? ecrire_cle(db, MH_INV_CLE, s) : -1;
	json_decref(s);
	if (rc != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char idz[MH_INV_ID_LEN + 1];
	memcpy(idz, id, MH_INV_ID_LEN);
	idz[MH_INV_ID_LEN] = 0;
	noter(db, u.id, "invitation_revoked", idz);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	mh_info("invitation %s révoquée par le compte %" PRId64, idz, u.id);
	repondre_liste(c, liste, now);
	mh_no_store(c);
out:
	json_decref(liste);
	sortie(c, db, &u);
}

/* POST /api/v1/account-invitations/accept */
void mh_h_c_seul_invitations_accepter(mh_ctx *c)
{
	if (!mh_guard_tls_admin(c))
		return;
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return;
	json_t *corps = nullptr, *liste = nullptr;
	char empreinte[65] = "", hash[MH_PHC_MAX] = "";
	if (mh_body_value(c, &corps) != 0)
		goto out;
	const char *jeton, *mdp;
	size_t jl, ml;
	const char *refus = mh_inv_corps_acceptation(corps, &jeton, &jl, &mdp, &ml);
	if (refus) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	mh_sha256_hex(jeton, jl, empreinte);
	int64_t now = (int64_t)time(nullptr);
	/* Premier regard sans verrou : le coûteux argon2 n'est fait que pour un jeton valable. */
	if (liste_courante(c, db, false, now, &liste) != 0)
		goto out;
	if (mh_inv_trouver(liste, empreinte, now) < 0) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	json_decref(liste);
	liste = nullptr;
	if (mh_password_hash(mdp, ml, hash) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "argon2", 0);
		goto out;
	}
	if (mh_db_begin(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "BEGIN refusé", 0);
		goto out;
	}
	if (liste_courante(c, db, true, now, &liste) != 0) {
		mh_db_rollback(db);
		goto out;
	}
	long i = mh_inv_trouver(liste, empreinte, now);
	if (i < 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		goto out;
	}
	const json_t *e = json_array_get(liste, (size_t)i);
	char role[16], inv_id[MH_INV_ID_LEN + 1];
	snprintf(role, sizeof role, "%s", json_string_value(json_object_get(e, "role")));
	snprintf(inv_id, sizeof inv_id, "%s", json_string_value(json_object_get(e, "id")));
	const char *v[3] = {json_string_value(json_object_get(e, "username")), hash, role};
	PGresult *r = mh_q(db, "INSERT INTO users (username, password_hash, role) VALUES ($1, $2, $3) RETURNING id", 3,
			   v, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1;
	int64_t uid = ok ? mh_db_i64(r, 0, 0) : 0;
	if (mh_tx_step(c, db, r) != 0)
		goto out;
	mh_inv_utilisee(liste, (size_t)i, now, uid);
	json_t *s = mh_inv_stock(liste);
	int rc = s ? ecrire_cle(db, MH_INV_CLE, s) : -1;
	json_decref(s);
	if (rc != 0) {
		mh_db_rollback(db);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	noter(db, uid, "invitation_used", inv_id);
	if (mh_db_commit(db) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, "COMMIT refusé", 0);
		goto out;
	}
	mh_info("invitation %s utilisée : compte %" PRId64 " créé", inv_id, uid);
	if (!strcmp(role, "admin")) {
		char d[160];
		snprintf(d, sizeof d, "Nouveau compte administrateur n° %" PRId64 ", créé par invitation.", uid);
		mh_securite_evenement(c, db, "admin", d);
	}
	mh_resp_json(c, 200, json_pack("{s:b, s:I, s:s}", "ok", 1, "id", (json_int_t)uid, "role", role));
	mh_no_store(c);
out:
	mh_wipe(hash, sizeof hash);
	json_decref(corps);
	json_decref(liste);
	mh_db_release(c->app->db, db);
}

/* ---- dernière venue ---- */

/* GET /api/v1/users/last-seen */
void mh_h_c_seul_users_last_seen(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, true, false, &u);
	if (!db)
		return;
	mh_conservation cons;
	int32_t reglage = 0;
	bool illisible = false;
	char err[256];
	if (mh_db_conservation(db, c->app->cfg.retention_days, &cons, &reglage, &illisible, err, sizeof err) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	PGresult *r = mh_q(db,
			   "SELECT user_id::text, to_char(max(last_seen) AT TIME ZONE 'UTC', 'YYYY-MM-DD')"
			   " FROM user_sessions GROUP BY user_id",
			   0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	json_t *jours = json_object();
	for (int i = 0; i < PQntuples(r); i++)
		json_object_set_new(jours, PQgetvalue(r, i, 0), json_string(PQgetvalue(r, i, 1)));
	PQclear(r);
	mh_resp_json(c, 200,
		     json_pack("{s:o, s:s, s:s, s:i}", "days", jours, "rounding", "day_utc", "source", "browser_sessions",
			       "kept_days", (int)cons.plafond));
	mh_no_store(c);
out:
	sortie(c, db, &u);
}

/* ---- coupure de la dernière mise à jour du hub ---- */

static bool lire_date(const json_t *v, double *out)
{
	if (!json_is_string(v))
		return false;
	int64_t s;
	int32_t ns;
	if (!mh_rfc3339_strict(json_string_value(v), json_string_length(v), &s, &ns))
		return false;
	*out = (double)s + (double)ns / 1e9;
	return true;
}

/* GET /api/v1/host/outage */
void mh_h_c_seul_host_outage(mh_ctx *c)
{
	mh_user u;
	mh_db *db = entree(c, false, false, &u);
	if (!db)
		return;
	json_t *la = nullptr, *garde = nullptr, *mesure = nullptr;
	double *t = nullptr;
	PGresult *r = mh_q(db, "SELECT last_action::text FROM host_state WHERE id = 1", 0, nullptr, nullptr);
	if (!mh_db_ok(r)) {
		mh_db_error(c, r);
		PQclear(r);
		goto out;
	}
	if (PQntuples(r) == 1 && !PQgetisnull(r, 0, 0))
		la = json_loadb(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), 0, nullptr);
	PQclear(r);
	if (lire_cle(db, CLE_COUPURE, false, &garde) != 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	double debut = 0, fin = 0;
	const json_t *act = json_object_get(la, "action");
	bool maj = json_is_string(act) &&
		   (!strcmp(json_string_value(act), "hub-update") || mh_vh_demandee(json_string_value(act))) &&
		   lire_date(json_object_get(la, "started_at"), &debut) &&
		   lire_date(json_object_get(la, "finished_at"), &fin) && fin >= debut && fin - debut < 86400.0;
	if (maj) {
		char d[64], f[64];
		snprintf(d, sizeof d, "%.3f", debut - 2.0 * INTERVALLE_AGENT_S);
		snprintf(f, sizeof f, "%.3f", fin + MH_COUPURE_APRES_S);
		const char *v[2] = {d, f};
		r = mh_q(db,
			 "SELECT extract(epoch FROM at)::float8 FROM host_metrics"
			 " WHERE at >= to_timestamp($1::float8) AND at <= to_timestamp($2::float8) ORDER BY at LIMIT 4096",
			 2, v, nullptr);
		if (!mh_db_ok(r)) {
			mh_db_error(c, r);
			PQclear(r);
			goto out;
		}
		size_t n = (size_t)PQntuples(r);
		t = calloc(n ? n : 1, sizeof *t);
		if (!t) {
			PQclear(r);
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		for (size_t i = 0; i < n; i++)
			t[i] = strtod(PQgetvalue(r, (int)i, 0), nullptr);
		PQclear(r);
		mesure = mh_coupure_mesurer(t, n, debut, fin, INTERVALLE_AGENT_S, (double)time(nullptr));
		if (!mesure) {
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
			goto out;
		}
		json_object_set(mesure, "started_at", json_object_get(la, "started_at"));
		json_object_set(mesure, "finished_at", json_object_get(la, "finished_at"));
		json_object_set_new(mesure, "ok", json_boolean(json_is_true(json_object_get(la, "ok"))));
	}
	const json_t *st = json_object_get(mesure, "state");
	bool mesuree = json_is_string(st) && !strcmp(json_string_value(st), "measured");
	if (mesuree && !json_equal(garde, mesure) && ecrire_cle(db, CLE_COUPURE, mesure) != 0)
		mh_warn("coupure de la mise à jour : mesure non gardée");
	json_t *rep;
	if (mesuree)
		rep = json_pack("{s:O, s:n, s:s}", "last", mesure, "current", "source", "host_metrics");
	else if (json_is_object(garde))
		rep = json_pack("{s:O, s:O, s:s}", "last", garde, "current", mesure ? mesure : json_null(), "source",
				"kept");
	else
		rep = json_pack("{s:n, s:O, s:s, s:s}", "last", "current", mesure ? mesure : json_null(), "source",
				"none", "reason", mesure ? "not_measurable_yet" : "no_hub_update_recorded");
	mh_resp_json(c, 200, rep);
	mh_no_store(c);
out:
	free(t);
	json_decref(la);
	json_decref(garde);
	json_decref(mesure);
	sortie(c, db, &u);
}
