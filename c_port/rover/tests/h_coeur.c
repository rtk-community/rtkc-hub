/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parité du port de rover-core, logique pure (lot D) : nmea, demux, fix, mavlink. Format du
 * corpus : oracle-rover/src/coeur.rs. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "rover/rv_demux.h"
#include "rover/rv_fix.h"
#include "rover/rv_mavlink.h"
#include "rover/rv_nmea.h"

static void oc(sb_t *o, rv_const c)
{
    if (c == RV_CONST_NONE)
        sb_none(o);
    else
        sb_u(o, (uint64_t)c);
}

static void xs(sb_t *o, ge_sv s) { sb_x(o, s.p, s.n); }

static void xd(sb_t *o, ge_ds *d)
{
    sb_x(o, d->s ? d->s : "", d->len);
    ge_ds_free(d);
}

static void ofv(sb_t *o, bool h, double v) { sb_of(o, h, v); }

static void utc_out(sb_t *o, bool has, rv_utc t)
{
    if (!has) {
        sb_none(o);
        return;
    }
    sb_u(o, t.hour);
    sb_u(o, t.minute);
    sb_f(o, t.second);
    ge_ds d = {0};
    rv_utc_display(&d, t);
    xd(o, &d);
}

static void date_out(sb_t *o, bool has, rv_date t)
{
    if (!has) {
        sb_none(o);
        return;
    }
    sb_u(o, t.year);
    sb_u(o, t.month);
    sb_u(o, t.day);
    ge_ds d = {0};
    rv_date_display(&d, t);
    xd(o, &d);
}

static void sentence_out(sb_t *o, const rv_sentence *s)
{
    xs(o, s->talker);
    xs(o, s->kind);
    sb_u(o, s->n_fields);
    for (size_t i = 0; i < s->n_fields; i++) xs(o, s->fields[i]);
    rv_gga g;
    if (!rv_gga_from(s, &g))
        sb_none(o);
    else {
        sb_tok(o, "G");
        utc_out(o, g.has_time, g.time);
        ofv(o, g.has_pos, g.lat);
        ofv(o, g.has_pos, g.lon);
        sb_u(o, g.quality);
        sb_ou(o, g.has_satellites, g.satellites);
        ofv(o, g.has_hdop, g.hdop);
        ofv(o, g.has_alt_msl_m, g.alt_msl_m);
        ofv(o, g.has_geoid_sep_m, g.geoid_sep_m);
        ofv(o, g.has_diff_age_s, g.diff_age_s);
        sb_ou(o, g.has_diff_station, g.diff_station);
    }
    rv_gst t;
    if (!rv_gst_from(s, &t))
        sb_none(o);
    else {
        sb_tok(o, "S");
        utc_out(o, t.has_time, t.time);
        ofv(o, t.has_rms, t.rms);
        ofv(o, t.has_semi_major_m, t.semi_major_m);
        ofv(o, t.has_semi_minor_m, t.semi_minor_m);
        ofv(o, t.has_orientation_deg, t.orientation_deg);
        ofv(o, t.has_sigma_lat_m, t.sigma_lat_m);
        ofv(o, t.has_sigma_lon_m, t.sigma_lon_m);
        ofv(o, t.has_sigma_alt_m, t.sigma_alt_m);
    }
    rv_rmc r;
    if (!rv_rmc_from(s, &r))
        sb_none(o);
    else {
        sb_tok(o, "R");
        utc_out(o, r.has_time, r.time);
        sb_b(o, r.valid);
        ofv(o, r.has_lat, r.lat);
        ofv(o, r.has_lon, r.lon);
        ofv(o, r.has_speed_knots, r.speed_knots);
        ofv(o, r.has_course_deg, r.course_deg);
        date_out(o, r.has_date, r.date);
        sb_ou(o, r.has_mode, (unsigned char)r.mode);
    }
    rv_vtg v;
    if (!rv_vtg_from(s, &v))
        sb_none(o);
    else {
        sb_tok(o, "V");
        ofv(o, v.has_course_true_deg, v.course_true_deg);
        ofv(o, v.has_speed_knots, v.speed_knots);
        ofv(o, v.has_speed_kmh, v.speed_kmh);
        sb_ou(o, v.has_mode, (unsigned char)v.mode);
    }
    rv_gsa a;
    if (!rv_gsa_from(s, &a))
        sb_none(o);
    else {
        sb_tok(o, "A");
        sb_ou(o, a.has_fix_type, a.fix_type);
        sb_u(o, a.n_prns);
        for (size_t i = 0; i < a.n_prns; i++) sb_u(o, a.prns[i]);
        ofv(o, a.has_pdop, a.pdop);
        ofv(o, a.has_hdop, a.hdop);
        ofv(o, a.has_vdop, a.vdop);
        oc(o, a.system);
        rv_gsa_free(&a);
    }
    rv_gsv w;
    if (!rv_gsv_from(s, &w))
        sb_none(o);
    else {
        sb_tok(o, "V");
        sb_ou(o, w.has_total_messages, w.total_messages);
        sb_ou(o, w.has_message_number, w.message_number);
        sb_ou(o, w.has_in_view, w.in_view);
        sb_u(o, w.n_sats);
        for (size_t i = 0; i < w.n_sats; i++) {
            sb_u(o, w.sats[i].prn);
            if (w.sats[i].has_elevation_deg)
                sb_i(o, w.sats[i].elevation_deg);
            else
                sb_none(o);
            sb_ou(o, w.sats[i].has_azimuth_deg, w.sats[i].azimuth_deg);
            sb_ou(o, w.sats[i].has_snr_dbhz, w.sats[i].snr_dbhz);
        }
        sb_ou(o, w.has_signal_id, w.signal_id);
        rv_gsv_free(&w);
    }
}

static bool h_nmea_parse(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *l = tr_x(in, &n);
    rv_sentence s;
    rv_nmea_err e = rv_parse_sentence((const char *)l, n, &s);
    if (e == RV_NMEA_OK) {
        sb_tok(out, "O");
        sentence_out(out, &s);
        rv_sentence_free(&s);
    } else {
        sb_tok(out, "E");
        sb_u(out, (uint64_t)e);
        ge_ds d = {0};
        rv_nmea_err_text(&d, e, s.expected, s.got);
        xd(out, &d);
        if (e == RV_NMEA_BAD_CHECKSUM) {
            sb_u(out, s.expected);
            sb_u(out, s.got);
        }
    }
    return true;
}

static bool h_nmea_champs(tr_t *in, sb_t *out)
{
    size_t n, hn;
    uint8_t *s = tr_x(in, &n), *h = tr_x(in, &hn);
    rv_utc t;
    bool ok = rv_utc_parse((const char *)s, n, &t);
    utc_out(out, ok, t);
    rv_date d;
    ok = rv_date_parse((const char *)s, n, &d);
    date_out(out, ok, d);
    double v;
    ok = rv_num((const char *)s, n, &v);
    ofv(out, ok, v);
    ok = rv_parse_lat((const char *)s, n, (const char *)h, hn, &v);
    ofv(out, ok, v);
    ok = rv_parse_lon((const char *)s, n, (const char *)h, hn, &v);
    ofv(out, ok, v);
    return true;
}

static rv_const const_in(tr_t *in)
{
    if (tr_none(in)) return RV_CONST_NONE;
    return (rv_const)tr_u(in);
}

static bool h_const(tr_t *in, sb_t *out)
{
    uint16_t prn = (uint16_t)tr_u(in);
    size_t tn;
    uint8_t *t = tr_x(in, &tn);
    uint8_t id = (uint8_t)tr_u(in);
    rv_const hint = const_in(in);
    sb_u(out, (uint64_t)rv_const_from_prn(prn));
    oc(out, rv_const_from_talker((const char *)t, tn));
    oc(out, rv_const_from_system_id(id));
    sb_u(out, (uint64_t)rv_const_classify(prn, hint));
    return true;
}

static bool h_demux(tr_t *in, sb_t *out)
{
    size_t nc = (size_t)tr_u(in);
    rv_demux d;
    rv_demux_init(&d);
    for (size_t k = 0; k < nc; k++) {
        size_t n;
        uint8_t *b = tr_x(in, &n);
        rv_items it = {0};
        rv_demux_push(&d, b, n, &it);
        sb_u(out, it.n);
        for (size_t i = 0; i < it.n; i++) {
            const rv_item *x = &it.v[i];
            if (x->k == RV_ITEM_NMEA) {
                sb_tok(out, "N");
                sb_x(out, x->data, x->len);
            } else if (x->k == RV_ITEM_UBX) {
                sb_tok(out, "U");
                sb_u(out, x->ubx_class);
                sb_u(out, x->ubx_id);
                sb_u(out, x->len);
            } else {
                sb_tok(out, "R");
                sb_u(out, x->msg_type);
                sb_u(out, x->len);
                sb_x(out, x->data, x->len);
            }
        }
        rv_items_free(&it);
        const rv_demux_stats *s = &d.stats;
        sb_u(out, s->nmea_sentences);
        sb_u(out, s->bad_checksums);
        sb_u(out, s->malformed);
        sb_u(out, s->ubx_frames);
        sb_u(out, s->rtcm_frames);
        sb_u(out, s->skipped_bytes);
        sb_u(out, rv_demux_pending(&d));
    }
    rv_demux_free(&d);
    return true;
}

static bool h_ubx(tr_t *in, sb_t *out)
{
    uint8_t cl = (uint8_t)tr_u(in), id = (uint8_t)tr_u(in);
    size_t n, fl;
    uint8_t *p = tr_x(in, &n);
    uint8_t *f = rv_encode_ubx(cl, id, p, n, &fl);
    sb_x(out, f, fl);
    free(f);
    uint8_t a, b;
    rv_ubx_checksum(p, n, &a, &b);
    sb_u(out, a);
    sb_u(out, b);
    return true;
}

static bool h_fix(tr_t *in, sb_t *out)
{
    rv_fix_tracker t;
    rv_fix_tracker_init(&t);
    size_t ne = (size_t)tr_u(in);
    for (size_t k = 0; k < ne; k++) {
        size_t nl = (size_t)tr_u(in);
        for (size_t l = 0; l < nl; l++) {
            size_t n;
            uint8_t *s = tr_x(in, &n);
            int64_t now = tr_i(in);
            sb_b(out, rv_fix_push_line(&t, (const char *)s, n, now));
        }
        int64_t at = tr_i(in);
        rv_fix f = rv_fix_snapshot(&t, at);
        rj j = rv_fix_json(&f);
        size_t jn;
        char *js = rj_to_string(&j, &jn);
        sb_x(out, js, jn);
        free(js);
        rj_free(&j);
        rv_fix fp;
        bool fresh = rv_fix_fresh_position(&t, at, &fp);
        if (fresh) rv_fix_free(&fp);
        sb_b(out, fresh);
        sb_b(out, rv_fix_has_epoch(&t));
        ge_ds d = {0};
        if (rv_fix_tracker_caster_gga(&t, at, &d))
            xd(out, &d);
        else
            sb_none(out);
        ge_ds d2 = {0};
        if (rv_fix_caster_gga(&f, at, &d2))
            xd(out, &d2);
        else
            sb_none(out);
        rv_fix_free(&f);
    }
    rv_fix_tracker_free(&t);
    return true;
}

static bool h_x25(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *b = tr_x(in, &n);
    sb_u(out, rv_x25(b, n));
    for (uint32_t id = 0; id < 300; id++) {
        uint8_t e;
        if (rv_crc_extra(id, &e)) {
            sb_u(out, id);
            sb_u(out, e);
        }
    }
    return true;
}

static bool h_mav_parser(tr_t *in, sb_t *out)
{
    size_t nc = (size_t)tr_u(in);
    rv_mav_parser p;
    rv_mav_parser_init(&p);
    for (size_t k = 0; k < nc; k++) {
        size_t n;
        uint8_t *b = tr_x(in, &n);
        rv_mav_frames f = {0};
        rv_mav_parser_push(&p, b, n, &f);
        sb_u(out, f.n);
        for (size_t i = 0; i < f.n; i++) {
            sb_u(out, f.v[i].seq);
            sb_u(out, f.v[i].system_id);
            sb_u(out, f.v[i].component_id);
            sb_u(out, f.v[i].msg_id);
            sb_x(out, f.v[i].payload, f.v[i].len);
        }
        rv_mav_frames_free(&f);
        sb_u(out, p.frames);
        sb_u(out, p.bad_crc);
        sb_u(out, p.unknown);
        sb_u(out, p.dropped_bytes);
    }
    rv_mav_parser_free(&p);
    return true;
}

static bool h_mav_sender(tr_t *in, sb_t *out)
{
    uint8_t sys = (uint8_t)tr_u(in), comp = (uint8_t)tr_u(in);
    rv_mav_sender s;
    rv_mav_sender_init(&s, sys, comp);
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n; k++) {
        uint64_t op = tr_u(in);
        if (op == 0) {
            ge_ds d = {0};
            rv_mav_heartbeat(&s, &d);
            xd(out, &d);
        } else if (op == 1) {
            uint8_t ts = (uint8_t)tr_u(in), tc = (uint8_t)tr_u(in);
            uint32_t id = (uint32_t)tr_u(in), iv = (uint32_t)tr_u(in);
            ge_ds d = {0};
            rv_mav_set_message_interval(&s, ts, tc, id, iv, &d);
            xd(out, &d);
        } else {
            size_t bn;
            uint8_t *b = tr_x(in, &bn);
            ge_ds f[5] = {0};
            size_t m = rv_mav_rtcm(&s, b, bn, f);
            sb_u(out, m);
            for (size_t i = 0; i < m; i++) xd(out, &f[i]);
        }
    }
    return true;
}

static bool h_mav_gps(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *p = tr_x(in, &n);
    int64_t now = tr_i(in);
    rv_gps_raw r;
    rv_decode_gps_raw(p, n, &r);
    sb_u(out, r.time_usec);
    sb_f(out, r.lat);
    sb_f(out, r.lon);
    sb_f(out, r.alt_msl);
    ofv(out, r.has_alt_ellipsoid, r.alt_ellipsoid);
    ofv(out, r.has_hdop, r.hdop);
    ofv(out, r.has_vdop, r.vdop);
    ofv(out, r.has_speed_ms, r.speed_ms);
    ofv(out, r.has_course_deg, r.course_deg);
    sb_u(out, r.fix_type);
    sb_u(out, r.satellites);
    ofv(out, r.has_h_acc, r.h_acc);
    ofv(out, r.has_v_acc, r.v_acc);
    sb_u(out, rv_gga_quality(r.fix_type));
    ge_ds d = {0};
    (void)rv_to_nmea(&r, now, &d);
    xd(out, &d);
    return true;
}

const handler_t COEUR_HANDLERS[] = {
    {"rv_nmea_parse", h_nmea_parse}, {"rv_nmea_champs", h_nmea_champs}, {"rv_const", h_const},
    {"rv_demux", h_demux}, {"rv_ubx", h_ubx}, {"rv_fix", h_fix}, {"rv_x25", h_x25},
    {"rv_mav_parser", h_mav_parser}, {"rv_mav_sender", h_mav_sender}, {"rv_mav_gps", h_mav_gps},
    {nullptr, nullptr}};
