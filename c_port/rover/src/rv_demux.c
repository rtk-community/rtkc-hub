/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : demux.rs (voir rv_demux.h). */
#include "rover/rv_demux.h"

#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_frame.h"
#include "rover/rv_json.h"
#include "rover/rv_nmea.h"

void rv_demux_init(rv_demux *d) { memset(d, 0, sizeof *d); }

void rv_demux_free(rv_demux *d)
{
    free(d->buf);
    memset(d, 0, sizeof *d);
}

void rv_items_free(rv_items *it)
{
    for (size_t i = 0; i < it->n; i++) free(it->v[i].data);
    free(it->v);
    memset(it, 0, sizeof *it);
}

static void add(rv_items *it, rv_item x)
{
    if (it->n == it->cap) {
        it->cap = it->cap ? it->cap * 2 : 8;
        it->v = rv_xrealloc(it->v, it->cap * sizeof *it->v);
    }
    it->v[it->n++] = x;
}

typedef enum { INCOMPLETE, DONE, SKIP } scan_kind;
typedef struct {
    scan_kind k;
    size_t n;
} scan;

static scan scan_nmea(const uint8_t *b, size_t n)
{
    for (size_t i = 1; i < n; i++) {
        uint8_t c = b[i];
        if (c == '\r' || c == '\n') return (scan){DONE, i};
        if (c == '$' || c < 0x20 || c > 0x7E) return (scan){SKIP, i};
        if (i >= RV_MAX_SENTENCE) return (scan){SKIP, i};
    }
    return (scan){INCOMPLETE, 0};
}

/* 0 : valide ; 1 : somme fausse ; 2 : forme invalide. */
static int validate_nmea(const uint8_t *line, size_t n)
{
    size_t star = n;
    for (size_t i = n; i-- > 0;)
        if (line[i] == '*') {
            star = i;
            break;
        }
    if (star == n) return 2;
    if (star + 3 != n || star < 2) return 2;
    uint8_t got;
    if (!rv_parse_hex_u8((ge_sv){(const char *)line + star + 1, 2}, &got)) return 2;
    if (got != rv_nmea_checksum(line + 1, star - 1)) return 1;
    return 0;
}

static scan scan_rtcm(const uint8_t *b, size_t n)
{
    if (n < 3) return (scan){INCOMPLETE, 0};
    if (b[1] & 0xFC) return (scan){SKIP, 1};
    size_t len = ((size_t)(b[1] & 3) << 8) | b[2];
    size_t total = len + 6;
    if (n < total) return (scan){INCOMPLETE, 0};
    uint32_t crc = gc_crc24q(b, len + 3);
    uint32_t got = (uint32_t)b[len + 3] << 16 | (uint32_t)b[len + 4] << 8 | b[len + 5];
    return crc == got ? (scan){DONE, total} : (scan){SKIP, 1};
}

void rv_ubx_checksum(const uint8_t *data, size_t n, uint8_t *pa, uint8_t *pb)
{
    uint8_t a = 0, b = 0;
    for (size_t i = 0; i < n; i++) {
        a = (uint8_t)(a + data[i]);
        b = (uint8_t)(b + a);
    }
    *pa = a;
    *pb = b;
}

static scan scan_ubx(const uint8_t *b, size_t n)
{
    if (n < 2) return (scan){INCOMPLETE, 0};
    if (b[1] != 0x62) return (scan){SKIP, 1};
    if (n < 6) return (scan){INCOMPLETE, 0};
    size_t len = (size_t)b[4] | (size_t)b[5] << 8;
    if (len > RV_MAX_UBX_PAYLOAD) return (scan){SKIP, 1};
    size_t total = len + 8;
    if (n < total) return (scan){INCOMPLETE, 0};
    uint8_t a, c;
    rv_ubx_checksum(b + 2, 4 + len, &a, &c);
    return (a == b[6 + len] && c == b[7 + len]) ? (scan){DONE, total} : (scan){SKIP, 1};
}

/* UBXDOC-304424225-21263 R02, § 3.16.1.1. Le démultiplexeur a déjà vérifié la trame UBX. */
static rv_osnma_report osnma_payload(const uint8_t *p, size_t n)
{
    const size_t fixe = 28, taille_sv = 4;
    if (n < fixe || p[0] != RV_OSNMA_VERSION) return (rv_osnma_report){0};
    uint8_t nb = p[24] & 0x3f;
    if (n != fixe + taille_sv * nb) return (rv_osnma_report){0};
    rv_osnma_report r = {
        .present = true,
        .enabled = (p[2] & 1) != 0,
        .header_authenticated = (p[1] & 1) != 0,
        .no_data = (p[3] & 1) != 0,
        .inconsistent_data = (p[3] & 2) != 0,
        .service_status = (p[1] >> 1) & 3,
        .satellites_collecting = (p[2] >> 1) & 0x1f,
        .satellites_reported = nb,
    };
    for (size_t i = 0; i < nb; i++)
        if (p[fixe + taille_sv * i + 1] & 0x80) r.satellites_authenticated++;
    return r;
}

void rv_demux_push(rv_demux *d, const uint8_t *data, size_t dn, rv_items *out)
{
    if (dn) {
        if (d->n + dn > d->cap) {
            d->cap = (d->n + dn) * 2;
            d->buf = rv_xrealloc(d->buf, d->cap);
        }
        memcpy(d->buf + d->n, data, dn);
        d->n += dn;
    }
    const uint8_t *buf = d->buf;
    size_t pos = 0, n = d->n;
    while (pos < n) {
        const uint8_t *b = buf + pos;
        size_t rem = n - pos;
        uint8_t c0 = b[0];
        if (c0 == '$') {
            scan s = scan_nmea(b, rem);
            if (s.k == INCOMPLETE) break;
            if (s.k == SKIP) {
                d->stats.malformed++;
                pos += s.n;
                continue;
            }
            int v = validate_nmea(b, s.n);
            if (v == 0) {
                d->stats.nmea_sentences++;
                rv_item it = {.k = RV_ITEM_NMEA, .len = s.n};
                it.data = rv_xmalloc(s.n + 1);
                memcpy(it.data, b, s.n);
                it.data[s.n] = 0;
                add(out, it);
            } else if (v == 1)
                d->stats.bad_checksums++;
            else
                d->stats.malformed++;
            pos += s.n;
        } else if (c0 == 0xD3) {
            scan s = scan_rtcm(b, rem);
            if (s.k == INCOMPLETE) break;
            if (s.k == SKIP) {
                d->stats.skipped_bytes += s.n;
                pos += s.n;
                continue;
            }
            d->stats.rtcm_frames++;
            rv_item it = {.k = RV_ITEM_RTCM, .len = s.n};
            it.msg_type = gc_msg_type(b + 3, s.n - 6);
            it.data = rv_xmalloc(s.n);
            memcpy(it.data, b, s.n);
            add(out, it);
            pos += s.n;
        } else if (c0 == 0xB5) {
            scan s = scan_ubx(b, rem);
            if (s.k == INCOMPLETE) break;
            if (s.k == SKIP) {
                d->stats.skipped_bytes += s.n;
                pos += s.n;
                continue;
            }
            d->stats.ubx_frames++;
            rv_item it = {.k = RV_ITEM_UBX, .len = s.n, .ubx_class = b[2], .ubx_id = b[3]};
            if (it.ubx_class == 0x27 && it.ubx_id == 0x0a) it.osnma = osnma_payload(b + 6, s.n - 8);
            add(out, it);
            pos += s.n;
        } else if (c0 == '\r' || c0 == '\n') {
            pos++;
        } else {
            size_t k = 0;
            while (k < rem && !(b[k] == '$' || b[k] == 0xD3 || b[k] == 0xB5 || b[k] == '\r' || b[k] == '\n')) k++;
            d->stats.skipped_bytes += k;
            pos += k;
        }
    }
    memmove(d->buf, d->buf + pos, n - pos);
    d->n = n - pos;
}

uint8_t *rv_encode_ubx(uint8_t cls, uint8_t id, const uint8_t *payload, size_t n, size_t *len)
{
    size_t l = n < 65535 ? n : 65535;
    uint8_t *v = rv_xmalloc(l + 8);
    v[0] = 0xB5;
    v[1] = 0x62;
    v[2] = cls;
    v[3] = id;
    v[4] = (uint8_t)(l & 0xFF);
    v[5] = (uint8_t)(l >> 8);
    if (l) memcpy(v + 6, payload, l);
    rv_ubx_checksum(v + 2, 4 + l, &v[6 + l], &v[7 + l]);
    *len = l + 8;
    return v;
}
