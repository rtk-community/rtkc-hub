/* Parité de gnss_engine::ppp, ar et atmo (lot 2c). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_atmo.h"
#include "gnss_engine/ge_ppp.h"

static void summary_out(sb_t *o, const ge_ar_summary *a)
{
    sb_b(o, a->fixed);
    sb_fc(o, a->ratio);
    sb_fc(o, a->success_rate);
    sb_u(o, a->n_candidates);
    sb_u(o, a->n_fixed);
    sb_u(o, a->n_held);
    sb_fc(o, a->max_resid_sigma);
    sb_fc(o, a->consistency);
    sb_fc(o, a->pos_var_ratio);
    sb_u(o, a->n_excluded);
    for (size_t i = 0; i < a->n_excluded; i++) {
        sb_u(o, (uint64_t)a->excluded[i].sat.sys);
        sb_u(o, a->excluded[i].sat.prn);
        sb_x(o, a->excluded[i].why.s, a->excluded[i].why.len);
    }
    if (a->has_refusal)
        sb_x(o, a->reason.s, a->reason.len);
    else
        sb_none(o);
}

void sb_ppp_result(sb_t *o, int rc, const ge_ppp_solution *s, const ge_ppp_error *err)
{
    if (rc == GC_ERR_DOMAIN) {
        sb_tok(o, "E");
        sb_xs(o, err->msg);
        return;
    }
    sb_i(o, s->t.sec);
    sb_fc(o, s->t.frac);
    sb_v3(o, s->pos);
    for (int k = 0; k < 3; k++) sb_v3(o, s->cov[k]);
    sb_v3(o, s->sigma_enu);
    sb_fc(o, s->ztd_wet);
    sb_fc(o, s->ztd_sigma);
    sb_fc(o, s->zhd);
    sb_u(o, s->n_clk);
    for (size_t i = 0; i < s->n_clk; i++) {
        sb_u(o, (uint64_t)s->clk[i].sys);
        sb_fc(o, s->clk[i].value);
    }
    sb_u(o, s->n_sat);
    sb_u(o, s->n_obs);
    sb_u(o, s->n_rejected);
    sb_fc(o, s->rms_code);
    sb_fc(o, s->rms_phase);
    sb_u(o, s->epochs);
    sb_b(o, s->fixed);
    sb_fc(o, s->ratio);
    sb_u(o, s->n_sats);
    for (size_t i = 0; i < s->n_sats; i++) {
        const ge_sat_solution *q = &s->sats[i];
        sb_u(o, (uint64_t)q->sat.sys);
        sb_u(o, q->sat.prn);
        sb_fc(o, q->az_deg);
        sb_fc(o, q->el_deg);
        sb_u(o, q->n_residuals);
        for (size_t k = 0; k < q->n_residuals; k++) {
            sb_u(o, q->residuals[k].band);
            if (q->residuals[k].has_code)
                sb_fc(o, q->residuals[k].code);
            else
                sb_none(o);
            if (q->residuals[k].has_phase)
                sb_fc(o, q->residuals[k].phase);
            else
                sb_none(o);
        }
        if (q->has_iono)
            sb_fc(o, q->iono_m);
        else
            sb_none(o);
        sb_b(o, q->slip);
        sb_b(o, q->rejected);
    }
    if (s->has_ar)
        summary_out(o, &s->ar);
    else
        sb_none(o);
}

bool tr_ar_config(tr_t *in, ge_ar_config *a)
{
    a->enabled = tr_b(in);
    a->ratio_threshold = tr_f(in);
    a->min_success_rate = tr_f(in);
    a->consistency_alpha = tr_f(in);
    a->consistency_tolerance_cycles = tr_f(in);
    a->max_resid_sigma = tr_f(in);
    a->max_exclusions = (size_t)tr_u(in);
    a->max_search_iter = (size_t)tr_u(in);
    a->min_elevation_deg = tr_f(in);
    a->min_arc_epochs = (uint32_t)tr_u(in);
    a->min_amb = (size_t)tr_u(in);
    a->max_pos_var_ratio = tr_f(in);
    a->max_pos_sigma_h_m = tr_f(in);
    a->max_pos_sigma_u_m = tr_f(in);
    a->max_var_cycles2 = tr_f(in);
    a->hold = tr_b(in);
    a->hold_min_epochs = (uint32_t)tr_u(in);
    a->hold_sigma_cycles = tr_f(in);
    a->n_systems = (size_t)tr_u(in);
    if (a->n_systems > GE_AR_MAX_SYS) return false;
    for (size_t i = 0; i < a->n_systems; i++) a->systems[i] = tr_sys(in);
    return !in->err;
}

bool tr_ppp_config(tr_t *in, ge_ppp_config *c)
{
    ge_ppp_config_default(c);
    switch (tr_u(in)) {
    case 1:
        c->mode.kind = GE_POS_KINEMATIC;
        c->mode.q = tr_f(in);
        break;
    case 2:
        c->mode.kind = GE_POS_FIXED;
        tr_v3(in, c->mode.fixed);
        break;
    default: c->mode.kind = GE_POS_STATIC; break;
    }
    c->n_systems = (size_t)tr_u(in);
    if (c->n_systems > GE_PPP_MAX_SYS) return false;
    for (size_t i = 0; i < c->n_systems; i++) c->systems[i] = tr_sys(in);
    c->n_bands = (size_t)tr_u(in);
    if (c->n_bands > GE_PPP_MAX_SYS) return false;
    for (size_t i = 0; i < c->n_bands; i++) {
        c->bands[i].sys = tr_sys(in);
        c->bands[i].n = (size_t)tr_u(in);
        if (c->bands[i].n > GE_PPP_MAX_BANDS) return false;
        for (size_t k = 0; k < c->bands[i].n; k++) c->bands[i].bands[k] = (uint8_t)tr_u(in);
    }
    double *v[15] = {&c->elevation_mask_deg, &c->sigma_code, &c->sigma_phase, &c->glonass_code_factor, &c->q_ztd,
                     &c->q_iono, &c->sigma0_pos, &c->sigma0_ztd, &c->sigma0_iono, &c->sigma0_amb, &c->max_gap_s,
                     &c->outlier_sigma, &c->gf_slip_m, &c->mw_slip_cycles, &c->noise_correlation_s};
    for (int i = 0; i < 15; i++) *v[i] = tr_f(in);
    c->tides = tr_b(in);
    c->station_tides.ocean = nullptr;
    c->station_tides.has_pole = !tr_none(in);
    if (c->station_tides.has_pole) {
        c->station_tides.xp = tr_f(in);
        c->station_tides.yp = tr_f(in);
    }
    c->windup = tr_b(in);
    tr_v3(in, c->arp_offset_enu);
    c->humidity = tr_f(in);
    c->use_code_bias = tr_b(in);
    c->use_phase_bias = tr_b(in);
    c->has_ar = !tr_none(in);
    if (c->has_ar && !tr_ar_config(in, &c->ar)) return false;
    c->has_iono_gm = !tr_none(in);
    if (c->has_iono_gm) {
        c->iono_gm_sz = tr_f(in);
        c->iono_gm_tau = tr_f(in);
    }
    return !in->err;
}

static bool run_common(tr_t *in, sb_t *out, bool step);
static bool h_run(tr_t *in, sb_t *out) { return run_common(in, out, false); }
/* Lot 3 : `min_arc_step_s` en tête de l'entrée (la configuration écrite ne le porte pas). */
static bool h_run_step(tr_t *in, sb_t *out) { return run_common(in, out, true); }

static bool run_common(tr_t *in, sb_t *out, bool step)
{
    ge_sim_config scfg;
    ge_ppp_config pcfg;
    double step_s = step ? tr_f(in) : 0.0;
    if (!tr_sim_config(in, &scfg) || !tr_ppp_config(in, &pcfg)) return false;
    if (step) {
        if (!pcfg.has_ar) return false;
        pcfg.ar.min_arc_step_s = step_s;
    }
    uint64_t prov_kind = tr_u(in);
    size_t drop_from = (size_t)tr_u(in), drop_n = (size_t)tr_u(in);
    ge_sim_world w;
    if (ge_sim_world_new(&w, &scfg) != GC_OK) return false;
    ge_epoch_obs *eps;
    size_t ne;
    if (ge_sim_generate(&w, &eps, nullptr, &ne) != GC_OK) {
        ge_sim_world_free(&w);
        return false;
    }
    ge_ppp ppp;
    bool ok = ge_ppp_new(&ppp, &pcfg) == GC_OK;
    ge_sat_provider prov = prov_kind == 0 ? ge_sim_ssr_provider(&w) : ge_sim_provider(&w);
    for (size_t i = 0; ok && i < ne; i++) {
        if (i >= drop_from && i < drop_from + drop_n) continue;
        ge_ppp_solution sol;
        ge_ppp_error err;
        int rc = ge_ppp_process(&ppp, &eps[i], &prov, &sol, &err);
        if (rc != GC_OK && rc != GC_ERR_DOMAIN) {
            ok = false;
            break;
        }
        sb_ppp_result(out, rc, &sol, &err);
        if (rc == GC_OK) ge_ppp_solution_free(&sol);
    }
    if (ok) {
        double vc, vp;
        ge_ppp_variance_factors(&ppp, &vc, &vp);
        sb_fc(out, vc);
        sb_fc(out, vp);
        sb_u(out, ppp.n_keys);
        ge_ppp_ambiguity *am;
        size_t na;
        ok = ge_ppp_ambiguities(&ppp, &am, &na) == GC_OK;
        for (size_t i = 0; ok && i < na; i++) {
            sb_u(out, (uint64_t)am[i].sat.sys);
            sb_u(out, am[i].sat.prn);
            sb_u(out, am[i].band);
            sb_fc(out, am[i].value);
            sb_u(out, am[i].idx);
        }
        if (ok) free(am);
        ge_fixed_sd *h;
        size_t nh;
        if (ok && ge_ar_memory_held(&ppp.ar_mem, &h, &nh) == GC_OK) {
            sb_u(out, nh);
            sb_u(out, ppp.ar_mem.releases);
            for (size_t i = 0; i < nh; i++) {
                sb_u(out, (uint64_t)h[i].sat.sys);
                sb_u(out, h[i].sat.prn);
                sb_u(out, h[i].band);
                sb_u(out, h[i].ref.prn);
                sb_i(out, h[i].n);
            }
            free(h);
        } else {
            ok = false;
        }
    }
    ge_ppp_free(&ppp);
    for (size_t i = 0; i < ne; i++) ge_epoch_obs_free(&eps[i]);
    free(eps);
    ge_sim_world_free(&w);
    return ok;
}

static bool h_atmo(tr_t *in, sb_t *out)
{
    ge_sim_config base;
    if (!tr_sim_config(in, &base)) return false;
    size_t ns = (size_t)tr_u(in);
    if (ns > 16) return false;
    ge_station_atmo *st[16] = {0};
    size_t nst[16] = {0};
    ge_epoch last_t = base.start;
    bool ok = true;
    for (size_t s = 0; ok && s < ns; s++) {
        ge_sim_config cfg = base;
        cfg.receiver_seed = 100 + s;
        cfg.marker = tr_geo(in);
        ge_sim_world w;
        if (ge_sim_world_new(&w, &cfg) != GC_OK) return false;
        ge_epoch_obs *eps;
        size_t ne;
        if (ge_sim_generate(&w, &eps, nullptr, &ne) != GC_OK) {
            ge_sim_world_free(&w);
            return false;
        }
        ge_ppp_config pc;
        ge_ppp_config_default(&pc);
        pc.mode.kind = GE_POS_FIXED;
        ge_sim_truth_position(&w, cfg.start, pc.mode.fixed);
        pc.systems[0] = GC_GPS;
        pc.n_systems = 1;
        memcpy(pc.arp_offset_enu, cfg.arp_offset_enu, sizeof pc.arp_offset_enu);
        ge_ppp ppp;
        ok = ge_ppp_new(&ppp, &pc) == GC_OK;
        ge_sat_provider tp = ge_sim_provider(&w);
        st[s] = calloc(ne + 1, sizeof *st[s]);
        ok = ok && st[s];
        for (size_t i = 0; ok && i < ne; i++) {
            ge_ppp_solution sol;
            ge_ppp_error err;
            int rc = ge_ppp_process(&ppp, &eps[i], &tp, &sol, &err);
            if (rc == GC_OK) {
                char name[16];
                int nn = snprintf(name, sizeof name, "BASE%zu", s);
                ok = ge_atmo_extract(name, (size_t)nn, &ppp, &sol, &st[s][nst[s]]) == GC_OK;
                if (ok) nst[s]++;
                last_t = eps[i].t;
                ge_ppp_solution_free(&sol);
            } else if (rc != GC_ERR_DOMAIN) {
                ok = false;
            }
        }
        ge_ppp_free(&ppp);
        for (size_t i = 0; i < ne; i++) ge_epoch_obs_free(&eps[i]);
        free(eps);
        ge_sim_world_free(&w);
    }
    size_t ne = SIZE_MAX;
    for (size_t s = 0; s < ns; s++) ne = nst[s] < ne ? nst[s] : ne;
    if (ns == 0) ne = 0;
    double sb = tr_f(in);
    ge_station_atmo *at = case_alloc((ns + 1) * sizeof *at);
    ge_regional_model last = {0};
    bool has_last = false;
    for (size_t e = 0; ok && e < ne; e++) {
        for (size_t s = 0; s < ns; s++) {
            at[s] = st[s][e];
            const ge_station_atmo *a = &at[s];
            sb_x(out, a->station.s, a->station.len);
            sb_fc(out, a->pos.lat);
            sb_fc(out, a->pos.lon);
            sb_fc(out, a->pos.h);
            sb_fc(out, a->zwd);
            sb_fc(out, a->zwd_sigma);
            sb_u(out, a->n_slants);
            for (size_t k = 0; k < a->n_slants; k++) {
                const ge_slant_iono *sl = &a->slants[k];
                sb_u(out, sl->sat.prn);
                double v[7] = {sl->az, sl->el, sl->lat_pp, sl->lon_pp, sl->mf, sl->stec_tecu, sl->sigma_tecu};
                for (int q = 0; q < 7; q++) sb_fc(out, v[q]);
            }
        }
        ge_regional_model m;
        int rc = ge_atmo_fit(at, ns, sb, &m);
        if (rc == GC_NONE) {
            sb_none(out);
            continue;
        }
        if (rc != GC_OK) {
            ok = false;
            break;
        }
        sb_fc(out, m.lat0);
        sb_fc(out, m.lon0);
        for (int k = 0; k < 4; k++) sb_fc(out, m.a[k]);
        sb_fc(out, m.sigma_vtec);
        for (int k = 0; k < 4; k++) sb_fc(out, m.cov_diag[k]);
        sb_u(out, m.n_station_bias);
        for (size_t k = 0; k < m.n_station_bias; k++) {
            sb_x(out, m.station_bias[k].station.s, m.station_bias[k].station.len);
            sb_u(out, (uint64_t)m.station_bias[k].sys);
            sb_fc(out, m.station_bias[k].bias);
        }
        sb_u(out, m.n_zwd_nodes);
        sb_fc(out, m.h0);
        sb_u(out, m.n_obs);
        for (size_t k = 0; k < m.n_zwd_nodes; k++) {
            const ge_zwd_node *z = &m.zwd_nodes[k];
            sb_fc(out, z->lat);
            sb_fc(out, z->lon);
            sb_fc(out, z->h);
            sb_fc(out, z->zwd);
            sb_fc(out, z->sigma);
        }
        double qla = m.lat0 + 0.001, qlo = m.lon0 - 0.001, z;
        sb_fc(out, ge_regional_vtec_at(&m, qla, qlo));
        sb_fc(out, ge_regional_sigma_at(&m, qla, qlo));
        bool hz = ge_regional_zwd_at(&m, qla, qlo, 120.0, &z) == GC_OK;
        sb_of(out, hz, z);
        if (has_last) ge_regional_model_free(&last);
        last = m;
        has_last = true;
    }
    if (ok && has_last) {
        last.zwd_constraint = tr_b(in);
        ge_combine_config cc;
        ge_combine_config_default(&cc);
        gc_ssr_message msg;
        ge_ssr_messages ms = {0};
        ok = ge_atmo_to_message(&last, &cc, 3, &msg) == GC_OK;
        if (ok) {
            ms.v = &msg;
            ms.n = 1;
            sb_ssr_messages(out, &ms);
        }
        ge_ssr_store store;
        ge_ssr_store_init(&store, nullptr);
        uint8_t *buf = case_alloc(GC_SSR_MAX_LEN);
        size_t len;
        gc_ssr_encode_error ee;
        if (ok && gc_encode_ssr_igs(&msg, buf, GC_SSR_MAX_LEN, &len, &ee) == GC_OK) {
            gc_ssr_message d;
            if (gc_decode_ssr(buf, len, &d) == GC_OK) {
                size_t nu;
                ok = ge_ssr_ingest(&store, &d, last_t, &nu) != GC_ERR_NOMEM;
                gc_ssr_message_free(&d);
            }
        }
        if (ok) gc_ssr_message_free(&msg);
        ge_sim_config rc = base;
        rc.receiver_seed = 999;
        rc.marker.lat = tr_f(in);
        rc.marker.lon = tr_f(in);
        bool use_ssr = tr_b(in);
        ge_sim_world w;
        if (ok && ge_sim_world_new(&w, &rc) == GC_OK) {
            ge_epoch_obs *eps;
            size_t nep;
            if (ge_sim_generate(&w, &eps, nullptr, &nep) == GC_OK) {
                ge_ppp_config pc;
                ge_ppp_config_default(&pc);
                pc.systems[0] = GC_GPS;
                pc.n_systems = 1;
                memcpy(pc.arp_offset_enu, rc.arp_offset_enu, sizeof pc.arp_offset_enu);
                ge_ppp ppp;
                ok = ge_ppp_new(&ppp, &pc) == GC_OK;
                ge_sat_provider tp = ge_sim_provider(&w);
                ge_ssr_vtec sv = {&store, 1e9};
                ge_iono_model im = use_ssr ? ge_ssr_vtec_model(&sv) : ge_regional_iono_model(&last);
                for (size_t i = 0; ok && i < nep; i++) {
                    ge_ppp_solution sol;
                    ge_ppp_error err;
                    int r = ge_ppp_process_with(&ppp, &eps[i], &tp, &im, &sol, &err);
                    if (r != GC_OK && r != GC_ERR_DOMAIN) ok = false;
                    else {
                        sb_ppp_result(out, r, &sol, &err);
                        if (r == GC_OK) ge_ppp_solution_free(&sol);
                    }
                }
                ge_ppp_free(&ppp);
                for (size_t i = 0; i < nep; i++) ge_epoch_obs_free(&eps[i]);
                free(eps);
            } else {
                ok = false;
            }
            ge_sim_world_free(&w);
        } else {
            ok = false;
        }
        ge_ssr_store_free(&store);
    }
    if (has_last) ge_regional_model_free(&last);
    for (size_t s = 0; s < ns; s++) {
        for (size_t e = 0; e < nst[s]; e++) ge_station_atmo_free(&st[s][e]);
        free(st[s]);
    }
    return ok;
}

const handler_t PPP_HANDLERS[] = {{"ppp_run", h_run}, {"ppp_run_step", h_run_step}, {"ppp_atmo", h_atmo}, {nullptr, nullptr}};
