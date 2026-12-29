/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Veille du hub par la machine (deploy/host/veille-hub.py) : lecture de data/host/veille.json, pour dire
 * dans Vigie si quelqu'un sera prévenu quand le hub ou sa base s'arrêtent. Propre au hub C. Le dossier
 * est inscriptible par un conteneur : le fichier n'est pas cru, chaque valeur est contrôlée.
 */
#ifndef MH_VEILLE_H
#define MH_VEILLE_H

#include <jansson.h>
#include <stdint.h>

#include "compat.h"

#define MH_VEILLE_FICHIER "veille.json"
#define MH_VEILLE_MAX 1024
#define MH_VEILLE_SILENCE_S 900 /* relevé écrit toutes les 5 min au moins */

/* {etat, canaux, envoi_ok, envoi_at} d'un relevé lu (nullptr : illisible), à l'instant `now`. « etat » :
 * active, eteinte (aucun canal réglé), muette (relevé trop vieux) ou illisible. nullptr : mémoire. */
NODISCARD json_t *mh_veille_vue(const json_t *releve, int64_t now);
/* Lit `dossier`/veille.json (ni lien, ni tube) ; fichier absent : « absente ». */
NODISCARD json_t *mh_veille_lire(const char *dossier, int64_t now);

#endif
