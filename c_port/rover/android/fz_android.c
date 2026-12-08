/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* libFuzzer : entrées nouvelles du pont Android (premier octet : laquelle).
 *   0  configuration JSON de nativeStart : lue (rj_parse), désérialisée comme
 *      serde_json::from_value::<Config> (rv_config_from_json), validée, libérée ;
 *   1  chaîne de Java (UTF-8 modifié de GetStringUTFChars) : le résultat est de l'UTF-8 valide,
 *      et sa réécriture (to_java_cesu8) se relit à l'identique. */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rv_android.h"
#include "rover/rv_config.h"
#include "rover/rv_json.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static bool utf8_ok(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n;) {
        uint8_t c = p[i];
        size_t w = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
        if (!w || i + w > n) return false;
        for (size_t k = 1; k < w; k++)
            if ((p[i + k] & 0xC0) != 0x80) return false;
        if (w == 3 && ((c == 0xE0 && p[i + 1] < 0xA0) || (c == 0xED && p[i + 1] > 0x9F))) return false;
        if (w == 4 && ((c == 0xF0 && p[i + 1] < 0x90) || (c == 0xF4 && p[i + 1] > 0x8F))) return false;
        i += w;
    }
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    const char *s = (const char *)data + 1;
    size_t n = size - 1;
    if (data[0] & 1) {
        ge_ds a = {0}, b = {0}, c = {0};
        rva_from_mutf8(s, n, &a);
        if (!utf8_ok((const uint8_t *)a.s, a.len)) abort();
        rva_to_mutf8(a.s ? a.s : "", a.len, &b);
        if (memchr(b.s ? b.s : "", 0, b.len)) abort(); /* jamais de NUL brut pour NewStringUTF */
        rva_from_mutf8(b.s ? b.s : "", b.len, &c);
        if (c.len != a.len || (a.len && memcmp(a.s, c.s, a.len))) abort();
        ge_ds_free(&a);
        ge_ds_free(&b);
        ge_ds_free(&c);
        return 0;
    }
    rj v;
    ge_ds e = {0};
    if (rj_parse(s, n, &v, &e)) {
        rv_config c;
        ge_ds err = {0};
        if (rv_config_from_json(&v, &c, &err)) {
            if (err.len) abort();
            (void)rv_config_validate(&c, &err);
            rv_config_free(&c);
        } else if (!err.len)
            abort();
        ge_ds_free(&err);
        rj_free(&v);
    }
    ge_ds_free(&e);
    return 0;
}
