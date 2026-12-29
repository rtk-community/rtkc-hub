/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Conventions SSR du Rust, pour les seuls essais de parité du moteur (make test) : elles remplacent, à l'édition de
 * liens, les quatre fonctions du codec qui suivent la norme là où le Rust s'en écarte (table des signaux IGS SSR,
 * instant de référence de l'intervalle d'indice 0, numéro d'éphéméride BeiDou). Le reste du code essayé est celui du produit, sans condition de
 * compilation. Jamais lié à un programme livré.
 */
#include <math.h>
#include <string.h>

#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_ssr.h"

/* Dans l'ordre de gc_constellation ; « -- » : pas de signal. */
static const char *const TABLE[] = {
    "1C 1P 1W 1S 1L 1X 2C 2S 2L 2X 2P 2W -- -- 5I 5Q 5X",
    "1C 1P 2C 2P 4A 4B 4X 6A 6B 6X 3I 3Q 3X",
    "1A 1B 1C 1X 1Z 5I 5Q 5X 7I 7Q 7X 8I 8Q 8X 6A 6B 6C 6X 6Z",
    "1C 5I 5Q 5X",
    "1C 1S 1L 2S 2L 2X 5I 5Q 5X 6S 6L 6X 1X 1Z 5D 5P 5Z 6E 6Z",
    "2I 2Q 2X 6I 6Q 6X 7I 7Q 7X 1D 1P 1X 5D 5P 5X 1A 6D 6P 6Z 7D 7P 7Z 8D 8P 8X",
};

int gc_igs_signal(gc_constellation c, uint8_t indicator, gc_signal *out)
{
    if ((int)c < 0 || (size_t)c >= sizeof TABLE / sizeof *TABLE) return GC_NONE;
    if (3u * indicator >= strlen(TABLE[c])) return GC_NONE;
    gc_signal s;
    if (gc_signal_parse(TABLE[c] + 3u * indicator, 2, &s) != GC_OK) return GC_NONE;
    if (out) *out = s;
    return GC_OK;
}

int gc_igs_signal_indicator(gc_constellation c, gc_signal sig, uint8_t *out)
{
    for (uint8_t i = 0; i < 32; i++) {
        gc_signal s;
        if (gc_igs_signal(c, i, &s) == GC_OK && gc_signal_eq(s, sig)) {
            if (out) *out = i;
            return GC_OK;
        }
    }
    return GC_NONE;
}

double gc_ssr_reference_offset_s(uint8_t index) { return gc_update_interval_s(index) / 2.0; }

/* Le premier est publié ; à la lecture, le Rust les accepte tous. */
size_t gc_igs_iod(gc_constellation c, uint32_t issue, double toe_s, uint32_t out[3])
{
    out[0] = issue & 0xff;
    out[1] = c == GC_BEIDOU ? (uint32_t)round(toe_s / 720.0) % 240u : issue;
    out[2] = c == GC_BEIDOU ? (uint32_t)round(toe_s / 8.0) & 0x3ffu : issue;
    return 3;
}
