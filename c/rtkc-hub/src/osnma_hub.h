/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * OSNMA en lecture seule, côté hub (PROPRE AU HUB C ; le hub Rust répond 404 à la route et refuse la
 * clé `osnma` de la télémétrie). La Station lit l'état d'authentification Galileo OSNMA que son
 * récepteur calcule, et le joint à sa télémétrie quand son réglage est actif ET que le hub annonce
 * la fonction (`features` de GET /api/v1/station/status). Le hub ne calcule rien : il vérifie la
 * forme de ce qu'il reçoit, le garde avec la télémétrie, lève ou résout une alerte, et l'affiche
 * (GET /api/v1/osnma, page Vigie « OSNMA »). Aucune commande n'est jamais envoyée à une Station
 * ou à un récepteur. Aucune donnée personnelle : un état et des numéros de satellites.
 */
#ifndef MH_OSNMA_HUB_H
#define MH_OSNMA_HUB_H

#include <stdbool.h>
#include <stddef.h>

#include <jansson.h>

#include "compat.h"
#include "db.h"

/* Nom de la fonction dans `features`. */
#define MH_OSNMA_FEATURE "osnma"

/* Vérifie la forme de la clé `osnma` d'une télémétrie : objet de clés connues seulement (state,
 * code, age_s, since_s, authenticated_sats, spoofed_sats, time_delta_s, alert), `state` et `alert`
 * obligatoires, valeurs bornées. 0 si valide ; sinon -1 et *why (texte statique en français). */
NODISCARD int mh_osnma_check(const json_t *v, const char **why);

typedef enum { MH_OSNMA_NONE = 0, MH_OSNMA_WARNING = 1, MH_OSNMA_CRITICAL = 2 } mh_osnma_niveau;

/* Alerte à lever pour cet état (déjà vérifié par mh_osnma_check) : niveau (NONE : rien à lever),
 * message en français et données JSON (texte, à libérer par free) dans les tampons donnés. */
mh_osnma_niveau mh_osnma_alerte(const json_t *osnma, const char *mountpoint, char *msg, size_t msg_n, char **data);

/* Reçu avec une télémétrie (osnma : nullptr si la clé manque) : lève l'alerte « osnma:<base> » (clé
 * unique par base) si l'état en demande une, la résout sinon. N'échoue jamais (une alerte non enregistrée est journalisée). */
void mh_osnma_telemetrie(mh_db *db, const char *mountpoint, const json_t *osnma);
#endif
