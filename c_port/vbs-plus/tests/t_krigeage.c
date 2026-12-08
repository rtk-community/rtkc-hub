/* Essais du krigeage universel à dérive plane (vp_krigeage). */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vbs_plus/vp_krigeage.h"

static int echecs, essais;
#define VERIFIER(cond)                                                                 \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            fprintf(stderr, "  échec %s:%d : %s\n", __FILE__, __LINE__, #cond);       \
            echecs++;                                                                  \
        }                                                                              \
    } while (0)
#define ESSAI(nom)                         \
    do {                                   \
        int avant = echecs;                \
        essais++;                          \
        nom();                             \
        printf("%s %s\n", avant == echecs ? "ok   " : "ÉCHEC", #nom); \
    } while (0)

#define PI 3.14159265358979323846

/* Sept bases : une au centre, six autour, côté `maille` (m). */
static void reseau(double maille, double pts[7][2])
{
    pts[0][0] = pts[0][1] = 0.0;
    for (int k = 0; k < 6; k++) {
        pts[k + 1][0] = maille * cos(k * PI / 3.0);
        pts[k + 1][1] = maille * sin(k * PI / 3.0);
    }
}

static double interpoler(const double (*pts)[2], const double *v, size_t n, const double p[2], double expo, int *rc)
{
    double w[VP_KRIGEAGE_MAX], s = 0.0;
    *rc = vp_krigeage_poids(pts, n, p, expo, w, nullptr);
    for (size_t k = 0; k < n && *rc == GC_OK; k++) s += w[k] * v[k];
    return s;
}

static void les_poids_reproduisent_tout_plan(void)
{
    double pts[7][2], w[7];
    reseau(60e3, pts);
    /* Dedans, dans un trou, dehors. */
    const double points[3][2] = {{29e3, 17e3}, {-5e3, 41e3}, {62e3, 36e3}};
    for (int i = 0; i < 3; i++) {
        int rc = vp_krigeage_poids((const double (*)[2])pts, 7, points[i], VP_KRIGEAGE_EXPO, w, nullptr);
        VERIFIER(rc == GC_OK);
        double s = 0.0, sx = 0.0, sy = 0.0, plan = 0.0;
        for (int k = 0; k < 7; k++) {
            s += w[k];
            sx += w[k] * pts[k][0];
            sy += w[k] * pts[k][1];
            plan += w[k] * (0.3 + 2e-6 * pts[k][0] - 5e-6 * pts[k][1]);
        }
        VERIFIER(fabs(s - 1.0) < 1e-9 && fabs(sx - points[i][0]) < 1e-4 && fabs(sy - points[i][1]) < 1e-4);
        VERIFIER(fabs(plan - (0.3 + 2e-6 * points[i][0] - 5e-6 * points[i][1])) < 1e-9);
    }
}

static void le_krigeage_passe_par_les_bases(void)
{
    double pts[7][2], w[7];
    reseau(30e3, pts);
    for (int q = 0; q < 7; q++) {
        VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, pts[q], VP_KRIGEAGE_EXPO, w, nullptr) == GC_OK);
        for (int k = 0; k < 7; k++) VERIFIER(fabs(w[k] - (k == q ? 1.0 : 0.0)) < 1e-8);
    }
}

static void les_poids_ne_dependent_pas_de_l_unite(void)
{
    double m[7][2], km[7][2], wm[7], wk[7];
    reseau(95e3, m);
    reseau(95.0, km);
    const double pm[2] = {40e3, 25e3}, pk[2] = {40.0, 25.0};
    double vm, vk;
    VERIFIER(vp_krigeage_poids((const double (*)[2])m, 7, pm, 1.5, wm, &vm) == GC_OK);
    VERIFIER(vp_krigeage_poids((const double (*)[2])km, 7, pk, 1.5, wk, &vk) == GC_OK);
    for (int k = 0; k < 7; k++) VERIFIER(fabs(wm[k] - wk[k]) < 1e-9);
    /* La variance, elle, est dans l'unité du variogramme : m^1,5 contre km^1,5. */
    VERIFIER(vm > 0.0 && fabs(vm / vk - pow(1000.0, 1.5)) < 1e-6 * pow(1000.0, 1.5));
}

/* Une bosse de 40 km de rayon posée sur la base centrale d'un réseau de 60 km : au centre d'un
 * triangle, le krigeage se trompe quatre fois moins que le plan des moindres carrés sur les sept
 * bases (0,03 contre 0,12 pour une bosse de 0,5). */
static void sur_un_champ_courbe_le_krigeage_se_trompe_moins_que_le_plan(void)
{
    double pts[7][2], v[7];
    reseau(60e3, pts);
    const double c[2] = {0.0, 0.0}, p[2] = {30e3, 17.3e3};
    double sxx = 0.0, sxy = 0.0, syy = 0.0, sx = 0.0, sy = 0.0, s1 = 7.0, sv = 0.0, sxv = 0.0, syv = 0.0;
    for (int k = 0; k < 7; k++) {
        double d2 = (pts[k][0] - c[0]) * (pts[k][0] - c[0]) + (pts[k][1] - c[1]) * (pts[k][1] - c[1]);
        v[k] = 0.5 * exp(-d2 / (40e3 * 40e3));
        double x = pts[k][0] / 1e4, y = pts[k][1] / 1e4;
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        syy += y * y;
        sv += v[k];
        sxv += x * v[k];
        syv += y * v[k];
    }
    /* Plan des moindres carrés (le réseau est centré : les sommes croisées avec 1 sont nulles). */
    VERIFIER(fabs(sx) < 1e-9 && fabs(sy) < 1e-9 && fabs(sxy) < 1e-9);
    double plan = sv / s1 + (sxv / sxx) * (p[0] / 1e4) + (syv / syy) * (p[1] / 1e4);
    double vrai = 0.5 * exp(-((p[0] - c[0]) * (p[0] - c[0]) + (p[1] - c[1]) * (p[1] - c[1])) / (40e3 * 40e3));
    int rc;
    double krige = interpoler((const double (*)[2])pts, v, 7, p, VP_KRIGEAGE_EXPO, &rc);
    VERIFIER(rc == GC_OK);
    VERIFIER(fabs(plan - vrai) > 0.10 && fabs(krige - vrai) < 0.5 * fabs(plan - vrai));
    /* La validation croisée voit que le champ n'est pas plan ; sur un plan, elle ne voit rien. */
    double pire, rms, vp[7];
    VERIFIER(vp_krigeage_croise((const double (*)[2])pts, v, 7, VP_KRIGEAGE_EXPO, &pire, &rms) == GC_OK);
    VERIFIER(pire > 0.05 && rms > 0.02 && rms <= pire);
    for (int k = 0; k < 7; k++) vp[k] = 1.0 + 3e-6 * pts[k][0] + 1e-6 * pts[k][1];
    VERIFIER(vp_krigeage_croise((const double (*)[2])pts, vp, 7, VP_KRIGEAGE_EXPO, &pire, &rms) == GC_OK);
    VERIFIER(pire < 1e-9);
}

static void la_variance_grandit_hors_du_reseau(void)
{
    double pts[7][2], w[7], dedans, bord, loin;
    reseau(30e3, pts);
    const double a[2] = {13e3, 7.5e3}, b[2] = {31e3, 18e3}, c[2] = {39e3, 22.5e3};
    VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, a, VP_KRIGEAGE_EXPO, w, &dedans) == GC_OK);
    VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, b, VP_KRIGEAGE_EXPO, w, &bord) == GC_OK);
    VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, c, VP_KRIGEAGE_EXPO, w, &loin) == GC_OK);
    VERIFIER(dedans > 0.0 && bord > dedans && loin > 2.0 * bord);
}

static void les_cas_sans_solution_sont_refuses(void)
{
    double w[8], var;
    const double alignes[4][2] = {{0, 0}, {10e3, 10e3}, {20e3, 20e3}, {35e3, 35e3}};
    const double p[2] = {5e3, 2e3};
    VERIFIER(vp_krigeage_poids(alignes, 4, p, 1.5, w, &var) == GC_NONE);
    const double deux[2][2] = {{0, 0}, {10e3, 0}};
    VERIFIER(vp_krigeage_poids(deux, 2, p, 1.5, w, &var) == GC_NONE);
    const double confondus[3][2] = {{1e3, 1e3}, {1e3, 1e3}, {1e3, 1e3}};
    VERIFIER(vp_krigeage_poids(confondus, 3, p, 1.5, w, &var) == GC_NONE);
    double pts[7][2];
    reseau(30e3, pts);
    VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, p, 2.0, w, &var) == GC_NONE);
    VERIFIER(vp_krigeage_poids((const double (*)[2])pts, 7, p, 0.0, w, &var) == GC_NONE);
    VERIFIER(vp_krigeage_poids(nullptr, 7, p, 1.5, w, &var) == GC_ERR_NULL);
    /* Trois points non alignés : le plan qui passe par eux. */
    const double trois[3][2] = {{0, 0}, {30e3, 0}, {0, 30e3}};
    VERIFIER(vp_krigeage_poids(trois, 3, p, 1.5, w, &var) == GC_OK);
    VERIFIER(fabs(w[1] - 5.0 / 30.0) < 1e-9 && fabs(w[2] - 2.0 / 30.0) < 1e-9);
    double pire, rms;
    VERIFIER(vp_krigeage_croise(trois, w, 3, 1.5, &pire, &rms) == GC_NONE);
}

int main(void)
{
    ESSAI(les_poids_reproduisent_tout_plan);
    ESSAI(le_krigeage_passe_par_les_bases);
    ESSAI(les_poids_ne_dependent_pas_de_l_unite);
    ESSAI(sur_un_champ_courbe_le_krigeage_se_trompe_moins_que_le_plan);
    ESSAI(la_variance_grandit_hors_du_reseau);
    ESSAI(les_cas_sans_solution_sont_refuses);
    printf("%d essais, %d vérifications en échec\n", essais, echecs);
    return echecs ? 1 : 0;
}
