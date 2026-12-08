/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : nmea.rs (voir rv_nmea.h). */
#include "rover/rv_nmea.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_json.h"

static const char *const CNAMES[RV_NCONST] = {"gps", "glonass", "galileo", "beidou", "qzss", "navic", "sbas", "unknown"};

const char *rv_const_name(rv_const c) { return (unsigned)c < RV_NCONST ? CNAMES[c] : "?"; }

static bool sv_is(ge_sv s, const char *lit) { return s.n == strlen(lit) && memcmp(s.p, lit, s.n) == 0; }

rv_const rv_const_from_talker(const char *t, size_t n)
{
    ge_sv s = {t, n};
    if (sv_is(s, "GP")) return RV_GPS;
    if (sv_is(s, "GL")) return RV_GLONASS;
    if (sv_is(s, "GA")) return RV_GALILEO;
    if (sv_is(s, "GB") || sv_is(s, "BD")) return RV_BEIDOU;
    if (sv_is(s, "GQ") || sv_is(s, "QZ")) return RV_QZSS;
    if (sv_is(s, "GI")) return RV_NAVIC;
    return RV_CONST_NONE;
}

rv_const rv_const_from_system_id(uint8_t id)
{
    switch (id) {
    case 1: return RV_GPS;
    case 2: return RV_GLONASS;
    case 3: return RV_GALILEO;
    case 4: return RV_BEIDOU;
    case 5: return RV_QZSS;
    case 6: return RV_NAVIC;
    default: return RV_CONST_NONE;
    }
}

rv_const rv_const_from_prn(uint16_t prn)
{
    if (prn >= 1 && prn <= 32) return RV_GPS;
    if ((prn >= 33 && prn <= 64) || (prn >= 120 && prn <= 158)) return RV_SBAS;
    if (prn >= 65 && prn <= 96) return RV_GLONASS;
    if (prn >= 193 && prn <= 202) return RV_QZSS;
    if (prn >= 301 && prn <= 336) return RV_GALILEO;
    if (prn >= 401 && prn <= 437) return RV_BEIDOU;
    return RV_UNKNOWN;
}

rv_const rv_const_classify(uint16_t prn, rv_const hint)
{
    bool sbas = (prn >= 33 && prn <= 64) || (prn >= 120 && prn <= 158);
    if ((hint == RV_GPS || hint == RV_CONST_NONE) && sbas) return RV_SBAS;
    if (hint != RV_CONST_NONE) return hint;
    return rv_const_from_prn(prn);
}

uint8_t rv_nmea_checksum(const uint8_t *body, size_t n)
{
    uint8_t a = 0;
    for (size_t i = 0; i < n; i++) a ^= body[i];
    return a;
}

void rv_with_checksum(ge_ds *d, const char *body, size_t n)
{
    static const char H[] = "0123456789ABCDEF";
    uint8_t c = rv_nmea_checksum((const uint8_t *)body, n);
    ge_ds_ch(d, '$');
    ge_ds_catn(d, body, n);
    ge_ds_ch(d, '*');
    ge_ds_ch(d, H[c >> 4]);
    ge_ds_ch(d, H[c & 15]);
    ge_ds_cat(d, "\r\n");
}

/* ---- Entiers (`str::parse`, `from_str_radix`) ---- */
bool rv_parse_u64(ge_sv s, uint64_t max, uint64_t *out) { return ge_parse_uint(s, max, out); }

bool rv_parse_i64(ge_sv s, int64_t min, int64_t max, int64_t *out) { return ge_parse_int(s, min, max, out); }

bool rv_parse_hex_u8(ge_sv s, uint8_t *out)
{
    size_t i = 0;
    if (s.n == 0) return false;
    if (s.p[0] == '+') {
        if (s.n == 1) return false;
        i = 1;
    }
    unsigned v = 0;
    for (; i < s.n; i++) {
        char c = s.p[i];
        int d;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            d = c - 'A' + 10;
        else
            return false;
        v = v * 16 + (unsigned)d;
        if (v > 255) return false;
    }
    *out = (uint8_t)v;
    return true;
}

/* ---- Découpage ---- */
rv_nmea_err rv_parse_sentence(const char *line, size_t n, rv_sentence *s)
{
    memset(s, 0, sizeof *s);
    while (n && (line[n - 1] == '\r' || line[n - 1] == '\n')) n--;
    if (n > RV_MAX_SENTENCE) return RV_NMEA_TOO_LONG;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)line[i] < 0x20 || (unsigned char)line[i] > 0x7E) return RV_NMEA_NOT_PRINTABLE;
    if (n == 0 || line[0] != '$') return RV_NMEA_NO_DOLLAR;
    const char *rest = line + 1;
    size_t rn = n - 1, star = rn;
    for (size_t i = rn; i-- > 0;)
        if (rest[i] == '*') {
            star = i;
            break;
        }
    if (star == rn) return RV_NMEA_NO_CHECKSUM;
    ge_sv cs = {rest + star + 1, rn - star - 1};
    if (cs.n != 2) return RV_NMEA_NO_CHECKSUM;
    uint8_t got;
    if (!rv_parse_hex_u8(cs, &got)) return RV_NMEA_NO_CHECKSUM;
    uint8_t expected = rv_nmea_checksum((const uint8_t *)rest, star);
    if (got != expected) {
        s->expected = expected;
        s->got = got;
        return RV_NMEA_BAD_CHECKSUM;
    }
    const char *body = rest;
    size_t bn = star;
    size_t a = 0;
    while (a < bn && body[a] != ',') a++;
    ge_sv address = {body, a};
    if (address.n == 0) return RV_NMEA_BAD_ADDRESS;
    for (size_t i = 0; i < address.n; i++) {
        char c = address.p[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return RV_NMEA_BAD_ADDRESS;
    }
    if (address.p[0] == 'P') {
        s->talker = (ge_sv){"P", 1};
        s->kind = (ge_sv){address.p + 1, address.n - 1};
    } else if (address.n == 5) {
        s->talker = (ge_sv){address.p, 2};
        s->kind = (ge_sv){address.p + 2, 3};
    } else
        return RV_NMEA_BAD_ADDRESS;
    size_t cnt = 0;
    if (a < bn)
        for (size_t i = a; i < bn; i++) cnt += body[i] == ',';
    s->fields = rv_xmalloc((cnt ? cnt : 1) * sizeof *s->fields);
    size_t start = a + 1;
    for (size_t k = 0; k < cnt; k++) {
        size_t e = start;
        while (e < bn && body[e] != ',') e++;
        s->fields[k] = (ge_sv){body + start, e - start};
        start = e + 1;
    }
    s->n_fields = cnt;
    return RV_NMEA_OK;
}

void rv_sentence_free(rv_sentence *s)
{
    free(s->fields);
    s->fields = nullptr;
    s->n_fields = 0;
}

void rv_nmea_err_text(ge_ds *d, rv_nmea_err e, uint8_t expected, uint8_t got)
{
    static const char H[] = "0123456789ABCDEF";
    switch (e) {
    case RV_NMEA_OK: break;
    case RV_NMEA_NO_DOLLAR: ge_ds_cat(d, "phrase sans « $ » initial"); break;
    case RV_NMEA_NOT_PRINTABLE: ge_ds_cat(d, "caractère non imprimable"); break;
    case RV_NMEA_TOO_LONG: ge_ds_cat(d, "phrase trop longue"); break;
    case RV_NMEA_NO_CHECKSUM: ge_ds_cat(d, "phrase sans somme de contrôle"); break;
    case RV_NMEA_BAD_CHECKSUM:
        ge_ds_cat(d, "somme de contrôle fausse (");
        ge_ds_ch(d, H[got >> 4]);
        ge_ds_ch(d, H[got & 15]);
        ge_ds_cat(d, " au lieu de ");
        ge_ds_ch(d, H[expected >> 4]);
        ge_ds_ch(d, H[expected & 15]);
        ge_ds_ch(d, ')');
        break;
    case RV_NMEA_BAD_ADDRESS: ge_ds_cat(d, "adresse de phrase invalide"); break;
    }
}

/* ---- Heure, date, nombres ---- */
static bool digits(const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (s[i] < '0' || s[i] > '9') return false;
    return true;
}

bool rv_num(const char *s, size_t n, double *out)
{
    if (n == 0) return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || c == '+')) return false;
    }
    double v;
    if (!gc_parse_f64(s, n, &v) || !isfinite(v)) return false;
    *out = v;
    return true;
}

bool rv_utc_parse(const char *s, size_t n, rv_utc *out)
{
    if (n < 6 || !digits(s, 6)) return false;
    uint64_t h, m;
    double sec;
    if (!rv_parse_u64((ge_sv){s, 2}, 255, &h) || !rv_parse_u64((ge_sv){s + 2, 2}, 255, &m)) return false;
    if (!rv_num(s + 4, n - 4, &sec)) return false;
    if (h > 23 || m > 59 || !(sec >= 0.0 && sec < 61.0)) return false;
    *out = (rv_utc){(uint8_t)h, (uint8_t)m, sec};
    return true;
}

void rv_utc_display(ge_ds *d, rv_utc t)
{
    ge_ds_uint(d, t.hour, 2, true);
    ge_ds_ch(d, ':');
    ge_ds_uint(d, t.minute, 2, true);
    ge_ds_ch(d, ':');
    char b[64];
    size_t k = gc_fmt_fixed(b, sizeof b, t.second, 2, 5, true);
    if (k >= sizeof b) k = sizeof b - 1;
    ge_ds_catn(d, b, k);
}

bool rv_date_parse(const char *s, size_t n, rv_date *out)
{
    if (n != 6 || !digits(s, 6)) return false;
    unsigned day = (unsigned)(s[0] - '0') * 10 + (unsigned)(s[1] - '0');
    unsigned month = (unsigned)(s[2] - '0') * 10 + (unsigned)(s[3] - '0');
    unsigned yy = (unsigned)(s[4] - '0') * 10 + (unsigned)(s[5] - '0');
    if (day < 1 || day > 31 || month < 1 || month > 12) return false;
    *out = (rv_date){(uint16_t)(yy >= 80 ? 1900 + yy : 2000 + yy), (uint8_t)month, (uint8_t)day};
    return true;
}

void rv_date_display(ge_ds *d, rv_date t)
{
    ge_ds_uint(d, t.year, 4, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, t.month, 2, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, t.day, 2, true);
}

static bool parse_dm(const char *v, size_t vn, const char *h, size_t hn, double max_deg, char pos, char neg, double *out)
{
    if (vn == 0) return false;
    for (size_t i = 0; i < vn; i++)
        if (!((v[i] >= '0' && v[i] <= '9') || v[i] == '.')) return false;
    size_t dot = vn;
    for (size_t i = 0; i < vn; i++)
        if (v[i] == '.') {
            dot = i;
            break;
        }
    if (dot < 3) return false;
    double deg, min;
    if (!gc_parse_f64(v, dot - 2, &deg) || !gc_parse_f64(v + dot - 2, vn - (dot - 2), &min)) return false;
    if (!(min >= 0.0 && min < 60.0)) return false;
    double d = deg + min / 60.0;
    if (!isfinite(d) || d > max_deg) return false;
    if (hn == 1 && h[0] == pos) {
        *out = d;
        return true;
    }
    if (hn == 1 && h[0] == neg) {
        *out = -d;
        return true;
    }
    return false;
}

bool rv_parse_lat(const char *v, size_t vn, const char *h, size_t hn, double *out)
{
    return parse_dm(v, vn, h, hn, 90.0, 'N', 'S', out);
}

bool rv_parse_lon(const char *v, size_t vn, const char *h, size_t hn, double *out)
{
    return parse_dm(v, vn, h, hn, 180.0, 'E', 'W', out);
}

/* ---- Phrases ---- */
static ge_sv F(const rv_sentence *s, size_t i) { return i < s->n_fields ? s->fields[i] : (ge_sv){"", 0}; }

static bool numf(const rv_sentence *s, size_t i, double *o) { return rv_num(F(s, i).p, F(s, i).n, o); }

static bool num_pos(const rv_sentence *s, size_t i, double *o) { return numf(s, i, o) && *o >= 0.0; }

static bool u8f(ge_sv v, uint8_t *o)
{
    uint64_t u;
    if (!rv_parse_u64(v, 255, &u)) return false;
    *o = (uint8_t)u;
    return true;
}

static bool u16f(ge_sv v, uint16_t *o)
{
    uint64_t u;
    if (!rv_parse_u64(v, 65535, &u)) return false;
    *o = (uint16_t)u;
    return true;
}

static bool first_char(ge_sv v, char *o)
{
    if (v.n == 0) return false;
    *o = v.p[0];
    return true;
}

bool rv_gga_from(const rv_sentence *s, rv_gga *o)
{
    if (!sv_is(s->kind, "GGA") || s->n_fields < 9) return false;
    memset(o, 0, sizeof *o);
    double lat, lon;
    bool a = rv_parse_lat(F(s, 1).p, F(s, 1).n, F(s, 2).p, F(s, 2).n, &lat);
    bool b = rv_parse_lon(F(s, 3).p, F(s, 3).n, F(s, 4).p, F(s, 4).n, &lon);
    if (a && b) {
        o->has_pos = true;
        o->lat = lat;
        o->lon = lon;
    }
    o->has_time = rv_utc_parse(F(s, 0).p, F(s, 0).n, &o->time);
    if (!u8f(F(s, 5), &o->quality)) o->quality = 0;
    o->has_satellites = u8f(F(s, 6), &o->satellites);
    o->has_hdop = num_pos(s, 7, &o->hdop);
    o->has_alt_msl_m = numf(s, 8, &o->alt_msl_m);
    o->has_geoid_sep_m = numf(s, 10, &o->geoid_sep_m);
    o->has_diff_age_s = num_pos(s, 12, &o->diff_age_s);
    o->has_diff_station = u16f(F(s, 13), &o->diff_station);
    return true;
}

bool rv_gst_from(const rv_sentence *s, rv_gst *o)
{
    if (!sv_is(s->kind, "GST") || s->n_fields < 8) return false;
    memset(o, 0, sizeof *o);
    o->has_time = rv_utc_parse(F(s, 0).p, F(s, 0).n, &o->time);
    o->has_rms = num_pos(s, 1, &o->rms);
    o->has_semi_major_m = num_pos(s, 2, &o->semi_major_m);
    o->has_semi_minor_m = num_pos(s, 3, &o->semi_minor_m);
    o->has_orientation_deg = numf(s, 4, &o->orientation_deg);
    o->has_sigma_lat_m = num_pos(s, 5, &o->sigma_lat_m);
    o->has_sigma_lon_m = num_pos(s, 6, &o->sigma_lon_m);
    o->has_sigma_alt_m = num_pos(s, 7, &o->sigma_alt_m);
    return true;
}

static bool course(const rv_sentence *s, size_t i, double *o) { return numf(s, i, o) && *o >= 0.0 && *o <= 360.0; }

bool rv_rmc_from(const rv_sentence *s, rv_rmc *o)
{
    if (!sv_is(s->kind, "RMC") || s->n_fields < 9) return false;
    memset(o, 0, sizeof *o);
    o->has_time = rv_utc_parse(F(s, 0).p, F(s, 0).n, &o->time);
    o->valid = sv_is(F(s, 1), "A");
    o->has_lat = rv_parse_lat(F(s, 2).p, F(s, 2).n, F(s, 3).p, F(s, 3).n, &o->lat);
    o->has_lon = rv_parse_lon(F(s, 4).p, F(s, 4).n, F(s, 5).p, F(s, 5).n, &o->lon);
    o->has_speed_knots = num_pos(s, 6, &o->speed_knots);
    o->has_course_deg = course(s, 7, &o->course_deg);
    o->has_date = rv_date_parse(F(s, 8).p, F(s, 8).n, &o->date);
    o->has_mode = first_char(F(s, 11), &o->mode);
    return true;
}

bool rv_vtg_from(const rv_sentence *s, rv_vtg *o)
{
    if (!sv_is(s->kind, "VTG") || s->n_fields < 8) return false;
    memset(o, 0, sizeof *o);
    o->has_course_true_deg = course(s, 0, &o->course_true_deg);
    o->has_speed_knots = num_pos(s, 4, &o->speed_knots);
    o->has_speed_kmh = num_pos(s, 6, &o->speed_kmh);
    o->has_mode = first_char(F(s, 8), &o->mode);
    return true;
}

bool rv_gsa_from(const rv_sentence *s, rv_gsa *o)
{
    if (!sv_is(s->kind, "GSA") || s->n_fields < 5) return false;
    memset(o, 0, sizeof *o);
    size_t n = s->n_fields, dop_start;
    o->system = RV_CONST_NONE;
    if (n >= 18) {
        uint8_t id;
        if (rv_parse_hex_u8(s->fields[n - 1], &id)) o->system = rv_const_from_system_id(id);
        dop_start = n - 4;
    } else
        dop_start = n - 3;
    if (dop_start < 2) return false;
    o->has_fix_type = u8f(F(s, 1), &o->fix_type);
    o->prns = rv_xmalloc((dop_start - 2 + 1) * sizeof *o->prns);
    for (size_t i = 2; i < dop_start; i++) {
        uint16_t p;
        if (u16f(s->fields[i], &p) && p > 0) o->prns[o->n_prns++] = p;
    }
    o->has_pdop = num_pos(s, dop_start, &o->pdop);
    o->has_hdop = num_pos(s, dop_start + 1, &o->hdop);
    o->has_vdop = num_pos(s, dop_start + 2, &o->vdop);
    return true;
}

bool rv_gsv_from(const rv_sentence *s, rv_gsv *o)
{
    if (!sv_is(s->kind, "GSV") || s->n_fields < 3) return false;
    memset(o, 0, sizeof *o);
    const ge_sv *rest = s->fields + 3;
    size_t rn = s->n_fields - 3, gn = rn;
    if (rn % 4 == 1) {
        gn = rn - 1;
        o->has_signal_id = rv_parse_hex_u8(rest[rn - 1], &o->signal_id);
    }
    o->sats = rv_xmalloc((gn / 4 + 1) * sizeof *o->sats);
    for (size_t g = 0; g < gn; g += 4) {
        size_t m = gn - g < 4 ? gn - g : 4;
        const ge_sv *c = rest + g;
        rv_gsv_sat st = {0};
        if (!u16f(c[0], &st.prn) || st.prn == 0) continue;
        int64_t e;
        if (m > 1 && rv_parse_i64(c[1], INT16_MIN, INT16_MAX, &e) && e >= -90 && e <= 90) {
            st.has_elevation_deg = true;
            st.elevation_deg = (int16_t)e;
        }
        uint16_t az;
        if (m > 2 && u16f(c[2], &az) && az <= 360) {
            st.has_azimuth_deg = true;
            st.azimuth_deg = az;
        }
        uint8_t snr;
        if (m > 3 && u8f(c[3], &snr) && snr <= 99) {
            st.has_snr_dbhz = true;
            st.snr_dbhz = snr;
        }
        o->sats[o->n_sats++] = st;
    }
    o->has_total_messages = u8f(F(s, 0), &o->total_messages);
    o->has_message_number = u8f(F(s, 1), &o->message_number);
    o->has_in_view = u16f(F(s, 2), &o->in_view);
    return true;
}

void rv_gsa_free(rv_gsa *g)
{
    free(g->prns);
    g->prns = nullptr;
}

void rv_gsv_free(rv_gsv *g)
{
    free(g->sats);
    g->sats = nullptr;
}
