/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Outil de comparaison de gc_decode_full_json avec l'oracle Rust (c_port/oracle) : même
 * protocole, une commande par ligne sur l'entrée standard, une réponse par ligne.
 *
 *   full HEX   →  JSON écrit comme serde_json::to_string (c/rtkc-hub/src/json.c),
 *                 « panic » quand le Rust panique sur cette trame (GC_FULL_RUST_PANIC).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rtcm_full.h"
#include "json.h"

static int hexv(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

int main(void)
{
    static char line[1 << 16];
    static uint8_t buf[1 << 15];
    while (fgets(line, sizeof line, stdin)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        if (strncmp(line, "full ", 5) != 0) {
            puts("?");
            fflush(stdout);
            continue;
        }
        const char *h = line + 5;
        size_t hl = n - 5, bl = 0;
        bool ok = hl % 2 == 0 && hl / 2 <= sizeof buf;
        for (size_t i = 0; ok && i < hl; i += 2) {
            int a = hexv(h[i]), b = hexv(h[i + 1]);
            if (a < 0 || b < 0)
                ok = false;
            else
                buf[bl++] = (uint8_t)(a * 16 + b);
        }
        if (!ok) {
            puts("skip");
            fflush(stdout);
            continue;
        }
        int notes = 0;
        json_t *v = gc_decode_full_json(buf, bl, &notes);
        if (!v) {
            puts("nomem");
        } else if (notes & GC_FULL_RUST_PANIC) {
            puts("panic");
        } else {
            mh_buf o;
            mh_buf_init(&o, 0);
            if (mh_json_dump(v, &o) != 0 || mh_buf_failed(&o))
                puts("dump");
            else
                printf("%.*s\n", (int)o.len, o.data ? o.data : "");
            mh_buf_free(&o);
        }
        json_decref(v);
        fflush(stdout);
    }
    return 0;
}
