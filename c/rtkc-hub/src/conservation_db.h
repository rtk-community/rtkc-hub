/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglage de conservation lu en base (table `settings`, clé « conservation:jours »), propre au hub
 * C (audit de conservation, D1). Partagé par la purge (mh-poller, mh-hubctl) et le back-office.
 */
#ifndef MH_CONSERVATION_DB_H
#define MH_CONSERVATION_DB_H

#include <stddef.h>
#include <stdint.h>

#include "conservation.h"
#include "db.h"

/* Réglage du back-office lu en base, puis durées en vigueur pour `retention_days` (RETENTION_DAYS),
 * remplacé par la durée gardée des statistiques si elle est réglée (out->r, out->r_reglage).
 * Plafond absent : *reglage = 0 ; illisible : 0 et *illisible vrai. 0, ou -1 si la base refuse
 * (err). */
NODISCARD int mh_db_conservation(mh_db *db, int64_t retention_days, mh_conservation *out, int32_t *reglage,
				 bool *illisible, char *err, size_t el);

/* Positions journalières des bases (conservation.h) : durée réglée en base, ou 1 095 jours si le
 * réglage est absent (*regle faux) ou illisible (*illisible vrai). 0, ou -1 si la base refuse. */
NODISCARD int mh_db_positions_bases(mh_db *db, int32_t *jours, bool *regle, bool *illisible, char *err, size_t el);

/* Résume chaque jour UTC terminé de base_ppp pas encore résumé (médiane de x, y, z ; rayon de 6 300
 * à 6 400 km ; 12 lignes au moins : protocole du mouvement, § 1) dans base_position_daily ; un jour
 * déjà résumé ne change plus (idempotent). Lignes ajoutées dans *n. 0, ou -1. */
NODISCARD int mh_db_positions_bases_resumer(mh_db *db, uint64_t *n, char *err, size_t el);

/* Retire de base_position_daily les jours de plus de `jours` jours avant le dernier jour UTC
 * terminé. Lignes retirées ajoutées à *n. 0, ou -1. */
NODISCARD int mh_db_positions_bases_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el);

/* Durée gardée des statistiques (clé « conservation:series_jours ») : *jours = 0 si absente ;
 * illisible ou hors de 7..182 : 0 et *illisible vrai. 0, ou -1 si la base refuse (err). */
NODISCARD int mh_db_conservation_series(mh_db *db, int32_t *jours, bool *illisible, char *err, size_t el);

/* Demandes à l'assistant IA (conservation.h) : réglage lu en base, *reglage = 0 s'il est absent ;
 * illisible : 0 et *illisible vrai. 0, ou -1 si la base refuse (err). */
NODISCARD int mh_db_ia_demandes_reglage(mh_db *db, int32_t *reglage, bool *illisible, char *err, size_t el);

/* Efface le texte des demandes de plus de `jours` jours (question, réponse, message d'erreur, base
 * visée, compte, empreinte du résumé envoyé), puis les lignes entières de plus de `jours` jours et de
 * plus de 31 jours. Demandes dont le texte est effacé ajoutées à *textes, lignes effacées à *lignes.
 * 0, ou -1 (err). */
NODISCARD int mh_db_ia_demandes_purger(mh_db *db, int32_t jours, uint64_t *textes, uint64_t *lignes, char *err,
				       size_t el);

/* Passe en échec les demandes restées « en cours » plus de 10 minutes : elles ne comptent plus dans
 * le plafond du mois. Demandes touchées ajoutées à *n. 0, ou -1 (err). */
NODISCARD int mh_db_ia_demandes_abandonner(mh_db *db, uint64_t *n, char *err, size_t el);

/* Traces des rovers (conservation.h) : durée en vigueur en heures (0 : aucune trace gardée), son
 * origine, et *illisible si le réglage ou la variable ROVER_TRACK_HOURS est illisible (durée 0).
 * 0, ou -1 si la base refuse (err). */
NODISCARD int mh_db_traces_rovers(mh_db *db, int32_t *heures, mh_traces_origine *origine, bool *illisible, char *err,
				  size_t el);

/* Efface les points GGA des rovers plus vieux que `heures` heures ; tous si `heures` vaut 0.
 * Lignes effacées ajoutées à *n. 0, ou -1. */
NODISCARD int mh_db_traces_rovers_purger(mh_db *db, int32_t heures, uint64_t *n, char *err, size_t el);

#endif
