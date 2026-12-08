#define _POSIX_C_SOURCE 200809L
#include "vbs_plus/vp_champ.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_vrs/gv_geometrie.h"

#define MAX_BASES 64
#define ECHELLE_M 50000.0 /* coordonnées ramenées à l'unité pour l'ajustement */

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

static double mediane(double *v, size_t n)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Résout a·x = b (6 × 6, élimination de Gauss à pivot partiel). */
static bool resoudre6(double a[6][6], double b[6], double x[6])
{
    for (int c = 0; c < 6; c++) {
        int piv = c;
        for (int l = c + 1; l < 6; l++)
            if (fabs(a[l][c]) > fabs(a[piv][c])) piv = l;
        if (!(fabs(a[piv][c]) > 1e-10)) return false;
        if (piv != c) {
            for (int k = 0; k < 6; k++) {
                double t = a[c][k];
                a[c][k] = a[piv][k];
                a[piv][k] = t;
            }
            double t = b[c];
            b[c] = b[piv];
            b[piv] = t;
        }
        for (int l = c + 1; l < 6; l++) {
            double f = a[l][c] / a[c][c];
            for (int k = c; k < 6; k++) a[l][k] -= f * a[c][k];
            b[l] -= f * b[c];
        }
    }
    for (int c = 5; c >= 0; c--) {
        double s = b[c];
        for (int k = c + 1; k < 6; k++) s -= a[c][k] * x[k];
        x[c] = s / a[c][c];
    }
    return true;
}

/* Termes de la surface. Six : second degré complet. Quatre : plan plus une courbure égale dans
 * toutes les directions (moins d'inconnues : tient sur une géométrie de bases irrégulière). */
static void termes(double x, double y, int nt, double h[6])
{
    h[0] = 1.0;
    h[1] = x;
    h[2] = y;
    if (nt == 6) {
        h[3] = x * x;
        h[4] = x * y;
        h[5] = y * y;
    } else {
        h[3] = x * x + y * y;
        h[4] = 0.0;
        h[5] = 0.0;
    }
}

/* `poids` (facultatif, n valeurs) : la valeur au point est une somme pondérée des valeurs des bases ;
 * ces poids ne dépendent que de la géométrie. */
static bool surface(const double *xs, const double *ys, const double *v, size_t n, double px, double py, int nt, double *au_point,
                    double *residu, double *poids)
{
    if (n < (size_t)nt || (nt != 4 && nt != 6)) return false;
    double a[6][6] = {{0.0}}, b[6] = {0.0}, c[6];
    for (size_t i = 0; i < n; i++) {
        double h[6];
        termes(xs[i], ys[i], nt, h);
        for (int p = 0; p < 6; p++) {
            b[p] += h[p] * v[i];
            for (int q = 0; q < 6; q++) a[p][q] += h[p] * h[q];
        }
    }
    /* Quatre termes : les deux dernières inconnues sont fixées à zéro. */
    if (nt == 4) a[4][4] = a[5][5] = 1.0;
    double a2[6][6];
    memcpy(a2, a, sizeof a2);
    if (!resoudre6(a, b, c)) return false;
    double h[6], s = 0.0, s2 = 0.0;
    termes(px, py, nt, h);
    if (poids) {
        /* (AᵀA) z = h(point), puis poids de la base i = h(base i) · z. */
        double hp[6], z[6];
        memcpy(hp, h, sizeof hp);
        if (!resoudre6(a2, hp, z)) return false;
        for (size_t i = 0; i < n; i++) {
            double hi[6], g = 0.0;
            termes(xs[i], ys[i], nt, hi);
            for (int q = 0; q < 6; q++) g += hi[q] * z[q];
            poids[i] = g;
        }
    }
    for (int p = 0; p < 6; p++) s += c[p] * h[p];
    for (size_t i = 0; i < n; i++) {
        double r = v[i];
        termes(xs[i], ys[i], nt, h);
        for (int p = 0; p < 6; p++) r -= c[p] * h[p];
        s2 += r * r;
    }
    *au_point = s;
    *residu = n > (size_t)nt ? sqrt(s2 / (double)(n - (size_t)nt)) : 0.0;
    return isfinite(s);
}

int vp_champ_courbure(const ge_net_core *core, const ge_net_epoch *ep, const double *coords, size_t n_coords, size_t triangle,
                      double est, double nord, vp_courbure_sat **out, size_t *n)
{
    if (!core || !ep || !coords || !out || !n) return GC_ERR_NULL;
    *out = nullptr;
    *n = 0;
    if (triangle >= core->n_triangles || n_coords < core->n_stations || core->n_stations > MAX_BASES) return GC_NONE;
    const size_t *som = core->triangles[triangle].stations;
    double w[3];
    const double p[2] = {est, nord};
    if (gv_poids_barycentriques(&coords[2 * som[0]], &coords[2 * som[1]], &coords[2 * som[2]], p, w) != GC_OK) return GC_NONE;

    ge_base_corrections *bc = nullptr;
    size_t nb = 0;
    int rc = ge_net_core_corrections_from(core, som[0], ep, true, &bc, &nb);
    if (rc != GC_OK) return rc < 0 ? rc : GC_NONE;
    /* Médiane par constellation, à chaque base : le terme commun n'est pas un champ. */
    for (size_t k = 0; k < nb; k++)
        for (int sys = 0; sys < 8; sys++) {
            double vi[128], vn[128];
            size_t m = 0;
            for (size_t i = 0; i < bc[k].n_sats && m < 128; i++)
                if ((int)bc[k].sats[i].sat.sys == sys) {
                    vi[m] = bc[k].sats[i].iono_m;
                    vn[m] = bc[k].sats[i].nondisp_m + bc[k].sats[i].tropo_model_m;
                    m++;
                }
            if (m == 0) continue;
            double mi = mediane(vi, m), mn = mediane(vn, m);
            for (size_t i = 0; i < bc[k].n_sats; i++)
                if ((int)bc[k].sats[i].sat.sys == sys) {
                    bc[k].sats[i].iono_m -= mi;
                    bc[k].sats[i].nondisp_m = bc[k].sats[i].nondisp_m + bc[k].sats[i].tropo_model_m - mn;
                }
        }
    /* La maîtresse vaut zéro pour tous les satellites ; on prend la liste des satellites chez le
     * deuxième sommet (ils doivent être aux trois sommets). */
    const ge_base_corrections *b1 = nullptr;
    for (size_t k = 0; k < nb; k++)
        if (bc[k].station == som[1]) b1 = &bc[k];
    size_t cap = b1 ? b1->n_sats : 0;
    vp_courbure_sat *res = cap ? calloc(cap, sizeof *res) : nullptr;
    if (cap && !res) {
        ge_base_corrections_free(bc, nb);
        return GC_ERR_NOMEM;
    }
    size_t nr = 0;
    for (size_t i = 0; i < cap; i++) {
        gc_sat sat = b1->sats[i].sat;
        double xs[MAX_BASES + 1], ys[MAX_BASES + 1], vi[MAX_BASES + 1], vn[MAX_BASES + 1];
        double sommet_i[3] = {0.0, 0.0, 0.0}, sommet_n[3] = {0.0, 0.0, 0.0};
        bool sommet_ok[3] = {true, false, false};
        size_t sommets_rang[3] = {0, SIZE_MAX, SIZE_MAX}; /* rang de chaque sommet du triangle dans les listes */
        size_t m = 0;
        /* La maîtresse. */
        xs[m] = coords[2 * som[0]] / ECHELLE_M;
        ys[m] = coords[2 * som[0] + 1] / ECHELLE_M;
        vi[m] = 0.0;
        vn[m] = 0.0;
        m++;
        for (size_t k = 0; k < nb && m <= MAX_BASES; k++) {
            if (bc[k].station == som[0] || bc[k].station >= core->n_stations) continue;
            for (size_t q = 0; q < bc[k].n_sats; q++) {
                const ge_sat_correction *c = &bc[k].sats[q];
                if (c->sat.sys != sat.sys || c->sat.prn != sat.prn) continue;
                xs[m] = coords[2 * bc[k].station] / ECHELLE_M;
                ys[m] = coords[2 * bc[k].station + 1] / ECHELLE_M;
                vi[m] = c->iono_m;
                vn[m] = c->nondisp_m;
                for (int z = 1; z < 3; z++)
                    if (bc[k].station == som[z]) {
                        sommet_ok[z] = true;
                        sommets_rang[z] = m;
                        sommet_i[z] = c->iono_m;
                        sommet_n[z] = c->nondisp_m;
                    }
                m++;
                break;
            }
        }
        if (!sommet_ok[1] || !sommet_ok[2]) continue;
        /* Surface complète d'abord ; si la géométrie des bases amplifie trop le bruit, surface à
         * courbure égale ; si elle l'amplifie encore trop, la courbure n'est pas mesurable ici
         * pour ce satellite, et il n'est pas rendu. Gain de bruit de l'écart « surface moins plan » :
         * il vaut Σ (poids surface − poids plan) × valeur de la base, donc un bruit de 1 cm sur
         * chaque base donne `gain` cm sur l'écart. Il ne dépend que de la géométrie. */
        double qi = 0.0, qn = 0.0, ri = 0.0, rn = 0.0, gain = 0.0, poids[MAX_BASES + 1];
        int nt = 0;
        for (int essai = 6; essai >= 4 && nt == 0; essai -= 2) {
            if (!surface(xs, ys, vi, m, est / ECHELLE_M, nord / ECHELLE_M, essai, &qi, &ri, poids)) continue;
            gain = 0.0;
            for (size_t q = 0; q < m; q++) {
                double pp = 0.0;
                for (int z = 0; z < 3; z++)
                    if (sommets_rang[z] == q) pp = w[z];
                gain += (poids[q] - pp) * (poids[q] - pp);
            }
            gain = sqrt(gain);
            if (gain <= VP_CHAMP_GAIN_MAX) nt = essai;
        }
        if (nt == 0 || !surface(xs, ys, vn, m, est / ECHELLE_M, nord / ECHELLE_M, nt, &qn, &rn, nullptr)) continue;
        double plan_i = w[1] * sommet_i[1] + w[2] * sommet_i[2], plan_n = w[1] * sommet_n[1] + w[2] * sommet_n[2];
        res[nr++] = (vp_courbure_sat){.sat = sat, .n_bases = m, .iono_m = qi - plan_i, .nondisp_m = qn - plan_n, .residu_iono_m = ri, .gain = gain, .termes = nt};
    }
    ge_base_corrections_free(bc, nb);
    if (nr == 0) {
        free(res);
        res = nullptr;
    }
    *out = res;
    *n = nr;
    return GC_OK;
}

void vp_champ_corriger(ge_epoch_obs *epoch, const vp_courbure_sat *cs, size_t n, size_t *sans)
{
    if (sans) *sans = 0;
    if (!epoch || (!cs && n > 0)) return;
    for (size_t i = 0; i < epoch->n_sats; i++) {
        ge_sat_obs *so = &epoch->sats[i];
        const vp_courbure_sat *c = nullptr;
        for (size_t q = 0; q < n; q++)
            if (cs[q].sat.sys == so->sat.sys && cs[q].sat.prn == so->sat.prn) c = &cs[q];
        if (!c) {
            if (sans) (*sans)++;
            continue;
        }
        double f1;
        if (gc_frequency(so->sat.sys, 1, so->has_glo_channel, so->glo_channel, &f1) != GC_OK) continue;
        for (size_t q = 0; q < so->n_signals; q++) {
            ge_obs_signal *sg = &so->signals[q];
            double f;
            if (gc_frequency(so->sat.sys, sg->sig.band, so->has_glo_channel, so->glo_channel, &f) != GC_OK) continue;
            double iono = c->iono_m * (f1 / f) * (f1 / f);
            if (sg->has_code) sg->code += iono + c->nondisp_m;
            if (sg->has_phase) sg->phase += (-iono + c->nondisp_m) * f / GC_C;
        }
    }
}
