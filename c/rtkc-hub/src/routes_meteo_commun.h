/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ce que les routes des sources météo (routes_meteo_sources.c) prêtent aux autres routes du hub C : des
 * lectures, sans appel sortant ni écriture, et l'oubli de l'accord d'une base qui change de propriétaire.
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
/* L'accord du propriétaire est-il exigé avec cette source ? Faux seulement pour le serveur inclus dans le hub. */
NODISCARD bool mh_meteo_accord_requis(const mh_meteo_reglage *g);
/* Mention d'origine de la source choisie, ou null JSON. */
NODISCARD json_t *mh_meteo_attribution(const mh_meteo_reglage *g);

/* Verrou unique des accords, tenu jusqu'à la fin de la transaction : à prendre AVANT toute ligne (compte, base,
 * réglage) par qui donne ou efface un accord, et par qui range une valeur reçue. Deux bases de la même case ne se
 * croient donc jamais couvertes l'une par l'autre, une valeur ne revient pas après un accord effacé, et deux
 * demandes ne se bloquent pas l'une l'autre. Faux : base en échec, annuler. */
NODISCARD bool mh_meteo_accords_verrouiller(mh_db *db);

/* La base `mp` va changer de propriétaire (ou ne plus en avoir) : l'accord donné par l'ancien est effacé, avec
 * les valeurs de sa case si aucune autre base avec accord n'y est ; noté au journal (`acteur`). Rien si la base
 * n'a pas d'accord. À appeler DANS la transaction du changement, ouverte
 * par mh_meteo_accords_verrouiller, avant toute écriture de la position de la base
 * (la case se calcule sur la position encore en vigueur). Vrai si tout s'est bien passé ; faux : annuler. */
NODISCARD bool mh_meteo_accord_oublier(mh_db *db, const char *mp, int64_t acteur);

#endif
