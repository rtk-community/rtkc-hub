/* Parité de gnss_engine::lambda. */
#include <math.h>
#include "ge_test/eng.h"
#include "gnss_engine/ge_lambda.h"

static void cands_out(sb_t *o, const ge_lambda_search *s)
{
    sb_u(o, s->n_cands);
    for (size_t c = 0; c < s->n_cands; c++) {
        sb_u(o, s->dim);
        for (size_t i = 0; i < s->dim; i++) sb_fc(o, s->cands[c * s->dim + i]);
    }
    for (size_t c = 0; c < s->n_cands; c++) sb_fc(o, s->dists[c]);
}

static bool h_lambda(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (n > 1000) return false;
    double *a = case_alloc((n + 1) * sizeof *a);
    for (size_t k = 0; k < n; k++) a[k] = tr_f(in);
    cp_mat q;
    if (!tr_mat(in, &q)) return false;
    size_t s1 = (size_t)tr_u(in), m2 = (size_t)tr_u(in), it3 = (size_t)tr_u(in);
    size_t starts[4] = {0, s1, n, n + 3}, ms[3] = {1, 2, m2}, iters[4] = {GE_MAX_SEARCH_ITER, 0, 1, it3};
    double p0s[6] = {0.999, 0.9, 0.5, 1.5, -0.1, NAN};
    ge_decorrelated dc = {0};
    ge_lambda_search s = {0};
    int rc = ge_decorrelate(&dc, a, n, &q);
    if (rc == GC_NONE) {
        sb_none(out);
    } else if (rc == GC_OK) {
        sb_mat(out, &dc.l);
        for (size_t k = 0; k < n; k++) sb_fc(out, dc.d[k]);
        sb_mat(out, &dc.z);
        for (size_t k = 0; k < n; k++) sb_fc(out, dc.zhat[k]);
        sb_u(out, dc.n);
        sb_b(out, dc.n == 0);
        for (int k = 0; k < 4; k++) sb_fc(out, ge_decorrelated_success_rate(&dc, starts[k]));
        for (int k = 0; k < 6; k++) {
            size_t p;
            if (ge_decorrelated_partial_start(&dc, p0s[k], &p) == GC_OK)
                sb_u(out, p);
            else
                sb_none(out);
        }
        for (int si = 0; si < 4; si++) {
            for (int mi = 0; mi < 3; mi++)
                for (int ii = 0; ii < 4; ii++) {
                    if (ge_decorrelated_search(&dc, starts[si], ms[mi], iters[ii], &s) != GC_OK) return false;
                    cands_out(out, &s);
                    sb_b(out, s.complete);
                }
            if (starts[si] <= n) {
                cp_mat r = {0};
                if (ge_decorrelated_rows_of(&dc, starts[si], &r) != GC_OK) return false;
                sb_mat(out, &r);
                cp_mat_free(&r);
            }
        }
    } else {
        return false;
    }
    for (int mi = 0; mi < 3; mi++) {
        rc = ge_lambda(a, n, &q, ms[mi], &s);
        if (rc == GC_OK)
            cands_out(out, &s);
        else if (rc == GC_NONE)
            sb_none(out);
        else
            return false;
        for (int ii = 0; ii < 4; ii++) {
            rc = ge_lambda_with(a, n, &q, ms[mi], iters[ii], &s);
            if (rc == GC_OK) {
                cands_out(out, &s);
                sb_b(out, s.complete);
            } else if (rc == GC_NONE) {
                sb_none(out);
            } else {
                return false;
            }
        }
    }
    sb_tok(out, ge_lambda(a, n, &q, 0, &s) == GC_NONE ? "~" : "?");
    ge_lambda_search_free(&s);
    ge_decorrelated_free(&dc);
    return true;
}

static bool h_law(tr_t *in, sb_t *out)
{
    double x = tr_f(in);
    size_t k = (size_t)tr_u(in);
    sb_fc(out, ge_erfc(x));
    sb_fc(out, ge_norm_quantile(x));
    sb_fc(out, ge_chi2_quantile(k, x));
    return true;
}

const handler_t LAMBDA_HANDLERS[] = {
    {"lambda", h_lambda},
    {"lambda_law", h_law},
    {nullptr, nullptr},
};
