/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapport de qualité journalier d'une base : lecture des mesures, rapport figé, purge. Propre au hub C,
 * éteint d'origine (règles : rapport_qualite.h). Appelé par mh-poller chaque heure et par « mh-hubctl
 * purge », AVANT la purge : le résumé horaire et la purge du détail viennent après.
 */
#ifndef MH_RAPPORT_QUALITE_DB_H
#define MH_RAPPORT_QUALITE_DB_H

#include <stddef.h>
#include <stdint.h>

#include "config.h"
#include "db.h"
#include "rapport_qualite.h"

/* Réglage en base : absent → éteint ; illisible → éteint et *illisible vrai. 0, ou -1 si erreur. */
NODISCARD int mh_db_rq_reglage(mh_db *db, mh_rq_reglage *r, bool *illisible, char *err, size_t el);

/* Un passage. Allumé : écrit les rapports manquants des jours UTC terminés depuis 5 minutes au moins,
 * de la veille de l'allumage à aujourd'hui, 7 jours en arrière au plus ; un rapport écrit ne change
 * plus. Toujours, même éteint : efface les rapports plus vieux que le plafond de conservation.
 * `arret` (ou nul) : regardé entre deux bases ; les rapports qui manquent sont écrits au passage suivant,
 * à condition que la purge ne passe pas entre-temps. *ecrits : rapports écrits. 0, ou -1 si erreur. */
NODISCARD int mh_db_rq_passage(mh_db *db, const mh_config *cfg, const _Atomic bool *arret, uint64_t *ecrits, char *err,
			       size_t el);

#endif
