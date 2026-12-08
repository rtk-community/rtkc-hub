/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Entrée du fuzzer : un RINEX de navigation quelconque, lu comme le cœur le lit
 * (ge_parse_rinex_nav dans un NavStore sans limite, sans préférence I/NAV), puis une sélection
 * d'éphéméride et une horloge par satellite. clang 18 : « make fuzz » (voir README). */
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_products.h"

#include <stdint.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t n)
{
    ge_nav_store nav;
    ge_string err = {};
    size_t ajoutees = 0;
    ge_nav_store_unbounded(&nav);
    nav.gal_prefer_inav = false;
    if (ge_parse_rinex_nav((const char *)data, n, &nav, &ajoutees, &err) == GC_OK) {
        gc_sat sats[64];
        size_t total = 0, k = ge_nav_store_sats(&nav, sats, 64, &total);
        for (size_t i = 0; i < k; i++) {
            const ge_ephemeris *e = ge_nav_store_select(&nav, sats[i], ge_epoch_new(1477476000, 0.0));
            if (e) {
                volatile double h = ge_eph_clock(e, ge_epoch_new(1477476000, 0.25));
                (void)h;
            }
        }
    }
    ge_string_free(&err);
    ge_nav_store_free(&nav);
    return 0;
}
