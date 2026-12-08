/* libFuzzer : second rover d'évaluation (banc/vp_rover2.c).
 *  1. Recherche des entiers sur un vecteur et une matrice quelconques (non symétrique, non définie positive, valeurs
 *     non finies) : jamais de lecture hors bornes ni de boucle sans fin ; quand elle réussit, deux candidats entiers
 *     rangés par distance et un taux de succès entre 0 et 1.
 *  2. Une suite d'époques d'une courte scène simulée à quatre constellations (GPS, Galileo, BeiDou, GLONASS) dont des
 *     mesures sont abîmées par l'entrée (valeurs non finies, drapeaux, canal de fréquence GLONASS retiré) : une
 *     position rendue est finie. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vp_rover2.h"
#include "vp_scene.h"

#define EPOQUES 12

static vp_scene *scene;

static void entiers(const uint8_t *data, size_t size)
{
    if (size < 1) return;
    size_t n = data[0] % 10;
    double a[9], q[81], z1[9], z2[9], om[2], ps = -1.0;
    memset(a, 0, sizeof a);
    memset(q, 0, sizeof q);
    size_t pris = size - 1 < sizeof a ? size - 1 : sizeof a;
    memcpy(a, data + 1, pris);
    size_t reste = size - 1 - pris < sizeof q ? size - 1 - pris : sizeof q;
    memcpy(q, data + 1 + pris, reste);
    if (vp_rover2_entiers(n, a, q, z1, z2, om, &ps) != GC_OK) return;
    for (size_t i = 0; i < n; i++)
        if (z1[i] != round(z1[i]) || z2[i] != round(z2[i])) abort();
    if (!(om[0] <= om[1]) || !(ps >= 0.0 && ps <= 1.0)) abort();
}

typedef struct {
    double *ou;
    double avant;
} retouche;

static void epoques(const uint8_t *data, size_t size)
{
    if (!scene) {
        vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 2, .chauffe_s = 0.0, .duree_s = EPOQUES, .distances_km = {2.5}, .n_rovers = 1, .systemes = VP_SYS_TOUT};
        scene = calloc(1, sizeof *scene);
        if (!scene || vp_scene_creer(&r, scene) != GC_OK) abort();
    }
    static const double valeurs[8] = {0.0, 1.0, -1.0, 1e12, -1e300, 0.5, 1e-9, 12345.678};
    retouche fait[64];
    ge_sat_obs *canal[64];
    size_t nf = 0, ncanal = 0;
    /* Chaque octuplet abîme une mesure : époque, récepteur (base ou rover), satellite, signal, champ, valeur. */
    for (size_t i = 0; i + 8 <= size && nf < 64; i += 8) {
        const uint8_t *o = data + i;
        ge_receiver_run *rr = &scene->run.receivers[o[1] % 2 ? VP_N_BASES : 0];
        ge_epoch_obs *e = &rr->obs[o[0] % EPOQUES];
        if (e->n_sats == 0) continue;
        ge_sat_obs *so = &e->sats[o[2] % e->n_sats];
        if (so->n_signals == 0) continue;
        ge_obs_signal *x = &so->signals[o[3] % so->n_signals];
        double v;
        if (o[5] < 8) v = valeurs[o[5]];
        else if (o[5] == 8) v = NAN;
        else if (o[5] == 9) v = INFINITY;
        else v = ((double)o[6] - 128.0) * pow(10.0, (double)(o[7] % 12) - 6.0);
        double *ou = o[4] % 2 ? &x->phase : &x->code;
        fait[nf++] = (retouche){ou, *ou};
        if (o[4] & 4) *ou = v;
        else *ou += v;
        if (o[4] & 8) x->slip = !x->slip;
        if ((o[4] & 16) && so->has_glo_channel) {
            /* Canal de fréquence retiré (GLONASS) : le rover doit s'en passer ou écarter le satellite. */
            so->has_glo_channel = false;
            canal[ncanal++] = so;
        }
    }
    double base[3], pos0[3];
    ge_geodetic_to_ecef(scene->recepteurs[0].marker, base);
    ge_geodetic_to_ecef(scene->recepteurs[VP_N_BASES].marker, pos0);
    vp_rover2 *rv = nullptr;
    if (vp_rover2_new(nullptr, &rv) != GC_OK) abort();
    const ge_receiver_run *rr = &scene->run.receivers[VP_N_BASES];
    for (size_t k = 0; k < EPOQUES && k < scene->n; k++) {
        vp_rover2_solution sol;
        if (vp_rover2_epoque(rv, &scene->run.receivers[0].obs[k], base, &rr->obs[k], &scene->run.nav, rr->truth[k].t, &sol) != GC_OK) abort();
        if (sol.has_pos && !(isfinite(sol.pos[0]) && isfinite(sol.pos[1]) && isfinite(sol.pos[2]))) abort();
        if (sol.fixe && !(isfinite(sol.sigma_enu[0]) && isfinite(sol.sigma_enu[2]) && sol.ratio >= 0.0)) abort();
    }
    vp_rover2_free(rv);
    /* La scène est rendue comme elle était (les drapeaux de saut restent : ils ne coûtent rien). */
    while (nf > 0) {
        nf--;
        *fait[nf].ou = fait[nf].avant;
    }
    while (ncanal > 0) canal[--ncanal]->has_glo_channel = true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (size < 1) return 0;
    if (data[0] & 1) entiers(data + 1, size - 1);
    else epoques(data + 1, size - 1);
    return 0;
}
