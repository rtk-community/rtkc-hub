/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz du contrôle croisé : l'entrée est découpée en 2 à 4 flux RTCM en mémoire, lus par petits
 * morceaux de taille variable, puis analysés, jugés et rendus en texte et en JSON.
 * Octet 0 : nombre de flux (2 + o % 3) ; octet 1 : taille des lectures (1 + o % 64) ; le reste
 * est partagé en parts égales entre les flux. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "controle_recepteurs/cr_controle.h"
#include "gnss_engine/ge_models.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
    if (n < 2) return 0;
    size_t k = 2 + (size_t)(d[0] % 3), pas = 1 + (size_t)(d[1] % 64);
    d += 2;
    n -= 2;
    size_t part = n / k;
    cr_memoire m[CR_MAX_RECEPTEURS];
    cr_source src[CR_MAX_RECEPTEURS];
    static const char *const noms[CR_MAX_RECEPTEURS] = {"A", "B", "C", "D"};
    for (size_t i = 0; i < k; i++) {
        size_t debut = i * part, fin = i + 1 == k ? n : debut + part;
        m[i] = (cr_memoire){d + debut, fin - debut, 0, pas};
        src[i] = (cr_source){cr_lire_memoire, &m[i], noms[i]};
    }
    cr_seuils s;
    cr_seuils_defaut(&s);
    cr_resultat r;
    cr_verdict v = {0};
    if (cr_analyser(src, k, ge_epoch_from_utc(2026, 10, 31, 12, 0, 0.0), &s, &r) == GC_OK &&
        cr_conclure(&r, &s, &v) == GC_OK) {
        char *t = nullptr, *j = nullptr;
        if (cr_texte(&r, &s, &v, &t) == GC_OK) free(t);
        if (cr_json(&r, &s, &v, &j) == GC_OK) free(j);
    }
    cr_verdict_liberer(&v);
    cr_resultat_liberer(&r);
    return 0;
}
