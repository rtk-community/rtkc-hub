/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de la politique de sécurité de contenu (CSP), PROPRE AU HUB C (ROUTES_C_SEUL de
 * tools/routes_rust.py ; le hub Rust répond 404). Écran : Système › Serveur › Sécurité.
 *
 *   GET  /api/v1/security/csp          personnel : mode en vigueur, relevé des violations
 *   PUT  /api/v1/security/csp          administrateur : {mode: "rapport" | "bloquant"}
 *   POST /api/v1/security/csp-reports  sans compte : rapport de violation d'un navigateur
 *
 * Sans migration : table `settings`. Clé « securite:csp » : {"mode": …}. Absente : le mode du
 * démarrage (MH_CSP_MODE, « rapport » par défaut). Clés « securite:csp:releve:AAAA-MM-JJ » : le
 * compte des rapports du jour, par clé de csp_releve.h.
 *
 * Vie privée : le corps d'un rapport n'est ni gardé ni journalisé ; l'adresse du visiteur n'est
 * pas lue ; aucun journal de ce fichier ne porte de compte ni de donnée d'une requête.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "csp.h"
#include "csp_releve.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

#define CLE_MODE "securite:csp"
#define PREFIXE "securite:csp:releve:"

static const char *const MODES[] = {"rapport", "bloquant"};

/* Débit : MH_CSP_RAPPORTS_PAR_MINUTE rapports comptés par minute, tous visiteurs confondus. */
static _Atomic int64_t g_minute;
static _Atomic unsigned g_dans_minute;
static _Atomic uint64_t g_ignores; /* rapports ignorés depuis le démarrage (débit, forme, base) */
static _Atomic int64_t g_purge;    /* heure de la dernière purge */

/* Lit le réglage en base. 1 : bloquant ; 0 : rapport ; -1 : pas de réglage ; -2 : base en échec. */
static int mode_en_base(mh_db *db)
{
	const char *v[1] = {CLE_MODE};
	PGresult *r = mh_q(db, "SELECT value->>'mode' FROM settings WHERE key = $1", 1, v, nullptr);
	int out = -2;
	if (mh_db_ok(r)) {
		out = -1;
		if (PQntuples(r) > 0 && !PQgetisnull(r, 0, 0)) {
			const char *m = PQgetvalue(r, 0, 0);
			if (!strcmp(m, "bloquant"))
				out = 1;
			else if (!strcmp(m, "rapport"))
				out = 0;
		}
	}
	PQclear(r);
	return out;
}

/* Met le mode en vigueur d'accord avec la base. Rend ce que mode_en_base a rendu. */
static int appliquer(mh_app *app, mh_db *db)
{
	int m = mode_en_base(db);
	if (m != -2)
		atomic_store(&app->csp_bloquant, m == -1 ? app->cfg.csp_bloquant : m == 1);
	return m;
}

void mh_csp_mode_charger(mh_app *app)
{
	atomic_store(&app->csp_bloquant, app->cfg.csp_bloquant);
	mh_db *db = mh_db_acquire(app->db, 10000);
	int m = db ? appliquer(app, db) : -2;
	if (db)
		mh_db_release(app->db, db);
	if (m == -2)
		mh_warn("politique de sécurité de contenu : réglage illisible en base, mode du démarrage gardé");
	mh_info("politique de sécurité de contenu : mode « %s » (%s)",
		atomic_load(&app->csp_bloquant) ? "bloquant" : "rapport seulement",
		m >= 0 ? "réglage du back-office" : "démarrage, MH_CSP_MODE");
}

/* Purge à borne stricte : tout jour avant le premier jour gardé. Au plus une fois par heure,
 * sauf `toujours`. Faux si la base a refusé. */
static bool purger(mh_db *db, int64_t maintenant, bool toujours)
{
	int64_t vu = atomic_load(&g_purge);
	if (!toujours && maintenant - vu < 3600 && maintenant >= vu)
		return true;
	char jour[11], borne[sizeof PREFIXE + 11];
	if (!mh_csp_jour_limite(maintenant, jour))
		return false;
	snprintf(borne, sizeof borne, PREFIXE "%s", jour);
	const char *v[2] = {PREFIXE, borne};
	PGresult *r = mh_q(db, "DELETE FROM settings WHERE starts_with(key, $1) AND key < $2", 2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	if (ok)
		atomic_store(&g_purge, maintenant);
	return ok;
}

/* Document rendu par GET et PUT. */
static void repondre(mh_ctx *c, mh_db *db, int en_base)
{
	int64_t maintenant = (int64_t)time(nullptr);
	char jour[11], borne[sizeof PREFIXE + 11];
	json_t *lignes = json_array();
	PGresult *r = nullptr;
	if (!lignes || !mh_csp_jour_limite(maintenant, jour) || !purger(db, maintenant, true))
		goto echec;
	snprintf(borne, sizeof borne, PREFIXE "%s", jour);
	const char *v[2] = {PREFIXE, borne};
	r = mh_q(db,
		 "SELECT substr(s.key, length($1) + 1), e.key, e.value FROM settings s,"
		 " jsonb_each_text(s.value) e WHERE starts_with(s.key, $1) AND s.key >= $2"
		 " AND jsonb_typeof(s.value) = 'object' ORDER BY s.key DESC, e.key LIMIT 5000",
		 2, v, nullptr);
	if (!mh_db_ok(r))
		goto echec;
	json_int_t total = 0;
	for (int i = 0; i < PQntuples(r); i++) {
		char mots[4][24];
		const char *j = PQgetvalue(r, i, 0);
		char *fin = nullptr;
		long long n = strtoll(PQgetvalue(r, i, 2), &fin, 10);
		/* Seules les lignes de la forme écrite ici sont rendues (jour, clé des listes fermées). */
		if (strlen(j) != 10 || !mh_csp_cle_valide(PQgetvalue(r, i, 1), mots) || !fin || *fin || n <= 0)
			continue;
		json_t *l = json_pack("{s:s, s:s, s:s, s:s, s:s, s:I}", "day", j, "page", mots[0], "directive", mots[1],
				      "source", mots[2], "mode", mots[3], "count", (json_int_t)n);
		if (!l || json_array_append_new(lignes, l) != 0)
			goto echec;
		total += n < 1000000000 ? (json_int_t)n : 1000000000;
	}
	PQclear(r);
	bool bloquant = atomic_load(&c->app->csp_bloquant);
	json_t *doc =
	    json_pack("{s:s, s:s, s:s, s:s, s:s, s:i, s:s, s:I, s:I, s:o}", "mode", bloquant ? "bloquant" : "rapport",
		      "origin", en_base >= 0 ? "reglage" : "demarrage", "startup_mode",
		      c->app->cfg.csp_bloquant ? "bloquant" : "rapport", "default_mode", "rapport", "recommended_mode",
		      "rapport", "retention_days", MH_CSP_RELEVE_JOURS, "oldest_day", jour, "reports_total", total,
		      "ignored_since_start", (json_int_t)atomic_load(&g_ignores), "reports", lignes);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	return;
echec:
	PQclear(r);
	json_decref(lignes);
	mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* Compte vérifié ; rend la connexion à la base (à relâcher par l'appelant) ou nul, réponse écrite. */
static mh_db *entree(mh_ctx *c, bool admin)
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
	mh_user_free(&u);
	if (!ok) {
		mh_db_release(c->app->db, db);
		return nullptr;
	}
	return db;
}

/* GET /api/v1/security/csp */
void mh_h_c_seul_securite_csp_lire(mh_ctx *c)
{
	mh_db *db = entree(c, false);
	if (!db)
		return;
	int m = appliquer(c->app, db);
	if (m == -2)
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	else
		repondre(c, db, m);
	mh_db_release(c->app->db, db);
}

/* PUT /api/v1/security/csp : {mode} → 200 et le même document que GET. */
void mh_h_c_seul_securite_csp_regler(mh_ctx *c)
{
	mh_db *db = entree(c, true);
	if (!db)
		return;
	enum { MODE, NF };
	mh_field f[NF] = {[MODE] = {.name = "mode", .type = MH_T_ENUM, .variants = MODES, .nvariants = 2}};
	if (mh_body(c, "CspSettings", f, NF) != 0) {
		mh_db_release(c->app->db, db);
		return;
	}
	const char *mode = MODES[f[MODE].i];
	const char *v[2] = {CLE_MODE, mode};
	PGresult *r = mh_q(db,
			   "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object('mode', $2::text), now())"
			   " ON CONFLICT (key) DO UPDATE SET value = EXCLUDED.value, updated_at = now()",
			   2, v, nullptr);
	bool ok = mh_db_ok(r);
	PQclear(r);
	int m = ok ? appliquer(c->app, db) : -2;
	if (m < 0) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		/* Ni compte ni adresse : le journal dit seulement que le réglage a changé. */
		mh_info("politique de sécurité de contenu : mode réglé sur « %s » dans le back-office",
			m == 1 ? "bloquant" : "rapport seulement");
		repondre(c, db, m);
	}
	mh_fields_free(f, NF);
	mh_db_release(c->app->db, db);
}

/* Vrai si ce rapport tient dans le débit de la minute en cours. */
static bool dans_le_debit(int64_t maintenant)
{
	int64_t minute = maintenant / 60, vue = atomic_load(&g_minute);
	if (vue != minute && atomic_compare_exchange_strong(&g_minute, &vue, minute))
		atomic_store(&g_dans_minute, 0);
	return atomic_fetch_add(&g_dans_minute, 1) < MH_CSP_RAPPORTS_PAR_MINUTE;
}

/* POST /api/v1/security/csp-reports : toujours 204, que le rapport soit compté ou non (rien à
 * apprendre pour qui envoie n'importe quoi). Le corps n'est ni gardé ni journalisé. */
void mh_h_c_seul_securite_csp_rapport(mh_ctx *c)
{
	char cle[MH_CSP_CLE_MAX], jour[11], k[sizeof PREFIXE + 11];
	int64_t maintenant = (int64_t)time(nullptr);
	bool compte = false;
	if (c->body_len <= MH_CSP_RAPPORT_MAX && dans_le_debit(maintenant) &&
	    mh_csp_rapport_cle(c->body, c->body_len, cle) && mh_csp_jour(maintenant, jour)) {
		mh_db *db = mh_db_acquire(c->app->db, 2000);
		if (db) {
			snprintf(k, sizeof k, PREFIXE "%s", jour);
			const char *v[2] = {k, cle};
			PGresult *r = mh_q(
			    db,
			    "INSERT INTO settings (key, value, updated_at) VALUES ($1, jsonb_build_object($2::text, 1), now())"
			    " ON CONFLICT (key) DO UPDATE SET value = jsonb_set(CASE WHEN jsonb_typeof(settings.value) = 'object'"
			    " THEN settings.value ELSE '{}'::jsonb END, ARRAY[$2::text],"
			    " to_jsonb(least(coalesce((settings.value->>$2)::bigint, 0), 999999999) + 1)), updated_at = now()",
			    2, v, nullptr);
			compte = mh_db_ok(r);
			PQclear(r);
			if (compte && !purger(db, maintenant, false))
				mh_warn("relevé des violations de la politique de sécurité de contenu : purge refusée par la base");
			mh_db_release(c->app->db, db);
		}
	}
	if (!compte)
		atomic_fetch_add(&g_ignores, 1);
	mh_resp_text(c, 204, nullptr, "", 0);
}
