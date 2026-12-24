/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ce que les routes des sources météo (routes_meteo_sources.c) prêtent aux autres routes météo du hub C :
 * lectures seulement, aucun appel sortant, aucune écriture.
 */
#ifndef MH_ROUTES_METEO_COMMUN_H
#define MH_ROUTES_METEO_COMMUN_H

#include <jansson.h>

#include "compat.h"
#include "comptes.h"
#include "db.h"
#include "meteo_sources.h"

/* Préfixe des accords dans settings, et valeur d'un accord donné : toute autre valeur vaut « pas d'accord ». */
#define MH_METEO_CLE_ACCORD "meteo:accord:"

/* Connexion et compte (équipe, ou administrateur avec `admin`), ou nul et la réponse écrite. */
NODISCARD mh_db *mh_meteo_entree(mh_ctx *c, mh_user *u, bool admin);
/* Réglage des sources : 0 (illisible : tout est éteint), ou -1 (base en échec). */
NODISCARD int mh_meteo_reglage_charger(mh_db *db, mh_meteo_reglage *g);
/* Pourquoi la météo n'est pas proposée sur ce hub, ou nul si elle l'est. */
NODISCARD const char *mh_meteo_absente(const mh_meteo_reglage *g);
/* Mention d'origine de la source choisie, ou null JSON. */
NODISCARD json_t *mh_meteo_attribution(const mh_meteo_reglage *g);

#endif
