/* Parité de gnss_engine::ssr et gnss_engine::provider. */
#include "ge_test/eng.h"
#include "gnss_engine/ge_provider.h"

#include <string.h>

static ge_epoch ep_in(tr_t *in)
{
    ge_epoch e;
    e.sec = tr_i(in);
    e.frac = tr_f(in);
    return e;
}

/* Éphéméride au format `eph_in` de l'oracle. */
void tr_eph(tr_t *in, ge_ephemeris *e)
{
    memset(e, 0, sizeof *e);
    e->glonass = tr_u(in) == 1;
    if (e->glonass) {
        ge_glo_eph *g = &e->g;
        g->sat.sys = (gc_constellation)tr_u(in);
        g->sat.prn = (uint8_t)tr_u(in);
        g->channel = (int8_t)tr_i(in);
        g->iode = (uint32_t)tr_u(in);
        g->toe = ep_in(in);
        for (int i = 0; i < 3; i++) g->pos[i] = tr_f(in);
        for (int i = 0; i < 3; i++) g->vel[i] = tr_f(in);
        for (int i = 0; i < 3; i++) g->acc[i] = tr_f(in);
        g->taun = tr_f(in);
        g->gamn = tr_f(in);
        g->dtaun = tr_f(in);
        g->age_days = (uint32_t)tr_u(in);
        g->healthy = tr_b(in);
        return;
    }
    ge_kepler_eph *k = &e->k;
    k->sat.sys = (gc_constellation)tr_u(in);
    k->sat.prn = (uint8_t)tr_u(in);
    k->source = (ge_eph_source)tr_u(in);
    k->iode = (uint32_t)tr_u(in);
    k->iodc = (uint32_t)tr_u(in);
    k->toe = ep_in(in);
    k->toc = ep_in(in);
    double *f[20] = {&k->sqrt_a, &k->e,   &k->i0,  &k->omega0, &k->omega,  &k->m0,    &k->delta_n,
                     &k->omega_dot, &k->idot, &k->cuc, &k->cus,    &k->crc,    &k->crs,   &k->cic,
                     &k->cis,    &k->af0, &k->af1, &k->af2,    &k->tgd[0], &k->tgd[1]};
    for (int i = 0; i < 20; i++) *f[i] = tr_f(in);
    k->ura_index = (uint8_t)tr_u(in);
    k->health = (uint32_t)tr_u(in);
    k->healthy = tr_b(in);
}

void sb_state(sb_t *o, int rc, const ge_sat_state *s)
{
    if (rc != GC_OK) {
        sb_none(o);
        return;
    }
    for (int i = 0; i < 3; i++) sb_fc(o, s->pos[i]);
    for (int i = 0; i < 3; i++) sb_fc(o, s->vel[i]);
    sb_fc(o, s->clk);
    sb_fc(o, s->clk_drift);
    sb_fc(o, s->var);
    sb_u(o, s->iode);
}

static void ofc(sb_t *o, int rc, double v)
{
    if (rc == GC_OK)
        sb_fc(o, v);
    else
        sb_none(o);
}

static bool h_ssr(tr_t *in, sb_t *out)
{
    ge_ssr_options opts;
    opts.half_interval = tr_b(in);
    opts.bds_epoch_is_bdt = tr_b(in);
    opts.max_age_orbit_s = tr_f(in);
    opts.max_age_clock_s = tr_f(in);
    opts.max_age_hr_clock_s = tr_f(in);
    opts.max_age_bias_s = tr_f(in);
    opts.glonass_relativity = tr_b(in);
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    bool ok = true;
    size_t ne = (size_t)tr_u(in);
    for (size_t k = 0; k < ne && ok; k++) {
        ge_ephemeris e;
        tr_eph(in, &e);
        bool added;
        ok = ge_nav_store_insert(&nav, &e, &added) == GC_OK;
    }
    ge_ssr_store st;
    ge_ssr_store_init(&st, &opts);
    size_t nmsg = (size_t)tr_u(in);
    for (size_t m = 0; m < nmsg && ok; m++) {
        size_t n;
        uint8_t *p = tr_x(in, &n);
        ge_epoch recv = ep_in(in);
        gc_ssr_message msg;
        if (gc_decode_ssr(p, n, &msg) == GC_OK) {
            size_t nu;
            ok = ge_ssr_ingest(&st, &msg, recv, &nu) == GC_OK;
            sb_u(out, nu);
            gc_ssr_message_free(&msg);
        } else {
            sb_none(out);
        }
        sb_u(out, st.messages);
        sb_u(out, st.stale_rejected);
        sb_u(out, st.future_rejected);
        sb_u(out, st.older_ignored);
        sb_u(out, st.contradictions);
        sb_ou(out, st.has_provider_id, st.provider_id);
        sb_ou(out, st.has_solution_id, st.solution_id);
        size_t nq = (size_t)tr_u(in);
        for (size_t q = 0; q < nq && ok; q++) {
            gc_sat sat = {(gc_constellation)tr_u(in), (uint8_t)tr_u(in)};
            gc_signal sig;
            sig.band = (uint8_t)tr_u(in);
            sig.attr = (uint32_t)tr_u(in);
            ge_epoch t = ep_in(in);
            ge_bias_source bs = (ge_bias_source)tr_u(in);
            bool fb = tr_b(in);
            double v;
            int rc = ge_ssr_code_bias(&st, sat, sig, t, &v);
            ofc(out, rc, v);
            const gc_phase_bias *pb;
            if (ge_ssr_phase_bias(&st, sat, sig, t, &pb) == GC_OK) {
                sb_fc(out, pb->bias);
                sb_b(out, pb->integer_indicator);
                sb_u(out, pb->indicator);
                sb_u(out, pb->discontinuity_counter);
            } else {
                sb_none(out);
            }
            ge_sat_state ss;
            rc = ge_ssr_precise_state(&st, &nav, sat, t, &ss);
            sb_state(out, rc, &ss);
            rc = ge_ssr_orbit_age(&st, sat, t, &v);
            ofc(out, rc, v);
            ge_sat_provider prov[2] = {{GE_PROVIDER_BROADCAST, &nav, bs, nullptr, false, nullptr, nullptr, nullptr},
                                       {GE_PROVIDER_SSR, &nav, GE_BIAS_NONE, &st, fb, nullptr, nullptr, nullptr}};
            for (int k = 0; k < 2; k++) {
                const ge_sat_provider *p = &prov[k];
                rc = ge_provider_sat_state(p, sat, t, &ss);
                sb_state(out, rc, &ss);
                rc = ge_provider_code_bias(p, sat, sig, t, &v);
                ofc(out, rc, v);
                bool integer;
                if (ge_provider_phase_bias(p, sat, sig, t, &v, &integer) == GC_OK) {
                    sb_fc(out, v);
                    sb_b(out, integer);
                } else {
                    sb_none(out);
                }
                int8_t ch;
                if (ge_provider_glo_channel(p, sat, &ch) == GC_OK)
                    sb_i(out, ch);
                else
                    sb_none(out);
                double pco[3];
                sb_b(out, ge_provider_sat_pco_delta(p, sat, 1, t, pco) == GC_OK);
                sb_xs(out, ge_provider_name(p));
            }
            const ge_ephemeris *e0 = ge_nav_store_all(&nav, sat, 0);
            uint32_t cand[3];
            size_t nc = e0 ? ge_ssr_iod_candidates(e0, cand) : 0;
            sb_u(out, nc);
            for (size_t k = 0; k < nc; k++) sb_u(out, cand[k]);
        }
    }
    if (st.has_vtec) {
        sb_f(out, st.vtec.quality_tecu);
        sb_u(out, st.vtec.n_layers);
        sb_i(out, st.vtec_stamp.epoch.sec);
        sb_f(out, st.vtec_stamp.t0.frac);
    } else {
        sb_none(out);
    }
    ge_ssr_store_free(&st);
    ge_nav_store_free(&nav);
    return ok;
}

const handler_t SSR_ENGINE_HANDLERS[] = {
    {"ssr_stream", h_ssr},
    {nullptr, nullptr},
};
