/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Résultat d'un levé (abs_surveys.result) lu pour mh_leve_juger, et textes de sa décision. */
#ifndef MH_LEVE_ADOPTION_TEXTE_H
#define MH_LEVE_ADOPTION_TEXTE_H

#include <jansson.h>

#include "buf.h"
#include "leve_adoption.h"

/* Champ absent, null ou d'une autre forme (levé d'une ancienne version) : valeur absente. */
mh_leve_qualite mh_leve_lire(const json_t *result);
/* Raisons en une phrase, sans point final ; vide si le levé est accepté. */
void mh_leve_texte(const mh_leve_qualite *q, const mh_leve_decision *d, bool anglais, mh_buf *out);
/* {"verdict", "reasons": [codes], "fr", "en"}, ou nullptr si la mémoire manque. */
NODISCARD json_t *mh_leve_avis(const mh_leve_qualite *q, const mh_leve_decision *d);

#endif
