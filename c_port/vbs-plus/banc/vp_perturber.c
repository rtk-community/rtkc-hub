/* Scénarios de brouillage et de leurre posés sur les mesures d'un récepteur : voir vp_perturber.h. */
#include "vp_perturber.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"

const char *const VP_PERT_NOMS[VP_PERT_N] = {"J1", "J2", "J3", "J4", "L1", "L2", "L3", "L4", "L5"};

#define PI 3.14159265358979323846

/* ---- Hasard reproductible ------------------------------------------------------------------- */

typedef struct {
    uint64_t s;
} alea;

static uint64_t suivant(alea *a)
{
    uint64_t z = (a->s += UINT64_C(0x9e3779b97f4a7c15));
    z = (z ^ (z >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
    z = (z ^ (z >> 27)) * UINT64_C(0x94d049bb133111eb);
    return z ^ (z >> 31);
}

/* Dans [0, 1[. */
static double u01(alea *a) { return (double)(suivant(a) >> 11) * (1.0 / 9007199254740992.0); }

static double gauss(alea *a)
{
    double u1 = 1.0 - u01(a), u2 = u01(a);
    return sqrt(-2.0 * log(u1)) * cos(2.0 * PI * u2);
}

/* Entier dans [0, n[. */
static size_t tirer(alea *a, size_t n) { return n ? (size_t)(u01(a) * (double)n) % n : 0; }

/* ---- Décalages de phase qui durent (sauts de cycle) ------------------------------------------ */

typedef struct {
    gc_sat sat;
    uint8_t bande;
    double cycles;
    size_t depuis;  /* rang de la première époque décalée */
    bool annonce;   /* le récepteur l'annonce (drapeau, temps de verrouillage reparti de zéro) */
    bool pose;      /* le drapeau a déjà été posé */
    size_t pose_k;
} decalage;

typedef struct {
    decalage *d;
    size_t n, cap;
} decalages;

static decalage *trouver(decalages *l, gc_sat sat, uint8_t bande, size_t depuis)
{
    for (size_t i = 0; i < l->n; i++)
        if (l->d[i].bande == bande && l->d[i].depuis == depuis && gc_sat_cmp(l->d[i].sat, sat) == 0) return &l->d[i];
    return nullptr;
}

static bool ajouter(decalages *l, gc_sat sat, uint8_t bande, double cycles, size_t depuis, bool annonce)
{
    if (l->n == l->cap) {
        size_t c = l->cap ? 2 * l->cap : 64;
        decalage *g = realloc(l->d, c * sizeof *g);
        if (!g) return false;
        l->d = g;
        l->cap = c;
    }
    l->d[l->n++] = (decalage){.sat = sat, .bande = bande, .cycles = cycles, .depuis = depuis, .annonce = annonce};
    return true;
}

/* Saut entier de −20 à +20 cycles, jamais nul. */
static double saut_entier(alea *a)
{
    double c = (double)(1 + tirer(a, 20));
    return u01(a) < 0.5 ? -c : c;
}

/* ---- Outils sur une époque -------------------------------------------------------------------- */

static void retirer_signal(ge_sat_obs *so, size_t q)
{
    for (size_t z = q + 1; z < so->n_signals; z++) so->signals[z - 1] = so->signals[z];
    so->n_signals--;
}

static void retirer_satellite(ge_epoch_obs *e, size_t i)
{
    ge_sat_obs_free(&e->sats[i]);
    for (size_t z = i + 1; z < e->n_sats; z++) e->sats[z - 1] = e->sats[z];
    e->n_sats--;
    memset(&e->sats[e->n_sats], 0, sizeof e->sats[0]);
}

static const ge_sat_truth *verite_de(const ge_epoch_truth *v, gc_sat sat)
{
    if (!v) return nullptr;
    for (size_t i = 0; i < v->n_sats; i++)
        if (gc_sat_cmp(v->sats[i].sat, sat) == 0) return &v->sats[i];
    return nullptr;
}

static bool longueur(const ge_sat_obs *so, const ge_obs_signal *x, double *lambda)
{
    return gc_wavelength(so->sat.sys, x->sig.band, so->has_glo_channel, so->glo_channel, lambda) == GC_OK && *lambda > 0.0;
}

/* Ajoute `m` mètres au code et à la phase d'un signal. */
static void retarder(const ge_sat_obs *so, ge_obs_signal *x, double m, bool code, bool phase)
{
    double lambda;
    if (code && x->has_code) x->code += m;
    if (phase && x->has_phase && longueur(so, x, &lambda)) x->phase += m / lambda;
}

/* Écart-type du bruit thermique à ce rapport signal/bruit : 0,3 m (code) et 1 mm (phase) à 45 dB-Hz. */
static double loi_bruit(double cnr) { return pow(10.0, (45.0 - cnr) / 20.0); }

int vp_perturber(const vp_perturbation *p, ge_epoch_obs *obs, const ge_epoch_truth *verite, size_t n, double pas_s, vp_pert_bilan *bilan)
{
    if (!p || !obs) return GC_ERR_NULL;
    vp_pert_bilan local;
    vp_pert_bilan *b = bilan ? bilan : &local;
    *b = (vp_pert_bilan){0};
    if ((int)p->genre < 0 || p->genre >= VP_PERT_N || !isfinite(p->intensite) || !(pas_s > 0.0) || !isfinite(p->azimut_rad)) return GC_ERR_ARG;
    if (p->genre != VP_PERT_J4 && p->intensite == 0.0) return GC_ERR_ARG;
    if ((p->genre == VP_PERT_J1 || p->genre == VP_PERT_J2) && p->intensite < 0.0) return GC_ERR_ARG;
    if (p->genre == VP_PERT_J3 && (p->intensite < 0.0 || p->intensite > 1.0)) return GC_ERR_ARG;
    if (p->genre != VP_PERT_L2 && p->duree == 0) return GC_ERR_ARG;
    if ((p->genre == VP_PERT_L3 || p->genre == VP_PERT_L4 || p->genre == VP_PERT_L5) && !verite) return GC_ERR_NULL;
    if (p->debut >= n) return GC_NONE;
    size_t fin = p->genre == VP_PERT_L2 ? n : (p->duree > n - p->debut ? n : p->debut + p->duree); /* première époque après l'événement */
    alea a = {.s = p->graine ^ UINT64_C(0x5a17c0de) ^ ((uint64_t)p->genre << 56)};
    decalages l = {0};
    int rc = GC_OK;

    /* Choix faits une fois, à la première époque touchée. */
    gc_sat choisis[64];
    size_t n_choisis = 0;
    const ge_epoch_obs *e0 = &obs[p->debut];
    if (p->genre == VP_PERT_L3 || p->genre == VP_PERT_L4) {
        gc_sat hauts[64];
        size_t nh = 0;
        for (size_t i = 0; i < e0->n_sats && nh < 64; i++) {
            const ge_sat_truth *v = verite_de(&verite[p->debut], e0->sats[i].sat);
            if (v && v->el >= VP_PERT_EL_MIN_DEG * PI / 180.0) hauts[nh++] = e0->sats[i].sat;
        }
        size_t veut = p->genre == VP_PERT_L3 ? 1 : 2 + tirer(&a, 3);
        if (nh == 0 || (p->genre == VP_PERT_L4 && nh < 2)) return GC_NONE;
        if (veut > nh) veut = nh;
        for (size_t q = 0; q < veut; q++) {
            size_t z = tirer(&a, nh);
            b->sats[q] = hauts[z];
            b->retards_m[q] = p->genre == VP_PERT_L3 ? p->intensite : p->intensite * (0.4 + 0.6 * u01(&a));
            hauts[z] = hauts[--nh];
        }
        b->n_sats = veut;
    } else if (p->genre == VP_PERT_J3) {
        if (e0->n_sats == 0) return GC_NONE;
        size_t veut = (size_t)ceil(p->intensite * (double)e0->n_sats);
        gc_sat tous[64];
        size_t nt = 0;
        for (size_t i = 0; i < e0->n_sats && nt < 64; i++) tous[nt++] = e0->sats[i].sat;
        if (veut > nt) veut = nt;
        for (size_t q = 0; q < veut; q++) {
            size_t z = tirer(&a, nt);
            choisis[n_choisis++] = tous[z];
            tous[z] = tous[--nt];
        }
        b->n_sats = n_choisis;
    }

    for (size_t k = p->debut; k < n && rc == GC_OK; k++) {
        ge_epoch_obs *e = &obs[k];
        bool dedans = k < fin, touche = false;
        double depuis_s = (double)(k - p->debut + 1) * pas_s;

        /* J4 : les sauts de cette époque sont tirés avant d'être appliqués avec les autres. */
        if (dedans && p->genre == VP_PERT_J4 && e->n_sats > 0) {
            size_t combien = 1 + tirer(&a, 4);
            for (size_t q = 0; q < combien && rc == GC_OK; q++) {
                const ge_sat_obs *so = &e->sats[tirer(&a, e->n_sats)];
                if (so->n_signals == 0) continue;
                const ge_obs_signal *x = &so->signals[tirer(&a, so->n_signals)];
                if (!x->has_phase) continue;
                bool annonce = u01(&a) < 0.5;
                if (!ajouter(&l, so->sat, x->sig.band, saut_entier(&a), k, annonce)) rc = GC_ERR_NOMEM;
                b->sauts++;
                if (annonce) b->sauts_annonces++;
            }
        }

        for (size_t i = 0; i < e->n_sats && rc == GC_OK;) {
            ge_sat_obs *so = &e->sats[i];
            bool retire = false;
            if (dedans && p->genre == VP_PERT_J3) {
                retire = p->intensite >= 1.0;
                for (size_t q = 0; q < n_choisis && !retire; q++) retire = gc_sat_cmp(choisis[q], so->sat) == 0;
            }
            if (retire) {
                for (size_t q = 0; q < so->n_signals && rc == GC_OK; q++) {
                    b->perdus++;
                    if (so->signals[q].has_phase && !trouver(&l, so->sat, so->signals[q].sig.band, fin)) {
                        if (!ajouter(&l, so->sat, so->signals[q].sig.band, saut_entier(&a), fin, true)) rc = GC_ERR_NOMEM;
                        b->sauts++;
                        b->sauts_annonces++;
                    }
                }
                retirer_satellite(e, i);
                touche = true;
                continue;
            }
            const ge_sat_truth *v = verite ? verite_de(&verite[k], so->sat) : nullptr;
            for (size_t q = 0; q < so->n_signals && rc == GC_OK;) {
                ge_obs_signal *x = &so->signals[q];
                bool change = false;
                if (dedans) {
                    switch (p->genre) {
                    case VP_PERT_J1: {
                        double avant = x->has_cnr ? x->cnr : 45.0, apres = avant - p->intensite;
                        if (apres < VP_PERT_CNR_PERDU) {
                            b->perdus++;
                            if (x->has_phase && !trouver(&l, so->sat, x->sig.band, fin)) {
                                if (!ajouter(&l, so->sat, x->sig.band, saut_entier(&a), fin, true)) rc = GC_ERR_NOMEM;
                                b->sauts++;
                                b->sauts_annonces++;
                            }
                            retirer_signal(so, q);
                            touche = true;
                            continue;
                        }
                        double s0 = loi_bruit(avant), s1 = loi_bruit(apres), plus = sqrt(s1 * s1 - s0 * s0);
                        if (x->has_cnr) x->cnr = apres;
                        retarder(so, x, 0.3 * plus * gauss(&a), true, false);
                        retarder(so, x, 0.001 * plus * gauss(&a), false, true);
                        change = true;
                        break;
                    }
                    case VP_PERT_J2:
                        retarder(so, x, p->intensite * gauss(&a), true, false);
                        retarder(so, x, 0.01 * p->intensite * gauss(&a), false, true);
                        change = true;
                        break;
                    case VP_PERT_L1:
                        retarder(so, x, p->intensite / 60.0 * depuis_s, true, false);
                        b->erreur_fin_m = p->intensite / 60.0 * depuis_s;
                        change = x->has_code;
                        break;
                    case VP_PERT_L2:
                        retarder(so, x, p->intensite, true, true);
                        change = true;
                        break;
                    case VP_PERT_L3:
                    case VP_PERT_L4:
                        for (size_t z = 0; z < b->n_sats; z++)
                            if (gc_sat_cmp(b->sats[z], so->sat) == 0) {
                                retarder(so, x, b->retards_m[z], true, true);
                                change = true;
                            }
                        break;
                    case VP_PERT_L5:
                        if (v) {
                            /* Antenne déplacée de d dans la direction `azimut` : la distance au satellite diminue de la
                             * projection de d sur la ligne de visée. */
                            double d = p->intensite / 60.0 * depuis_s;
                            retarder(so, x, -cos(v->el) * cos(v->az - p->azimut_rad) * d, true, true);
                            b->erreur_fin_m = d;
                            change = true;
                        }
                        break;
                    default: break;
                    }
                }
                /* Sauts de cycle qui durent : J4, et reprise après une perte. */
                for (size_t z = 0; z < l.n; z++) {
                    decalage *d = &l.d[z];
                    if (k < d->depuis || d->bande != x->sig.band || !x->has_phase || gc_sat_cmp(d->sat, so->sat) != 0) continue;
                    x->phase += d->cycles;
                    change = true;
                    if (d->annonce) {
                        if (!d->pose) {
                            d->pose = true;
                            d->pose_k = k;
                            x->slip = true;
                        }
                        uint64_t ms = (uint64_t)((double)(k - d->pose_k) * pas_s * 1000.0);
                        if (!x->has_lock || x->lock_ms > ms) x->lock_ms = ms;
                        x->has_lock = true;
                    }
                }
                if (change) {
                    b->mesures++;
                    touche = true;
                }
                q++;
            }
            if (so->n_signals == 0) {
                retirer_satellite(e, i);
                continue;
            }
            i++;
        }
        if (touche) b->epoques++;
    }
    free(l.d);
    if (rc == GC_OK && b->epoques == 0) rc = GC_NONE;
    return rc;
}
