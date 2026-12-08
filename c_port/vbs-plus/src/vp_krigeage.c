/* VBS+ : krigeage universel à dérive plane (voir vp_krigeage.h). */
#include "vbs_plus/vp_krigeage.h"

#include <math.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

#define N_MAX (VP_KRIGEAGE_MAX + 3)

/* Résout a·x = b (ordre m) par élimination de Gauss à pivot partiel. Faux si la matrice est
 * singulière à la précision près. */
static bool resoudre(double a[N_MAX][N_MAX], double *b, size_t m)
{
    double echelle = 0.0;
    for (size_t i = 0; i < m; i++)
        for (size_t j = 0; j < m; j++) echelle = fmax(echelle, fabs(a[i][j]));
    if (!(echelle > 0.0)) return false;
    for (size_t c = 0; c < m; c++) {
        size_t piv = c;
        for (size_t i = c + 1; i < m; i++)
            if (fabs(a[i][c]) > fabs(a[piv][c])) piv = i;
        if (!(fabs(a[piv][c]) > 1e-11 * echelle)) return false;
        if (piv != c) {
            for (size_t j = 0; j < m; j++) {
                double t = a[c][j];
                a[c][j] = a[piv][j];
                a[piv][j] = t;
            }
            double t = b[c];
            b[c] = b[piv];
            b[piv] = t;
        }
        for (size_t i = c + 1; i < m; i++) {
            double f = a[i][c] / a[c][c];
            if (f == 0.0) continue;
            for (size_t j = c; j < m; j++) a[i][j] -= f * a[c][j];
            b[i] -= f * b[c];
        }
    }
    for (size_t i = m; i-- > 0;) {
        double s = b[i];
        for (size_t j = i + 1; j < m; j++) s -= a[i][j] * b[j];
        b[i] = s / a[i][i];
    }
    return true;
}

int vp_krigeage_poids(const double (*pts)[2], size_t n, const double p[2], double expo, double *poids, double *variance)
{
    if (!pts || !p || !poids) return GC_ERR_NULL;
    if (n < 3 || n > VP_KRIGEAGE_MAX || !(expo > 0.0 && expo < 2.0)) return GC_NONE;
    /* Coordonnées ramenées au barycentre et à l'étendue des points : le système est bien
     * conditionné quelle que soit l'unité. */
    double cx = 0.0, cy = 0.0, etendue = 0.0;
    for (size_t k = 0; k < n; k++) {
        cx += pts[k][0] / (double)n;
        cy += pts[k][1] / (double)n;
    }
    for (size_t k = 0; k < n; k++) etendue = fmax(etendue, hypot(pts[k][0] - cx, pts[k][1] - cy));
    if (!(etendue > 0.0) || !isfinite(etendue)) return GC_NONE;
    double x[VP_KRIGEAGE_MAX], y[VP_KRIGEAGE_MAX];
    for (size_t k = 0; k < n; k++) {
        x[k] = (pts[k][0] - cx) / etendue;
        y[k] = (pts[k][1] - cy) / etendue;
    }
    double xp = (p[0] - cx) / etendue, yp = (p[1] - cy) / etendue;
    if (!isfinite(xp) || !isfinite(yp)) return GC_NONE;
    /* Système du krigeage universel :
     *   | Γ  F | |w|   |γ(p)|
     *   | Fᵀ 0 | |μ| = |f(p)|     avec F = (1, x, y). */
    size_t m = n + 3;
    double a[N_MAX][N_MAX], b[N_MAX], g[VP_KRIGEAGE_MAX];
    memset(a, 0, sizeof a);
    for (size_t i = 0; i < n; i++) {
        for (size_t j = 0; j < n; j++) a[i][j] = i == j ? 0.0 : pow(hypot(x[i] - x[j], y[i] - y[j]), expo);
        a[i][n] = a[n][i] = 1.0;
        a[i][n + 1] = a[n + 1][i] = x[i];
        a[i][n + 2] = a[n + 2][i] = y[i];
        double h = hypot(x[i] - xp, y[i] - yp);
        g[i] = h > 0.0 ? pow(h, expo) : 0.0;
        b[i] = g[i];
    }
    b[n] = 1.0;
    b[n + 1] = xp;
    b[n + 2] = yp;
    if (!resoudre(a, b, m)) return GC_NONE;
    double var = b[n] + b[n + 1] * xp + b[n + 2] * yp;
    for (size_t k = 0; k < n; k++) {
        if (!isfinite(b[k])) return GC_NONE;
        poids[k] = b[k];
        var += b[k] * g[k];
    }
    /* Retour à l'unité des points : γ est en distance^expo. */
    if (variance) *variance = fmax(var, 0.0) * pow(etendue, expo);
    return GC_OK;
}

int vp_krigeage_croise(const double (*pts)[2], const double *valeurs, size_t n, double expo, double *pire, double *rms)
{
    if (!pts || !valeurs || !pire || !rms) return GC_ERR_NULL;
    if (n < 4 || n > VP_KRIGEAGE_MAX) return GC_NONE;
    double autres[VP_KRIGEAGE_MAX][2], v[VP_KRIGEAGE_MAX], w[VP_KRIGEAGE_MAX];
    double somme = 0.0, max = 0.0;
    size_t faits = 0;
    for (size_t k = 0; k < n; k++) {
        size_t q = 0;
        for (size_t i = 0; i < n; i++) {
            if (i == k) continue;
            autres[q][0] = pts[i][0];
            autres[q][1] = pts[i][1];
            v[q++] = valeurs[i];
        }
        int rc = vp_krigeage_poids((const double (*)[2])autres, q, pts[k], expo, w, nullptr);
        if (rc == GC_NONE) continue; /* les autres points sont alignés : ce point ne se vérifie pas */
        if (rc != GC_OK) return rc;
        double pred = 0.0;
        for (size_t i = 0; i < q; i++) pred += w[i] * v[i];
        double e = fabs(pred - valeurs[k]);
        max = fmax(max, e);
        somme += e * e;
        faits++;
    }
    if (faits == 0) return GC_NONE;
    *pire = max;
    *rms = sqrt(somme / (double)faits);
    return GC_OK;
}
