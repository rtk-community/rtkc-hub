/* libFuzzer : bases à horloge libre (src/vp_horloge.c, et son entrée dans la veille, src/vp_veille.c).
 * Une époque d'une courte scène simulée (base centrale à l'horloge décalée), dont des mesures et l'écart d'horloge
 * sont abîmés par l'entrée (valeurs non finies ou démesurées, satellites retirés, seuil quelconque) : jamais de
 * lecture hors bornes ; un écart rendu est fini ; une époque rendue n'a que des satellites de l'entrée, des mesures
 * finies (code et phase) là où l'entrée en avait de finies, la même correction sur le code et la phase d'un signal
 * gardé, et aucune phase sans longueur d'onde connue. Puis la veille lit
 * quelques époques ainsi abîmées. La base centrale porte un Doppler cohérent avec sa phase (le simulateur n'en donne
 * pas), que l'entrée peut aussi abîmer ou retirer : le contrôle Doppler de la veille, qui retire le tremblement commun
 * d'une base à horloge libre (08/12/2026), est ainsi fuzzé. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_models.h"
#include "vbs_plus/vp_horloge.h"
#include "vbs_plus/vp_veille.h"
#include "vp_scene.h"

#define EPOQUES 8

static vp_scene *scene;

static bool copier(const ge_epoch_obs *e, ge_epoch_obs *out)
{
    *out = (ge_epoch_obs){.t = e->t, .station_id = e->station_id};
    for (size_t i = 0; i < e->n_sats; i++)
        if (ge_epoch_obs_push(out, &e->sats[i]) != GC_OK) return false;
    return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    if (!scene) {
        vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 0.0, .duree_s = EPOQUES,
                               .distances_km = {2.5}, .n_rovers = 1, .horloge_base = 1, .horloge_s = 300.0e-6};
        scene = calloc(1, sizeof *scene);
        if (!scene || vp_scene_creer(&r, scene) != GC_OK) abort();
        ge_receiver_run *rr = &scene->run.receivers[0];
        for (size_t j = 0; j < rr->n; j++)
            for (size_t i = 0; i < rr->obs[j].n_sats; i++) {
                ge_sat_obs *so = &rr->obs[j].sats[i];
                size_t j0 = j > 0 ? j - 1 : j, j1 = j + 1 < rr->n ? j + 1 : j;
                const ge_sat_obs *av = ge_epoch_obs_sat(&rr->obs[j0], so->sat), *ap = ge_epoch_obs_sat(&rr->obs[j1], so->sat);
                for (size_t z = 0; z < so->n_signals; z++) {
                    const ge_obs_signal *a = av ? ge_sat_obs_signal(av, so->signals[z].sig) : nullptr;
                    const ge_obs_signal *c = ap ? ge_sat_obs_signal(ap, so->signals[z].sig) : nullptr;
                    if (!a || !c || j1 == j0) continue;
                    so->signals[z].has_doppler = true;
                    so->signals[z].doppler = -(c->phase - a->phase) / (double)(j1 - j0);
                }
            }
    }
    if (size < 2) return 0;
    static const double valeurs[8] = {0.0, 1.0, -1.0, 1e12, -1e300, 0.5, 1e-9, 299792.458};
    size_t k = data[0] % EPOQUES;
    ge_epoch_obs e;
    if (!copier(&scene->run.receivers[0].obs[k], &e)) abort();
    double seuil = data[1] < 200 ? (double)data[1] * 1e-7 : (data[1] < 250 ? -1.0 : NAN);
    /* Chaque quadruplet abîme une mesure : satellite, signal, champ, valeur ; ou retire un satellite. */
    for (size_t i = 2; i + 4 <= size && e.n_sats > 0; i += 4) {
        const uint8_t *o = data + i;
        size_t s = o[0] % e.n_sats;
        if (o[2] == 255) {
            ge_sat_obs_free(&e.sats[s]);
            memmove(&e.sats[s], &e.sats[s + 1], (e.n_sats - s - 1) * sizeof e.sats[0]);
            e.n_sats--;
            continue;
        }
        if (e.sats[s].n_signals == 0) continue;
        ge_obs_signal *x = &e.sats[s].signals[o[1] % e.sats[s].n_signals];
        double v = o[3] < 8 ? valeurs[o[3]] : (o[3] == 8 ? NAN : (o[3] == 9 ? INFINITY : ((double)o[3] - 128.0) * 1000.0));
        if (o[2] & 1) x->phase += v;
        else x->code += v;
        if (o[2] & 2) x->has_code = !x->has_code;
        if (o[2] & 4) x->doppler += v;
        if (o[2] & 8) x->has_doppler = !x->has_doppler;
    }
    double pos[3];
    ge_geodetic_to_ecef(scene->recepteurs[0].marker, pos);
    ge_epoch_obs r = {0};
    double d = 7.0;
    int rc = vp_horloge_ramener(&e, pos, &scene->run.nav, seuil, &r, &d);
    if (!(isfinite(seuil) && seuil >= 0.0)) {
        if (rc != GC_ERR_ARG) abort();
    } else if (rc == GC_OK) {
        if (!isfinite(d) || fabs(d) > VP_HORLOGE_MAX_S || r.n_sats > e.n_sats) abort();
        vp_horloge_retirer_commun(&r, d);
        /* Chaque satellite rendu était dans l'entrée ; chaque mesure finie de l'entrée reste finie ; un signal gardé
         * avec code et phase a reçu la même correction sur les deux (relecture du 07/12/2026, point 5). */
        for (size_t i = 0; i < r.n_sats; i++) {
            const ge_sat_obs *a = ge_epoch_obs_sat(&e, r.sats[i].sat);
            if (!a) abort();
            for (size_t q = 0; q < r.sats[i].n_signals; q++) {
                const ge_obs_signal *x = &r.sats[i].signals[q], *y = ge_sat_obs_signal(a, x->sig);
                if (!y) abort();
                bool code_ok = y->has_code && isfinite(y->code) && fabs(y->code) < 1e9;
                bool phase_ok = y->has_phase && isfinite(y->phase) && fabs(y->phase) < 1e10;
                if (code_ok && x->has_code && !isfinite(x->code)) abort();
                if (phase_ok && x->has_phase && !isfinite(x->phase)) abort();
                double lambda;
                if (code_ok && phase_ok && x->has_code && x->has_phase &&
                    gc_wavelength(r.sats[i].sat.sys, x->sig.band, r.sats[i].has_glo_channel, r.sats[i].glo_channel, &lambda) == GC_OK) {
                    double dc = x->code - y->code, dp = (x->phase - y->phase) * lambda;
                    if (!(fabs(dc - dp) <= 1e-3 + 1e-12 * (fabs(y->code) + fabs(y->phase * lambda)))) abort();
                }
                /* Une phase gardée a une longueur d'onde connue (sinon elle est invalidée, jamais laissée à moitié). */
                if (x->has_phase && gc_wavelength(r.sats[i].sat.sys, x->sig.band, r.sats[i].has_glo_channel, r.sats[i].glo_channel, &lambda) != GC_OK) abort();
            }
        }
        ge_epoch_obs_free(&r);
    } else if (rc != GC_NONE || !isfinite(d)) {
        abort();
    }
    /* La veille lit l'époque abîmée à la place de la base centrale. */
    double reperes[VP_N_BASES][3];
    for (size_t b = 0; b < VP_N_BASES; b++) ge_geodetic_to_ecef(scene->recepteurs[b].marker, reperes[b]);
    static const size_t liens[6][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6}};
    vp_reglages_veille rv;
    vp_reglages_veille_defaut(&rv);
    vp_veille *v = nullptr;
    if (vp_veille_creer(&v, &rv, (const double (*)[3])reperes, VP_N_BASES, liens, 6) != GC_OK) abort();
    for (size_t j = 0; j < EPOQUES; j++) {
        const ge_epoch_obs *obs[VP_N_BASES];
        for (size_t b = 0; b < VP_N_BASES; b++) obs[b] = vp_scene_base(scene, b, j);
        if (j == k) obs[0] = &e;
        if (vp_veille_epoque(v, scene->run.receivers[0].truth[j].t, obs, VP_N_BASES, &scene->run.nav) != GC_OK) abort();
        (void)vp_veille_horloge(v, 0, nullptr);
    }
    vp_veille_liberer(v);
    ge_epoch_obs_free(&e);
    return 0;
}
