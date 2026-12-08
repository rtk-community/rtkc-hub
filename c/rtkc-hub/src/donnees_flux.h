/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Débits par lien (pages Vigie), PROPRE AU HUB C : GET /api/v1/stats/flows?minutes=M.
 * Calculé de la table `traffic` (octets reçus et envoyés par point de montage et par minute,
 * écrite par mh-poller) : rien de nouveau n'est collecté.
 *
 *   minutes  1 à 1 440 (5 par défaut) : débit moyen sur les M dernières minutes
 *
 * Genre de chaque point de montage (`kind`), dans cet ordre :
 *   virtual        point de montage virtuel du caster (dernier relevé, clé caster:virtual),
 *                  la station virtuelle (VBS_MOUNTPOINT) et son amont `<vbs>:vbsd` ;
 *   ssr            sorties du hub : combiné SSR, Ginan, éphémérides (ssr_config) ;
 *   transformation cible d'un relais transformateur (transform_rules) ;
 *   base           base connue du hub (bases) ;
 *   other          le reste.
 *
 * Personnel seulement (tout le réseau).
 */
#ifndef MH_DONNEES_FLUX_H
#define MH_DONNEES_FLUX_H

#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_FLUX_MINUTES_MAX = 1440, MH_FLUX_MINUTES_DEFAUT = 5 };

/* Lit ?minutes= : 0 et *minutes (1 à 1 440), ou -1 et la réponse 400 écrite. */
NODISCARD int mh_flux_params_lire(mh_ctx *c, int64_t *minutes);

#endif
