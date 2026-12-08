/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Journal des bases, PROPRE AU HUB C (données des maquettes Vigie, chantier 13) : table
 * base_journal (migration 0120), écrite seulement si le réglage « journal » est activé
 * (bases_reglages.h). Lue par GET /api/v1/bases/{mp}/events (routes_bases_journal.c).
 */
#ifndef MH_BASES_JOURNAL_H
#define MH_BASES_JOURNAL_H

#include <jansson.h>
#include <stdint.h>

#include "bases_reglages.h"
#include "db.h"

/* Réglages en vigueur : 0 (absent : tout désactivé ; *illisible vrai si le document ne se lit
 * pas), ou -1 si la base ne répond pas (tout désactivé). */
NODISCARD int mh_bases_reglages_charger(mh_db *db, mh_bases_reglages *r, bool *illisible);

/* Note un évènement de la base `mp` (longueur mpl) au journal, si le réglage l'active : `kind`
 * (« reference_adopted », « reference_set », « state_set »), auteur `actor` (0 : aucun), texte
 * `message`, `details` (pris, peut être nul). Toute erreur est journalisée et ignorée : la route qui
 * l'appelle a déjà répondu. */
void mh_base_journal_noter(mh_db *db, const char *mp, size_t mpl, const char *kind, int64_t actor,
			   const char *message, json_t *details);

#endif
