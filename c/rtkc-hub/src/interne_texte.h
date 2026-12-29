/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub : un texte venu d'une Station, d'un rover ou d'une personne (nom d'une base, message ou
 * clé d'une alerte) avant d'être cité dans la page « À faire ». Fonction pure.
 *
 * Citer n'est pas échapper : la page met le texte entre guillemets et l'échappe pour HTML.
 */
#ifndef MH_INTERNE_TEXTE_H
#define MH_INTERNE_TEXTE_H

#include <stddef.h>

#include "buf.h"
#include "compat.h"

/* Ajoute à `out` les `n` octets de `s` sur une ligne : au plus `max` caractères, puis « … » s'il en manque.
 *   - commandes, retours à la ligne et suites de blancs : une seule espace, aucune aux deux bouts ;
 *   - caractères invisibles, ou qui renversent le sens de lecture : ôtés ;
 *   - guillemets « » : remplacés par ", pour qu'un texte ne puisse pas fermer la citation ;
 *   - octets qui ne sont pas de l'UTF-8 : U+FFFD.
 * 0, ou -1 faute de mémoire. */
NODISCARD int mh_interne_citer(const char *s, size_t n, size_t max, mh_buf *out);

#endif
