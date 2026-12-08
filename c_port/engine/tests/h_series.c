/* Parité de gnss_engine::series et gnss_engine::network. */
#include "ge_test/eng.h"
#include "gnss_engine/ge_network.h"
#include "gnss_engine/ge_series.h"

static bool h_series(tr_t *in, sb_t *out)
{
    ge_series_config cfg;
    cfg.min_side = (size_t)tr_u(in);
    cfg.step_sigma = tr_f(in);
    cfg.step_min_m = tr_f(in);
    cfg.outlier_sigma = tr_f(in);
    cfg.max_steps = (size_t)tr_u(in);
    size_t n = (size_t)tr_u(in);
    ge_daily_point *p = case_alloc((n + 1) * sizeof *p);
    for (size_t i = 0; i < n; i++) {
        p[i].mjd = tr_f(in);
        for (int c = 0; c < 3; c++) p[i].enu[c] = tr_f(in);
        for (int c = 0; c < 3; c++) p[i].sigma[c] = tr_f(in);
    }
    ge_series_analysis a;
    int rc = ge_series_analyse(p, n, &cfg, &a);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, a.n);
    sb_fc(out, a.span_days);
    for (int c = 0; c < 3; c++) sb_fc(out, a.velocity[c]);
    for (int c = 0; c < 3; c++) sb_fc(out, a.velocity_sigma[c]);
    sb_u(out, a.n_steps);
    for (size_t k = 0; k < a.n_steps; k++) {
        sb_f(out, a.steps[k].mjd);
        for (int c = 0; c < 3; c++) sb_fc(out, a.steps[k].delta_enu[c]);
        sb_fc(out, a.steps[k].significance);
    }
    sb_u(out, a.n_outliers);
    for (size_t k = 0; k < a.n_outliers; k++) sb_f(out, a.outliers[k]);
    for (int c = 0; c < 3; c++) sb_fc(out, a.scatter[c]);
    for (int c = 0; c < 3; c++) sb_fc(out, a.last_level[c]);
    ge_series_analysis_free(&a);
    return true;
}

static bool h_network(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    ge_network_config cfg;
    cfg.sigma_prior = tr_f(in);
    cfg.min_link_sigma = tr_f(in);
    cfg.k = tr_f(in);
    cfg.max_iter = (size_t)tr_u(in);
    size_t nl = (size_t)tr_u(in);
    ge_link *l = case_alloc((nl + 1) * sizeof *l);
    for (size_t i = 0; i < nl; i++) {
        l[i].from = (size_t)tr_u(in);
        l[i].to = (size_t)tr_u(in);
        for (int c = 0; c < 3; c++) l[i].l[c] = tr_f(in);
        l[i].sigma = tr_f(in);
    }
    ge_network_result r;
    if (ge_network_adjust(n, l, nl, &cfg, &r) != GC_OK) return false;
    sb_u(out, r.iterations);
    sb_u(out, r.n_stations);
    for (size_t i = 0; i < r.n_stations; i++) {
        const ge_station_result *s = &r.stations[i];
        for (int c = 0; c < 3; c++) sb_fc(out, s->u[c]);
        sb_fc(out, s->prior_weight);
        sb_u(out, s->n_links);
        sb_u(out, s->component_size);
        sb_b(out, s->identifiable);
    }
    sb_u(out, r.n_link_residuals);
    for (size_t i = 0; i < r.n_link_residuals; i++) sb_fc(out, r.link_residuals[i]);
    ge_network_result_free(&r);
    return true;
}

const handler_t SERIES_HANDLERS[] = {
    {"series_analyse", h_series},
    {"network_adjust", h_network},
    {nullptr, nullptr},
};
