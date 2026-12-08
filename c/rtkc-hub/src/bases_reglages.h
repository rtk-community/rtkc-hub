/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages des données des bases pour les maquettes Vigie, PROPRES AU HUB C (chantier « données
 * B »). Table `settings`, clé « bases:vigie », document JSON {"journal": bool, …}. Absent : tout est
 * désactivé (règle du projet : une donnée nouvellement collectée est désactivée par défaut).
 *
 *   journal   journal des bases (table base_journal) : qui a validé la position de référence, qui a
 *             changé l'état d'une base ; le désactiver vide la table.
 *   notify_owner « Prévenir le propriétaire » par courriel (POST /api/v1/bases/{mp}/notify-owner,
 *             table base_owner_notices : qui a prévenu qui, quand) ; le désactiver vide la table.
 *
 * Lecture pure (fuzzée, fuzz/fuzz_bases_reglages.c) : un document illisible vaut « tout désactivé ».
 */
#ifndef MH_BASES_REGLAGES_H
#define MH_BASES_REGLAGES_H

#include <stddef.h>

#include "compat.h"

#define MH_BASES_REGLAGES_CLE "bases:vigie"
/* Au-delà, le document n'est pas lu (illisible). */
enum { MH_BASES_REGLAGES_MAX = 4096 };

typedef struct {
	bool journal;
	bool notify_owner;
} mh_bases_reglages;

/* Lit le texte JSON du réglage. Vrai si c'est un objet lisible (champs absents ou d'un autre type :
 * désactivés) ; faux sinon, et tout est désactivé. */
NODISCARD bool mh_bases_reglages_lire(const char *s, size_t n, mh_bases_reglages *out);

#endif
