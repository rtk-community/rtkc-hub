/* Parité de gnss_engine::obs. */
#include "ge_test/eng.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_sigqc.h"

#include <string.h>

static ge_epoch ep_in(tr_t *in)
{
    ge_epoch e;
    e.sec = tr_i(in);
    e.frac = tr_f(in);
    return e;
}

static bool opt_f(tr_t *in, double *v)
{
    if (tr_none(in)) {
        *v = 0.0;
        return false;
    }
    *v = tr_f(in);
    return true;
}

/* Satellite lu (signaux alloués : à libérer). */
bool tr_sat_obs(tr_t *in, ge_sat_obs *s)
{
    memset(s, 0, sizeof *s);
    s->sat.sys = (gc_constellation)tr_u(in);
    s->sat.prn = (uint8_t)tr_u(in);
    if (!tr_none(in)) {
        s->has_glo_channel = true;
        s->glo_channel = (int8_t)tr_i(in);
    }
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n && !in->err; k++) {
        ge_obs_signal x;
        memset(&x, 0, sizeof x);
        x.sig.band = (uint8_t)tr_u(in);
        x.sig.attr = (uint32_t)tr_u(in);
        x.has_code = opt_f(in, &x.code);
        x.has_phase = opt_f(in, &x.phase);
        x.has_doppler = opt_f(in, &x.doppler);
        x.has_cnr = opt_f(in, &x.cnr);
        if (!tr_none(in)) {
            x.has_lock = true;
            x.lock_ms = tr_u(in);
        }
        x.slip = tr_b(in);
        x.half_cycle = tr_b(in);
        if (ge_sat_obs_push(s, &x)) return false;
    }
    return !in->err;
}

static void ofc(sb_t *o, bool has, double v)
{
    if (has)
        sb_fc(o, v);
    else
        sb_none(o);
}

void sb_sat_obs(sb_t *o, const ge_sat_obs *s)
{
    sb_u(o, (uint64_t)s->sat.sys);
    sb_u(o, s->sat.prn);
    if (s->has_glo_channel)
        sb_i(o, s->glo_channel);
    else
        sb_none(o);
    sb_u(o, s->n_signals);
    for (size_t k = 0; k < s->n_signals; k++) {
        const ge_obs_signal *x = &s->signals[k];
        sb_u(o, x->sig.band);
        sb_u(o, x->sig.attr);
        ofc(o, x->has_code, x->code);
        ofc(o, x->has_phase, x->phase);
        ofc(o, x->has_doppler, x->doppler);
        ofc(o, x->has_cnr, x->cnr);
        sb_ou(o, x->has_lock, x->lock_ms);
        sb_b(o, x->slip);
        sb_b(o, x->half_cycle);
    }
}

void sb_epoch_obs(sb_t *o, const ge_epoch_obs *e)
{
    sb_i(o, e->t.sec);
    sb_f(o, e->t.frac);
    sb_u(o, e->station_id);
    sb_u(o, e->n_sats);
    for (size_t k = 0; k < e->n_sats; k++) sb_sat_obs(o, &e->sats[k]);
}

static bool block_out(sb_t *o, int rc, const ge_msm_block *b)
{
    if (rc == GC_NONE) {
        sb_none(o);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_i(o, b->e.t.sec);
    sb_f(o, b->e.t.frac);
    sb_u(o, b->e.station_id);
    sb_b(o, b->more);
    sb_u(o, b->e.n_sats);
    for (size_t k = 0; k < b->e.n_sats; k++) sb_sat_obs(o, &b->e.sats[k]);
    return true;
}

static bool h_lock(tr_t *in, sb_t *out)
{
    for (unsigned n = 0; n <= 255; n++) sb_u(out, ge_lock_ms_4bit((uint8_t)n));
    for (unsigned n = 0; n <= 1100; n++) sb_u(out, ge_lock_ms_10bit((uint16_t)n));
    const uint16_t ex[3] = {UINT16_MAX, 32768, 4095};
    for (int k = 0; k < 3; k++) sb_u(out, ge_lock_ms_10bit(ex[k]));
    const uint64_t ms[13] = {0, 1, 63, 64, 65, 127, 128, 1000, 524287, 524288, (uint64_t)1 << 30, (uint64_t)1 << 40,
                             UINT64_MAX};
    for (int k = 0; k < 13; k++) sb_u(out, ge_lock_10bit_from_ms(ms[k]));
    while (!tr_done(in) && !in->err) sb_u(out, ge_lock_10bit_from_ms(tr_u(in)));
    return true;
}

static bool h_msm_epoch(tr_t *in, sb_t *out)
{
    gc_constellation sys = (gc_constellation)tr_u(in);
    uint32_t raw = (uint32_t)tr_u(in);
    ge_epoch near = ep_in(in);
    uint8_t id = (uint8_t)tr_u(in);
    gc_signal sig;
    sig.band = (uint8_t)tr_u(in);
    sig.attr = (uint32_t)tr_u(in);
    ge_epoch e = ge_msm_epoch(sys, raw, near);
    sb_i(out, e.sec);
    sb_f(out, e.frac);
    sb_u(out, ge_msm_sat(sys, id).prn);
    sb_b(out, ge_msm_signal_ok(sys, sig));
    return true;
}

static bool h_msm_decode(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *p = tr_x(in, &n);
    ge_epoch near = ep_in(in);
    size_t nch = (size_t)tr_u(in);
    ge_glo_channel *ch = case_alloc((nch + 1) * sizeof *ch);
    for (size_t k = 0; k < nch; k++) {
        ch[k].sat = gc_sat_new(GC_GLONASS, (uint8_t)tr_u(in));
        ch[k].channel = (int8_t)tr_i(in);
    }
    ge_msm_block b;
    int rc = ge_msm_from_rtcm(p, n, near, ch, nch, &b);
    bool ok = block_out(out, rc, &b);
    ge_msm_block_free(&b);
    return ok;
}

bool tr_epoch_obs(tr_t *in, ge_epoch_obs *e)
{
    memset(e, 0, sizeof *e);
    e->t = ep_in(in);
    e->station_id = (uint16_t)tr_u(in);
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n && !in->err; k++) {
        ge_sat_obs s;
        bool ok = tr_sat_obs(in, &s) && ge_epoch_obs_push(e, &s) == GC_OK;
        ge_sat_obs_free(&s);
        if (!ok) return false;
    }
    return !in->err;
}

static bool h_msm7(tr_t *in, sb_t *out)
{
    size_t nep = (size_t)tr_u(in);
    ge_msm7_encoder enc;
    ge_msm7_encoder_init(&enc);
    bool ok = true;
    for (size_t q = 0; q < nep && ok; q++) {
        ge_epoch_obs e;
        if (!tr_epoch_obs(in, &e)) {
            ge_epoch_obs_free(&e);
            ok = false;
            break;
        }
        uint16_t station = (uint16_t)tr_u(in);
        bool fresh = tr_b(in);
        ge_payloads pl;
        int rc = fresh ? ge_encode_msm7(&e, station, &pl) : ge_msm7_encode(&enc, &e, station, &pl);
        if (rc != GC_OK) {
            ge_epoch_obs_free(&e);
            ok = false;
            break;
        }
        sb_u(out, pl.n);
        for (size_t k = 0; k < pl.n; k++) {
            sb_x(out, pl.items[k].data, pl.items[k].len);
            ge_msm_block b;
            int r2 = ge_msm_from_rtcm(pl.items[k].data, pl.items[k].len, e.t, nullptr, 0, &b);
            ok &= block_out(out, r2, &b);
            ge_msm_block_free(&b);
        }
        ge_payloads_free(&pl);
        for (size_t s = 0; s < e.n_sats; s++) {
            const ge_sat_obs *so = &e.sats[s];
            for (size_t g = 0; g < so->n_signals; g++) {
                int64_t c;
                if (ge_msm7_phase_offset_cycles(&enc, so->sat, so->signals[g].sig, &c) == GC_OK)
                    sb_i(out, c);
                else
                    sb_none(out);
            }
            double f;
            bool hf = ge_sat_obs_frequency(so, 1, &f) == GC_OK;
            ofc(out, hf, f);
            sb_b(out, ge_epoch_obs_sat(&e, so->sat) != nullptr);
        }
        ge_epoch_obs_free(&e);
    }
    ge_msm7_encoder_free(&enc);
    return ok;
}

static bool h_assembler(tr_t *in, sb_t *out)
{
    ge_epoch_assembler a;
    ge_epoch_assembler_init(&a);
    size_t nops = (size_t)tr_u(in);
    bool ok = true;
    for (size_t q = 0; q < nops && ok; q++) {
        uint64_t op = tr_u(in);
        ge_epoch_obs e;
        bool has;
        if (op == 0) {
            has = ge_epoch_assembler_pop(&a, &e);
        } else if (op == 1) {
            has = ge_epoch_assembler_flush(&a, &e);
        } else {
            ge_msm_block b;
            memset(&b, 0, sizeof b);
            b.e.t = ep_in(in);
            b.e.station_id = (uint16_t)tr_u(in);
            b.more = tr_b(in);
            size_t n = (size_t)tr_u(in);
            for (size_t k = 0; k < n && ok; k++) {
                ge_sat_obs s;
                ok = tr_sat_obs(in, &s) && ge_epoch_obs_push(&b.e, &s) == GC_OK;
                ge_sat_obs_free(&s);
            }
            if (!ok) {
                ge_msm_block_free(&b);
                break;
            }
            ok = ge_epoch_assembler_push(&a, &b, &e, &has) == GC_OK;
            C_CHECK(b.e.sats == nullptr && b.e.n_sats == 0, "assembler : bloc consommé");
        }
        if (has) {
            sb_epoch_obs(out, &e);
            ge_epoch_obs_free(&e);
        } else {
            sb_none(out);
        }
        sb_u(out, a.mixed_station_ids);
    }
    ge_epoch_obs e;
    while (ok && ge_epoch_assembler_flush(&a, &e)) {
        sb_epoch_obs(out, &e);
        ge_epoch_obs_free(&e);
    }
    sb_u(out, a.mixed_station_ids);
    ge_epoch_assembler_free(&a);
    return ok;
}

typedef struct {
    gc_sat sat[64];
    double el[64];
    size_t n;
} elev_t;

static bool elev_fn(gc_sat sat, void *ctx, double *out)
{
    const elev_t *e = ctx;
    for (size_t k = 0; k < e->n; k++)
        if (e->sat[k].sys == sat.sys && e->sat[k].prn == sat.prn) {
            *out = e->el[k];
            return true;
        }
    return false;
}

static void entries_out(sb_t *o, const ge_sigqc_entry *v, size_t n)
{
    sb_u(o, n);
    for (size_t k = 0; k < n; k++) {
        sb_xs(o, v[k].key);
        sb_fc(o, v[k].value);
    }
}

static bool h_sigqc(tr_t *in, sb_t *out)
{
    ge_signal_qc q;
    ge_signal_qc_init(&q);
    size_t nwin = (size_t)tr_u(in);
    bool ok = true;
    for (size_t w = 0; w < nwin && ok; w++) {
        size_t nep = (size_t)tr_u(in);
        for (size_t k = 0; k < nep && ok; k++) {
            ge_epoch_obs e;
            memset(&e, 0, sizeof e);
            e.t = ep_in(in);
            e.station_id = 1;
            size_t n = (size_t)tr_u(in);
            for (size_t s = 0; s < n && ok; s++) {
                ge_sat_obs so;
                ok = tr_sat_obs(in, &so) && ge_epoch_obs_push(&e, &so) == GC_OK;
                ge_sat_obs_free(&so);
            }
            ok = ok && ge_signal_qc_push(&q, &e) == GC_OK;
            ge_epoch_obs_free(&e);
        }
        elev_t el = {.n = 0};
        size_t ne = (size_t)tr_u(in);
        for (size_t k = 0; k < ne && ok; k++) {
            gc_sat s = {(gc_constellation)tr_u(in), (uint8_t)tr_u(in)};
            double v = tr_f(in);
            if (el.n < 64) {
                el.sat[el.n] = s;
                el.el[el.n++] = v;
            }
        }
        if (!ok) break;
        ge_sigqc_window r;
        if (ge_signal_qc_close(&q, elev_fn, &el, &r) != GC_OK) {
            ok = false;
            break;
        }
        entries_out(out, r.mp_rms_m, r.n_mp_rms_m);
        entries_out(out, r.mp_rms_sys_m, r.n_mp_rms_sys_m);
        if (r.has_slips_per_1000)
            sb_fc(out, r.slips_per_1000);
        else
            sb_none(out);
        sb_u(out, r.slips);
        sb_u(out, r.phases);
        if (r.has_completeness)
            sb_fc(out, r.completeness);
        else
            sb_none(out);
        sb_u(out, r.epochs);
        sb_u(out, r.observed);
        sb_u(out, r.expected);
        sb_ob(out, r.has_igs_ok, r.igs_ok);
        ge_sigqc_window_free(&r);
    }
    ge_signal_qc_free(&q);
    return ok;
}

const handler_t OBS_HANDLERS[] = {
    {"sigqc_window", h_sigqc},
    {"obs_lock", h_lock},       {"obs_msm_epoch", h_msm_epoch}, {"obs_msm_decode", h_msm_decode},
    {"obs_msm7", h_msm7},       {"obs_msm7_proche", h_msm7},    {"obs_assembler", h_assembler}, {nullptr, nullptr},
};
