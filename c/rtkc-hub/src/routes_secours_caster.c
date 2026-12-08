/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * État de la bascule du caster (décideur `caster-bascule` du dépôt du caster, docs/bascule.md),
 * PROPRE AU HUB C (ROUTES_C_SEUL de tools/routes_rust.py ; le hub Rust répond 404).
 *
 *   GET /api/v1/bascule/caster   personnel (require_staff)
 *
 * LECTURE SEULE. Fermée par défaut : sans MH_SECOURS_CASTER_ETAT (chemin absolu du fichier d'état
 * du décideur), 403 feature_disabled après le contrôle du compte. Le hub ne lance pas le décideur,
 * n'écrit pas son fichier, ne touche ni au DNS ni au caster : il montre ce que le décideur a écrit,
 * relu strictement (secours_caster.c), avec l'âge du fichier (un décideur arrêté se voit).
 *
 * Réponse : {enabled: true, present: bool, age_s: entier ou null, state: objet ou null}.
 * Fichier absent : present false. Fichier illisible ou refusé : 409, jamais de valeur inventée.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "comptes.h"
#include "db.h"
#include "log.h"
#include "outils_routes.h"
#include "routes.h"
#include "secours_caster.h"

#include "mh_common.h"

#define FERME "état de la bascule du caster fermé sur ce hub (MH_SECOURS_CASTER_ETAT pour l'ouvrir)"

static bool entree(mh_ctx *c)
{
	mh_db *db = mh_db_or_500(c);
	if (!db)
		return false;
	mh_user u;
	bool ok = false;
	if (mh_auth_user(c, db, &u) != 0)
		goto out;
	ok = mh_staff(c, &u);
	if (ok && !c->app->cfg.secours_caster_etat) {
		mh_api_error(c, MH_E_DISABLED, nullptr, FERME, 0);
		ok = false;
	}
	mh_user_free(&u);
out:
	mh_db_release(c->app->db, db);
	return ok;
}

/* 1 : lu (texte, n, mtime) ; 0 : absent ; -1 : illisible (pas un fichier ordinaire, lien, trop
 * grand, erreur de lecture). */
static int lire(const char *chemin, char *texte, size_t taille, size_t *n, time_t *mtime)
{
	int fd = open(chemin, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT ? 0 : -1;
	struct stat st;
	int rc = -1;
	*n = 0;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || (size_t)st.st_size > taille)
		goto out;
	while (*n < taille) {
		ssize_t k = read(fd, texte + *n, taille - *n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0)
			goto out;
		if (k == 0)
			break;
		*n += (size_t)k;
	}
	*mtime = st.st_mtime;
	rc = *n > 0 && *n <= taille ? 1 : -1;
out:
	close(fd);
	return rc;
}

void mh_h_c_seul_secours_caster(mh_ctx *c)
{
	if (!entree(c))
		return;
	char texte[MH_SC_FICHIER_MAX + 1];
	size_t n = 0;
	time_t mtime = 0;
	int lu = lire(c->app->cfg.secours_caster_etat, texte, MH_SC_FICHIER_MAX + 1, &n, &mtime);
	if (lu == 0) {
		json_t *doc = json_pack("{s:b, s:b, s:n, s:n}", "enabled", 1, "present", 0, "age_s", "state");
		if (doc)
			mh_resp_json(c, 200, doc);
		else
			mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
		return;
	}
	json_t *etat = nullptr;
	char err[160];
	if (lu < 0 || n > MH_SC_FICHIER_MAX || mh_sc_analyser(texte, n, &etat, err, sizeof err) != 0) {
		if (lu < 0 || n > MH_SC_FICHIER_MAX)
			snprintf(err, sizeof err, "fichier illisible ou trop grand");
		mh_error("état de la bascule du caster : %s", err);
		mh_api_error(c, MH_E_CONFLICT, nullptr, "fichier d'état du décideur illisible sur le hub", 0);
		return;
	}
	time_t maintenant = time(nullptr);
	json_int_t age = maintenant >= mtime ? (json_int_t)(maintenant - mtime) : 0;
	json_t *doc = json_pack("{s:b, s:b, s:I, s:o}", "enabled", 1, "present", 1, "age_s", age, "state", etat);
	if (doc)
		mh_resp_json(c, 200, doc);
	else
		mh_api_error(c, MH_E_INTERNAL, nullptr, nullptr, 0);
}
