/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers distincts et heures servies (pages Vigie), PROPRE AU HUB C :
 * GET /api/v1/stats/rovers/distinct?days=J&mountpoint=MP.
 *
 *   days        1 à 182 (30 par défaut) : les J derniers jours UTC, aujourd'hui compris
 *   mountpoint  une base servie (un propriétaire n'a droit qu'aux siennes)
 *
 * distinct_rovers : empreintes différentes de la table rover_ids_daily (collecte
 * « rovers_distincts », éteinte par défaut, collecte.h) ; null si la collecte est éteinte.
 * served_hours, sessions : sessions de rover (table sessions) qui touchent la fenêtre, durée
 * comptée dans la fenêtre seulement ; calculées de l'existant, toujours rendues.
 */
#ifndef MH_DONNEES_DISTINCTS_H
#define MH_DONNEES_DISTINCTS_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_DISTINCTS_JOURS_MAX = 182, MH_DISTINCTS_JOURS_DEFAUT = 30 };

typedef struct {
	int64_t jours;
	char *mountpoint; /* alloué, ou nullptr */
} mh_distincts_params;

/* Lit la requête : 0, ou -1 et la réponse 400 écrite. À libérer par mh_distincts_params_free. */
NODISCARD int mh_distincts_params_lire(mh_ctx *c, mh_distincts_params *p);
void mh_distincts_params_free(mh_distincts_params *p);

/* Nom de point de montage permis (règle de castercfg : 1 à 100 caractères [A-Za-z0-9_.-]). */
NODISCARD bool mh_distincts_mountpoint_ok(const char *s, size_t n);

#endif
