/* Parité de gnss_engine::simnet (lot 2d). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_simnet.h"

static ge_motion tr_motion(tr_t *in)
{
    ge_motion m = {.kind = GE_MOTION_STATIC};
    switch (tr_u(in)) {
    case 1:
        m.kind = GE_MOTION_CIRCLE;
        m.radius_m = tr_f(in);
        m.period_s = tr_f(in);
        break;
    case 2:
        m.kind = GE_MOTION_STEP;
        m.at_s = tr_f(in);
        tr_v3(in, m.enu);
        break;
    case 3:
        m.kind = GE_MOTION_LINE;
        m.speed_mps = tr_f(in);
        m.azimuth = tr_f(in);
        m.length_m = tr_f(in);
        break;
    default: break;
    }
    return m;
}

static void sb_pts(sb_t *o, int rc, double *v, size_t n)
{
    if (rc != GC_OK) {
        sb_tok(o, "!");
        return;
    }
    sb_u(o, n);
    for (size_t k = 0; k < n; k++) {
        sb_fc(o, v[2 * k]);
        sb_fc(o, v[2 * k + 1]);
    }
    free(v);
}

static bool h_layout(tr_t *in, sb_t *out)
{
    double side = tr_f(in);
    size_t nx = (size_t)tr_u(in), ny = (size_t)tr_u(in);
    double sp = tr_f(in);
    uint64_t seed = tr_u(in);
    double *v = nullptr;
    size_t n = 0;
    int rc = ge_simnet_triangle(side, &v, &n);
    sb_pts(out, rc, v, n);
    rc = ge_simnet_grid(nx, ny, sp, &v, &n);
    sb_pts(out, rc, v, n);
    rc = ge_simnet_sparse(nx, ny, sp, seed, &v, &n);
    sb_pts(out, rc, v, n);
    double p[4][2];
    for (int k = 0; k < 4; k++) {
        p[k][0] = tr_f(in);
        p[k][1] = tr_f(in);
    }
    double w[3];
    rc = ge_simnet_plane_weights(p[0], p[1], p[2], p[3], w);
    if (rc == GC_OK) {
        sb_fc(out, w[0]);
        sb_fc(out, w[1]);
        sb_fc(out, w[2]);
    } else
        sb_none(out);
    ge_geodetic a = tr_geo(in), b = tr_geo(in);
    sb_fc(out, ge_simnet_distance_km(&a, &b));
    return !in->err;
}

/* `json_out` de l'oracle : texte, puis relecture et réécriture. */
static bool json_out(sb_t *o, const ge_network_truth *t)
{
    ge_string j = {0};
    if (ge_network_truth_to_json(t, &j) != GC_OK) return false;
    sb_x(o, j.s, j.len);
    ge_network_truth back;
    int rc = ge_network_truth_from_json((const uint8_t *)j.s, j.len, &back, nullptr);
    ge_string_free(&j);
    if (rc == GC_OK) {
        sb_u(o, 0);
        if (ge_network_truth_to_json(&back, &j) != GC_OK) {
            ge_network_truth_free(&back);
            return false;
        }
        sb_x(o, j.s, j.len);
        ge_string_free(&j);
        ge_network_truth_free(&back);
    } else if (rc == GC_ERR_DOMAIN)
        sb_tok(o, "E");
    else
        return false;
    return true;
}

static bool h_simulate(tr_t *in, sb_t *out)
{
    ge_sim_config world;
    if (!tr_sim_config(in, &world)) return false;
    ge_geodetic center = tr_geo(in);
    ge_simnet_config cfg;
    ge_simnet_config_new(&cfg, center, &world);
    if (!tr_atmosphere(in, &cfg.atmosphere)) return false;
    size_t nr = (size_t)tr_u(in);
    if (in->err || nr > 16) return false;
    ge_net_receiver *rs = case_alloc((nr ? nr : 1) * sizeof *rs);
    for (size_t k = 0; k < nr; k++) {
        size_t n;
        const char *name = (const char *)tr_x(in, &n);
        uint64_t role = tr_u(in);
        ge_geodetic m = tr_geo(in);
        ge_motion mo = tr_motion(in);
        if (in->err) return false;
        ge_net_receiver *r = &rs[k];
        *r = (ge_net_receiver){.marker = m};
        r->name.len = n;
        r->name.s = case_alloc(n + 1);
        memcpy(r->name.s, name, n);
        r->name.s[n] = 0;
        r->role = role ? GE_ROLE_ROVER : GE_ROLE_BASE;
        r->motion = mo;
        r->arp_h = tr_f(in);
        r->receiver_seed = tr_u(in);
        r->has_clock_s = !tr_none(in);
        if (r->has_clock_s) r->clock_s = tr_f(in);
    }
    if (in->err) return false;
    cfg.receivers = rs;
    cfg.n_receivers = nr;
    for (size_t k = 0; k <= nr; k++) {
        sb_u(out, ge_simnet_receiver_seed(&cfg, k));
        ge_sim_config w;
        if (ge_simnet_receiver_config(&cfg, k, &w) == GC_OK) {
            sb_f(out, w.clk_rcv_s);
            sb_u(out, w.receiver_seed);
            sb_f(out, w.arp_offset_enu[2]);
        } else
            sb_none(out);
    }
    for (size_t k = 0; k < nr; k++) {
        double e, n;
        ge_simnet_plane_km(&cfg, &rs[k], &e, &n);
        sb_fc(out, e);
        sb_fc(out, n);
    }
    ge_network_run run;
    if (ge_simnet_simulate(&cfg, &run) != GC_OK) return false;
    sb_nav(out, &run.nav);
    sb_u(out, run.n_receivers);
    for (size_t k = 0; k < run.n_receivers; k++) {
        const ge_receiver_run *r = &run.receivers[k];
        sb_x(out, r->receiver.name.s, r->receiver.name.len);
        sb_u(out, r->receiver_seed);
        sb_u(out, r->n);
        for (size_t e = 0; e < r->n; e++) sb_epoch_obs(out, &r->obs[e]);
        for (size_t e = 0; e < r->n; e++) sb_truth(out, &r->truth[e]);
    }
    const char *names[3] = {"BASE", "ROV1", "x"};
    for (int k = 0; k < 3; k++) {
        const ge_receiver_run *r = ge_network_run_receiver(&run, names[k], strlen(names[k]));
        sb_ob(out, r != nullptr, r && r->receiver.role == GE_ROLE_BASE);
    }
    ge_network_truth t;
    bool ok = ge_network_truth_from_run(&cfg, &run, &t) == GC_OK;
    ge_network_run_free(&run);
    if (!ok) return false;
    ok = json_out(out, &t);
    const char *look[2] = {"BASE", "nope"};
    for (int q = 0; ok && q < 2; q++) {
        const ge_receiver_truth *r = ge_network_truth_receiver(&t, look[q], strlen(look[q]));
        if (!r) {
            sb_none(out);
            continue;
        }
        for (size_t k = 0; k <= r->n_epochs; k++) {
            double e, n;
            if (ge_receiver_truth_plane_km(r, &cfg.atmosphere, k, &e, &n) == GC_OK) {
                sb_fc(out, e);
                sb_fc(out, n);
            } else
                sb_none(out);
        }
        if (r->n_epochs) {
            const ge_epoch_record *e = &r->epochs[0];
            if (e->n_sats) {
                const ge_sat_record *s = &e->sats[0];
                const ge_sat_record *x = ge_epoch_record_sat(e, s->sat.s, s->sat.len);
                sb_ob(out, x != nullptr, x && x->sat.len == s->sat.len && memcmp(x->sat.s, s->sat.s, s->sat.len) == 0);
                sb_fc(out, ge_sat_record_iono_m(s, 1.57542e9));
            } else
                sb_none(out);
            sb_ob(out, ge_epoch_record_sat(e, "Z99", 3) != nullptr, true);
        }
    }
    ge_network_truth_free(&t);
    return ok && !in->err;
}

static bool tr_str(tr_t *in, ge_string *s)
{
    size_t n;
    const uint8_t *b = tr_x(in, &n);
    s->s = malloc(n + 1);
    if (!s->s) return false;
    if (n) memcpy(s->s, b, n);
    s->s[n] = 0;
    s->len = n;
    return true;
}

static bool tr_truth(tr_t *in, ge_network_truth *t)
{
    memset(t, 0, sizeof *t);
    if (!tr_str(in, &t->format) || !tr_str(in, &t->start_utc)) return false;
    t->start_gps_week = tr_i(in);
    t->start_gps_tow = tr_f(in);
    t->duration_s = tr_f(in);
    t->interval_s = tr_f(in);
    t->seed = tr_u(in);
    t->orbit_errors = tr_b(in);
    t->noise_code_m = tr_f(in);
    t->noise_phase_m = tr_f(in);
    t->center.lat_deg = tr_f(in);
    t->center.lon_deg = tr_f(in);
    t->center.h_m = tr_f(in);
    t->plane_radius_km = tr_f(in);
    if (!tr_atmosphere(in, &t->atmosphere) || !tr_str(in, &t->nav)) return false;
    size_t nr = (size_t)tr_u(in);
    if (in->err || nr > 64) return false;
    t->receivers = calloc(nr ? nr : 1, sizeof *t->receivers);
    if (!t->receivers) return false;
    for (size_t k = 0; k < nr; k++) {
        ge_receiver_truth *r = &t->receivers[k];
        t->n_receivers++;
        if (!tr_str(in, &r->name)) return false;
        r->role = tr_u(in) ? GE_ROLE_ROVER : GE_ROLE_BASE;
        if (!tr_str(in, &r->obs)) return false;
        r->lat_deg = tr_f(in);
        r->lon_deg = tr_f(in);
        r->h_m = tr_f(in);
        tr_v3(in, r->ecef);
        r->east_km = tr_f(in);
        r->north_km = tr_f(in);
        r->arp_h_m = tr_f(in);
        r->receiver_seed = tr_u(in);
        r->moving = tr_b(in);
        size_t ne = (size_t)tr_u(in);
        if (in->err || ne > 64) return false;
        r->epochs = calloc(ne ? ne : 1, sizeof *r->epochs);
        if (!r->epochs) return false;
        for (size_t q = 0; q < ne; q++) {
            ge_epoch_record *e = &r->epochs[q];
            r->n_epochs++;
            e->t_s = tr_f(in);
            tr_v3(in, e->ecef);
            e->clock_s = tr_f(in);
            e->zhd_m = tr_f(in);
            e->zwd_m = tr_f(in);
            size_t ns = (size_t)tr_u(in);
            if (in->err || ns > 4096) return false;
            e->sats = calloc(ns ? ns : 1, sizeof *e->sats);
            if (!e->sats) return false;
            for (size_t z = 0; z < ns; z++) {
                ge_sat_record *s = &e->sats[z];
                e->n_sats++;
                if (!tr_str(in, &s->sat)) return false;
                double *v[9] = {&s->az_deg, &s->el_deg, &s->stec_tecu, &s->vtec_tecu, &s->tropo_m,
                                &s->range_m, &s->sat_clock_m, &s->orbit_m, &s->windup_cycles};
                for (int w = 0; w < 9; w++) *v[w] = tr_f(in);
                size_t na = (size_t)tr_u(in);
                if (in->err || na > 64) return false;
                s->amb = calloc(na ? na : 1, sizeof *s->amb);
                if (!s->amb) return false;
                for (size_t w = 0; w < na; w++) {
                    s->n_amb++;
                    if (!tr_str(in, &s->amb[w].sig)) return false;
                    s->amb[w].n = tr_i(in);
                }
            }
        }
    }
    return !in->err;
}

static bool h_json(tr_t *in, sb_t *out)
{
    ge_network_truth t;
    bool ok = tr_truth(in, &t);
    if (ok) ok = json_out(out, &t);
    ge_network_truth_free(&t);
    if (!ok) return false;
    size_t n;
    const uint8_t *b = tr_x(in, &n);
    if (in->err) return false;
    ge_network_truth x;
    int rc = ge_network_truth_from_json(b, n, &x, nullptr);
    if (rc == GC_OK) {
        ge_string j;
        sb_u(out, 0);
        if (ge_network_truth_to_json(&x, &j) != GC_OK) {
            ge_network_truth_free(&x);
            return false;
        }
        sb_x(out, j.s, j.len);
        ge_string_free(&j);
        ge_network_truth_free(&x);
    } else if (rc == GC_ERR_DOMAIN)
        sb_tok(out, "E");
    else
        return false;
    return true;
}

const handler_t SIMNET_HANDLERS[] = {
    {"sn_layout", h_layout}, {"sn_simulate", h_simulate}, {"sn_json", h_json}, {nullptr, nullptr}};
