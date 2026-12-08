/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durées de conservation de la base du hub C, PROPRE AU HUB C (audit de conservation, écarts G1,
 * G2 et G10 ; décisions D1 et D3 du propriétaire du 08/12/2026).
 *
 * Plafond dur : 182 jours (jamais 183), pour tout ce que purge mh_db_purge. Le réglage du
 * back-office (table `settings`, clé « conservation:jours », {"jours": N}) ne peut que le baisser :
 * de 1 à 182 jours ; absent ou illisible, le plafond vaut 182.
 *
 *   séries (RETENTION_DAYS = R) et sessions des clients : min(R, plafond)
 *   sessions des sources, alertes résolues, signalements fermés : min(4 × R, plafond)
 *   tables à identifiant : plafond
 *   alertes non résolues : max(plafond, 30) (plancher : décision du propriétaire du 10/12/2026)
 *
 * R inférieur à 1 : séries refusées (0), comme avant ; les tables à identifiant sont purgées
 * quand même. R supérieur à 182 : ramené au plafond, avec un avertissement.
 */
#ifndef MH_CONSERVATION_H
#define MH_CONSERVATION_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum { MH_CONSERVATION_MAX_JOURS = 182, MH_CONSERVATION_PLANCHER_ALERTES = 30, MH_CONSERVATION_REGLAGE_MAX = 256 };

#define MH_CONSERVATION_CLE "conservation:jours"

typedef struct {
	int32_t plafond; /* réglage du back-office, ou 182 */
	int32_t series;  /* min(R, plafond) ; 0 si R < 1 (séries non purgées) */
	int32_t longues; /* min(4 × R, plafond) ; 0 si R < 1 */
	int32_t alertes_ouvertes; /* max(plafond, 30) : alertes non résolues */
	bool r_ramenee;  /* R > 182 : ramené au plafond dur */
} mh_conservation;

/* Vrai si 1 ≤ j ≤ 182. */
bool mh_conservation_jours_valides(int64_t j);

/* `reglage` : jours du back-office, 0 s'il est absent ; hors de 1..182, il est ignoré. */
void mh_conservation_calculer(int64_t retention_days, int64_t reglage, mh_conservation *out);

/* Valeur de la clé en base (texte JSON, au plus MH_CONSERVATION_REGLAGE_MAX octets) :
 * {"jours": N}, N entier de 1 à 182. Faux sinon (*jours inchangé). */
NODISCARD bool mh_conservation_reglage_lire(const char *txt, size_t n, int32_t *jours);

#endif
