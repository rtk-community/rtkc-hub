/* Parité de gnss_engine::sim (lot 2c). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_sim.h"

bool tr_sim_config(tr_t *in, ge_sim_config *c)
{
    ge_sim_config_default(c);
    c->start = tr_epoch(in);
    c->duration_s = tr_f(in);
    c->interval_s = tr_f(in);
    c->marker = tr_geo(in);
    switch (tr_u(in)) {
    case 1:
        c->motion.kind = GE_MOTION_CIRCLE;
        c->motion.radius_m = tr_f(in);
        c->motion.period_s = tr_f(in);
        break;
    case 2:
        c->motion.kind = GE_MOTION_STEP;
        c->motion.at_s = tr_f(in);
        tr_v3(in, c->motion.enu);
        break;
    case 3:
        c->motion.kind = GE_MOTION_LINE;
        c->motion.speed_mps = tr_f(in);
        c->motion.azimuth = tr_f(in);
        c->motion.length_m = tr_f(in);
        break;
    default: c->motion.kind = GE_MOTION_STATIC; break;
    }
    c->n_systems = (size_t)tr_u(in);
    if (c->n_systems > GE_SIM_MAX_SYSTEMS) return false;
    for (size_t i = 0; i < c->n_systems; i++) c->systems[i] = tr_sys(in);
    c->n_signals = (size_t)tr_u(in);
    if (c->n_signals > GE_SIM_MAX_SYSTEMS) return false;
    for (size_t i = 0; i < c->n_signals; i++) {
        c->signals[i].sys = tr_sys(in);
        c->signals[i].n = (size_t)tr_u(in);
        if (c->signals[i].n > GE_SIM_MAX_SIGNALS) return false;
        for (size_t k = 0; k < c->signals[i].n; k++) {
            c->signals[i].sigs[k].band = (uint8_t)tr_u(in);
            c->signals[i].sigs[k].attr = (uint32_t)tr_u(in);
        }
    }
    c->noise_code = tr_f(in);
    c->noise_phase = tr_f(in);
    c->vtec_tecu = tr_f(in);
    c->vtec_amplitude = tr_f(in);
    c->zwd_m = tr_f(in);
    c->zwd_amplitude = tr_f(in);
    c->clk_rcv_s = tr_f(in);
    c->clk_rcv_drift = tr_f(in);
    c->tides = tr_b(in);
    c->windup = tr_b(in);
    c->ssr_offsets = tr_b(in);
    c->sat_code_bias_m = tr_f(in);
    c->sat_phase_bias_m = tr_f(in);
    c->rcv_code_bias_m = tr_f(in);
    c->rcv_phase_bias_m = tr_f(in);
    c->has_slip_every = !tr_none(in);
    if (c->has_slip_every) c->slip_every_s = tr_f(in);
    c->elevation_mask_deg = tr_f(in);
    tr_v3(in, c->arp_offset_enu);
    c->seed = tr_u(in);
    c->receiver_seed = tr_u(in);
    c->has_atmosphere = !tr_none(in);
    if (c->has_atmosphere && !tr_atmosphere(in, &c->atmosphere)) return false;
    return !in->err;
}

void sb_truth(sb_t *o, const ge_epoch_truth *t)
{
    sb_i(o, t->t.sec);
    sb_fc(o, t->t.frac);
    sb_v3(o, t->pos);
    sb_fc(o, t->clock_s);
    sb_fc(o, t->zhd);
    sb_fc(o, t->zwd);
    sb_u(o, t->n_sats);
    for (size_t i = 0; i < t->n_sats; i++) {
        const ge_sat_truth *s = &t->sats[i];
        sb_u(o, (uint64_t)s->sat.sys);
        sb_u(o, s->sat.prn);
        double v[9] = {s->az, s->el, s->stec, s->vtec, s->tropo, s->range, s->sat_clock, s->orbit, s->windup};
        for (int k = 0; k < 9; k++) sb_fc(o, v[k]);
        sb_u(o, s->n_ambiguities);
        for (size_t k = 0; k < s->n_ambiguities; k++) {
            sb_u(o, s->ambiguities[k].sig.band);
            sb_u(o, s->ambiguities[k].sig.attr);
            sb_i(o, s->ambiguities[k].n);
        }
    }
}

static bool h_world(tr_t *in, sb_t *out)
{
    ge_sim_config cfg;
    if (!tr_sim_config(in, &cfg)) return false;
    ge_sim_world w;
    if (ge_sim_world_new(&w, &cfg) != GC_OK) return false;
    sb_nav(out, &w.nav);
    ge_epoch_obs *eps;
    ge_epoch_truth *tr;
    size_t n;
    bool ok = ge_sim_generate(&w, &eps, &tr, &n) == GC_OK;
    if (ok) {
        sb_u(out, n);
        for (size_t i = 0; i < n; i++) {
            sb_epoch_obs(out, &eps[i]);
            sb_truth(out, &tr[i]);
            ge_epoch_obs_free(&eps[i]);
            ge_epoch_truth_free(&tr[i]);
        }
        free(eps);
        free(tr);
        sb_u(out, w.n_injected_slips);
        for (size_t i = 0; i < w.n_injected_slips; i++) {
            sb_i(out, w.injected_slips[i].t.sec);
            sb_fc(out, w.injected_slips[i].t.frac);
            sb_u(out, (uint64_t)w.injected_slips[i].sat.sys);
            sb_u(out, w.injected_slips[i].sat.prn);
        }
    }
    ge_epoch t_next = ge_epoch_add_secs(ge_epoch_add_secs(cfg.start, cfg.duration_s), cfg.interval_s);
    ge_epoch_obs e;
    ge_epoch_truth t;
    if (ok && ge_sim_next_epoch(&w, t_next, &e, &t) == GC_OK) {
        sb_epoch_obs(out, &e);
        sb_truth(out, &t);
        ge_epoch_obs_free(&e);
        ge_epoch_truth_free(&t);
    } else {
        ok = false;
    }
    double ext = tr_f(in);
    size_t added;
    if (ok && ge_sim_extend_nav(&w, ge_epoch_add_secs(t_next, ext), &added) == GC_OK) {
        sb_u(out, added);
        sb_u(out, ge_nav_store_len(&w.nav));
    } else {
        ok = false;
    }
    ge_combine_config cc;
    ge_combine_config_default(&cc);
    cc.update_interval_s = tr_f(in);
    cc.provider_id = 3;
    ge_ssr_messages msgs;
    if (ok && ge_sim_truth_ssr_messages(&w, ge_epoch_add_secs(cfg.start, cfg.duration_s / 2.0), &cc, 4, &msgs) == GC_OK) {
        sb_ssr_messages(out, &msgs);
        ge_ssr_messages_free(&msgs);
    } else {
        ok = false;
    }
    ge_sat_provider p[2] = {ge_sim_provider(&w), ge_sim_ssr_provider(&w)};
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; ok && q < nq && !in->err; q++) {
        gc_sat s;
        s.sys = tr_sys(in);
        s.prn = (uint8_t)tr_u(in);
        ge_epoch tq = tr_epoch(in);
        gc_signal sig = {(uint8_t)tr_u(in), (uint32_t)tr_u(in)};
        for (int k = 0; k < 2; k++) {
            ge_sat_state st;
            int rc = ge_provider_sat_state(&p[k], s, tq, &st);
            sb_state(out, rc, &st);
            double v;
            rc = ge_provider_code_bias(&p[k], s, sig, tq, &v);
            sb_of(out, rc == GC_OK, v);
            bool integer;
            if (ge_provider_phase_bias(&p[k], s, sig, tq, &v, &integer) == GC_OK) {
                sb_fc(out, v);
                sb_b(out, integer);
            } else {
                sb_none(out);
            }
            int8_t ch;
            if (ge_provider_glo_channel(&p[k], s, &ch) == GC_OK)
                sb_i(out, ch);
            else
                sb_none(out);
            sb_xs(out, ge_provider_name(&p[k]));
        }
        double bc, bp, pos[3];
        ge_sim_truth_sat_bias(&w, s, sig, &bc, &bp);
        sb_fc(out, bc);
        sb_fc(out, bp);
        ge_sim_truth_position(&w, tq, pos);
        sb_v3(out, pos);
        sb_fc(out, ge_sim_truth_zwd(&w, tq));
        sb_fc(out, ge_sim_truth_vtec(&w, tq, 0.3));
    }
    ge_sim_world_free(&w);
    return ok;
}

const handler_t SIM_HANDLERS[] = {{"sim_world", h_world}, {nullptr, nullptr}};
