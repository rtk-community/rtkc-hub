/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pages publiques Vigie du hub C : routes (routes_publiques.c) et lecture des données de chaque page
 * dans la base (publiques_donnees.c). Voir publiques.h pour le cœur (rendu, cache, limite de visites).
 */
#ifndef MH_ROUTES_PUBLIQUES_H
#define MH_ROUTES_PUBLIQUES_H

#include <stddef.h>

#include "compat.h"
#include "config.h"
#include "db.h"
#include "publiques.h"

/* Clé de la table settings : {clé du réglage: valeur} (publiques.h, mh_pub_reglages_desc). */
#define MH_PUBLIQUES_CLE "pages_publiques"
/* Nom de l'exploitant (chaîne JSON, règles du nom du hub, nom_hub.h), nommé par le badge des coûts
 * de /bilan ; absent : « l'administrateur ». */
#define MH_PUBLIQUES_EXPLOITANT_CLE "pages_publiques.exploitant"

/* Ce qu'une lecture garde vivant jusqu'au calcul de la page (réponses de la base, tableaux). */
#define MH_PUBLIQUES_LOT_MAX 8
typedef struct {
	PGresult *res[MH_PUBLIQUES_LOT_MAX];
	size_t nres;
	void *mem[MH_PUBLIQUES_LOT_MAX];
	size_t nmem;
} mh_publiques_lot;

/* Remplit `d` pour la demande `q` (`cfg` : services offerts par ce hub) (le nom du hub et l'heure sont déjà posés). 0 : prêt ; 1 : rien à
 * montrer (404) ; -1 : base en échec (503). Ce qui est lu reste dans `lot` jusqu'à
 * mh_publiques_lot_liberer. */
NODISCARD int mh_publiques_donnees(mh_db *db, const mh_config *cfg, const mh_pub_requete *q, mh_pub_donnees *d,
				   mh_publiques_lot *lot);
void mh_publiques_lot_liberer(mh_publiques_lot *lot);

/* Réglages gardés (défauts, puis la clé MH_PUBLIQUES_CLE). 0, ou -1 si la base refuse. */
NODISCARD int mh_publiques_reglages_lire(mh_db *db, mh_pub_reglages *r);
/* GET /aide : la page Vigie des utilisateurs si le réglage « pages_publiques.aide » est allumé,
 * sinon 404 avec la page « fonction éteinte » (jamais l'ancien manuel : décision du 16/12/2026). */
struct mh_ctx;
void mh_publiques_aide(struct mh_ctx *c);
/* GET /vie-privee : de même avec le réglage « pages_publiques.vie_privee » (jamais l'ancienne
 * page). */
void mh_publiques_vie_privee(struct mh_ctx *c);
/* GET /rover : page Vigie de l'application des rovers si « pages_publiques.rover » est allumé, sinon
 * 404 avec la page « fonction éteinte ». */
void mh_publiques_rover(struct mh_ctx *c);
/* Vrai si /rover est allumée ; avec `nom`, le nom du hub réglé (alloué, nul s'il n'est pas réglé). */
struct mh_app;
NODISCARD bool mh_publiques_rover_allumee(struct mh_app *app, char **nom);
/* Une donnée publiée a changé : la prochaine visite recalcule la page. */
void mh_publiques_oublier(void);

#endif
