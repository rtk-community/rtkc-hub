/* Parité de gnss_engine::baseline (lot 2d). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_simnet.h"

/* Générateur splitmix64 de l'oracle (tok.rs, `Rng`). */
uint64_t orng_next(uint64_t *s)
{
    *s += UINT64_C(0x9E3779B97F4A7C15);
    uint64_t z = *s;
    z = (z ^ (z >> 30)) * UINT64_C(0xBF58476D1CE4E5B9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94D049BB133111EB);
    return z ^ (z >> 31);
}

uint64_t orng_below(uint64_t *s, uint64_t n) { return n == 0 ? 0 : orng_next(s) % n; }

/* `alter` de l'oracle (baseline.rs). */
void bl_alter(uint64_t *h, ge_epoch_obs *e)
{
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs *s = &e->sats[i];
        size_t keep = 0;
        for (size_t q = 0; q < s->n_signals; q++) {
            ge_obs_signal *x = &s->signals[q];
            bool drop = false;
            switch (orng_below(h, 20)) {
            case 0:
                if (s->sat.sys == GC_GPS && x->sig.band == 2 && x->sig.attr == 'W') x->sig = (gc_signal){2, 'L'};
                break;
            case 1:
                if (s->sat.sys == GC_GPS && x->sig.band == 2) x->sig = (gc_signal){2, 'X'};
                break;
            case 2: x->has_phase = false; break;
            case 3: x->has_cnr = false; break;
            case 4:
                x->has_lock = true;
                x->lock_ms = orng_below(h, 100000);
                break;
            case 5: drop = true; break;
            default: break;
            }
            if (!drop) s->signals[keep++] = *x;
        }
        s->n_signals = keep;
    }
}

static int obs_clone(ge_epoch_obs *dst, const ge_epoch_obs *src)
{
    *dst = (ge_epoch_obs){.t = src->t, .station_id = src->station_id};
    for (size_t i = 0; i < src->n_sats; i++) {
        int rc = ge_epoch_obs_push(dst, &src->sats[i]);
        if (rc != GC_OK) return rc;
    }
    return GC_OK;
}

static bool h_misc(tr_t *in, sb_t *out)
{
    size_t n;
    const char *rec = (const char *)tr_x(in, &n);
    gc_constellation sys = tr_sys(in);
    gc_signal a = {(uint8_t)tr_u(in), (uint32_t)tr_u(in)};
    gc_signal b = {(uint8_t)tr_u(in), (uint32_t)tr_u(in)};
    double l = tr_f(in), dh = tr_f(in);
    if (in->err) return false;
    ge_baseline_config cfg;
    ge_baseline_config_default(&cfg);
    sb_b(out, ge_l2w_unreliable(rec, n));
    sb_b(out, ge_same_signal(sys, a, b));
    sb_b(out, ge_same_signal(sys, a, a));
    sb_fc(out, ge_baseline_ztd_sigma(&cfg, l, dh));
    return true;
}

static bool h_run(tr_t *in, sb_t *out)
{
    ge_sim_config world;
    if (!tr_sim_config(in, &world)) return false;
    ge_geodetic center = tr_geo(in);
    ge_simnet_config net;
    ge_simnet_config_new(&net, center, &world);
    if (!tr_atmosphere(in, &net.atmosphere)) return false;
    ge_net_receiver rs[2];
    for (int k = 0; k < 2; k++) {
        rs[k] = (ge_net_receiver){.name = {k ? "B" : "A", 1}, .role = GE_ROLE_BASE, .motion = {.kind = GE_MOTION_STATIC}};
        rs[k].marker = tr_geo(in);
        rs[k].arp_h = tr_f(in);
    }
    net.receivers = rs;
    net.n_receivers = 2;
    ge_baseline_config cfg;
    ge_baseline_config_default(&cfg);
    if (!tr_ppp_config(in, &cfg.ppp)) return false;
    ge_antenna_model ant[2];
    bool has_ant[2] = {false, false};
    bool ok = true;
    for (int k = 0; k < 2 && ok; k++) {
        if (tr_none(in)) continue;
        has_ant[k] = true;
        ok = tr_antenna(in, &ant[k]);
    }
    cfg.ref_antenna = has_ant[0] ? &ant[0] : nullptr;
    cfg.ppp.rcv_antenna = has_ant[1] ? &ant[1] : nullptr;
    cfg.avoid_gps_l2w_b = tr_b(in);
    cfg.avoid_gps_l2w_a = tr_b(in);
    cfg.humidity = tr_f(in);
    double ref_pos[3];
    tr_v3(in, ref_pos);
    uint64_t seed = tr_u(in);
    ge_network_run run = {0};
    bool have_run = false;
    if (ok && !in->err) {
        ok = ge_simnet_simulate(&net, &run) == GC_OK && run.n_receivers == 2;
        have_run = true;
    }
    ge_baseline bl;
    bool have_bl = false;
    if (ok && !in->err) {
        ok = ge_baseline_new(&bl, &cfg, ref_pos) == GC_OK;
        have_bl = ok;
    }
    uint64_t h = seed;
    for (size_t k = 0; ok && !in->err && k < run.receivers[0].n; k++) {
        ge_epoch_obs ea, eb;
        if (obs_clone(&ea, &run.receivers[0].obs[k]) != GC_OK || obs_clone(&eb, &run.receivers[1].obs[k]) != GC_OK) {
            ok = false;
            break;
        }
        bl_alter(&h, &ea);
        bl_alter(&h, &eb);
        uint64_t act = orng_below(&h, 12);
        if (act == 1) {
            ea.t = ge_epoch_add_secs(ea.t, 1.0);
        } else if (act == 2) {
            double p[3], q[3];
            ge_baseline_reference(&bl, p);
            const double d[3] = {0.01, -0.02, 0.005};
            ge_add(p, d, q);
            ge_baseline_move_reference(&bl, q);
        } else if (act == 3 && k > 2) {
            ok = ge_baseline_reset(&bl) == GC_OK;
        }
        if (act != 0 && ok) ok = ge_baseline_push_reference(&bl, &ea) == GC_OK;
        ge_epoch_obs_free(&ea);
        ge_ppp_solution sol = {0};
        ge_ppp_error err;
        int rc = ok ? ge_baseline_push_rover(&bl, &eb, &run.nav, &sol, &err) : GC_ERR_ARG;
        ge_epoch_obs_free(&eb);
        if (rc == GC_NONE)
            sb_none(out);
        else if (rc == GC_OK || rc == GC_ERR_DOMAIN) {
            sb_ppp_result(out, rc, &sol, &err);
            if (rc == GC_OK) ge_ppp_solution_free(&sol);
        } else {
            ok = false;
            break;
        }
        sb_u(out, bl.n_epochs);
        sb_u(out, bl.n_skipped);
        ge_string codes;
        if (ge_baseline_signal_codes(&bl, &codes) != GC_OK) {
            ok = false;
            break;
        }
        sb_x(out, codes.s, codes.len);
        ge_string_free(&codes);
        double p[3];
        if (ge_ppp_position(&bl.ppp, p) == GC_OK)
            sb_v3(out, p);
        else
            sb_none(out);
    }
    if (ok && have_bl) {
        ge_antenna_fallback fb[140];
        size_t n = ge_baseline_antenna_fallbacks(&bl, fb);
        sb_u(out, n);
        for (size_t k = 0; k < n; k++) {
            sb_u(out, fb[k].sys);
            sb_u(out, fb[k].band);
            sb_u(out, fb[k].used_sys);
            sb_u(out, fb[k].used_band);
        }
    }
    if (have_bl) ge_baseline_free(&bl);
    if (have_run) ge_network_run_free(&run);
    for (int k = 0; k < 2; k++)
        if (has_ant[k]) ge_antenna_model_free(&ant[k]);
    return ok && !in->err;
}

const handler_t BASELINE_HANDLERS[] = {{"bl_misc", h_misc}, {"bl_run", h_run}, {nullptr, nullptr}};
