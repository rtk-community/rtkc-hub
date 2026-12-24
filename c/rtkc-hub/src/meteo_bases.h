/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * « Bases couvertes » (Réseau › Météo et ionosphère), PROPRE AU HUB C : comptes des cases, budget
 * d'appels et texte du rappel aux propriétaires. Fonctions pures, sans base ni réseau ; les routes sont
 * dans routes_meteo_bases.c.
 */
#ifndef MH_METEO_BASES_H
#define MH_METEO_BASES_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "meteo_sources.h"

/* Cadence prévue du relevé de chaque case (3 h, soit 8 appels par case et par jour) ; un propriétaire
 * reçoit au plus un rappel par période de 7 jours. */
enum { MH_MBASES_CADENCE_S = 10800, MH_MBASES_RAPPEL_JOURS = 7 };

typedef struct {
	mh_meteo_cellule c;
	size_t bases; /* bases avec accord dans cette case */
	bool servie;  /* case portée par le quota du jour */
} mh_mbases_case;

/* Cases portées par un quota : partie entière de 0,9 × quota du jour × cadence ÷ 86 400. */
uint32_t mh_mbases_cases_max(uint32_t quota_jour);
/* Appels par jour nécessaires pour relever `cases` cases à la cadence prévue. */
uint64_t mh_mbases_appels_jour(size_t cases);

/* Cases distinctes des `n` cellules (même pas ; `cel` est trié sur place) et, au plus `max`, celles qui
 * sont servies : d'abord les cases qui ont le plus de bases, puis dans l'ordre de la case (latitude, puis
 * longitude). *out est alloué (à libérer), rangé dans l'ordre des cases ; nul et *no = 0 si n = 0.
 * 0, ou -1 (mémoire). */
NODISCARD int mh_mbases_cases(mh_meteo_cellule *cel, size_t n, uint32_t max, mh_mbases_case **out, size_t *no);
/* Case de la cellule dans ce tableau, ou nul. */
NODISCARD const mh_mbases_case *mh_mbases_trouver(const mh_mbases_case *v, size_t n, const mh_meteo_cellule *c);

/* Objet et corps du rappel (terminés par un nul) à un propriétaire qui a `bases` bases sans accord ;
 * `url` : adresse publique du hub, ou nul. Le courriel ne donne aucun accord et ne contient aucun lien qui
 * le donnerait : il mène à la page Bases, où le propriétaire choisit. 0, ou -1 (mémoire). */
NODISCARD int mh_mbases_courriel(uint64_t bases, const char *url, mh_buf *objet, mh_buf *corps);

#endif
