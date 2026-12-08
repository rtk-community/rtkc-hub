/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Situation de l'antenne d'une base, PROPRE AU HUB C (données des maquettes Vigie, chantier 9) :
 * liste fermée, dans l'ordre des filtres de la maquette (Toit, Mât au sol, Pylône, Littoral,
 * Montagne, En mer, Mobile). Mêmes codes que la contrainte de la table base_situation (migration
 * 0121). Lecture pure (fuzzée, fuzz/fuzz_bases_situation.c).
 */
#ifndef MH_BASES_SITUATION_H
#define MH_BASES_SITUATION_H

#include <stddef.h>

#include "compat.h"

enum { MH_SITUATIONS_N = 7 };

/* Codes rendus par l'API, dans l'ordre de la liste. */
extern const char *const mh_situations[MH_SITUATIONS_N];

/* Rang du code `s` (n octets, sans terminaison exigée) dans mh_situations, ou -1 : code inconnu,
 * casse différente, espaces, octet nul. */
NODISCARD int mh_situation_code(const char *s, size_t n);

#endif
