/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fenêtres de maintenance déclarées (mise à jour du routeur UniFi…), PROPRE AU HUB C
 * (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Sans base ni migration : le
 * fichier $MH_MAINTENANCE_DIR/fenetres.jsonl, partagé avec deploy/maintenance-fenetre.sh et lu
 * par les relevés du banc d'endurance (src/fenetres.c). Fermé par défaut : sans
 * MH_MAINTENANCE_DIR, chaque route répond 403 feature_disabled, après le contrôle du compte.
 *
 *   GET  /api/v1/maintenance/windows             personnel (require_staff)
 *   POST /api/v1/maintenance/windows             administrateur
 *   POST /api/v1/maintenance/windows/{id}/cancel administrateur
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "comptes.h"
#include "db.h"
#include "fenetres.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

#define FERME "fenêtres de maintenance fermées sur ce hub (MH_MAINTENANCE_DIR pour les ouvrir)"

static bool require_enabled(mh_ctx *c)
{
	if (c->app->cfg.maintenance_dir)
		return true;
	mh_api_error(c, MH_E_DISABLED, nullptr, FERME, 0);
	return false;
}

/* Compte vérifié (personnel ou administrateur) puis fonction ouverte ; la connexion à la base
 * est rendue aussitôt (le reste ne la touche pas). Vrai si la route peut continuer, avec
 * l'auteur « backoffice:<compte> » dans `par`. */
/* `qui` : numéro du compte, pour le journal (le nom n'y va pas : audit de conservation, D4). */
static bool entree(mh_ctx *c, bool admin, char par[MH_FEN_PAR_MAX], int64_t *qui)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return false;
	mh_user u;
	bool ok = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	ok = (admin ? mh_require(c, &u, MH_ROLE_ADMIN) : mh_staff(c, &u)) && require_enabled(c);
	if (ok) {
		mh_fen_par(u.name, u.name_len, par);
		*qui = u.id;
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
	return ok;
}

static void repondre(mh_ctx *c, int status, const mh_fenetre *f, int64_t maintenant)
{
	json_t *j = mh_fen_json(f, maintenant);
	if (j)
		mh_resp_json(c, status, j);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

/* GET /api/v1/maintenance/windows : {enabled, dir_writable, windows} (triées par début). */
void mh_h_c_seul_maintenance_list(mh_ctx *c)
{
	char par[MH_FEN_PAR_MAX];
	int64_t qui = 0;
	if (!entree(c, false, par, &qui))
		return;
	const char *dir = c->app->cfg.maintenance_dir;
	char err[512];
	mh_fenetres l;
	if (mh_fen_lire(dir, &l, err, sizeof err) != 0) {
		mh_error("fenêtres de maintenance : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	int64_t maintenant = (int64_t)time(nullptr);
	json_t *arr = json_array();
	for (size_t i = 0; arr && i < l.n; i++)
		if (json_array_append_new(arr, mh_fen_json(&l.v[i], maintenant)) != 0) {
			json_decref(arr);
			arr = nullptr;
		}
	mh_fenetres_free(&l);
	json_t *doc = arr ? json_pack("{s:b, s:b, s:o}", "enabled", 1, "dir_writable", mh_fen_inscriptible(dir) ? 1 : 0,
				      "windows", arr)
			  : nullptr;
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

static const char *const KINDS[] = {"routeur_unifi", "box_internet", "electricite", "autre"};
static const char *const SCOPES[] = {"deux", "hub", "station"};

/* POST /api/v1/maintenance/windows : {start?, end?, duration_min?, kind, scope, reason?} → 201 et
 * la fenêtre. Début absent : maintenant ; fin absente : début + duration_min (30 par défaut). */
void mh_h_c_seul_maintenance_create(mh_ctx *c)
{
	char par[MH_FEN_PAR_MAX];
	int64_t qui = 0;
	if (!entree(c, true, par, &qui))
		return;
	enum { START, END, DURATION, KIND, SCOPE, REASON, NF };
	mh_field f[NF] = {
	    [START] = {.name = "start", .type = MH_T_OPT_UTC, .dflt = true},
	    [END] = {.name = "end", .type = MH_T_OPT_UTC, .dflt = true},
	    [DURATION] = {.name = "duration_min", .type = MH_T_OPT_I64, .dflt = true},
	    [KIND] = {.name = "kind", .type = MH_T_ENUM, .variants = KINDS, .nvariants = 4},
	    [SCOPE] = {.name = "scope", .type = MH_T_ENUM, .variants = SCOPES, .nvariants = 3},
	    [REASON] = {.name = "reason", .type = MH_T_OPT_STR, .dflt = true},
	};
	if (mh_body(c, "NewWindow", f, NF) != 0)
		return;
	mh_fenetre w = {0};
	mh_buf motif;
	mh_buf_init(&motif, 4096);
	int64_t maintenant = (int64_t)time(nullptr);
	w.declaree = maintenant;
	w.debut = f[START].present ? f[START].i : maintenant;
	if (f[END].present && f[DURATION].present) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "end ou duration_min, pas les deux", 0);
		goto out;
	}
	if (f[END].present) {
		w.fin = f[END].i;
	} else {
		int64_t min = f[DURATION].present ? f[DURATION].i : 30, s;
		if (ckd_mul(&s, min, (int64_t)60) || ckd_add(&w.fin, w.debut, s)) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "duration_min : durée hors de la plage permise", 0);
			goto out;
		}
	}
	snprintf(w.type, sizeof w.type, "%s", KINDS[f[KIND].i]);
	snprintf(w.portee, sizeof w.portee, "%s", SCOPES[f[SCOPE].i]);
	if (f[REASON].present && mh_fen_motif_normal(f[REASON].s, f[REASON].len, &motif) != 0) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "motif trop long (200 caractères au plus)", 0);
		goto out;
	}
	/* Un octet nul (« \u0000 ») est un caractère de contrôle : refusé par mh_fen_valider, qui
	 * lit la longueur ; le texte n'est copié qu'après. */
	const char *refus = mh_fen_valider(maintenant, w.debut, w.fin, w.type, w.portee, motif.data ? motif.data : "",
					   motif.len);
	if (refus) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	w.motif = strdup(motif.data ? motif.data : "");
	w.par = strdup(par);
	if (!w.motif || !w.par) {
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	char err[512];
	int r = mh_fen_declarer(c->app->cfg.maintenance_dir, &w, err, sizeof err);
	if (r == 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, err, 0);
	} else if (r != 0) {
		mh_error("fenêtres de maintenance : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		mh_info("fenêtre de maintenance %s déclarée par le compte n° %lld", w.id, (long long)qui);
		repondre(c, 201, &w, maintenant);
	}
out:
	mh_fenetre_free(&w);
	mh_buf_free(&motif);
	mh_fields_free(f, NF);
}

/* POST /api/v1/maintenance/windows/{id}/cancel : 404 id inconnu, 409 déjà annulée, 200 et la
 * fenêtre (annulée avant son début : « annulee » ; pendant : terminée maintenant). */
void mh_h_c_seul_maintenance_cancel(mh_ctx *c)
{
	char par[MH_FEN_PAR_MAX];
	int64_t qui = 0;
	if (!entree(c, true, par, &qui))
		return;
	size_t n = 0;
	const char *id = mh_param_len(c, "id", &n);
	if (!id || !mh_fen_id_valide(id, n)) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
		return;
	}
	int64_t maintenant = (int64_t)time(nullptr);
	mh_fenetre w = {0};
	char err[512];
	int r = mh_fen_annuler(c->app->cfg.maintenance_dir, id, maintenant, par, &w, err, sizeof err);
	if (r == MH_FEN_INCONNUE) {
		mh_api_error(c, MH_E_NOT_FOUND, nullptr, nullptr, 0);
	} else if (r == MH_FEN_DEJA_ANNULEE) {
		mh_api_error(c, MH_E_CONFLICT, nullptr, "fenêtre déjà annulée", 0);
	} else if (r != 0) {
		mh_error("fenêtres de maintenance : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
	} else {
		mh_info("fenêtre de maintenance %s annulée par le compte n° %lld", w.id, (long long)qui);
		repondre(c, 200, &w, maintenant);
	}
	mh_fenetre_free(&w);
}
