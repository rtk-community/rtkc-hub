/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Programmes extérieurs du hub (Système › Mises à jour, « Programmes utilisés »), propre au hub C.
 * La machine les relève (deploy/host/programmes.py) dans updates.json, sous « programs ». Le relevé
 * passe par un dossier où un conteneur écrit : il n'est pas cru, chaque valeur est contrôlée.
 */
#ifndef MH_PROGRAMMES_H
#define MH_PROGRAMMES_H

#include <jansson.h>
#include <stdint.h>

#define MH_PROGRAMMES_N 8
#define MH_PROGRAMMES_ANCIEN_S 3600 /* relevé toutes les 5 min, transmis toutes les 10 */

/* Même date d'inventaire pour les programmes et le pare-feu. Date illisible ou trop
 * éloignée dans le futur = mesure dont on ne peut pas se servir. */
bool mh_inventaire_ancien(const json_t *at, int64_t now_ns);

/* Remplace, dans `state` (réponse de GET /api/v1/host), updates.programs par sa vue contrôlée :
 *   {"debian_auto": bool|null, "stale": bool, "items": [les MH_PROGRAMMES_N programmes, ordre fixe :
 *     {"id", "state": "on"|"idle"|"off"|"paused"|"restarting"|null, "version": texte|null, "source": "running"|"planned"|"container"|null,
 *      "by": "hub"|"setting"|"image"|null}]}
 * Valeur manquante, inconnue ou mal formée : null. « stale » : updates.at de plus d'une heure, dans le
 * futur ou illisible. Relevé absent ou d'une autre forme : la clé est retirée. */
void mh_programmes_vue(json_t *state, int64_t now_ns);

#endif
