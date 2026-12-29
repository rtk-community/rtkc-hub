/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Recherche dans un texte pour un compte IA : seul compte ce qu'il peut lire. Partagé par la recherche
 * (routes_search.c) et la liste des bases (routes_bases.c). */
#ifndef MH_ROUTES_SEARCH_H
#define MH_ROUTES_SEARCH_H

#include <stddef.h>

#include "mh_common.h"

/* s[0..n) en minuscules, ajouté à `out` (str::to_lowercase). */
void mh_recherche_minuscules(const char *s, size_t n, mh_buf *out);

/* Vrai si `texte`, une fois protégé (ai_contexte.h), contient encore la question `q`, déjà en minuscules. Une
 * donnée masquée n'est donc jamais confirmée. Faux aussi si la mémoire manque. */
bool mh_recherche_visible(const char *texte, const char *q);

#endif
