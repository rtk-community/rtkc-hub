/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Adresses à la manière de Rust (voir rv_net.h) : transcription de core::net::parser et du
 * `Display` d'Ipv6Addr. */
#include "rover/rv_net.h"

#include <string.h>

typedef struct {
    const char *s;
    size_t n, i;
} rd;

static int peek(const rd *p) { return p->i < p->n ? (unsigned char)p->s[p->i] : -1; }

static bool given(rd *p, char c)
{
    if (peek(p) != (unsigned char)c) return false;
    p->i++;
    return true;
}

static int digit(int c, unsigned radix)
{
    int d = -1;
    if (c >= '0' && c <= '9')
        d = c - '0';
    else if (c >= 'a' && c <= 'z')
        d = c - 'a' + 10;
    else if (c >= 'A' && c <= 'Z')
        d = c - 'A' + 10;
    return (d >= 0 && (unsigned)d < radix) ? d : -1;
}

/* `read_number` (atomique : la position n'avance qu'en cas de succès). */
static bool read_number(rd *p, unsigned radix, size_t max_digits, bool allow_zero_prefix, uint64_t max, uint64_t *out)
{
    size_t save = p->i;
    uint64_t r = 0;
    size_t cnt = 0;
    bool lead0 = peek(p) == '0';
    int d;
    while ((d = digit(peek(p), radix)) >= 0) {
        p->i++;
        r = r * radix + (uint64_t)d;
        if (r > max) {
            p->i = save;
            return false;
        }
        cnt++;
        if (max_digits && cnt > max_digits) {
            p->i = save;
            return false;
        }
    }
    if (cnt == 0 || (!allow_zero_prefix && lead0 && cnt > 1)) {
        p->i = save;
        return false;
    }
    *out = r;
    return true;
}

static bool read_v4(rd *p, uint8_t o[4])
{
    size_t save = p->i;
    for (int k = 0; k < 4; k++) {
        if (k > 0 && !given(p, '.')) {
            p->i = save;
            return false;
        }
        uint64_t v;
        if (!read_number(p, 10, 3, false, 255, &v)) {
            p->i = save;
            return false;
        }
        o[k] = (uint8_t)v;
    }
    return true;
}

/* `read_separator(':', i, inner)` atomique. */
static bool sep_v4(rd *p, size_t i, uint8_t o[4])
{
    size_t save = p->i;
    if (i > 0 && !given(p, ':')) return false;
    if (!read_v4(p, o)) {
        p->i = save;
        return false;
    }
    return true;
}

static bool sep_group(rd *p, size_t i, uint16_t *g)
{
    size_t save = p->i;
    if (i > 0 && !given(p, ':')) return false;
    uint64_t v;
    if (!read_number(p, 16, 4, true, 0xFFFF, &v)) {
        p->i = save;
        return false;
    }
    *g = (uint16_t)v;
    return true;
}

static size_t read_groups(rd *p, uint16_t *groups, size_t limit, bool *ipv4)
{
    *ipv4 = false;
    for (size_t i = 0; i < limit; i++) {
        if (i + 1 < limit) {
            uint8_t o[4];
            if (sep_v4(p, i, o)) {
                groups[i] = (uint16_t)(o[0] << 8 | o[1]);
                groups[i + 1] = (uint16_t)(o[2] << 8 | o[3]);
                *ipv4 = true;
                return i + 2;
            }
        }
        if (!sep_group(p, i, &groups[i])) return i;
    }
    return limit;
}

static bool read_v6(rd *p, uint16_t seg[8])
{
    size_t save = p->i;
    uint16_t head[8] = {0};
    bool v4;
    size_t hs = read_groups(p, head, 8, &v4);
    if (hs == 8) {
        memcpy(seg, head, sizeof head);
        return true;
    }
    if (v4 || !given(p, ':') || !given(p, ':')) {
        p->i = save;
        return false;
    }
    uint16_t tail[7] = {0};
    size_t limit = 8 - (hs + 1);
    size_t ts = read_groups(p, tail, limit, &v4);
    memcpy(head + (8 - ts), tail, ts * sizeof *tail);
    memcpy(seg, head, sizeof head);
    return true;
}

static void set_v6(rv_sockaddr *a, const uint16_t seg[8])
{
    a->v6 = true;
    for (int k = 0; k < 8; k++) {
        a->a[2 * k] = (uint8_t)(seg[k] >> 8);
        a->a[2 * k + 1] = (uint8_t)seg[k];
    }
}

bool rv_ip_parse(const char *s, size_t n, rv_sockaddr *out)
{
    memset(out, 0, sizeof *out);
    rd p = {s, n, 0};
    uint8_t o[4];
    if (read_v4(&p, o) && p.i == n) {
        memcpy(out->a, o, 4);
        return true;
    }
    p.i = 0;
    uint16_t seg[8];
    if (read_v6(&p, seg) && p.i == n) {
        set_v6(out, seg);
        return true;
    }
    return false;
}

static bool read_port(rd *p, uint16_t *port)
{
    size_t save = p->i;
    uint64_t v;
    if (!given(p, ':') || !read_number(p, 10, 0, true, 0xFFFF, &v)) {
        p->i = save;
        return false;
    }
    *port = (uint16_t)v;
    return true;
}

bool rv_sockaddr_parse(const char *s, size_t n, rv_sockaddr *out)
{
    memset(out, 0, sizeof *out);
    rd p = {s, n, 0};
    uint8_t o[4];
    if (read_v4(&p, o) && read_port(&p, &out->port) && p.i == n) {
        memcpy(out->a, o, 4);
        return true;
    }
    memset(out, 0, sizeof *out);
    p.i = 0;
    uint16_t seg[8];
    if (!given(&p, '[') || !read_v6(&p, seg)) return false;
    size_t save = p.i;
    uint64_t scope = 0;
    if (given(&p, '%')) {
        if (!read_number(&p, 10, 0, true, 0xFFFFFFFFu, &scope)) {
            p.i = save;
            scope = 0;
        }
    }
    if (!given(&p, ']') || !read_port(&p, &out->port) || p.i != n) return false;
    set_v6(out, seg);
    out->scope_id = (uint32_t)scope;
    return true;
}

bool rv_sockaddr_eq(const rv_sockaddr *a, const rv_sockaddr *b)
{
    return a->v6 == b->v6 && memcmp(a->a, b->a, a->v6 ? 16 : 4) == 0 && a->port == b->port &&
           (!a->v6 || (a->scope_id == b->scope_id && a->flowinfo == b->flowinfo));
}

bool rv_ip_is_loopback(const rv_sockaddr *a)
{
    if (!a->v6) return a->a[0] == 127;
    for (int k = 0; k < 15; k++)
        if (a->a[k]) return false;
    return a->a[15] == 1;
}

static void v4_disp(ge_ds *d, const uint8_t *o)
{
    for (int k = 0; k < 4; k++) {
        if (k) ge_ds_ch(d, '.');
        ge_ds_uint(d, o[k], 0, false);
    }
}

static void hex(ge_ds *d, uint16_t v)
{
    static const char H[] = "0123456789abcdef";
    char b[4];
    int k = 0;
    do {
        b[k++] = H[v & 15];
        v >>= 4;
    } while (v);
    while (k) ge_ds_ch(d, b[--k]);
}

void rv_ip_display(ge_ds *d, const rv_sockaddr *a)
{
    if (!a->v6) {
        v4_disp(d, a->a);
        return;
    }
    uint16_t s[8];
    for (int k = 0; k < 8; k++) s[k] = (uint16_t)(a->a[2 * k] << 8 | a->a[2 * k + 1]);
    if (!s[0] && !s[1] && !s[2] && !s[3] && !s[4] && s[5] == 0xffff) {
        ge_ds_cat(d, "::ffff:");
        v4_disp(d, a->a + 12);
        return;
    }
    int ls = 0, ll = 0, cs = 0, cl = 0;
    for (int i = 0; i < 8; i++) {
        if (s[i] == 0) {
            if (cl == 0) cs = i;
            cl++;
            if (cl > ll) {
                ll = cl;
                ls = cs;
            }
        } else
            cl = 0;
    }
    if (ll > 1) {
        for (int i = 0; i < ls; i++) {
            if (i) ge_ds_ch(d, ':');
            hex(d, s[i]);
        }
        ge_ds_cat(d, "::");
        for (int i = ls + ll; i < 8; i++) {
            if (i > ls + ll) ge_ds_ch(d, ':');
            hex(d, s[i]);
        }
    } else
        for (int i = 0; i < 8; i++) {
            if (i) ge_ds_ch(d, ':');
            hex(d, s[i]);
        }
}

void rv_sockaddr_display(ge_ds *d, const rv_sockaddr *a)
{
    if (a->v6) {
        ge_ds_ch(d, '[');
        rv_ip_display(d, a);
        if (a->scope_id) {
            ge_ds_ch(d, '%');
            ge_ds_uint(d, a->scope_id, 0, false);
        }
        ge_ds_ch(d, ']');
    } else
        rv_ip_display(d, a);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, a->port, 0, false);
}
