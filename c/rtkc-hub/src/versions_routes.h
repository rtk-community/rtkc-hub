/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Versions publiées et mise à jour du hub : ce que les autres routes demandent à routes_versions.c. */
#ifndef MH_VERSIONS_ROUTES_H
#define MH_VERSIONS_ROUTES_H

#include <jansson.h>

#include "app.h"
#include "compat.h"
#include "db.h"

/* La version `etiquette` est-elle celle que ce hub montre ou annonce, installable ici ? 1, 0, ou -1. */
NODISCARD int mh_versions_installable(mh_db *db, const char *etiquette);
/* Avant de livrer une demande à l'agent : retire « hub-update@… » si la version n'est plus proposée ici. */
void mh_versions_revoir_demande(mh_db *db);
/* Au relevé de l'agent : close la recherche demandée si le dépôt a été interrogé depuis. */
void mh_versions_relevees(mh_db *db, const json_t *updates);

/* Pendant une mise à jour du hub : 409 avec `pourquoi`, et vrai. */
NODISCARD bool mh_maj_refuser(mh_ctx *c, const char *pourquoi);
/* Le même refus, et aussi quand une mise à jour du hub est demandée et attend la machine : une autre
 * action prendrait sa place sans un mot. Vrai aussi après une erreur de la base (réponse faite). */
NODISCARD bool mh_maj_refuser_action(mh_ctx *c, mh_db *db);
#define MH_MAJ_REFUS "refusé : le hub se met à jour. À redemander quand le bandeau dira « terminée »."

#endif
