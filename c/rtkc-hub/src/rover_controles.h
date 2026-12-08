/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Interrupteurs des contrôles automatiques des rovers, PROPRES AU HUB C (décision D7 du
 * propriétaire du 16/12/2026 : « coder le manque »). Un contrôle est un code de signalement levé
 * par le relevé (rovers.c pour la session, poller.c par adresse). Table rover_controls (migration
 * 0159) : une ligne par contrôle coupé ou rallumé ; sans ligne, le contrôle est ALLUMÉ (défaut).
 * Fonctions pures, essayées par tests/test_rover_donnees.c ; route dans routes_rover_donnees.c,
 * respect par le relevé dans poller.c.
 */
#ifndef MH_ROVER_CONTROLES_H
#define MH_ROVER_CONTROLES_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum { MH_RC_N = 8 };

/* Codes des contrôles, dans l'ordre de la page Modération. */
extern const char *const MH_RC_CODES[MH_RC_N];

/* Indice du contrôle dont le code est `code` (n octets), ou -1. */
NODISCARD int mh_rc_indice(const char *code, size_t n);

/* Vrai si le contrôle `code` (chaîne C) est coupé dans le masque `coupes` (bit i = MH_RC_CODES[i]
 * coupé). Un code inconnu n'est jamais coupé. */
NODISCARD bool mh_rc_coupe(uint32_t coupes, const char *code);

#endif
