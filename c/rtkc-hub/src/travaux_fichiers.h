/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fichiers des travaux RINEX et PPK des rovers : un dossier par travail, <archive>/_jobs/<id>
 * (journal du rover, positions calculées, RINEX). Le ramassage est propre au hub C.
 */
#ifndef MH_TRAVAUX_FICHIERS_H
#define MH_TRAVAUX_FICHIERS_H

#include "compat.h"
#include "config.h"
#include "db.h"

/* Efface le dossier du travail `id` et ses fichiers. Sans effet s'il n'existe pas ou si `id` n'est
 * pas fait de lettres et de chiffres. */
void mh_travail_effacer(const mh_config *cfg, const char *id);
/* Efface les dossiers de travaux sans ligne en base (compte supprimé, dépôt interrompu) et vieux de
 * plus d'une heure : un dépôt en cours crée son dossier avant sa ligne. Rend leur nombre. */
size_t mh_travaux_ramasser(mh_db *db, const mh_config *cfg);

#endif
