/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers simultanés (pages Vigie), PROPRE AU HUB C. Calculé de la table `traffic` (colonne
 * clients_max, écrite chaque minute par mh-poller) : aucune donnée nouvelle n'est collectée.
 *
 *   GET /api/v1/stats/network/concurrent?hours=H&mountpoint=MP
 *       hours 1 à 168 (24 par défaut) ; un point par minute jusqu'à 24 h, au-delà le plus haut de
 *       chaque tranche de mh_simult_pas(H) minutes (1 440 points au plus).
 *   GET /api/v1/stats/network/peaks?days=J&mountpoint=MP
 *       days 1 à 182 (30 par défaut) : le pic de chaque jour UTC.
 *
 * Personnel : tout ; propriétaire : une de ses bases (mountpoint obligatoire).
 * Paramètres hors bornes ramenés dans les bornes, comme les autres routes de statistiques.
 */
#ifndef MH_DONNEES_SIMULTANES_H
#define MH_DONNEES_SIMULTANES_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_SIMULT_HEURES_MAX = 168, MH_SIMULT_JOURS_MAX = 182, MH_SIMULT_POINTS_MAX = 1440 };

typedef struct {
	bool par_jour;     /* route des pics par jour */
	int64_t heures;    /* concurrent : 1 à 168 */
	int64_t pas_min;   /* concurrent : minutes par point */
	int64_t jours;     /* peaks : 1 à 182 */
	char *mountpoint;  /* alloué, ou nullptr */
} mh_simult_params;

/* Lit la requête : 0, ou -1 et la réponse 400 écrite. À libérer par mh_simult_params_free. */
NODISCARD int mh_simult_params_lire(mh_ctx *c, mh_simult_params *p, bool par_jour);
void mh_simult_params_free(mh_simult_params *p);

/* Nom de point de montage permis (règle de castercfg : 1 à 100 caractères [A-Za-z0-9_.-]). */
NODISCARD bool mh_simult_mountpoint_ok(const char *s, size_t n);

/* Minutes par point pour une fenêtre de `heures` heures : la plus petite valeur qui tient la
 * fenêtre en MH_SIMULT_POINTS_MAX points (1 jusqu'à 24 h, 7 pour 168 h). */
NODISCARD int64_t mh_simult_pas(int64_t heures);

#endif
