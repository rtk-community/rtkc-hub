/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Disques qui portent des données du hub, PROPRE AU HUB C : ses propres dossiers, mesurés ici, et ceux que
 * l'agent de la machine donne (« hub_volumes », mh_ha_volumes). Pour l'alerte de la réserve
 * (disque_reserve.h ; mh_check_disques du poller) et GET /health.
 */
#ifndef MH_DISQUES_HUB_H
#define MH_DISQUES_HUB_H

#include <jansson.h>

#include "config.h"
#include "disque_reserve.h"

#define MH_RESERVE_CLE "host:reserve:"
enum { MH_DISQUES_MAX = 16, MH_DISQUE_NOMS_MAX = 160 };

typedef struct {
	mh_place place;
	char noms[MH_DISQUE_NOMS_MAX]; /* dossiers portés, « data/archive, PostgreSQL » */
} mh_disque;

typedef struct {
	mh_disque d[MH_DISQUES_MAX];
	size_t n;
} mh_disques;

/* Un même disque vu d'ici et par l'agent n'a qu'une entrée. */
void mh_disques_locaux(mh_disques *l, const mh_config *cfg);
void mh_disques_volumes(mh_disques *l, const json_t *volumes);
/* Clé et texte de l'alerte de la réserve. */
void mh_disque_cle(const mh_disque *d, char out[64]);
void mh_disque_message(const mh_disque *d, char out[400]);

/* Dernier relevé de l'agent, gardé en mémoire : la base de données peut ne pas pouvoir le ranger. */
void mh_disques_retenir(const json_t *volumes);
/* Un des disques du hub est-il sous la réserve (dossiers du hub, et relevé de moins de 10 min) ? */
NODISCARD bool mh_disques_bas(const mh_config *cfg);

#endif
