/* Parité de gnss_engine::netrtk (lot 2d). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_simnet.h"

static void refusal_out(sb_t *o, const ge_ar_refusal *r)
{
    char t[1024];
    size_t n = ge_ar_refusal_format(r, t, sizeof t);
    sb_tok(o, "E");
    sb_x(o, t, n < sizeof t ? n : sizeof t - 1);
}

static bool h_delaunay(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 1000) return false;
    double *p = case_alloc((2 * n + 1) * sizeof *p);
    for (size_t i = 0; i < 2 * n; i++) p[i] = tr_f(in);
    size_t *t, nt;
    if (in->err || ge_delaunay(p, n, &t, &nt) != GC_OK) return false;
    sb_u(out, nt);
    for (size_t i = 0; i < 3 * nt; i++) sb_u(out, t[i]);
    free(t);
    return true;
}

static bool h_validate(tr_t *in, sb_t *out)
{
    ge_ar_config cfg;
    ge_ar_config_default(&cfg);
    if (!tr_ar_config(in, &cfg)) return false;
    size_t k = (size_t)tr_u(in), min_amb = (size_t)tr_u(in);
    if (in->err || k > 100) return false;
    double *a = case_alloc((k + 1) * sizeof *a);
    for (size_t i = 0; i < k; i++) a[i] = tr_f(in);
    cp_mat q = {0};
    if (cp_mat_zeros(&q, k, k) != GC_OK) return false;
    for (size_t i = 0; i < k * k; i++) q.data[i] = tr_f(in);
    ge_integer_fix f;
    ge_ar_refusal r;
    int rc = ge_validate_integers(a, k, &q, &cfg, min_amb, &f, &r);
    cp_mat_free(&q);
    if (rc == GC_OK) {
        sb_u(out, f.n_fixed);
        for (size_t i = 0; i < f.n_fixed; i++) {
            sb_u(out, f.fixed[i].idx);
            sb_i(out, f.fixed[i].n);
        }
        sb_fc(out, f.ratio);
        sb_fc(out, f.success_rate);
        sb_u(out, f.n_excluded);
        for (size_t i = 0; i < f.n_excluded; i++) sb_u(out, f.excluded[i]);
        ge_integer_fix_free(&f);
    } else if (rc == GC_ERR_DOMAIN)
        refusal_out(out, &r);
    else
        return false;
    return !in->err;
}

/* Station : antenne éventuelle dans ant (à libérer par l'appelant si *has_ant). */
static bool tr_station(tr_t *in, ge_net_station *s, ge_antenna_model *ant, bool *has_ant)
{
    size_t n;
    const char *name = (const char *)tr_x(in, &n);
    double m[3];
    tr_v3(in, m);
    ge_net_station_new(s, name, n, m);
    tr_v3(in, s->arp_enu);
    *has_ant = false;
    if (!tr_none(in)) {
        *has_ant = true;
        if (!tr_antenna(in, ant)) return false;
        s->antenna = ant;
    }
    s->receiver = (const char *)tr_x(in, &s->receiver_len);
    size_t nb = (size_t)tr_u(in);
    for (size_t i = 0; i < nb && !in->err; i++) {
        int sys = (int)tr_u(in);
        size_t k = (size_t)tr_u(in);
        if (sys < 0 || sys >= GE_NET_MAX_SYS) return false;
        s->has_bands[sys] = true;
        for (size_t j = 0; j < k; j++) s->bands[sys] |= 1u << (tr_u(in) & 31);
    }
    size_t np = (size_t)tr_u(in);
    if (np > GE_NET_MAX_PHASE_CODES) return false;
    for (size_t i = 0; i < np && !in->err; i++) {
        ge_phase_codes *pc = &s->phase_codes[s->n_phase_codes++];
        pc->sys = (gc_constellation)tr_u(in);
        pc->band = (uint8_t)tr_u(in);
        size_t k = (size_t)tr_u(in);
        for (size_t j = 0; j < k; j++) {
            uint64_t ch = tr_u(in);
            if (ch < 128) pc->chars[ch / 64] |= UINT64_C(1) << (ch % 64);
        }
    }
    if (!tr_none(in)) {
        s->has_l2_tracked = true;
        s->l2_tracked.l1 = tr_u(in);
        s->l2_tracked.py = tr_u(in);
        s->l2_tracked.civil = tr_u(in);
    }
    return !in->err;
}

static void plans_out(sb_t *o, const ge_band_plan *bp, bool has_l2, ge_l2_code l2, const bool *hs, const ge_l2_code *cs, size_t n)
{
    size_t cnt = 0;
    for (int s = 0; s < GE_NET_MAX_SYS; s++) cnt += bp->has[s];
    sb_u(o, cnt);
    for (int s = 0; s < GE_NET_MAX_SYS; s++)
        if (bp->has[s]) {
            sb_u(o, (uint64_t)s);
            sb_u(o, bp->b1[s]);
            sb_u(o, bp->b2[s]);
        }
    if (has_l2)
        sb_u(o, l2);
    else
        sb_none(o);
    sb_u(o, n);
    for (size_t i = 0; i < n; i++)
        if (hs[i])
            sb_u(o, cs[i]);
        else
            sb_none(o);
}

static bool h_plans(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 64) return false;
    ge_net_station *st = case_alloc((n + 1) * sizeof *st);
    ge_antenna_model *ants = case_alloc((n + 1) * sizeof *ants);
    bool *ha = case_alloc((n + 1) * sizeof *ha);
    memset(ha, 0, (n + 1) * sizeof *ha);
    bool ok = true;
    size_t done = 0;
    for (size_t i = 0; i < n && ok; i++, done++) ok = tr_station(in, &st[i], &ants[i], &ha[i]);
    gc_constellation sys[8];
    size_t ns = (size_t)tr_u(in);
    if (ns > 8) ok = false;
    for (size_t i = 0; ok && i < ns; i++) sys[i] = tr_sys(in);
    bool by = tr_b(in);
    if (ok && !in->err) {
        ge_band_plan bp;
        ge_band_plan_of(st, n, sys, ns, &bp);
        ge_l2_code l2 = GE_L2_PY;
        bool hl = ge_l2_plan(st, n, &bp, &l2) == GC_OK;
        bool *hs = case_alloc((n + 1) * sizeof *hs);
        ge_l2_code *cs = case_alloc((n + 1) * sizeof *cs);
        ge_l2_station_plan(st, n, &bp, by, hs, cs);
        plans_out(out, &bp, hl, l2, hs, cs, n);
        const char attrs[5] = {'W', 'L', 'S', 'X', 'C'};
        for (int c = 0; c < 2; c++)
            for (int a = 0; a < 5; a++) sb_b(out, ge_l2_code_has((ge_l2_code)c, (uint32_t)attrs[a]));
    }
    for (size_t i = 0; i < done; i++)
        if (ha[i]) ge_antenna_model_free(&ants[i]);
    return ok && !in->err;
}

static bool tr_net_config(tr_t *in, ge_net_config *c)
{
    ge_net_config_default(c);
    c->n_systems = (size_t)tr_u(in);
    if (c->n_systems > GE_NET_MAX_SYS) return false;
    for (size_t i = 0; i < c->n_systems; i++) c->systems[i] = tr_sys(in);
    double *v[6] = {&c->elevation_mask_deg, &c->max_link_km, &c->sigma_phase_m, &c->sigma_code_m, &c->orbit_sigma_m, &c->corr_time_s};
    for (int i = 0; i < 6; i++) *v[i] = tr_f(in);
    c->wl_min_epochs = (uint32_t)tr_u(in);
    c->wl_min_span_s = tr_f(in);
    c->nl_min_span_s = tr_f(in);
    c->nl_hold_span_s = tr_f(in);
    c->wl_monitor = tr_b(in);
    if (!tr_ar_config(in, &c->wl) || !tr_ar_config(in, &c->nl)) return false;
    double *w[9] = {&c->zwd_sigma_m, &c->zwd_diff_sigma_m, &c->zwd_diff_per_m, &c->zwd_diff_per_height_m, &c->zwd_walk,
                    &c->gf_slip_m, &c->gf_slip_rate, &c->max_gap_s, &c->nl_release_m};
    for (int i = 0; i < 9; i++) *w[i] = tr_f(in);
    c->l2_by_tracking = tr_b(in);
    return !in->err;
}

static void corr_out(sb_t *o, const ge_sat_correction *s)
{
    sb_u(o, s->sat.sys);
    sb_u(o, s->sat.prn);
    sb_fc(o, s->el_deg);
    sb_i(o, s->wl);
    sb_i(o, s->n1);
    sb_fc(o, s->iono_m);
    sb_fc(o, s->nondisp_m);
    sb_fc(o, s->tropo_model_m);
    sb_fc(o, s->sigma_iono_m);
    sb_fc(o, s->sigma_nondisp_m);
    sb_b(o, s->closed);
}

static bool epoch_out(sb_t *o, const ge_net_epoch *e)
{
    sb_u(o, e->n_links);
    for (size_t i = 0; i < e->n_links; i++) {
        const ge_link_epoch *le = &e->links[i];
        sb_u(o, le->link);
        sb_u(o, le->n_sats);
        sb_u(o, le->n_wl);
        sb_u(o, le->n_nl);
        sb_fc(o, le->zwd_a_m);
        sb_fc(o, le->zwd_b_m);
        sb_u(o, le->n_corr);
        for (size_t k = 0; k < le->n_corr; k++) corr_out(o, &le->sats[k]);
        ge_dd_correction *dd;
        size_t nd;
        if (ge_link_epoch_double_differences(le, &dd, &nd) != GC_OK) return false;
        sb_u(o, nd);
        for (size_t k = 0; k < nd; k++) {
            const ge_dd_correction *d = &dd[k];
            sb_u(o, d->sat.sys);
            sb_u(o, d->sat.prn);
            sb_u(o, d->reference.sys);
            sb_u(o, d->reference.prn);
            sb_i(o, d->wl);
            sb_i(o, d->n1);
            sb_fc(o, d->iono_m);
            sb_fc(o, d->nondisp_m);
            sb_fc(o, d->sigma_iono_m);
            sb_fc(o, d->sigma_nondisp_m);
            sb_b(o, d->closed);
        }
        free(dd);
    }
    sb_u(o, e->n_failures);
    for (size_t i = 0; i < e->n_failures; i++) {
        const ge_closure_failure *f = &e->failures[i];
        sb_u(o, f->triangle);
        sb_u(o, f->sat.sys);
        sb_u(o, f->sat.prn);
        sb_u(o, f->stage);
        sb_i(o, f->misclosure);
    }
    return true;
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

typedef enum { MODE_PLAIN = 0, MODE_SURV, MODE_BASES } run_mode;

/* Lot 3 : saut d'une base sur ses mesures (différence de distance aux satellites). */
static double dist3(const double a[3], const double b[3])
{
    double v[3] = {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
    return sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

static void apply_jump(ge_epoch_obs *e, const ge_nav_store *nav, const double p[3], const double q[3])
{
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs *s = &e->sats[i];
        const ge_ephemeris *eph = ge_nav_store_select(nav, s->sat, e->t);
        if (!eph) continue;
        ge_sat_state st = ge_eph_state(eph, e->t);
        double delta = dist3(st.pos, q) - dist3(st.pos, p);
        for (size_t k = 0; k < s->n_signals; k++) {
            ge_obs_signal *x = &s->signals[k];
            if (x->has_code) x->code += delta;
            double f;
            if (x->has_phase && gc_frequency(s->sat.sys, x->sig.band, s->has_glo_channel, s->glo_channel, &f) == GC_OK)
                x->phase += delta * f / GC_C;
        }
    }
}

static bool run_common(tr_t *in, sb_t *out, run_mode mode);
static bool h_run(tr_t *in, sb_t *out) { return run_common(in, out, MODE_PLAIN); }
static bool h_surv(tr_t *in, sb_t *out) { return run_common(in, out, MODE_SURV); }
static bool h_bases_run(tr_t *in, sb_t *out) { return run_common(in, out, MODE_BASES); }

static bool run_common(tr_t *in, sb_t *out, run_mode mode)
{
    /* Préfixe propre au mode (lot 3). */
    size_t j_saut = 0, k0 = 0, k1 = SIZE_MAX;
    double d_saut[3] = {0};
    ge_name *seuls = nullptr;
    ge_name_pair *paires = nullptr;
    size_t n_seuls = 0, n_paires = 0, move_at = SIZE_MAX, move_idx = 0;
    double move_d[3] = {0};
    ge_reglages_bases regl;
    ge_reglages_bases_default(&regl);
    bool use_noter = false, appliquer = false;
    if (mode == MODE_BASES) {
        j_saut = (size_t)tr_u(in);
        k0 = (size_t)tr_u(in);
        size_t k1v = (size_t)tr_u(in);
        if (tr_b(in)) k1 = k1v;
        for (int c = 0; c < 3; c++) d_saut[c] = tr_f(in);
        if (!tr_reglages_bases(in, &regl)) return false;
        use_noter = tr_b(in);
        appliquer = tr_b(in);
    }
    if (mode == MODE_SURV) {
        n_seuls = (size_t)tr_u(in);
        if (in->err || n_seuls > 64) return false;
        seuls = case_alloc((n_seuls + 1) * sizeof *seuls);
        for (size_t i = 0; i < n_seuls; i++) seuls[i].s = (const char *)tr_x(in, &seuls[i].n);
        n_paires = (size_t)tr_u(in);
        if (in->err || n_paires > 64) return false;
        paires = case_alloc((n_paires + 1) * sizeof *paires);
        for (size_t i = 0; i < n_paires; i++) {
            paires[i].a.s = (const char *)tr_x(in, &paires[i].a.n);
            paires[i].b.s = (const char *)tr_x(in, &paires[i].b.n);
        }
        move_at = (size_t)tr_u(in);
        move_idx = (size_t)tr_u(in);
        for (int c = 0; c < 3; c++) move_d[c] = tr_f(in);
    }
    if (in->err) return false;
    ge_sim_config world;
    if (!tr_sim_config(in, &world)) return false;
    ge_geodetic center = tr_geo(in);
    ge_simnet_config net;
    ge_simnet_config_new(&net, center, &world);
    if (!tr_atmosphere(in, &net.atmosphere)) return false;
    size_t nr = (size_t)tr_u(in);
    if (in->err || nr > 16) return false;
    ge_net_receiver *rs = case_alloc((nr + 1) * sizeof *rs);
    for (size_t k = 0; k < nr; k++) {
        size_t n;
        const char *name = (const char *)tr_x(in, &n);
        rs[k] = (ge_net_receiver){.role = GE_ROLE_BASE, .motion = {.kind = GE_MOTION_STATIC}};
        rs[k].name.s = case_alloc(n + 1);
        memcpy(rs[k].name.s, name, n);
        rs[k].name.len = n;
        rs[k].arp_h = tr_f(in);
        rs[k].marker = tr_geo(in);
    }
    net.receivers = rs;
    net.n_receivers = nr;
    ge_net_config cfg;
    if (!tr_net_config(in, &cfg)) return false;
    cfg.surveillance_only = seuls;
    cfg.n_surveillance_only = n_seuls;
    cfg.surveillance_links = paires;
    cfg.n_surveillance_links = n_paires;
    ge_net_station *st = case_alloc((nr + 1) * sizeof *st);
    ge_antenna_model *ants = case_alloc((nr + 1) * sizeof *ants);
    bool *ha = case_alloc((nr + 1) * sizeof *ha);
    bool (*drops)[3] = case_alloc((nr + 1) * sizeof *drops);
    memset(ha, 0, (nr + 1) * sizeof *ha);
    bool ok = true;
    size_t nst = 0;
    for (size_t k = 0; k < nr && ok; k++, nst++) {
        ok = tr_station(in, &st[k], &ants[k], &ha[k]);
        for (int z = 0; z < 3; z++) drops[k][z] = tr_b(in);
    }
    uint64_t seed = tr_u(in);
    ge_network_run run = {0};
    bool have_run = false, have_core = false;
    ge_epoch_obs **obs = case_alloc((nr + 1) * sizeof *obs);
    memset(obs, 0, (nr + 1) * sizeof *obs);
    size_t ne = 0;
    ge_net_core core;
    ge_net_epoch last = {0};
    if (ok && !in->err) {
        ok = ge_simnet_simulate(&net, &run) == GC_OK && run.n_receivers == nr;
        have_run = true;
    }
    if (ok) {
        uint64_t h = seed;
        ne = nr ? run.receivers[0].n : 0;
        for (size_t j = 0; j < nr && ok; j++) {
            obs[j] = case_alloc((run.receivers[j].n + 1) * sizeof **obs);
            memset(obs[j], 0, (run.receivers[j].n + 1) * sizeof **obs);
            for (size_t k = 0; k < run.receivers[j].n && ok; k++) {
                ge_epoch_obs *e = &obs[j][k];
                ok = obs_clone(e, &run.receivers[j].obs[k]) == GC_OK;
                for (size_t i = 0; ok && i < e->n_sats; i++) {
                    ge_sat_obs *s = &e->sats[i];
                    size_t w = 0;
                    for (size_t q = 0; q < s->n_signals; q++) {
                        gc_signal sg = s->signals[q].sig;
                        bool drop = s->sat.sys == GC_GPS && sg.band == 2 &&
                                    ((drops[j][0] && sg.attr == 'W') || (drops[j][1] && sg.attr == 'L'));
                        if (!drop) s->signals[w++] = s->signals[q];
                    }
                    s->n_signals = w;
                }
                if (ok && drops[j][2]) bl_alter(&h, e);
            }
        }
    }
    if (ok && mode == MODE_BASES) {
        if (j_saut >= nr) {
            ok = false;
        } else {
            const double *p = st[j_saut].marker;
            ge_geodetic gp = ge_geodetic_from_ecef(p);
            double de[3], q[3];
            ge_geodetic_from_enu(&gp, d_saut, de);
            for (int c = 0; c < 3; c++) q[c] = p[c] + de[c];
            for (size_t k = 0; k < run.receivers[j_saut].n; k++)
                if (k >= k0 && k < k1) apply_jump(&obs[j_saut][k], &run.nav, p, q);
        }
    }
    if (ok) {
        ok = ge_net_core_new(&core, &cfg, st, nr) == GC_OK;
        have_core = ok;
    }
    ge_surveillance_bases *sbs = nullptr;
    if (ok && mode == MODE_BASES) ok = ge_surveillance_bases_new(&sbs, nr, &regl) == GC_OK;
    if (ok) {
        plans_out(out, &core.band_plan, core.has_l2_plan, core.l2_plan, core.has_l2_station, core.l2_station, core.n_stations);
        sb_u(out, core.n_links);
        for (size_t i = 0; i < core.n_links; i++) {
            sb_u(out, core.links[i].a);
            sb_u(out, core.links[i].b);
            sb_fc(out, core.links[i].len_m);
            sb_fc(out, core.links[i].dh_m);
        }
        sb_u(out, core.n_triangles);
        for (size_t i = 0; i < core.n_triangles; i++) {
            const ge_triangle *t = &core.triangles[i];
            for (int z = 0; z < 3; z++) sb_u(out, t->stations[z]);
            for (int z = 0; z < 3; z++) {
                sb_u(out, t->link[z]);
                sb_i(out, t->sign[z]);
            }
        }
    }
    uint64_t ne_in = tr_u(in), inject_at = tr_u(in);
    ge_stage inject_stage = tr_u(in) ? GE_STAGE_NARROW_LANE : GE_STAGE_WIDE_LANE;
    if (ok && ne_in != ne) ok = false;
    ge_truth_stats ts = {0};
    ge_network_truth truth = {0};
    bool have_truth = false;
    if (ok) {
        ok = ge_network_truth_from_run(&net, &run, &truth) == GC_OK;
        have_truth = ok;
    }
    const ge_epoch_obs **refs = case_alloc((nr + 1) * sizeof *refs);
    for (size_t k = 0; ok && k < ne; k++) {
        for (size_t j = 0; j < nr; j++) refs[j] = tr_b(in) ? &obs[j][k] : nullptr;
        if (in->err) {
            ok = false;
            break;
        }
        ge_net_epoch e;
        if (ge_net_core_process(&core, obs[0][k].t, refs, nr, &run.nav, &e) != GC_OK) {
            ok = false;
            break;
        }
        ok = epoch_out(out, &e);
        ge_truth_stats_compare(&ts, &core, &e, &truth, k);
        ge_epoch t = obs[0][k].t;
        if (mode == MODE_SURV && k == move_at) {
            double m[3] = {1.0, 2.0, 3.0}, nm[3];
            if (move_idx < core.n_stations) memcpy(m, core.stations[move_idx].marker, sizeof m);
            for (int c = 0; c < 3; c++) nm[c] = m[c] + move_d[c];
            int rc = ge_net_core_move_station(&core, move_idx, nm);
            if (rc < 0) ok = false;
            sb_b(out, rc == GC_OK);
        }
        if (ok && mode == MODE_BASES) {
            ge_evenement_base *ev = nullptr;
            size_t nev = 0;
            int rc;
            if (use_noter) {
                rc = ge_surveillance_bases_noter(sbs, &core, &e, &run.nav, t, &ev, &nev);
            } else {
                ge_variation *v = nullptr;
                size_t nv = 0;
                rc = ge_surveillance_bases_variations(sbs, &core, &e, &run.nav, t, &v, &nv);
                double (*rp)[3] = case_alloc((core.n_stations + 1) * sizeof *rp);
                for (size_t i = 0; i < core.n_stations; i++) memcpy(rp[i], core.stations[i].marker, sizeof rp[i]);
                if (rc == GC_OK) {
                    sb_variations(out, v, nv);
                    rc = ge_surveillance_bases_avancer(sbs, t, v, nv, (const double (*)[3])rp, core.n_stations, &ev, &nev);
                }
                free(v);
            }
            if (rc != GC_OK) ok = false;
            if (ok) sb_evenements(out, ev, nev);
            for (size_t i = 0; ok && i < nev; i++)
                if (ev[i].kind == GE_EV_NOUVELLE_POSITION && appliquer) {
                    int mr = ge_net_core_move_station(&core, ev[i].base, ev[i].repere);
                    if (mr < 0) ok = false;
                    sb_b(out, mr == GC_OK);
                    ge_surveillance_bases_position_appliquee(sbs, ev[i].base, t);
                }
            free(ev);
            for (size_t b = 0; ok && b < nr + 1; b++) sb_b(out, ge_surveillance_bases_ecartee(sbs, b));
            for (size_t i = 0; ok && i < core.n_triangles; i++)
                sb_b(out, ge_surveillance_bases_zone_ecartee(sbs, core.triangles[i].stations, 3));
            if (!ok) {
                ge_net_epoch_free(&e);
                break;
            }
        }
        if (k == inject_at) {
            bool done = false;
            const uint8_t prns[13] = {1, 2, 3, 5, 7, 8, 11, 13, 15, 19, 20, 24, 30};
            const gc_constellation sy[2] = {GC_GPS, GC_GALILEO};
            for (size_t li = 0; li < core.n_links; li++)
                for (int p = 0; p < 13; p++)
                    for (int s = 0; s < 2; s++)
                        if (!done && ge_net_core_inject_integer_error(&core, li, (gc_sat){sy[s], prns[p]}, inject_stage, 1)) {
                            done = true;
                            sb_u(out, li);
                            sb_u(out, sy[s]);
                            sb_u(out, prns[p]);
                        }
            sb_b(out, done);
        }
        ge_net_epoch_free(&last);
        last = e;
    }
    if (ok) {
        for (size_t i = 0; i < core.n_links; i++) {
            const ge_net_link *l = &core.links[i];
            const ge_link_stats *s = &l->stats;
            ge_string sig;
            if (ge_net_link_signals(l, &sig) != GC_OK) {
                ok = false;
                break;
            }
            sb_x(out, sig.s, sig.len);
            ge_string_free(&sig);
            sb_u(out, s->epochs);
            sb_u(out, s->sat_epochs);
            sb_u(out, s->wl_sat_epochs);
            sb_u(out, s->nl_sat_epochs);
            sb_u(out, s->closed_sat_epochs);
            sb_of(out, s->has_first_wl_s, s->first_wl_s);
            sb_of(out, s->has_first_nl_s, s->first_nl_s);
            sb_u(out, s->wl_fixed);
            sb_u(out, s->nl_fixed);
            sb_u(out, s->slips);
            sb_u(out, s->wl_released);
            sb_u(out, s->nl_released);
            sb_u(out, s->closure_resets);
            /* motifs dans l'ordre des noms */
            int idx[GE_NET_N_REFUSAL_KINDS], m = 0;
            for (int k = 0; k < GE_NET_N_REFUSAL_KINDS; k++)
                if (s->nl_refusals[k]) idx[m++] = k;
            for (int a = 1; a < m; a++)
                for (int b = a; b > 0 && strcmp(ge_refusal_kind_name((ge_ar_refusal_kind)idx[b - 1]),
                                                ge_refusal_kind_name((ge_ar_refusal_kind)idx[b])) > 0;
                     b--) {
                    int t = idx[b];
                    idx[b] = idx[b - 1];
                    idx[b - 1] = t;
                }
            sb_u(out, (uint64_t)m);
            for (int k = 0; k < m; k++) {
                sb_xs(out, ge_refusal_kind_name((ge_ar_refusal_kind)idx[k]));
                sb_u(out, s->nl_refusals[idx[k]]);
            }
            const gc_constellation sy[3] = {GC_GPS, GC_GALILEO, GC_BEIDOU};
            for (int q = 0; q < 3; q++) {
                uint8_t a, b;
                if (ge_net_link_band_pair(l, sy[q], &a, &b) == GC_OK) {
                    sb_u(out, a);
                    sb_u(out, b);
                } else
                    sb_none(out);
                size_t sts[3] = {l->a, l->b, 99};
                for (int z = 0; z < 3; z++) {
                    gc_signal x[2];
                    if (ge_net_link_station_signals(l, sy[q], sts[z], x) == GC_OK) {
                        sb_u(out, x[0].band);
                        sb_u(out, x[0].attr);
                        sb_u(out, x[1].band);
                        sb_u(out, x[1].attr);
                    } else
                        sb_none(out);
                }
            }
            const uint8_t prns[3] = {1, 5, 12};
            for (int q = 0; q < 3; q++) {
                gc_sat sat = {GC_GPS, prns[q]};
                bool hw, hn;
                int64_t wl, n1, hv;
                ge_net_link_integers(l, sat, &hw, &wl, &hn, &n1);
                sb_ou(out, hw, (uint64_t)wl);
                sb_ou(out, hn, (uint64_t)n1);
                bool hh = ge_net_link_held(l, sat, GE_STAGE_NARROW_LANE, &hv) == GC_OK;
                sb_ou(out, hh, (uint64_t)hv);
            }
        }
        for (size_t i = 0; ok && i < core.n_triangles; i++) {
            const ge_closure_stats *cs = &core.closures[i];
            sb_u(out, cs->wl_checked);
            sb_u(out, cs->wl_failed);
            sb_u(out, cs->nl_checked);
            sb_u(out, cs->nl_failed);
            sb_u(out, cs->wl_incomparable);
            sb_u(out, cs->nl_incomparable);
            for (int pass = 0; pass < 2; pass++) {
                const bool *hs = pass ? cs->has_too_few : cs->has_no_majority;
                const uint64_t (*v)[2] = pass ? cs->too_few : cs->no_majority;
                size_t cnt = 0;
                for (int s = 0; s < GE_NET_MAX_SYS; s++) cnt += hs[s];
                sb_u(out, cnt);
                for (int s = 0; s < GE_NET_MAX_SYS; s++)
                    if (hs[s]) {
                        sb_u(out, (uint64_t)s);
                        sb_u(out, v[s][0]);
                        sb_u(out, v[s][1]);
                    }
            }
            sb_u(out, ge_closure_stats_no_majority_total(cs, GE_STAGE_WIDE_LANE));
            sb_u(out, ge_closure_stats_too_few_total(cs, GE_STAGE_NARROW_LANE));
        }
        for (int closed = 1; ok && closed >= 0; closed--) {
            ge_base_corrections *bc;
            size_t nb;
            if (ge_net_core_corrections_from(&core, 0, &last, closed, &bc, &nb) != GC_OK) {
                ok = false;
                break;
            }
            sb_u(out, nb);
            for (size_t i = 0; i < nb; i++) {
                sb_u(out, bc[i].station);
                sb_u(out, bc[i].hops);
                sb_u(out, bc[i].n_sats);
                for (size_t k = 0; k < bc[i].n_sats; k++) {
                    const ge_sat_correction *s = &bc[i].sats[k];
                    sb_u(out, s->sat.sys);
                    sb_u(out, s->sat.prn);
                    sb_fc(out, s->el_deg);
                    sb_i(out, s->wl);
                    sb_i(out, s->n1);
                    sb_fc(out, s->iono_m);
                    sb_fc(out, s->nondisp_m);
                    sb_fc(out, s->tropo_model_m);
                    sb_fc(out, s->sigma_iono_m);
                    sb_fc(out, s->sigma_nondisp_m);
                    sb_b(out, s->closed);
                }
            }
            ge_base_corrections_free(bc, nb);
        }
        const char *names[3] = {"B0", "B2", "zz"};
        for (int q = 0; ok && q < 3; q++) {
            size_t k;
            bool h = ge_net_core_station(&core, names[q], 2, &k) == GC_OK;
            sb_ou(out, h, h ? k : 0);
        }
        size_t li;
        int8_t sg;
        if (ok && ge_net_core_link_between(&core, 1, 0, &li, &sg) == GC_OK) {
            sb_u(out, li);
            sb_i(out, sg);
        } else if (ok)
            sb_none(out);
        if (ok) {
            sb_u(out, ts.wl_checked);
            sb_u(out, ts.wl_wrong);
            sb_u(out, ts.nl_checked);
            sb_u(out, ts.nl_wrong);
            sb_u(out, ts.nl_wrong_closed);
            sb_u(out, ts.corrections);
            const double v[10] = {ts.iono_rms_m, ts.iono_max_m, ts.nondisp_rms_m, ts.nondisp_max_m, ts.iono_truth_rms_m,
                                  ts.nondisp_truth_rms_m, ts.iono_max_sigma, ts.nondisp_max_sigma, ts.iono_chi2, ts.nondisp_chi2};
            for (int q = 0; q < 10; q++) sb_fc(out, v[q]);
        }
        if (ok && mode == MODE_SURV) {
            sb_u(out, core.n_links);
            for (size_t i = 0; i < core.n_links; i++) sb_b(out, core.links[i].surveillance_only);
        }
    }
    ge_surveillance_bases_free(sbs);
    ge_net_epoch_free(&last);
    if (have_truth) ge_network_truth_free(&truth);
    if (have_core) ge_net_core_free(&core);
    for (size_t j = 0; j < nr; j++)
        if (obs[j] && have_run)
            for (size_t k = 0; k < run.receivers[j].n; k++) ge_epoch_obs_free(&obs[j][k]);
    if (have_run) ge_network_run_free(&run);
    for (size_t i = 0; i < nst; i++)
        if (ha[i]) ge_antenna_model_free(&ants[i]);
    return ok && !in->err;
}

const handler_t NETRTK_HANDLERS[] = {{"nr_delaunay", h_delaunay}, {"nr_validate", h_validate}, {"nr_plans", h_plans},
                                     {"nr_run", h_run}, {"nr_surv", h_surv}, {"bs_run", h_bases_run}, {nullptr, nullptr}};
