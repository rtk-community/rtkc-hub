/* VBS+ : terme d'altitude de la troposphère du réseau (voir vp_tropo.h). */
#include "vbs_plus/vp_tropo.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"

#define RAD (3.14159265358979323846 / 180.0)

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double mediane(double *v, size_t n)
{
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

double vp_tropo_part_altitude(double pente, const ge_geodetic *station, double h_ancre_m, double el, double doy)
{
    if (!station || !(el > 0.0) || !isfinite(pente)) return 0.0;
    double mh, mw;
    ge_niell_mapping(station, el, doy, &mh, &mw);
    return isfinite(mw) ? pente * (station->h - h_ancre_m) * mw : 0.0;
}

/* Reste zénithal d'une base par rapport à l'ancre : régression de ses restes obliques sur la
 * fonction de projection humide. Chaque constellation porte une constante propre (horloge et
 * biais du récepteur) : on retire à chacune sa médiane, des deux côtés. GC_NONE s'il y a trop peu
 * de satellites ou trop peu d'écart d'élévation entre eux ; GC_ERR_NOMEM. */
static int reste_zenithal(const ge_base_corrections *bc, const ge_geodetic *geo, double doy, bool fermes_seulement, double *z)
{
    double sxx = 0.0, sxy = 0.0;
    size_t total = 0;
    double *x = malloc((bc->n_sats ? bc->n_sats : 1) * sizeof *x), *y = malloc((bc->n_sats ? bc->n_sats : 1) * sizeof *y),
           *tri = malloc((bc->n_sats ? bc->n_sats : 1) * sizeof *tri);
    bool ok = x && y && tri;
    for (int sys = 0; ok && sys < GC_N_CONSTELLATIONS; sys++) {
        size_t n = 0;
        for (size_t k = 0; k < bc->n_sats; k++) {
            const ge_sat_correction *s = &bc->sats[k];
            if ((int)s->sat.sys != sys || (fermes_seulement && !s->closed) || !isfinite(s->nondisp_m) || !(s->el_deg > 5.0)) continue;
            double mh, mw;
            ge_niell_mapping(geo, s->el_deg * RAD, doy, &mh, &mw);
            if (!isfinite(mw)) continue;
            x[n] = mw;
            y[n] = s->nondisp_m;
            n++;
        }
        if (n < 3) continue;
        memcpy(tri, x, n * sizeof *tri);
        double mx = mediane(tri, n);
        memcpy(tri, y, n * sizeof *tri);
        double my = mediane(tri, n);
        for (size_t k = 0; k < n; k++) {
            sxx += (x[k] - mx) * (x[k] - mx);
            sxy += (x[k] - mx) * (y[k] - my);
        }
        total += n;
    }
    free(x);
    free(y);
    free(tri);
    if (!ok) return GC_ERR_NOMEM;
    /* Il faut des satellites hauts et bas : somme des carrés des écarts de projection. */
    if (total < VP_ALTITUDE_SATS_MIN || !(sxx > 1.0)) return GC_NONE;
    *z = sxy / sxx;
    return isfinite(*z) ? GC_OK : GC_NONE;
}

int vp_tropo_altitude(const ge_net_core *core, const ge_net_epoch *epoch, ge_epoch t, size_t ancrage, const bool *utiles,
                      const double *coords, size_t n_coords, bool fermes_seulement, vp_altitude *out)
{
    if (!core || !epoch || !coords || !out) return GC_ERR_NULL;
    *out = (vp_altitude){0};
    if (ancrage >= core->n_stations || ancrage >= n_coords || (utiles && !utiles[ancrage])) return GC_NONE;
    ge_base_corrections *bc = nullptr;
    size_t nbc = 0;
    int rc = ge_net_core_corrections_from(core, ancrage, epoch, fermes_seulement, &bc, &nbc);
    if (rc != GC_OK) return rc < 0 ? rc : GC_NONE;
    double doy = ge_day_of_year(t);
    ge_geodetic ga = ge_geodetic_from_ecef(core->stations[ancrage].marker);
    /* Lignes de l'ajustement : (est, nord, altitude) par rapport à l'ancre, en kilomètres ; reste
     * zénithal en mètres. L'ancre est l'origine : pas de constante. */
    double a[3][3] = {{0}}, y[3] = {0}, hmin = ga.h, hmax = ga.h;
    double (*lignes)[4] = malloc((nbc ? nbc : 1) * sizeof *lignes);
    if (!lignes) {
        ge_base_corrections_free(bc, nbc);
        return GC_ERR_NOMEM;
    }
    size_t n = 0;
    for (size_t i = 0; i < nbc; i++) {
        size_t st = bc[i].station;
        if (st >= core->n_stations || st >= n_coords || st == ancrage || (utiles && !utiles[st])) continue;
        ge_geodetic g = ge_geodetic_from_ecef(core->stations[st].marker);
        double z;
        rc = reste_zenithal(&bc[i], &g, doy, fermes_seulement, &z);
        if (rc == GC_ERR_NOMEM) {
            ge_base_corrections_free(bc, nbc);
            free(lignes);
            return rc;
        }
        if (rc != GC_OK) continue;
        double f[3] = {(coords[2 * st] - coords[2 * ancrage]) / 1e3, (coords[2 * st + 1] - coords[2 * ancrage + 1]) / 1e3, (g.h - ga.h) / 1e3};
        for (int p = 0; p < 3; p++) {
            lignes[n][p] = f[p];
            y[p] += f[p] * z;
            for (int q = 0; q < 3; q++) a[p][q] += f[p] * f[q];
        }
        lignes[n][3] = z;
        hmin = fmin(hmin, g.h);
        hmax = fmax(hmax, g.h);
        n++;
    }
    ge_base_corrections_free(bc, nbc);
    out->n_bases = n + 1;
    out->etendue_m = hmax - hmin;
    rc = GC_NONE;
    if (n + 1 >= VP_ALTITUDE_BASES_MIN && out->etendue_m >= VP_ALTITUDE_ETENDUE_MIN_M) {
        /* Résolution 3 × 3 par les cofacteurs ; refus si l'altitude ne se sépare pas du plan
         * (bases dont l'altitude est elle-même un plan de l'est et du nord). */
        double c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1], c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2],
               c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
        double det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
        double det2 = a[0][0] * a[1][1] - a[0][1] * a[1][0];
        /* a[2][2] réduit : ce qui reste de l'altitude une fois le plan retiré (km²). */
        double reduit = det2 > 0.0 ? det / det2 : 0.0;
        if (det2 > 1e-9 * a[0][0] * a[1][1] && reduit > 1e-4 * a[2][2] && reduit > 1e-4) {
            double c12 = a[0][1] * a[2][0] - a[0][0] * a[2][1], c22 = a[0][0] * a[1][1] - a[0][1] * a[1][0];
            double c10 = a[0][2] * a[2][1] - a[0][1] * a[2][2], c11 = a[0][0] * a[2][2] - a[0][2] * a[2][0];
            double c20 = a[0][1] * a[1][2] - a[0][2] * a[1][1], c21 = a[0][2] * a[1][0] - a[0][0] * a[1][2];
            double be = (c00 * y[0] + c10 * y[1] + c20 * y[2]) / det, bn = (c01 * y[0] + c11 * y[1] + c21 * y[2]) / det,
                   bh = (c02 * y[0] + c12 * y[1] + c22 * y[2]) / det;
            double sr2 = 0.0, pire = 0.0;
            for (size_t i = 0; i < n; i++) {
                double r = lignes[i][3] - (be * lignes[i][0] + bn * lignes[i][1] + bh * lignes[i][2]);
                sr2 += r * r;
                pire = fmax(pire, fabs(r));
            }
            if (isfinite(bh)) {
                out->pente = bh / 1e3;
                out->ecart_m = pire;
                /* Variance de la pente : σ² · (AᵀA)⁻¹[2][2] = σ² · c22 / det ; σ² d'après les
                 * restes quand il y a de la redondance, sinon inconnue (nulle). */
                double s2 = n > 3 ? sr2 / (double)(n - 3) : 0.0;
                out->sigma = sqrt(fmax(s2 * c22 / det, 0.0)) / 1e3;
                rc = GC_OK;
            }
        }
    }
    free(lignes);
    return rc;
}
