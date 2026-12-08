/* Parité de l'algèbre linéaire (include/c_port/linalg.h) avec nalgebra 0.33.3. */
#include "ge_test/eng.h"

#include <stdlib.h>
#include <string.h>

bool tr_mat(tr_t *t, cp_mat *m)
{
    uint64_t r = tr_u(t), c = tr_u(t);
    if (t->err || r > 100000 || c > 100000) return false;
    m->nrows = (size_t)r;
    m->ncols = (size_t)c;
    m->data = case_alloc((size_t)(r * c) * sizeof(double));
    for (size_t k = 0; k < r * c; k++) m->data[k] = tr_f(t);
    return !t->err;
}

void sb_mat(sb_t *b, const cp_mat *m)
{
    sb_u(b, m->nrows);
    sb_u(b, m->ncols);
    for (size_t k = 0; k < m->nrows * m->ncols; k++) sb_fc(b, m->data[k]);
}

/* Vérifie le code de retour et libère la matrice produite après l'avoir écrite. */
static void emit(sb_t *out, int rc, cp_mat *m)
{
    if (rc == GC_OK)
        sb_mat(out, m);
    else if (rc == GC_NONE)
        sb_none(out);
    else
        sb_tok(out, "ERREUR");
    cp_mat_free(m);
}

static bool h_mul(tr_t *in, sb_t *out)
{
    cp_mat a, b, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    emit(out, cp_mat_mul(&r, &a, &b), &r);
    return true;
}

static bool h_tr_mul(tr_t *in, sb_t *out)
{
    cp_mat a, b, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    emit(out, cp_mat_tr_mul(&r, &a, &b), &r);
    return true;
}

static bool h_dot(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    if (in->err || n > 100000) return false;
    double *x = case_alloc(n * sizeof *x), *y = case_alloc(n * sizeof *y);
    for (size_t k = 0; k < n; k++) x[k] = tr_f(in);
    for (size_t k = 0; k < n; k++) y[k] = tr_f(in);
    sb_fc(out, cp_dot(x, 1, y, 1, n));
    return true;
}

static bool h_dot_static(tr_t *in, sb_t *out)
{
    double v[8];
    for (int k = 0; k < 8; k++) v[k] = tr_f(in);
    sb_fc(out, cp_dot_static(v, v + 4, 2));
    sb_fc(out, cp_dot_static(v, v + 4, 3));
    sb_fc(out, cp_dot_static(v, v + 4, 4));
    return true;
}

static bool h_elem(tr_t *in, sb_t *out)
{
    cp_mat a, b, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    double s = tr_f(in);
    emit(out, cp_mat_transpose(&r, &a), &r);
    emit(out, cp_mat_add(&r, &a, &b), &r);
    emit(out, cp_mat_subm(&r, &a, &b), &r);
    emit(out, cp_mat_scale(&r, &a, s), &r);
    emit(out, cp_mat_div(&r, &a, s), &r);
    emit(out, cp_mat_neg(&r, &a), &r);
    emit(out, cp_mat_identity(&r, a.nrows, a.ncols), &r);
    emit(out, cp_mat_from_row_slice(&r, a.ncols, a.nrows, a.data), &r);
    double *d = case_alloc((a.nrows + 1) * sizeof *d);
    for (size_t k = 0; k < a.nrows; k++) d[k] = k < a.nrows * a.ncols ? a.data[k] : 1.5;
    emit(out, cp_mat_from_diagonal(&r, d, a.nrows), &r);
    return true;
}

static bool h_inverse(tr_t *in, sb_t *out)
{
    cp_mat a, r = {0};
    if (!tr_mat(in, &a)) return false;
    emit(out, cp_mat_try_inverse(&r, &a), &r);
    return true;
}

static bool h_cholesky(tr_t *in, sb_t *out)
{
    cp_mat a, b, ch = {0}, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    int rc = cp_cholesky(&ch, &a);
    if (rc != GC_OK) {
        emit(out, rc, &ch);
        return true;
    }
    sb_mat(out, &ch);
    emit(out, cp_cholesky_l(&r, &ch), &r);
    emit(out, cp_cholesky_solve(&r, &ch, &b), &r);
    cp_mat_free(&ch);
    return true;
}

static bool h_lu(tr_t *in, sb_t *out)
{
    cp_mat a, b, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    cp_lu f = {0};
    if (cp_lu_new(&f, &a) != GC_OK) return false;
    size_t nr = a.nrows, nc = a.ncols, mn = nr < nc ? nr : nc;
    /* l() : colonnes 0..mn, triangle inférieur strict, diagonale 1 ; u() : lignes 0..mn,
     * triangle supérieur ; P appliquée à l'identité. */
    if (cp_mat_zeros(&r, nr, mn)) return false;
    for (size_t j = 0; j < mn; j++)
        for (size_t i = 0; i < nr; i++) CP_AT(&r, i, j) = i > j ? CP_AT(&f.lu, i, j) : i == j ? 1.0 : 0.0;
    emit(out, GC_OK, &r);
    if (cp_mat_zeros(&r, mn, nc)) return false;
    for (size_t j = 0; j < nc; j++)
        for (size_t i = 0; i < mn; i++) CP_AT(&r, i, j) = i <= j ? CP_AT(&f.lu, i, j) : 0.0;
    emit(out, GC_OK, &r);
    if (cp_mat_identity(&r, nr, nr)) return false;
    for (size_t k = 0; k < f.nperm; k++)
        for (size_t j = 0; j < nr; j++) {
            size_t p = f.perm[2 * k], q = f.perm[2 * k + 1];
            double t = CP_AT(&r, p, j);
            CP_AT(&r, p, j) = CP_AT(&r, q, j);
            CP_AT(&r, q, j) = t;
        }
    emit(out, GC_OK, &r);
    if (nr == nc && nr > 0) emit(out, cp_lu_solve(&r, &f, &b), &r);
    cp_lu_free(&f);
    return true;
}

static bool h_svd(tr_t *in, sb_t *out)
{
    cp_mat a, b, r = {0};
    if (!tr_mat(in, &a) || !tr_mat(in, &b)) return false;
    cp_svd s = {0};
    int rc = cp_svd_new(&s, &a);
    if (rc != GC_OK) {
        sb_tok(out, "ERREUR");
        return true;
    }
    sb_mat(out, &s.u);
    sb_mat(out, &s.v_t);
    for (size_t k = 0; k < s.n; k++) sb_fc(out, s.sv[k]);
    emit(out, cp_svd_solve(&r, &s, &b, 1e-8), &r);
    cp_svd_free(&s);
    return true;
}

static bool h_m3(tr_t *in, sb_t *out)
{
    cp_mat m = {0}, r = {0}, v = {0};
    double d[9];
    for (int k = 0; k < 9; k++) d[k] = tr_f(in);
    if (cp_mat_from_col_slice(&m, 3, 3, d)) return false;
    int rc = cp_mat_try_inverse(&r, &m);
    if (rc == GC_OK)
        for (int k = 0; k < 9; k++) sb_fc(out, r.data[k]);
    else
        sb_none(out);
    double vv[3] = {d[0], d[4], d[8]};
    if (cp_mat_from_col_slice(&v, 3, 1, vv) || cp_mat_mul(&r, &m, &v)) return false;
    for (int k = 0; k < 3; k++) sb_fc(out, r.data[k]);
    if (cp_mat_mul(&r, &m, &m)) return false;
    for (int k = 0; k < 9; k++) sb_fc(out, r.data[k]);
    cp_mat_free(&m);
    cp_mat_free(&r);
    cp_mat_free(&v);
    return true;
}

static bool h_m24(tr_t *in, sb_t *out)
{
    double m2[4], d[16];
    for (int k = 0; k < 4; k++) m2[k] = tr_f(in);
    for (int k = 0; k < 16; k++) d[k] = tr_f(in);
    cp_mat a = {0}, r = {0};
    if (cp_mat_from_col_slice(&a, 2, 2, m2)) return false;
    int rc = cp_mat_try_inverse(&r, &a);
    if (rc == GC_OK)
        for (int k = 0; k < 4; k++) sb_fc(out, r.data[k]);
    else
        sb_none(out);
    if (cp_mat_from_col_slice(&a, 4, 4, d)) return false;
    rc = cp_mat_try_inverse(&r, &a);
    if (rc == GC_OK)
        for (int k = 0; k < 16; k++) sb_fc(out, r.data[k]);
    else
        sb_none(out);
    cp_mat_free(&a);
    cp_mat_free(&r);
    return true;
}

static bool h_powi(tr_t *in, sb_t *out)
{
    double x = tr_f(in);
    int64_t n = tr_i(in);
    sb_fc(out, cp_powi(x, (int)n));
    return true;
}

static bool h_chol_inv(tr_t *in, sb_t *out)
{
    cp_mat a, ch = {0}, r = {0};
    if (!tr_mat(in, &a)) return false;
    int rc = cp_cholesky(&ch, &a);
    if (rc != GC_OK) {
        emit(out, rc, &ch);
        return true;
    }
    emit(out, cp_cholesky_inverse(&r, &ch), &r);
    cp_mat_free(&ch);
    return true;
}

static bool h_symeig(tr_t *in, sb_t *out)
{
    cp_mat a, r = {0};
    if (!tr_mat(in, &a)) return false;
    emit(out, cp_symmetric_eigenvalues(&r, &a), &r);
    return true;
}

const handler_t LA_HANDLERS[] = {
    {"la_chol_inv", h_chol_inv}, {"la_symeig", h_symeig},
    {"la_mul", h_mul},       {"la_tr_mul", h_tr_mul}, {"la_dot", h_dot},
    {"la_dot_static", h_dot_static}, {"la_elem", h_elem}, {"la_inverse", h_inverse},
    {"la_cholesky", h_cholesky},     {"la_lu", h_lu},     {"la_svd", h_svd},
    {"la_m3", h_m3},         {"la_m24", h_m24},       {"powi", h_powi},
    {nullptr, nullptr},
};
