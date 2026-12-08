/* Parité de gnss_engine::ubx, sbf, rxhealth (lot 2d). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_sbf.h"

static void health_out(sb_t *o, bool has, const ge_rx_health *h)
{
    if (!has) {
        sb_none(o);
        return;
    }
    sb_u(o, h->antenna);
    sb_of(o, h->has_temperature, h->temperature_c);
    sb_ou(o, h->has_cpu_load, h->cpu_load_pct);
    sb_b(o, h->cpu_overload);
    sb_ou(o, h->has_jamming, h->jamming);
    sb_ou(o, h->has_uptime, h->uptime_s);
}

static void health_of(sb_t *o, int rc, const ge_rx_health *h) { health_out(o, rc == GC_OK, h); }

static void output_out(sb_t *o, const ge_rx_output *out)
{
    sb_u(o, out->n_epochs);
    for (size_t i = 0; i < out->n_epochs; i++) sb_epoch_obs(o, &out->epochs[i]);
    sb_u(o, out->n_ephs);
    for (size_t i = 0; i < out->n_ephs; i++) sb_eph(o, &out->ephs[i]);
}

static bool ephs_out(sb_t *o, const ge_nav_decoder *d)
{
    const ge_ephemeris **v;
    size_t n;
    if (ge_nav_decoder_ephemerides(d, &v, &n) != GC_OK) return false;
    sb_u(o, n);
    for (size_t i = 0; i < n; i++) sb_eph(o, v[i]);
    free(v);
    return true;
}

static bool h_bits(tr_t *in, sb_t *out)
{
    size_t n;
    const uint8_t *src = tr_x(in, &n);
    uint8_t *b = case_alloc(n + 1);
    if (n) memcpy(b, src, n);
    for (int k = 0; k < 8 && !in->err; k++) {
        size_t pos = (size_t)tr_u(in), len = (size_t)tr_u(in);
        uint64_t v = tr_u(in);
        sb_u(out, ge_getbitu(b, n, pos, len));
        sb_u(out, (uint64_t)ge_getbits(b, n, pos, len ? len : 1));
        ge_setbitu(b, n, pos, len, v);
        sb_x(out, b, n);
    }
    return !in->err;
}

static bool h_health(tr_t *in, sb_t *out)
{
    uint8_t cpu = (uint8_t)tr_u(in);
    uint32_t st = (uint32_t)tr_u(in), er = (uint32_t)tr_u(in);
    bool ht = !tr_none(in);
    double temp = ht ? tr_f(in) : 0.0;
    size_t nb = (size_t)tr_u(in);
    if (in->err || nb > 16) return false;
    uint8_t blocks[16][3];
    for (size_t k = 0; k < nb; k++)
        for (int z = 0; z < 3; z++) blocks[k][z] = (uint8_t)tr_u(in);
    size_t rn;
    const uint8_t *raw = tr_x(in, &rn);
    if (in->err) return false;
    uint8_t *s, *u;
    size_t sn, un;
    ge_rx_health h;
    if (ge_encode_sbf_receiver_status(cpu, st, er, ht, temp, &s, &sn) != GC_OK) return false;
    sb_x(out, s, sn);
    int rc = ge_rx_health_from_sbf(s, sn, &h);
    health_of(out, rc, &h);
    free(s);
    if (ge_encode_ubx_mon_rf((const uint8_t(*)[3])blocks, nb, &u, &un) != GC_OK) return false;
    sb_x(out, u, un);
    rc = ge_rx_health_from_ubx_mon_rf(u, un, &h);
    health_of(out, rc, &h);
    free(u);
    rc = ge_rx_health_from_sbf(raw, rn, &h);
    health_of(out, rc, &h);
    rc = ge_rx_health_from_ubx_mon_rf(raw, rn, &h);
    health_of(out, rc, &h);
    uint8_t *rb = case_alloc(rn + 1);
    if (rn) memcpy(rb, raw, rn);
    if (rn >= 6) {
        rb[4] = 4014 & 0xFF;
        rb[5] = 4014 >> 8;
    }
    rc = ge_rx_health_from_sbf(rb, rn, &h);
    health_of(out, rc, &h);
    return true;
}

static bool push_out(sb_t *o, int rc, ge_rx_output *x)
{
    if (rc != GC_OK) return false;
    output_out(o, x);
    ge_rx_output_free(x);
    return true;
}

static bool h_nav(tr_t *in, sb_t *out)
{
    ge_ephemeris e;
    tr_eph(in, &e);
    ge_epoch t = {tr_i(in), 0.0};
    t.frac = tr_f(in);
    if (in->err) return false;
    ge_bytes *v;
    size_t n;
    if (ge_ubx_encode_sfrbx(&e, t, &v, &n) != GC_OK) return false;
    for (size_t i = 0; i < n; i++) sb_x(out, v[i].b, v[i].n);
    ge_bytes_list_free(v, n);
    sb_u(out, 0);
    if (ge_sbf_encode_raw_nav(&e, t, &v, &n) != GC_OK) return false;
    for (size_t i = 0; i < n; i++) sb_x(out, v[i].b, v[i].n);
    ge_bytes_list_free(v, n);
    sb_u(out, 0);
    ge_leap_source lu, ls;
    ge_leap_source_init(&lu);
    ge_leap_source_init(&ls);
    ge_ubx_converter cu;
    ge_ubx_converter_new(&cu, 3);
    cu.nav.leap = &lu;
    cu.has_time_hint = true;
    cu.time_hint = t;
    if (e.glonass) {
        cu.nav.has_glo_channel[e.g.sat.prn] = true;
        cu.nav.glo_channel[e.g.sat.prn] = e.g.channel;
    }
    ge_sbf_converter cs;
    ge_sbf_converter_new(&cs, 3);
    cs.nav.leap = &ls;
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++) {
        size_t fn, sn;
        const uint8_t *fu = tr_x(in, &fn), *fs = tr_x(in, &sn);
        if (in->err) {
            ok = false;
            break;
        }
        ge_rx_output x;
        ok = push_out(out, ge_ubx_converter_push(&cu, fu, fn, &x), &x) && push_out(out, ge_sbf_converter_push(&cs, fs, sn, &x), &x);
    }
    ok = ok && ephs_out(out, &cu.nav) && ephs_out(out, &cs.nav);
    if (ok) {
        sb_u(out, cu.sfrbx);
        sb_u(out, cs.raw_nav);
        sb_u(out, cu.deframer.frames);
        sb_u(out, cs.deframer.blocks);
    }
    ge_ubx_converter_free(&cu);
    ge_sbf_converter_free(&cs);
    return ok;
}

/* Fin de semaine (cas `rx_nav_semaine` : GPS et Galileo ; `rx_nav_bdt` : BeiDou D1) : l'éphéméride
 * encodée à l'instant d'émission `t` (UBX puis SBF, deux passages) doit être relue avec sa toe,
 * même quand toe est dans la semaine suivante. */
static bool decoded_toe(const ge_nav_decoder *d, gc_sat sat, ge_epoch toe)
{
    const ge_ephemeris **v;
    size_t n;
    if (ge_nav_decoder_ephemerides(d, &v, &n) != GC_OK) return false;
    bool ok = false;
    for (size_t i = 0; i < n; i++)
        if (!v[i]->glonass && v[i]->k.sat.sys == sat.sys && v[i]->k.sat.prn == sat.prn)
            ok = v[i]->k.toe.sec == toe.sec && v[i]->k.toe.frac == toe.frac;
    free(v);
    return ok;
}

static bool h_nav_semaine_fin(tr_t *in, sb_t *out)
{
    ge_ephemeris e;
    tr_eph(in, &e);
    ge_epoch t = {tr_i(in), 0.0};
    t.frac = tr_f(in);
    if (in->err || e.glonass) return false;
    ge_leap_source lu, ls;
    ge_leap_source_init(&lu);
    ge_leap_source_init(&ls);
    ge_ubx_converter cu;
    ge_ubx_converter_new(&cu, 3);
    cu.nav.leap = &lu;
    cu.has_time_hint = true;
    cu.time_hint = t;
    ge_sbf_converter cs;
    ge_sbf_converter_new(&cs, 3);
    cs.nav.leap = &ls;
    bool ok = true;
    for (int pass = 0; pass < 2 && ok; pass++) {
        ge_bytes *v = nullptr;
        size_t n = 0;
        ge_rx_output x;
        ok = ge_ubx_encode_sfrbx(&e, t, &v, &n) == GC_OK;
        for (size_t i = 0; ok && i < n; i++) {
            ok = ge_ubx_converter_push(&cu, v[i].b, v[i].n, &x) == GC_OK;
            if (ok) ge_rx_output_free(&x);
        }
        ge_bytes_list_free(v, n);
        v = nullptr;
        n = 0;
        ok = ok && ge_sbf_encode_raw_nav(&e, t, &v, &n) == GC_OK;
        for (size_t i = 0; ok && i < n; i++) {
            ok = ge_sbf_converter_push(&cs, v[i].b, v[i].n, &x) == GC_OK;
            if (ok) ge_rx_output_free(&x);
        }
        ge_bytes_list_free(v, n);
    }
    ok = ok && decoded_toe(&cu.nav, e.k.sat, e.k.toe) && decoded_toe(&cs.nav, e.k.sat, e.k.toe);
    if (ok)
        for (int k = 0; k < 2; k++) {
            sb_i(out, e.k.toe.sec);
            sb_f(out, e.k.toe.frac);
        }
    ge_ubx_converter_free(&cu);
    ge_sbf_converter_free(&cs);
    return ok;
}

static bool h_stream(tr_t *in, sb_t *out)
{
    bool sbf = tr_b(in);
    ge_sim_config cfg;
    if (!tr_sim_config(in, &cfg)) return false;
    size_t nc = (size_t)tr_u(in);
    if (in->err) return false;
    const uint8_t **ch = case_alloc((nc + 1) * sizeof *ch);
    size_t *cn = case_alloc((nc + 1) * sizeof *cn);
    for (size_t k = 0; k < nc; k++) ch[k] = tr_x(in, &cn[k]);
    if (in->err) return false;
    ge_leap_source ls;
    ge_leap_source_init(&ls);
    bool ok = true;
    if (sbf) {
        ge_sbf_converter cv;
        ge_sbf_converter_new(&cv, 7);
        cv.nav.leap = &ls;
        for (size_t k = 0; k < nc && ok; k++) {
            ge_rx_output x;
            ok = push_out(out, ge_sbf_converter_push(&cv, ch[k], cn[k], &x), &x);
        }
        ok = ok && ephs_out(out, &cv.nav);
        if (ok) {
            sb_u(out, cv.meas);
            sb_u(out, cv.raw_nav);
            sb_u(out, cv.deframer.blocks);
            sb_u(out, cv.deframer.crc_errors);
            health_out(out, cv.has_health, &cv.health);
            if (cv.has_last_epoch) {
                sb_i(out, cv.last_epoch.sec);
                sb_f(out, cv.last_epoch.frac);
            } else
                sb_none(out);
        }
        ge_sbf_converter_free(&cv);
    } else {
        bool hint = tr_b(in);
        ge_ubx_converter cv;
        ge_ubx_converter_new(&cv, 7);
        cv.nav.leap = &ls;
        if (hint) {
            cv.has_time_hint = true;
            cv.time_hint = cfg.start;
        }
        for (size_t k = 0; k < nc && ok; k++) {
            ge_rx_output x;
            ok = push_out(out, ge_ubx_converter_push(&cv, ch[k], cn[k], &x), &x);
        }
        ok = ok && ephs_out(out, &cv.nav);
        if (ok) {
            sb_u(out, cv.rawx);
            sb_u(out, cv.sfrbx);
            sb_u(out, cv.deframer.frames);
            sb_u(out, cv.deframer.checksum_errors);
            health_out(out, cv.has_health, &cv.health);
            if (cv.has_last_epoch) {
                sb_i(out, cv.last_epoch.sec);
                sb_f(out, cv.last_epoch.frac);
            } else
                sb_none(out);
        }
        ge_ubx_converter_free(&cv);
    }
    if (ok) {
        const int64_t d[4] = {-400 * 86400LL, 0, 200 * 86400LL, 900 * 86400LL};
        for (int k = 0; k < 4; k++) sb_u(out, (uint64_t)ge_leap_at_gps(&ls, cfg.start.sec + d[k]));
        sb_b(out, ge_leap_disagrees(&ls));
    }
    return ok && !in->err;
}

static bool h_raw(tr_t *in, sb_t *out)
{
    size_t n;
    const uint8_t *p = tr_x(in, &n);
    if (in->err) return false;
    double a, b, h;
    if (ge_ubx_parse_nav_pvt(p, n, &a, &b, &h) == GC_OK) {
        sb_f(out, a);
        sb_f(out, b);
        sb_f(out, h);
    } else
        sb_none(out);
    if (ge_sbf_parse_pvt_geodetic(p, n, &a, &b, &h) == GC_OK) {
        sb_fc(out, a);
        sb_fc(out, b);
        sb_f(out, h);
    } else
        sb_none(out);
    ge_lock_map lock = {0};
    ge_epoch_obs e;
    int rc = ge_ubx_parse_rawx(p, n, 2, &lock, &e);
    if (rc == GC_OK) {
        sb_epoch_obs(out, &e);
        ge_epoch_obs_free(&e);
    } else if (rc == GC_NONE)
        sb_none(out);
    else
        return false;
    ge_lock_map_free(&lock);
    int64_t ls;
    bool valid;
    if (ge_ubx_rawx_leap(p, n, &ls, &valid) == GC_OK) {
        sb_u(out, (uint64_t)ls);
        sb_b(out, valid);
    } else
        sb_none(out);
    gc_constellation sys;
    uint8_t prn;
    bool hc;
    int8_t chan;
    uint32_t *w;
    size_t nw;
    rc = ge_ubx_parse_sfrbx(p, n, &sys, &prn, &hc, &chan, &w, &nw);
    if (rc == GC_OK) {
        sb_u(out, sys);
        sb_u(out, prn);
        if (hc)
            sb_u(out, (uint64_t)(int64_t)chan);
        else
            sb_none(out);
        sb_u(out, nw);
        for (size_t i = 0; i < nw; i++) sb_u(out, w[i]);
        free(w);
    } else if (rc == GC_NONE)
        sb_none(out);
    else
        return false;
    rc = ge_sbf_parse_meas_epoch(p, n, 2, &lock, &e);
    if (rc == GC_OK) {
        sb_epoch_obs(out, &e);
        ge_epoch_obs_free(&e);
    } else if (rc == GC_NONE)
        sb_none(out);
    else
        return false;
    ge_lock_map_free(&lock);
    ge_sbf_deframer d = {0};
    ge_bytes blk;
    if (ge_sbf_deframer_push(&d, p, n) != GC_OK ||
        ge_sbf_block(ge_sbf_block_id(p, n), n ? p[0] & 7 : 0, p, n, &blk) != GC_OK)
        return false;
    rc = ge_sbf_deframer_push(&d, blk.b, blk.n);
    ge_bytes_free(&blk);
    if (rc != GC_OK) return false;
    ge_bytes b2;
    while (ge_sbf_deframer_next(&d, &b2) == GC_OK) {
        sb_x(out, b2.b, b2.n);
        ge_bytes_free(&b2);
    }
    sb_u(out, d.blocks);
    sb_u(out, d.crc_errors);
    sb_u(out, ge_sbf_crc16(p, n));
    ge_sbf_deframer_free(&d);
    ge_ubx_deframer du = {0};
    uint8_t *f;
    size_t fl;
    if (ge_ubx_deframer_push(&du, p, n) != GC_OK || ge_ubx_frame(n ? p[0] : 0, n > 1 ? p[1] : 0, p, n, &f, &fl) != GC_OK)
        return false;
    rc = ge_ubx_deframer_push(&du, f, fl);
    free(f);
    if (rc != GC_OK) return false;
    uint8_t cl, id, *pl;
    size_t pn;
    while (ge_ubx_deframer_next(&du, &cl, &id, &pl, &pn) == GC_OK) {
        sb_u(out, cl);
        sb_u(out, id);
        sb_x(out, pl, pn);
        free(pl);
    }
    sb_u(out, du.frames);
    sb_u(out, du.checksum_errors);
    ge_ubx_deframer_free(&du);
    for (unsigned v = 0; v <= 255; v++) {
        gc_sat s;
        if (ge_sbf_sat_of((uint8_t)v, &s) == GC_OK) {
            sb_u(out, s.sys);
            sb_u(out, s.prn);
        }
    }
    return true;
}

const handler_t RX_HANDLERS[] = {{"rx_bits", h_bits},     {"rx_health", h_health}, {"rx_nav", h_nav},
                                 {"rx_nav_semaine", h_nav_semaine_fin}, {"rx_nav_bdt", h_nav_semaine_fin},
                                 {"rx_stream", h_stream}, {"rx_raw", h_raw},       {nullptr, nullptr}};
