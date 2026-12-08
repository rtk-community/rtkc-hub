/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte en base (voir alertes_envois.h). Propre au hub C.
 */
#ifndef MH_ALERTES_ENVOIS_DB_H
#define MH_ALERTES_ENVOIS_DB_H

#include <stddef.h>
#include <stdint.h>

#include "alertes_envois.h"
#include "db.h"

/* Note un envoi tenté. Un échec déjà noté dans l'heure pour la même alerte, le même canal et le même
 * destinataire n'est pas noté de nouveau. Un refus de la base est signalé au journal, sans plus :
 * la notification elle-même n'en dépend pas. */
void mh_db_envoi_noter(mh_db *db, int64_t alerte, mh_envoi_canal canal, bool proprietaire, bool resolution, bool ok);

/* Réglage lu en base : *reglage = 0 s'il est absent ; illisible : 0 et *illisible vrai. 0, ou -1 si
 * la base refuse (err). */
NODISCARD int mh_db_envois_reglage(mh_db *db, int32_t *reglage, bool *illisible, char *err, size_t el);

/* Efface les envois plus vieux que `jours` ; ajoute le nombre de lignes à *n. 0 ou -1 (err). */
NODISCARD int mh_db_envois_purger(mh_db *db, int32_t jours, uint64_t *n, char *err, size_t el);

#endif
