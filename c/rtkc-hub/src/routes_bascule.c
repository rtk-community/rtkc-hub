/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages du contrôle de bascule (deploy/bascule/controle-bascule.sh), PROPRE AU HUB C
 * (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404). Sans base ni migration : le
 * fichier $MH_BASCULE_DIR/reglages.conf, lu par le script (src/bascule.c). Fermé par défaut : sans
 * MH_BASCULE_DIR, chaque route répond 403 feature_disabled, après le contrôle du compte.
 *
 * Le hub ne lance jamais le script, ne lit le contenu d'aucun relevé et n'en supprime aucun : il
 * montre et enregistre les réglages, et donne le nom et la date des relevés présents.
 *
 *   GET /api/v1/bascule/controle   personnel (require_staff)
 *   PUT /api/v1/bascule/controle   administrateur
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "bascule.h"
#include "comptes.h"
#include "db.h"
#include "fenetres.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"

#include "mh_common.h"

#define FERME "contrôle de bascule fermé sur ce hub (MH_BASCULE_DIR pour l'ouvrir)"

/* Compte vérifié (personnel ou administrateur) puis fonction ouverte ; la connexion à la base
 * est rendue aussitôt (le reste ne la touche pas). */
static bool entree(mh_ctx *c, bool admin, char par[MH_FEN_PAR_MAX])
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return false;
	mh_user u;
	bool ok = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	ok = admin ? mh_require(c, &u, MH_ROLE_ADMIN) : mh_staff(c, &u);
	if (ok && !c->app->cfg.bascule_dir) {
		mh_api_error(c, MH_E_DISABLED, nullptr, FERME, 0);
		ok = false;
	}
	if (ok)
		mh_fen_par(u.name, u.name_len, par);
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
	return ok;
}

static json_t *tables_json(const char *liste)
{
	json_t *a = json_array();
	const char *s = liste;
	while (a && *s) {
		size_t n = strcspn(s, ",");
		if (json_array_append_new(a, json_stringn(s, n)) != 0) {
			json_decref(a);
			return nullptr;
		}
		s += n + (s[n] == ',' ? 1 : 0);
	}
	return a;
}

static json_t *reglages_json(const mh_bascule *r)
{
	json_t *t = tables_json(r->tables_prevues);
	if (!t)
		return nullptr;
	return json_pack("{s:b, s:I, s:I, s:I, s:I, s:I, s:I, s:o}", "actif", r->actif ? 1 : 0, "facteur_docker",
			 (json_int_t)r->facteur_docker, "facteur_sauvegardes", (json_int_t)r->facteur_sauvegardes,
			 "reserve_mo", (json_int_t)r->reserve_mo, "seuil_disque_pct", (json_int_t)r->seuil_disque_pct,
			 "conservation_jours", (json_int_t)r->conservation_jours, "lignes_max_empreinte",
			 (json_int_t)r->lignes_max_empreinte, "tables_prevues", t);
}

/* {enabled, dir_writable, settings, defaults, releves, releves_total, releves_expired} */
static void repondre(mh_ctx *c, const mh_bascule *r)
{
	const char *dir = c->app->cfg.bascule_dir;
	mh_basc_releve *v = calloc(MH_BASC_RELEVES_MAX, sizeof *v);
	json_t *liste = json_array(), *doc = nullptr;
	size_t n = 0, total = 0, perimes = 0;
	char err[512];
	if (!v || !liste)
		goto out;
	if (mh_basc_releves(dir, (int64_t)time(nullptr), r->conservation_jours, v, MH_BASC_RELEVES_MAX, &n, &total,
			    &perimes, err, sizeof err) != 0) {
		mh_error("contrôle de bascule : %s", err);
		goto out;
	}
	for (size_t i = 0; i < n; i++) {
		char h[MH_FEN_HEURE_MAX];
		if (!mh_fen_heure(v[i].cree, h) ||
		    json_array_append_new(liste, json_pack("{s:s, s:s, s:b}", "name", v[i].nom, "created", h, "expired",
							   v[i].perime ? 1 : 0)) != 0)
			goto out;
	}
	mh_bascule d;
	mh_basc_defauts(&d);
	json_t *jr = reglages_json(r), *jd = reglages_json(&d);
	if (jr && jd) {
		doc = json_pack("{s:b, s:b, s:o, s:o, s:o, s:I, s:I}", "enabled", 1, "dir_writable",
				mh_basc_inscriptible(dir) ? 1 : 0, "settings", jr, "defaults", jd, "releves", liste,
				"releves_total", (json_int_t)total, "releves_expired", (json_int_t)perimes);
		if (doc)
			liste = nullptr;
	} else {
		json_decref(jr);
		json_decref(jd);
	}
out:
	free(v);
	json_decref(liste);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}

void mh_h_c_seul_bascule_get(mh_ctx *c)
{
	char par[MH_FEN_PAR_MAX];
	if (!entree(c, false, par))
		return;
	mh_bascule r;
	char err[512];
	if (mh_basc_lire(c->app->cfg.bascule_dir, &r, err, sizeof err) != 0) {
		/* Fichier abîmé (écrit à la main) : dit, jamais remplacé en silence par les défauts. */
		mh_error("contrôle de bascule : %s", err);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "reglages.conf illisible sur le hub : le corriger ou l'enregistrer de nouveau",
			     0);
		return;
	}
	repondre(c, &r);
}

/* PUT : chaque champ est facultatif ; un champ absent garde sa valeur. Un fichier abîmé est
 * remplacé (c'est le moyen de le réparer depuis le back-office) : on part alors des choix
 * recommandés. */
void mh_h_c_seul_bascule_put(mh_ctx *c)
{
	char par[MH_FEN_PAR_MAX];
	if (!entree(c, true, par))
		return;
	enum { ACTIF, F_DOCKER, F_SAUV, RESERVE, SEUIL, CONSERVATION, LIGNES, TABLES, NF };
	mh_field f[NF] = {
	    [ACTIF] = {.name = "actif", .type = MH_T_OPT_BOOL, .dflt = true},
	    [F_DOCKER] = {.name = "facteur_docker", .type = MH_T_OPT_I64, .dflt = true},
	    [F_SAUV] = {.name = "facteur_sauvegardes", .type = MH_T_OPT_I64, .dflt = true},
	    [RESERVE] = {.name = "reserve_mo", .type = MH_T_OPT_I64, .dflt = true},
	    [SEUIL] = {.name = "seuil_disque_pct", .type = MH_T_OPT_I64, .dflt = true},
	    [CONSERVATION] = {.name = "conservation_jours", .type = MH_T_OPT_I64, .dflt = true},
	    [LIGNES] = {.name = "lignes_max_empreinte", .type = MH_T_OPT_I64, .dflt = true},
	    [TABLES] = {.name = "tables_prevues", .type = MH_T_OPT_STRVEC, .dflt = true},
	};
	if (mh_body_deny(c, "ReglagesBascule", f, NF) != 0)
		return;
	const char *dir = c->app->cfg.bascule_dir;
	mh_bascule r;
	char err[512];
	if (mh_basc_lire(dir, &r, err, sizeof err) != 0)
		mh_warn("contrôle de bascule : %s ; réglages repris des choix recommandés", err);
	if (f[ACTIF].present)
		r.actif = f[ACTIF].b;
	int64_t *nombres[] = {[F_DOCKER] = &r.facteur_docker,   [F_SAUV] = &r.facteur_sauvegardes,
			      [RESERVE] = &r.reserve_mo,        [SEUIL] = &r.seuil_disque_pct,
			      [CONSERVATION] = &r.conservation_jours, [LIGNES] = &r.lignes_max_empreinte};
	for (size_t i = F_DOCKER; i <= LIGNES; i++)
		if (f[i].present)
			*nombres[i] = f[i].i;
	if (f[TABLES].present) {
		size_t pos = 0;
		bool ok = f[TABLES].nsv <= MH_BASC_TABLES_N;
		for (size_t i = 0; ok && i < f[TABLES].nsv; i++) {
			size_t l = f[TABLES].svl[i];
			/* Un nom avec une virgule ou un octet nul est refusé ici, avant la copie. */
			ok = l > 0 && l <= MH_BASC_NOM_MAX && mh_basc_tables_valides(f[TABLES].sv[i], l) &&
			     !memchr(f[TABLES].sv[i], ',', l) && pos + l + 2 <= sizeof r.tables_prevues;
			if (!ok)
				break;
			if (i > 0)
				r.tables_prevues[pos++] = ',';
			memcpy(r.tables_prevues + pos, f[TABLES].sv[i], l);
			pos += l;
		}
		if (!ok) {
			mh_api_error(c, MH_E_BAD_REQUEST, nullptr,
				     "tables_prevues : 32 noms de tables au plus (lettres minuscules, chiffres, _)", 0);
			goto out;
		}
		r.tables_prevues[pos] = '\0';
	}
	const char *refus = mh_basc_valider(&r);
	if (refus) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, refus, 0);
		goto out;
	}
	if (mh_basc_enregistrer(dir, &r, err, sizeof err) != 0) {
		mh_error("contrôle de bascule : %s", err);
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		goto out;
	}
	mh_info("contrôle de bascule : réglages enregistrés par %s (actif=%s)", par, r.actif ? "oui" : "non");
	repondre(c, &r);
out:
	mh_fields_free(f, NF);
}
