/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Messages RTCM par type (pages Vigie), PROPRE AU HUB C :
 * GET /api/v1/stats/rtcm/counts?hours=H&mountpoint=MP.
 *
 *   hours       1 à 4368 (182 jours ; 1 par défaut) : les H dernières heures entières, l'heure en
 *               cours comprise
 *   mountpoint  une base suivie par le contrôle qualité (un propriétaire n'a droit qu'aux siennes)
 *
 * Lit les tables rtcm_counts et rtcm_observed (collecte « rtcm », éteinte par défaut, collecte.h),
 * remplies par mh-qc à chaque fenêtre de 10 s. Collecte éteinte : enabled false, by_type vide.
 */
#ifndef MH_DONNEES_RTCM_H
#define MH_DONNEES_RTCM_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_RTCM_HEURES_MAX = 4368, MH_RTCM_HEURES_DEFAUT = 1 };

typedef struct {
	int64_t heures;
	char *mountpoint; /* alloué, ou nullptr */
} mh_rtcm_params;

/* Lit la requête : 0, ou -1 et la réponse 400 écrite. À libérer par mh_rtcm_params_free. */
NODISCARD int mh_rtcm_params_lire(mh_ctx *c, mh_rtcm_params *p);
void mh_rtcm_params_free(mh_rtcm_params *p);

#endif
