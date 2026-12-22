/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Âge des corrections lu dans les GGA des rovers, PROPRE AU HUB C (fiche d'une base, page VBS).
 *
 * Quand les traces des rovers sont gardées (conservation.h : réglage « rovers:traces » ou
 * ROVER_TRACK_HOURS, aucune par défaut), le hub garde un point GGA par minute et par session avec
 * l'âge des corrections (gga_points.diff_age, champ 13 de la phrase GGA). Réglage du back-office
 * « Âge des corrections vu par les rovers » (table `settings`, clé « bases:age_corrections »,
 * {"enabled": bool}), ÉTEINT PAR DÉFAUT. Allumé :
 *   - GET /api/v1/stats/bases/{mp} ajoute `corr_age_median_s` (médiane sur 24 h, secondes, une
 *     décimale), `corr_age_samples` et `corr_age_daily` (historique par jour) ;
 *   - GET /api/v1/vbs/stats ajoute `corr_age_median_s` et `corr_age_samples` (rovers du VBS) ;
 *   - mh-poller range chaque heure complète dans corr_age_hourly (médiane par point de montage
 *     servi), gardée jusqu'au plafond de conservation (182 jours au plus).
 * Éteint : les réponses restent celles du hub Rust, rien n'est rangé, et l'éteindre vide la table.
 *
 * Ce fichier : lecture du réglage (fonction pure, fuzzée) ; les routes sont dans
 * routes_age_corrections.c, le relevé horaire et la purge dans watch_db.c.
 */
#ifndef MH_AGE_CORRECTIONS_H
#define MH_AGE_CORRECTIONS_H

#include <stddef.h>

#include "compat.h"

#define MH_AGEC_CLE "bases:age_corrections"
enum { MH_AGEC_REGLAGE_MAX = 256 };

/* Valeur de la clé en base (texte JSON, MH_AGEC_REGLAGE_MAX octets au plus) : {"enabled": bool}.
 * Vrai et *actif ; faux sinon (*actif inchangé). */
NODISCARD bool mh_agec_reglage_lire(const char *txt, size_t n, bool *actif);

/* Côté base (routes_age_corrections.c). Réglage en vigueur : 1 allumé ; 0 éteint ; -1 absent
 * (éteint) ; -2 base en échec ; -3 valeur illisible (éteint). */
typedef struct mh_db mh_db;
int mh_agec_etat(mh_db *db);

/* Champs ajoutés à la réponse de GET /stats/bases/{mp} (`jours` : son paramètre days) et de
 * GET /vbs/stats (`vbs` : point de montage du VBS), seulement si le réglage est allumé. 0, ou -1
 * (base en échec : l'appelant répond 500). */
typedef struct json_t json_t;
NODISCARD int mh_agec_completer_base(mh_db *db, const char *mp, const char *jours, json_t *obj);
NODISCARD int mh_agec_completer_vbs(mh_db *db, const char *vbs, json_t *obj);

#endif
