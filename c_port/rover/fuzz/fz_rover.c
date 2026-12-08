/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cibles libFuzzer des entrées extérieures du port d'espace-rover (lot D). FZ_CIBLE choisit la
 * cible (Makefile, cible `fuzz-rover`) :
 *   0 rv_json      texte JSON (lecture, écriture, relecture)
 *   1 rl_call      requête JSON de l'application (releve, `Session::call`)
 *   2 rl_antex     texte ANTEX (pco_antex)
 * Les cibles du cœur (NMEA, démultiplexeur, MAVLink, configuration, commandes gpsd, requêtes de
 * l'API et du NTRIP local) sont ajoutées avec leurs modules. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rover/rl_releve.h"
#include "rover/rv_json.h"
#include "fz_rover_coeur.h"

#ifndef FZ_CIBLE
#define FZ_CIBLE 0
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    const char *t = (const char *)data;
    switch (FZ_CIBLE) {
    case 0: {
        rj v;
        ge_ds e = {0};
        if (rj_parse(t, size, &v, &e)) {
            size_t n;
            char *s = rj_to_string(&v, &n);
            /* La relecture doit réussir ; les flottants peuvent changer d'un ulp (lecture de
             * serde_json sans `float_roundtrip`, reproduite telle quelle). */
            rj w;
            if (!rj_parse(s, n, &w, nullptr)) abort();
            free(s);
            rj_free(&w);
            rj_free(&v);
        }
        ge_ds_free(&e);
        break;
    }
    case 1: {
        size_t n;
        char *r = rl_call(t, size, &n);
        rj v;
        if (!rj_parse(r, n, &v, nullptr)) abort();
        rj_free(&v);
        free(r);
        break;
    }
    case 2: {
        rl_pco p;
        (void)rl_pco_antex(t, size, "TRM59800.00", 11, "", 0, "", 0, &p);
        (void)rl_pco_antex(t, size, "TRM59800.00", 11, "NONE", 4, "G01", 3, &p);
        break;
    }
    default:
        fz_coeur(FZ_CIBLE, data, size);
        break;
    }
    return 0;
}
