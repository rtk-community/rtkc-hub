/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz de la lecture d'un fichier de seuils (`--seuils`) : texte quelconque, borné. Ce qui est
 * accepté doit rester fini et dans son intervalle (vérifié ici). */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "controle_recepteurs/cr_controle.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    cr_seuils s;
    cr_seuils_defaut(&s);
    size_t ligne = 0;
    if (cr_seuils_lire((const char *)d, n, &s, &ligne) == GC_OK) {
        const double *v = (const double *)&s;
        for (size_t i = 0; i < sizeof s / sizeof(double); i++)
            if (!isfinite(v[i]) || v[i] < 0.0) abort();
    }
    return 0;
}
