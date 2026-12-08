/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : mavlink.rs (voir rv_mavlink.h). */
#include "rover/rv_mavlink.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_json.h"
#include "rover/rv_nmea.h"

bool rv_crc_extra(uint32_t id, uint8_t *out)
{
    switch (id) {
    case RV_MSG_HEARTBEAT: *out = 50; return true;
    case RV_MSG_GPS_RAW_INT: *out = 24; return true;
    case RV_MSG_GLOBAL_POSITION_INT: *out = 104; return true;
    case RV_MSG_COMMAND_LONG: *out = 152; return true;
    case RV_MSG_GPS2_RAW: *out = 87; return true;
    case RV_MSG_GPS_RTCM_DATA: *out = 35; return true;
    default: return false;
    }
}

uint16_t rv_x25_accumulate(uint16_t crc, uint8_t b)
{
    uint8_t tmp = (uint8_t)(b ^ (uint8_t)(crc & 0xff));
    tmp = (uint8_t)(tmp ^ (uint8_t)(tmp << 4));
    return (uint16_t)((crc >> 8) ^ ((uint16_t)tmp << 8) ^ ((uint16_t)tmp << 3) ^ ((uint16_t)tmp >> 4));
}

uint16_t rv_x25(const uint8_t *data, size_t n)
{
    uint16_t c = 0xffff;
    for (size_t i = 0; i < n; i++) c = rv_x25_accumulate(c, data[i]);
    return c;
}

bool rv_mav_encode(ge_ds *d, uint8_t seq, uint8_t sys, uint8_t comp, uint32_t msg_id, const uint8_t *p, size_t n)
{
    uint8_t extra;
    if (!rv_crc_extra(msg_id, &extra)) return false;
    size_t end = n;
    while (end > 1 && p[end - 1] == 0) end--;
    uint8_t h[10] = {0xfd, (uint8_t)end, 0, 0, seq, sys, comp, (uint8_t)msg_id, (uint8_t)(msg_id >> 8), (uint8_t)(msg_id >> 16)};
    size_t from = d->len;
    ge_ds_catn(d, (const char *)h, 10);
    ge_ds_catn(d, (const char *)p, end);
    if (d->oom) return false;
    uint16_t crc = rv_x25_accumulate(rv_x25((const uint8_t *)d->s + from + 1, 9 + end), extra);
    ge_ds_ch(d, (char)(crc & 0xff));
    ge_ds_ch(d, (char)(crc >> 8));
    return true;
}

void rv_mav_parser_init(rv_mav_parser *p) { memset(p, 0, sizeof *p); }

void rv_mav_parser_free(rv_mav_parser *p)
{
    free(p->buf);
    memset(p, 0, sizeof *p);
}

void rv_mav_frames_free(rv_mav_frames *f)
{
    for (size_t i = 0; i < f->n; i++) free(f->v[i].payload);
    free(f->v);
    memset(f, 0, sizeof *f);
}

static void drain(rv_mav_parser *p, size_t k)
{
    memmove(p->buf, p->buf + k, p->n - k);
    p->n -= k;
}

void rv_mav_parser_push(rv_mav_parser *p, const uint8_t *data, size_t dn, rv_mav_frames *out)
{
    if (dn) {
        if (p->n + dn > p->cap) {
            p->cap = (p->n + dn) * 2;
            p->buf = rv_xrealloc(p->buf, p->cap);
        }
        memcpy(p->buf + p->n, data, dn);
        p->n += dn;
    }
    for (;;) {
        size_t start = 0;
        while (start < p->n && p->buf[start] != 0xfd && p->buf[start] != 0xfe) start++;
        if (start == p->n) {
            p->dropped_bytes += p->n;
            p->n = 0;
            return;
        }
        if (start > 0) {
            p->dropped_bytes += start;
            drain(p, start);
        }
        const uint8_t *b = p->buf;
        bool v2 = b[0] == 0xfd;
        size_t head = v2 ? 10 : 6;
        if (p->n < head) return;
        size_t len = b[1];
        bool sig = v2 && (b[2] & 1);
        size_t total = head + len + 2 + (sig ? 13 : 0);
        if (p->n < total) {
            if (total > 280) {
                drain(p, 1);
                p->dropped_bytes++;
                continue;
            }
            return;
        }
        uint8_t seq, sys, comp;
        uint32_t id;
        if (v2) {
            seq = b[4];
            sys = b[5];
            comp = b[6];
            id = (uint32_t)b[7] | (uint32_t)b[8] << 8 | (uint32_t)b[9] << 16;
        } else {
            seq = b[2];
            sys = b[3];
            comp = b[4];
            id = b[5];
        }
        size_t crc_at = head + len;
        uint16_t got = (uint16_t)(b[crc_at] | b[crc_at + 1] << 8);
        uint8_t extra;
        if (!rv_crc_extra(id, &extra)) {
            bool flags_ok = !v2 || b[2] <= 1;
            bool next_ok = p->n <= total || b[total] == 0xfd || b[total] == 0xfe;
            if (flags_ok && next_ok && p->n > total) {
                p->unknown++;
                drain(p, total);
            } else if (p->n <= total && flags_ok) {
                return;
            } else {
                p->dropped_bytes++;
                drain(p, 1);
            }
            continue;
        }
        uint16_t want = rv_x25_accumulate(rv_x25(b + 1, crc_at - 1), extra);
        if (want != got) {
            p->bad_crc++;
            drain(p, 1);
            continue;
        }
        rv_mav_frame f = {seq, sys, comp, id, rv_xmalloc(len ? len : 1), len};
        if (len) memcpy(f.payload, b + head, len);
        drain(p, total);
        p->frames++;
        if (out->n == out->cap) {
            out->cap = out->cap ? out->cap * 2 : 4;
            out->v = rv_xrealloc(out->v, out->cap * sizeof *out->v);
        }
        out->v[out->n++] = f;
    }
}

void rv_mav_sender_init(rv_mav_sender *s, uint8_t sys, uint8_t comp) { *s = (rv_mav_sender){0, 0, sys, comp}; }

static void frame(rv_mav_sender *s, uint32_t id, const uint8_t *p, size_t n, ge_ds *d)
{
    (void)rv_mav_encode(d, s->seq, s->system_id, s->component_id, id, p, n);
    s->seq = (uint8_t)(s->seq + 1);
}

void rv_mav_heartbeat(rv_mav_sender *s, ge_ds *d)
{
    const uint8_t p[9] = {0, 0, 0, 0, 18, 8, 0, 4, 3};
    frame(s, RV_MSG_HEARTBEAT, p, 9, d);
}

static void put_f32(uint8_t *b, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    b[0] = (uint8_t)u;
    b[1] = (uint8_t)(u >> 8);
    b[2] = (uint8_t)(u >> 16);
    b[3] = (uint8_t)(u >> 24);
}

void rv_mav_set_message_interval(rv_mav_sender *s, uint8_t ts, uint8_t tc, uint32_t msg_id, uint32_t interval_us,
                                 ge_ds *d)
{
    uint8_t p[33] = {0};
    put_f32(p, (float)msg_id);
    put_f32(p + 4, (float)interval_us);
    p[28] = 511 & 0xff;
    p[29] = 511 >> 8;
    p[30] = ts;
    p[31] = tc;
    p[32] = 0;
    frame(s, RV_MSG_COMMAND_LONG, p, 33, d);
}

size_t rv_mav_rtcm(rv_mav_sender *s, const uint8_t *rtcm, size_t n, ge_ds out[5])
{
    if (n > 4 * RV_RTCM_CHUNK) return 0;
    uint8_t seq = s->rtcm_seq & 0x1f;
    s->rtcm_seq = (uint8_t)(s->rtcm_seq + 1);
    size_t chunks = (n + RV_RTCM_CHUNK - 1) / RV_RTCM_CHUNK;
    bool frag = chunks > 1;
    size_t k = 0;
    for (size_t i = 0; i < chunks && i < 4; i++) {
        uint8_t p[2 + RV_RTCM_CHUNK] = {0};
        size_t cl = n - i * RV_RTCM_CHUNK < RV_RTCM_CHUNK ? n - i * RV_RTCM_CHUNK : RV_RTCM_CHUNK;
        p[0] = (uint8_t)((seq << 3) | ((i & 3) << 1) | (frag ? 1 : 0));
        p[1] = (uint8_t)cl;
        memcpy(p + 2, rtcm + i * RV_RTCM_CHUNK, cl);
        frame(s, RV_MSG_GPS_RTCM_DATA, p, sizeof p, &out[k++]);
    }
    if (frag && n % RV_RTCM_CHUNK == 0 && chunks < 4) {
        uint8_t p[2 + RV_RTCM_CHUNK] = {0};
        p[0] = (uint8_t)((seq << 3) | ((chunks & 3) << 1) | 1);
        frame(s, RV_MSG_GPS_RTCM_DATA, p, sizeof p, &out[k++]);
    }
    return k;
}

static int32_t le_i32(const uint8_t *b) { return (int32_t)((uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24); }
static uint32_t le_u32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }
static uint16_t le_u16(const uint8_t *b) { return (uint16_t)(b[0] | b[1] << 8); }

void rv_decode_gps_raw(const uint8_t *payload, size_t n, rv_gps_raw *g)
{
    uint8_t p[64] = {0};
    size_t m = n < sizeof p ? n : sizeof p;
    memcpy(p, payload, m);
    size_t len = n < 30 ? 30 : n;
    memset(g, 0, sizeof *g);
    for (int k = 7; k >= 0; k--) g->time_usec = g->time_usec << 8 | p[k];
    g->lat = (double)le_i32(p + 8) * 1e-7;
    g->lon = (double)le_i32(p + 12) * 1e-7;
    g->alt_msl = (double)le_i32(p + 16) * 1e-3;
    uint16_t v;
#define KNOWN(at, has, dst)                                  \
    v = le_u16(p + (at));                                    \
    if (v != 0xFFFF && v != 0) {                             \
        g->has = true;                                       \
        g->dst = (double)v / 100.0;                          \
    }
    KNOWN(20, has_hdop, hdop)
    KNOWN(22, has_vdop, vdop)
    KNOWN(24, has_speed_ms, speed_ms)
    KNOWN(26, has_course_deg, course_deg)
#undef KNOWN
    g->fix_type = p[28];
    g->satellites = p[29];
    if (len >= 34) {
        int32_t e = le_i32(p + 30);
        if (e != 0) {
            g->has_alt_ellipsoid = true;
            g->alt_ellipsoid = (double)e * 1e-3;
        }
    }
    if (len >= 38) {
        uint32_t h = le_u32(p + 34);
        if (h != 0) {
            g->has_h_acc = true;
            g->h_acc = (double)h * 1e-3;
        }
    }
    if (len >= 42) {
        uint32_t w = le_u32(p + 38);
        if (w != 0) {
            g->has_v_acc = true;
            g->v_acc = (double)w * 1e-3;
        }
    }
}

uint8_t rv_gga_quality(uint8_t f)
{
    switch (f) {
    case 2:
    case 3: return 1;
    case 4: return 2;
    case 5: return 5;
    case 6: return 4;
    case 7: return 1;
    case 8: return 3;
    default: return 0;
    }
}

static void fixed_zero(ge_ds *d, double v, int width, int prec)
{
    char b[512];
    size_t k = gc_fmt_fixed(b, sizeof b, v, prec, width, true);
    if (k >= sizeof b) k = sizeof b - 1;
    ge_ds_catn(d, b, k);
}

static void dm(ge_ds *d, double v, size_t width)
{
    double total_min = round(fabs(v) * 60.0 * 1e5) / 1e5;
    double dd = floor(total_min / 60.0);
    double m = total_min - dd * 60.0;
    ge_ds_uint(d, gc_f64_as_u32(dd), width, true);
    fixed_zero(d, m, 8, 5);
}

static void sentence(ge_ds *out, ge_ds *body)
{
    static const char H[] = "0123456789ABCDEF";
    uint8_t c = rv_nmea_checksum((const uint8_t *)(body->s ? body->s : ""), body->len);
    ge_ds_ch(out, '$');
    ge_ds_catn(out, body->s ? body->s : "", body->len);
    ge_ds_ch(out, '*');
    ge_ds_ch(out, H[c >> 4]);
    ge_ds_ch(out, H[c & 15]);
    ge_ds_cat(out, "\r\n");
    ge_ds_free(body);
}

static void civil_from_days(int64_t z, int64_t *y, uint32_t *m, uint32_t *d)
{
    z += 719468;
    int64_t era = gc_div_euclid(z, 146097);
    int64_t doe = gc_rem_euclid(z, 146097);
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t yy = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *d = (uint32_t)(doy - (153 * mp + 2) / 5 + 1);
    *m = (uint32_t)(mp < 10 ? mp + 3 : mp - 9);
    *y = *m <= 2 ? yy + 1 : yy;
}

size_t rv_to_nmea(const rv_gps_raw *g, int64_t now, ge_ds *out)
{
    int64_t t_ms = g->time_usec > UINT64_C(1000000000000000) ? (int64_t)(g->time_usec / 1000) : now;
    int64_t secs = gc_div_euclid(t_ms, 1000), ms = gc_rem_euclid(t_ms, 1000);
    int64_t sod = gc_rem_euclid(secs, 86400);
    ge_ds hms = {0};
    ge_ds_int(&hms, sod / 3600, 2, true);
    ge_ds_int(&hms, (sod % 3600) / 60, 2, true);
    ge_ds_int(&hms, sod % 60, 2, true);
    ge_ds_ch(&hms, '.');
    ge_ds_int(&hms, ms / 10, 2, true);
    uint8_t q = rv_gga_quality(g->fix_type);
    ge_ds b = {0};
    if (q == 0) {
        ge_ds_cat(&b, "GNGGA,");
        ge_ds_catn(&b, hms.s, hms.len);
        ge_ds_cat(&b, ",,,,,0,");
        ge_ds_uint(&b, g->satellites, 2, true);
        ge_ds_cat(&b, ",,,M,,M,,");
        sentence(out, &b);
        ge_ds_free(&hms);
        return 1;
    }
    char ns = g->lat >= 0.0 ? 'N' : 'S', ew = g->lon >= 0.0 ? 'E' : 'W';
    size_t count = 0;
    ge_ds_cat(&b, "GNGGA,");
    ge_ds_catn(&b, hms.s, hms.len);
    ge_ds_ch(&b, ',');
    dm(&b, g->lat, 2);
    ge_ds_ch(&b, ',');
    ge_ds_ch(&b, ns);
    ge_ds_ch(&b, ',');
    dm(&b, g->lon, 3);
    ge_ds_ch(&b, ',');
    ge_ds_ch(&b, ew);
    ge_ds_ch(&b, ',');
    ge_ds_uint(&b, q, 0, false);
    ge_ds_ch(&b, ',');
    ge_ds_uint(&b, g->satellites, 2, true);
    ge_ds_ch(&b, ',');
    if (g->has_hdop) ge_ds_fixed(&b, g->hdop, 0, 1);
    ge_ds_ch(&b, ',');
    ge_ds_fixed(&b, g->alt_msl, 0, 3);
    ge_ds_cat(&b, ",M,");
    if (g->has_alt_ellipsoid) ge_ds_fixed(&b, g->alt_ellipsoid - g->alt_msl, 0, 3);
    ge_ds_cat(&b, ",M,,");
    sentence(out, &b);
    count++;
    if (g->has_h_acc && g->has_v_acc) {
        double s = g->h_acc / sqrt(2.0);
        ge_ds_cat(&b, "GNGST,");
        ge_ds_catn(&b, hms.s, hms.len);
        ge_ds_cat(&b, ",,,,,");
        ge_ds_fixed(&b, s, 0, 3);
        ge_ds_ch(&b, ',');
        ge_ds_fixed(&b, s, 0, 3);
        ge_ds_ch(&b, ',');
        ge_ds_fixed(&b, g->v_acc, 0, 3);
        sentence(out, &b);
        count++;
    }
    int64_t y;
    uint32_t mo, da;
    civil_from_days(gc_div_euclid(secs, 86400), &y, &mo, &da);
    ge_ds_cat(&b, "GNRMC,");
    ge_ds_catn(&b, hms.s, hms.len);
    ge_ds_cat(&b, ",A,");
    dm(&b, g->lat, 2);
    ge_ds_ch(&b, ',');
    ge_ds_ch(&b, ns);
    ge_ds_ch(&b, ',');
    dm(&b, g->lon, 3);
    ge_ds_ch(&b, ',');
    ge_ds_ch(&b, ew);
    ge_ds_ch(&b, ',');
    if (g->has_speed_ms) ge_ds_fixed(&b, g->speed_ms * 1.943844, 0, 2);
    ge_ds_ch(&b, ',');
    if (g->has_course_deg) ge_ds_fixed(&b, g->course_deg, 0, 1);
    ge_ds_ch(&b, ',');
    ge_ds_uint(&b, da, 2, true);
    ge_ds_uint(&b, mo, 2, true);
    ge_ds_int(&b, y % 100, 2, true);
    ge_ds_cat(&b, ",,,");
    ge_ds_ch(&b, q == 4 ? 'R' : q == 5 ? 'F' : q == 2 ? 'D' : 'A');
    sentence(out, &b);
    count++;
    ge_ds_free(&hms);
    return count;
}
