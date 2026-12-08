/* Parité de gnss_engine::motion et gnss_engine::frames. */
#include "ge_test/eng.h"
#include "gnss_engine/ge_frames.h"
#include "gnss_engine/ge_motion.h"

#include <string.h>

static void snapshot(sb_t *o, const ge_track *tr, int64_t now)
{
    double m[3];
    if (ge_track_median(tr, m)) {
        sb_fc(o, m[0]);
        sb_fc(o, m[1]);
        sb_fc(o, m[2]);
    } else {
        sb_none(o);
    }
    sb_fc(o, ge_track_fixed_pct(tr));
    sb_b(o, ge_track_settled(tr));
    sb_b(o, ge_track_moved(tr, now));
    sb_xs(o, ge_track_state(tr, now));
    if (tr->has_jump_at)
        sb_i(o, tr->jump_at);
    else
        sb_none(o);
    if (tr->has_jump) {
        sb_fc(o, tr->jump[0]);
        sb_fc(o, tr->jump[1]);
        sb_fc(o, tr->jump[2]);
    } else {
        sb_none(o);
    }
    sb_u(o, tr->fix_len);
    sb_u(o, tr->ep_len);
}

static bool h_track(tr_t *in, sb_t *out)
{
    ge_track tr;
    ge_track_init(&tr, tr_i(in));
    uint64_t n = tr_u(in);
    bool ok = true;
    for (uint64_t k = 0; k < n && ok && !in->err; k++) {
        int64_t t = tr_i(in);
        double p[3];
        bool has = tr_u(in) == 1, j;
        if (has)
            for (int c = 0; c < 3; c++) p[c] = tr_f(in);
        if (ge_track_push(&tr, t, has ? p : nullptr, &j) != GC_OK) ok = false;
        sb_b(out, j);
        if (tr_none(in)) continue;
        snapshot(out, &tr, tr_i(in));
    }
    ge_track_free(&tr);
    return ok;
}

static bool h_full(tr_t *in, sb_t *out)
{
    ge_track tr;
    ge_track_init(&tr, 600000);
    uint64_t n = tr_u(in);
    double p[3] = {0.001, 0.002, 0.003};
    bool ok = true;
    for (uint64_t k = 0; k < n && ok; k++) {
        bool j;
        if (ge_track_push(&tr, 5, k % 2 == 0 ? p : nullptr, &j) != GC_OK) ok = false;
        sb_b(out, j);
    }
    snapshot(out, &tr, 5);
    ge_track_free(&tr);
    return ok;
}

static bool h_median(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (n > 1000) return false;
    double *v = case_alloc((n + 1) * sizeof *v);
    for (size_t k = 0; k < n; k++) v[k] = tr_f(in);
    sb_f(out, ge_median(v, n));
    return true;
}

static bool h_same_jump(tr_t *in, sb_t *out)
{
    double a[3], b[3];
    for (int k = 0; k < 3; k++) a[k] = tr_f(in);
    for (int k = 0; k < 3; k++) b[k] = tr_f(in);
    sb_b(out, ge_same_jump(a, b));
    return true;
}

static bool h_culprit(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (n > 100) return false;
    ge_jump *j = case_alloc((n + 1) * sizeof *j);
    for (size_t k = 0; k < n; k++) {
        j[k].base = (const char *)tr_x(in, &j[k].base_len);
        j[k].reference = (const char *)tr_x(in, &j[k].reference_len);
        j[k].t = tr_i(in);
        for (int c = 0; c < 3; c++) j[k].v[c] = tr_f(in);
    }
    size_t bl, rl;
    const char *b = (const char *)tr_x(in, &bl), *r = (const char *)tr_x(in, &rl);
    int64_t t = tr_i(in), tol = tr_i(in);
    double d[3] = {0.05, -0.02, 0.01};
    ge_culprit_kind kind;
    if (ge_culprit(j, n, b, bl, r, rl, t, d, tol, &kind) != GC_OK) return false;
    sb_u(out, kind == GE_CULPRIT_BASE ? 0 : kind == GE_CULPRIT_REFERENCE ? 1 : 2);
    if (kind != GE_CULPRIT_REFERENCE) sb_x(out, b, bl);
    if (kind != GE_CULPRIT_BASE) sb_x(out, r, rl);
    return true;
}

static bool h_frames_parse(tr_t *in, sb_t *out)
{
    size_t n;
    const char *s = (const char *)tr_x(in, &n);
    ge_ref_frame f;
    int rc = ge_ref_frame_parse(s, n, &f);
    if (rc == GC_OK)
        sb_tok(out, ge_ref_frame_name(f));
    else if (rc == GC_NONE)
        sb_none(out);
    else
        return false;
    return true;
}

static bool h_helmert(tr_t *in, sb_t *out)
{
    double p[3], r[3];
    for (int k = 0; k < 3; k++) p[k] = tr_f(in);
    ge_epoch t;
    t.sec = tr_i(in);
    t.frac = tr_f(in);
    double year = tr_f(in);
    sb_fc(out, ge_decimal_year(t));
    for (int f = 0; f < 2; f++) {
        ge_ref_frame_from_itrf2020((ge_ref_frame)f, p, t, r);
        for (int k = 0; k < 3; k++) sb_fc(out, r[k]);
        ge_ref_frame_to_itrf2020((ge_ref_frame)f, p, t, r);
        for (int k = 0; k < 3; k++) sb_fc(out, r[k]);
    }
    ge_itrf2020_to_etrf2000(p, year, r);
    for (int k = 0; k < 3; k++) sb_fc(out, r[k]);
    ge_etrf2000_to_itrf2020(p, year, r);
    for (int k = 0; k < 3; k++) sb_fc(out, r[k]);
    return true;
}

const handler_t MOTION_HANDLERS[] = {
    {"motion_track", h_track},         {"motion_full", h_full},       {"motion_median", h_median},
    {"motion_same_jump", h_same_jump}, {"motion_culprit", h_culprit}, {nullptr, nullptr},
};

const handler_t FRAMES_HANDLERS[] = {
    {"frames_parse", h_frames_parse},
    {"frames_helmert", h_helmert},
    {nullptr, nullptr},
};
