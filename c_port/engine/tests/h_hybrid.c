/* Parité de gnss_engine::hybrid (lot 2d). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_hybrid.h"

static void tr_cov(tr_t *in, double c[3][3])
{
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) c[i][j] = tr_f(in);
}

static bool tr_branch(tr_t *in, ge_hy_branch *b)
{
    b->kind = tr_u(in) ? GE_HY_PPP : GE_HY_RTK;
    b->t.sec = tr_i(in);
    b->t.frac = tr_f(in);
    tr_v3(in, b->pos);
    tr_cov(in, b->cov);
    b->frame = tr_u(in) ? GE_FRAME_ETRF2000 : GE_FRAME_ITRF2020;
    b->point = (ge_hy_point)tr_u(in);
    b->fixed = tr_b(in);
    b->partial = tr_b(in);
    b->generation = tr_u(in);
    return !in->err;
}

static void refusal_out(sb_t *o, const ge_hy_refusal *r)
{
    char t[512];
    size_t n = ge_hy_refusal_format(r, t, sizeof t);
    sb_x(o, t, n);
}

static bool h_steps(tr_t *in, sb_t *out)
{
    ge_hy_policy p;
    ge_hy_policy_default(&p);
    p.frame = tr_u(in) ? GE_FRAME_ETRF2000 : GE_FRAME_ITRF2020;
    p.point = (ge_hy_point)tr_u(in);
    p.epoch_tol_s = tr_f(in);
    p.max_age_s = tr_f(in);
    p.alpha = tr_f(in);
    p.floor_m = tr_f(in);
    p.max_sigma_h = tr_f(in);
    p.max_sigma_u = tr_f(in);
    p.ppp_float_ok = tr_b(in);
    ge_coupler c;
    ge_coupler_new(&c, &p);
    uint64_t n = tr_u(in);
    for (uint64_t k = 0; k < n && !in->err; k++) {
        ge_epoch now = {tr_i(in), 0.0};
        now.frac = tr_f(in);
        ge_hy_branch r, q;
        bool hr = !tr_none(in) && tr_branch(in, &r);
        bool hq = !tr_none(in) && tr_branch(in, &q);
        ge_hy_offsets off;
        bool ho = !tr_none(in);
        if (ho) {
            tr_v3(in, off.arp_from_marker);
            tr_v3(in, off.pco_l1);
        }
        if (in->err) return false;
        ge_hy_output o;
        ge_hy_refusal why;
        int rc = ge_coupler_step(&c, now, hr ? &r : nullptr, hq ? &q : nullptr, ho ? &off : nullptr, &o, &why);
        if (rc == GC_OK) {
            sb_u(out, 0);
            sb_i(out, o.t.sec);
            sb_fc(out, o.t.frac);
            sb_v3(out, o.pos);
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) sb_fc(out, o.cov[i][j]);
            sb_xs(out, o.frame);
            sb_u(out, o.point);
            sb_u(out, o.mode);
            if (o.has_omega_rtk)
                sb_fc(out, o.omega_rtk);
            else
                sb_none(out);
            if (o.has_score)
                sb_fc(out, o.score);
            else
                sb_none(out);
            sb_fc(out, o.threshold);
            sb_u(out, o.n_dropped);
            for (size_t d = 0; d < o.n_dropped; d++) {
                sb_u(out, o.dropped[d].kind);
                refusal_out(out, &o.dropped[d].why);
            }
        } else if (rc == GC_ERR_DOMAIN) {
            sb_tok(out, "E");
            refusal_out(out, &why);
        } else
            return false;
    }
    return !in->err;
}

static bool h_sigma(tr_t *in, sb_t *out)
{
    double p[3], c[3][3], h, u;
    tr_v3(in, p);
    tr_cov(in, c);
    if (in->err || ge_sigma_hu(p, c, &h, &u) != GC_OK) return false;
    sb_fc(out, h);
    sb_fc(out, u);
    return true;
}

const handler_t HYBRID_HANDLERS[] = {{"hy_steps", h_steps}, {"hy_sigma", h_sigma}, {nullptr, nullptr}};
