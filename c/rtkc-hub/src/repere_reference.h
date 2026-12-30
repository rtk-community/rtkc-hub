/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Repère, date et vitesse de la position de référence d'une base, PROPRES AU HUB C (migration
 * reference_repere_date, docs/hub-c/point-reference.md).
 *
 * Chaque base qui a une position dit son repère : changer REF_FRAME ensuite ne change le sens d'aucune
 * position enregistrée.
 */
#ifndef MH_REPERE_REFERENCE_H
#define MH_REPERE_REFERENCE_H

#include "db.h"

/* Année décimale d'une date de position : bornes de la saisie et de la base (la saisie refuse aussi
 * une date à venir). */
#define MH_REF_EPOQUE_MIN 1980.0
/* Vitesse, par axe, en mètres par an : au-delà, ce sont des millimètres. */
#define MH_REF_VITESSE_MAX 0.5

/* Repère en vigueur (REF_FRAME, règle de mh_ppp_frame_of) noté pour les positions à venir ; écrit dans
 * chaque base qui a une position et aucun repère, sans toucher à updated_at. À appeler à chaque
 * démarrage, après les migrations : rien à faire si tout est écrit. */
void mh_repere_demarrage(mh_db *db);

/* Date de la position : $1 = base, $2 = date, $3 à $5 = vitesse (NULL : inconnue). À lancer APRÈS
 * l'écriture de la position, qui les efface. Aucune ligne : la base n'a pas de position. */
#define SQL_REPERE_DATER                                                                           \
	"UPDATE bases SET ref_epoch = $2, ref_vx = $3, ref_vy = $4, ref_vz = $5, updated_at = now()" \
	" WHERE mountpoint = $1 AND ref_x IS NOT NULL"

/* Date d'une position prise dans un levé ($2) : milieu de l'enregistrement, seul instant de ses
 * coordonnées (survey.c, epoch_year). Absente ou invraisemblable : la date reste inconnue. */
#define SQL_REPERE_DATER_LEVE                                                                      \
	"UPDATE bases b SET ref_epoch = l.an FROM (SELECT CASE WHEN jsonb_typeof(s.result->'epoch_year')" \
	" = 'number' THEN (s.result->>'epoch_year')::float8 END AS an FROM abs_surveys s WHERE s.id = $2) l" \
	" WHERE b.mountpoint = $1 AND b.ref_x IS NOT NULL AND l.an BETWEEN 1980 AND 2200"

#endif
