/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des écarts des sources SSR au combiné (page SSR), PROPRE AU HUB C :
 * GET /api/v1/ssr/history?hours=H&source_id=N.
 *
 *   hours      1 à 4368 (182 jours ; 24 par défaut) : les H dernières heures
 *   source_id  une source (ssr_sources.id), sinon toutes
 *
 * Lit la table ssr_deviation (collecte « ssr_ecarts », éteinte par défaut, collecte.h), remplie
 * chaque minute par mh-poller. Pas des points : 60 s jusqu'à 24 h, puis 60 s × ⌈H / 24⌉ (1 440
 * points au plus par source), moyenne de chaque pas.
 */
#ifndef MH_DONNEES_SSR_H
#define MH_DONNEES_SSR_H

#include <stddef.h>
#include <stdint.h>

#include "app.h"
#include "compat.h"

enum { MH_SSRH_HEURES_MAX = 4368, MH_SSRH_HEURES_DEFAUT = 24 };

typedef struct {
	int64_t heures;
	int64_t source_id; /* 0 : toutes */
	int64_t pas_s;	   /* pas des points, en secondes */
} mh_ssrh_params;

/* Pas des points pour `heures` heures (1 à MH_SSRH_HEURES_MAX). */
NODISCARD int64_t mh_ssrh_pas(int64_t heures);

/* Lit la requête : 0, ou -1 et la réponse 400 écrite. */
NODISCARD int mh_ssrh_params_lire(mh_ctx *c, mh_ssrh_params *p);

#endif
