/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Enregistrement des mesures des bases : réglage en base (archive_garde.h) et lecture de l'archive
 * par le hub. Une base arrêtée (bases.enregistrement faux) n'est ni enregistrée ni remise.
 */
#ifndef MH_ARCHIVE_REGLAGE_H
#define MH_ARCHIVE_REGLAGE_H

#include "archive_garde.h"
#include "db.h"

/* 0, ou -1 si la base ne répond pas (*out intact). */
NODISCARD int mh_archive_reglage(mh_db *db, int64_t env, mh_arch_reglage *out);

#define MH_ARCHIVE_BASE_ARRETEE "enregistrement arrêté pour cette base : ses mesures ne sont ni enregistrées ni remises"

/* Début de lecture de l'archive de `mp` : 0, l'effacement attend alors mh_archive_lecture_fin (même
 * fil). Sinon rien à rendre et la raison dans `err` : -1 base arrêtée, -2 base de données muette. */
NODISCARD int mh_archive_lecture(mh_db *db, const char *mp, char *err, size_t el);
void mh_archive_lecture_fin(void);

/* Réservent l'archive pour l'effacer ; faux si un calcul la lit. */
NODISCARD bool mh_archive_reserver(void);
void mh_archive_liberer(void);

#endif
