/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Entrée du fuzzer de mnet-gnss-net : ce que le programme lit et qui ne passe pas par les
 * lecteurs de c_port déjà fuzzés (RINEX, ANTEX : c_port/engine/fuzz). Le premier octet
 * choisit la cible, le reste est le texte :
 *   0  fichier de vérité : messages de serde_json (gnet_serde.c), comparés au lecteur du
 *      moteur (ge_network_truth_from_json) : les deux doivent accepter et refuser les mêmes
 *      textes, sinon arrêt ;
 *   1  coordonnées publiées (gnet_parse_coords) ;
 *   2  --systems (gnet_parse_systems) ;
 *   3  noms de base (gnet_code4) et lecture « lossy » (gnet_utf8_lossy).
 * clang 18 : « make fuzz » (voir README). */
#include <stdlib.h>
#include <string.h>

#include "gnet.h"
#include "gnss_engine/ge_simnet.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
    if (n == 0) return 0;
    uint8_t which = data[0] % 4;
    const uint8_t *p = data + 1;
    n--;
    ge_ds e = {0};
    switch (which) {
    case 0: {
        int s = gnet_truth_serde_check(p, n, &e);
        ge_network_truth t;
        ge_string err = {0};
        int g = ge_network_truth_from_json(p, n, &t, &err);
        if (g == GC_OK) ge_network_truth_free(&t);
        ge_string_free(&err);
        if (s != -2 && g != GC_ERR_NOMEM && (s == 0) != (g == GC_OK)) abort();
        break;
    }
    case 1: {
        gnet_coord *c = nullptr;
        size_t nc = 0;
        if (gnet_parse_coords((const char *)p, n, &c, &nc, &e) == 0) gnet_coords_free(c, nc);
        break;
    }
    case 2: {
        char *s = malloc(n + 1);
        if (!s) return 0;
        memcpy(s, p, n);
        s[n] = 0;
        gc_constellation sys[64];
        size_t ns = 0;
        (void)gnet_parse_systems(s, sys, &ns, &e);
        free(s);
        break;
    }
    default: {
        ge_ds a = {0};
        gnet_code4((const char *)p, n, &a);
        gnet_utf8_lossy((const char *)p, n, &a);
        ge_ds_free(&a);
        break;
    }
    }
    ge_ds_free(&e);
    return 0;
}
