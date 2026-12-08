/* libFuzzer : le détecteur d'interférences et de leurres (vp_brouillage) et les scénarios posés sur les mesures
 * (vp_perturber), sur des mesures quelconques. Les octets fabriquent une suite d'époques (satellites, signaux,
 * codes, phases, rapports signal/bruit, temps de verrouillage, valeurs non finies comprises), puis un scénario
 * tiré des octets leur est appliqué, et le détecteur les lit avant et après. Rien ne doit planter ni fuir ; ce
 * que le détecteur rend doit rester cohérent. Le corpus part de zéro : aucune graine binaire n'est gardée. */
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_brouillage.h"
#include "vp_perturber.h"

#define MAX_EPOQUES 48

typedef struct {
    const uint8_t *p;
    size_t n, i;
} lecteur;

static uint8_t octet(lecteur *l) { return l->i < l->n ? l->p[l->i++] : 0; }

static double valeur(lecteur *l, double base, double pas)
{
    uint8_t o = octet(l);
    if (o == 255) return NAN;
    if (o == 254) return INFINITY;
    if (o == 253) return -1.0e30;
    return base + pas * (double)o;
}

static void lire(vp_brouillage *b, const ge_epoch_obs *obs, size_t n)
{
    for (size_t k = 0; k < n; k++) {
        vp_br_sortie s;
        int rc = vp_brouillage_epoque(b, obs[k].t, &obs[k], nullptr, &s);
        if (rc != GC_OK) abort(); /* les époques avancent toujours */
        if ((int)s.etat < 0 || s.etat > VP_BR_INCOHERENT || (int)s.cause < 0 || s.cause >= VP_BR_N_CAUSES) abort();
        if ((s.etat == VP_BR_SAIN) != (s.cause == VP_BR_AUCUNE)) abort();
        if (s.depassements >> VP_BR_N_CAUSES) abort();
        if (s.n_sats > obs[k].n_sats) abort();
        if (!isnan(s.n_perdus_part) && (s.n_perdus_part < 0.0 || s.n_perdus_part > 64.0)) abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    lecteur l = {.p = data, .n = size};
    ge_epoch_obs obs[MAX_EPOQUES] = {0};
    ge_epoch_truth verite[MAX_EPOQUES] = {0};
    size_t n = 1 + octet(&l) % MAX_EPOQUES;
    ge_epoch t = {.sec = INT64_C(1447000000)};
    bool ok = true;
    for (size_t k = 0; k < n && ok; k++) {
        t = ge_epoch_add_secs(t, 1.0 + (double)(octet(&l) % 8)); /* de 1 à 8 s : au-delà de 5 s, c'est un trou */
        obs[k].t = t;
        verite[k].t = t;
        size_t ns = octet(&l) % 13;
        verite[k].sats = calloc(ns ? ns : 1, sizeof *verite[k].sats);
        if (!verite[k].sats) {
            ok = false;
            break;
        }
        for (size_t i = 0; i < ns && ok; i++) {
            uint8_t o = octet(&l);
            gc_sat sat = gc_sat_new(o & 1 ? GC_GALILEO : GC_GPS, (uint8_t)(1 + (o >> 1) % 30));
            if (ge_epoch_obs_sat(&obs[k], sat)) continue; /* un satellite une seule fois par époque */
            ge_sat_obs so = {.sat = sat};
            size_t nsig = 1 + octet(&l) % 3;
            static const uint8_t bandes[3] = {1, 2, 5};
            for (size_t q = 0; q < nsig && ok; q++) {
                uint8_t f = octet(&l);
                ge_obs_signal g = {.sig = gc_signal_new(bandes[q], 'C'), .has_code = (f & 1) != 0, .has_phase = (f & 2) != 0, .has_cnr = (f & 4) != 0,
                                   .has_lock = (f & 8) != 0, .slip = (f & 16) != 0, .code = valeur(&l, 2.0e7, 1.0e4), .phase = valeur(&l, 1.0e8, 5.0e4),
                                   .cnr = valeur(&l, 20.0, 0.15), .lock_ms = (uint64_t)octet(&l) * 500u};
                ok = ge_sat_obs_push(&so, &g) == GC_OK;
            }
            if (ok) ok = ge_epoch_obs_push(&obs[k], &so) == GC_OK;
            ge_sat_obs_free(&so);
            if (ok) verite[k].sats[verite[k].n_sats++] = (ge_sat_truth){.sat = sat, .az = (double)octet(&l) * 0.0246, .el = (double)octet(&l) * 0.00616};
        }
    }
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    vp_brouillage *b = nullptr;
    if (ok && vp_brouillage_creer(&r, nullptr, &b) == GC_OK) {
        lire(b, obs, n);
        vp_brouillage_liberer(b);
    }
    /* Un scénario tiré des octets, puis une seconde lecture par un détecteur neuf. */
    if (ok) {
        vp_perturbation p = {.genre = (vp_pert_genre)(octet(&l) % (VP_PERT_N + 1)), .debut = octet(&l) % (MAX_EPOQUES + 4), .duree = octet(&l) % 40,
                             .intensite = valeur(&l, -2.0, 0.25), .azimut_rad = (double)octet(&l) * 0.0246, .graine = octet(&l)};
        vp_pert_bilan bl;
        int rc = vp_perturber(&p, obs, verite, n, 1.0, &bl);
        if (rc != GC_OK && rc != GC_NONE && rc != GC_ERR_ARG && rc != GC_ERR_NOMEM) abort();
        if (rc == GC_OK && (bl.epoques == 0 || bl.epoques > n || bl.sauts_annonces > bl.sauts)) abort();
        if (rc == GC_ERR_ARG && bl.epoques != 0) abort();
        b = nullptr;
        if (vp_brouillage_creer(&r, nullptr, &b) == GC_OK) {
            lire(b, obs, n);
            vp_brouillage_liberer(b);
        }
    }
    for (size_t k = 0; k < MAX_EPOQUES; k++) {
        ge_epoch_obs_free(&obs[k]);
        free(verite[k].sats);
    }
    return 0;
}
