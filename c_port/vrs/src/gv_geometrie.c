/* Plan local du réseau et interpolation : port de crates/gnss-vrs/src/geometrie.rs. */
#include "gnss_vrs/gv_geometrie.h"

#include <math.h>

#include "c_port/linalg.h"

/* Poids encore compté comme « dans le triangle ». */
#define BORD 1e-7

int gv_plan_du_reseau(const double (*marqueurs)[3], size_t n, gv_plan *out)
{
    if (!out || (!marqueurs && n)) return GC_ERR_NULL;
    if (n == 0) return GC_NONE;
    double c[3] = {0.0, 0.0, 0.0};
    double k = 1.0 / (double)n;
    for (size_t i = 0; i < n; i++) {
        double s[3];
        ge_scale(marqueurs[i], k, s);
        ge_add(c, s, c);
    }
    out->origin = ge_geodetic_from_ecef(c);
    out->centroid[0] = c[0];
    out->centroid[1] = c[1];
    out->centroid[2] = c[2];
    return GC_OK;
}

void gv_plan_projeter(const gv_plan *p, const double ecef[3], double *est, double *nord)
{
    double d[3], e[3];
    ge_sub(ecef, p->centroid, d);
    ge_geodetic_to_enu(&p->origin, d, e);
    *est = e[0];
    *nord = e[1];
}

void gv_plan_projeter_geo(const gv_plan *p, const ge_geodetic *g, double *est, double *nord)
{
    double x[3];
    ge_geodetic_to_ecef(*g, x);
    gv_plan_projeter(p, x, est, nord);
}

void gv_coordonnees(const gv_plan *p, const double (*marqueurs)[3], size_t n, double *out)
{
    for (size_t i = 0; i < n; i++) gv_plan_projeter(p, marqueurs[i], &out[2 * i], &out[2 * i + 1]);
}

int gv_poids_barycentriques(const double a[2], const double b[2], const double c[2], const double p[2], double w[3])
{
    double ux = b[0] - a[0], uy = b[1] - a[1];
    double vx = c[0] - a[0], vy = c[1] - a[1];
    double det = ux * vy - uy * vx;
    double echelle = sqrt(ux * ux + uy * uy) * sqrt(vx * vx + vy * vy);
    if (echelle == 0.0 || !isfinite(det) || fabs(det) < 1e-12 * echelle) return GC_NONE;
    double px = p[0] - a[0], py = p[1] - a[1];
    double wb = (px * vy - py * vx) / det;
    double wc = (ux * py - uy * px) / det;
    double r[3] = {1.0 - wb - wc, wb, wc};
    if (!isfinite(r[0]) || !isfinite(r[1]) || !isfinite(r[2])) return GC_NONE;
    w[0] = r[0];
    w[1] = r[1];
    w[2] = r[2];
    return GC_OK;
}

bool gv_dans_le_triangle(const double w[3]) { return w[0] >= -BORD && w[1] >= -BORD && w[2] >= -BORD; }

void gv_ajustement_predire(const gv_ajustement *a, double d_est, double d_nord, double *valeur, double *sigma)
{
    double v = a->pente_est * d_est + a->pente_nord * d_nord;
    double var = a->var_ee * d_est * d_est + a->var_nn * d_nord * d_nord + 2.0 * a->cov_en * d_est * d_nord;
    *valeur = v;
    *sigma = sqrt(fmax(var, 0.0));
}

int gv_surface_ancree(const double ancre[2], const double (*mesures)[4], size_t nm, gv_ajustement *out)
{
    double see = 0.0, sen = 0.0, snn = 0.0, sev = 0.0, snv = 0.0;
    size_t n = 0;
    for (size_t i = 0; i < nm; i++) {
        double est = mesures[i][0], nord = mesures[i][1], valeur = mesures[i][2], sigma = mesures[i][3];
        if (!isfinite(est) || !isfinite(nord) || !isfinite(valeur) || !isfinite(sigma)) continue;
        double de = est - ancre[0];
        double dn = nord - ancre[1];
        double w = 1.0 / cp_powi(fmax(fabs(sigma), 1e-6), 2);
        see += w * de * de;
        sen += w * de * dn;
        snn += w * dn * dn;
        sev += w * de * valeur;
        snv += w * dn * valeur;
        n++;
    }
    if (n < 2) return GC_NONE;
    double det = see * snn - sen * sen;
    double echelle = see + snn;
    if (!isfinite(det) || echelle == 0.0 || fabs(det) < 1e-12 * echelle * echelle) return GC_NONE;
    out->pente_est = (snn * sev - sen * snv) / det;
    out->pente_nord = (see * snv - sen * sev) / det;
    out->var_ee = snn / det;
    out->var_nn = see / det;
    out->cov_en = -sen / det;
    return GC_OK;
}
