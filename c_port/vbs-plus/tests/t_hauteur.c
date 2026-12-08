/* Essais de la veille de hauteur par le mode commun du réseau (vp_hauteur), sur un réseau fabriqué :
 * sept bases (une au centre, six autour), douze liaisons, douze satellites par liaison. La part non
 * dispersive de chaque satellite est posée à la main : horloge de la liaison, différence de hauteur des
 * deux bases fois le sinus de l'élévation, bruit borné et répétable. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_hauteur.h"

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

#define N_BASES 7
#define N_LIENS 12
#define N_SATS 12
#define PI 3.14159265358979323846

static const size_t LIENS[N_LIENS][2] = {{0, 1}, {0, 2}, {0, 3}, {0, 4}, {0, 5}, {0, 6}, {1, 2}, {2, 3}, {3, 4}, {4, 5}, {5, 6}, {6, 1}};
static const double ELEVATIONS[N_SATS] = {17.0, 22.0, 28.0, 35.0, 41.0, 48.0, 55.0, 62.0, 68.0, 74.0, 80.0, 86.0};

/* Bruit répétable, entre −1 et 1. */
static double bruit(uint64_t a, uint64_t b, uint64_t c)
{
    uint64_t x = a * 0x9E3779B97F4A7C15ull ^ (b + 0x632BE59BD9B4E019ull) * 0xD6E8FEB86659FD93ull ^ c * 0xA24BAED4963EE407ull;
    x ^= x >> 32;
    x *= 0xD6E8FEB86659FD93ull;
    x ^= x >> 29;
    return (double)(x % 2000001u) / 1.0e6 - 1.0;
}

typedef struct {
    ge_net_link liens[N_LIENS];
    ge_net_core core;
    ge_sat_correction sats[N_LIENS][N_SATS];
    ge_link_epoch le[N_LIENS];
    ge_net_epoch ep;
} reseau;

static void reseau_creer(reseau *r)
{
    memset(r, 0, sizeof *r);
    for (size_t q = 0; q < N_LIENS; q++) {
        r->liens[q].a = LIENS[q][0];
        r->liens[q].b = LIENS[q][1];
        r->liens[q].len_m = 30e3;
        r->le[q] = (ge_link_epoch){.link = q, .n_sats = N_SATS, .n_wl = N_SATS, .n_nl = N_SATS, .sats = r->sats[q], .n_corr = N_SATS};
    }
    r->core.links = r->liens;
    r->core.n_links = N_LIENS;
    r->ep.links = r->le;
    r->ep.n_links = N_LIENS;
}

/* Remplit l'époque `k` : hauteurs `h` des bases (m), écart troposphérique `zwd` par base (m au zénith),
 * bruit d'amplitude `sigma` (m). Une élévation qui dérive lentement, une horloge quelconque par liaison. */
static void epoque(reseau *r, size_t k, const double *h, const double *zwd, double sigma)
{
    for (size_t q = 0; q < N_LIENS; q++) {
        size_t a = LIENS[q][0], b = LIENS[q][1];
        double horloge = 2866.0 + 7.0 * (double)q + 0.3 * sin(0.01 * (double)k);
        for (size_t i = 0; i < N_SATS; i++) {
            double el = ELEVATIONS[i] + 0.002 * (double)k * (i % 2 ? 1.0 : -1.0);
            double se = sin(el * PI / 180.0);
            r->sats[q][i] = (ge_sat_correction){.sat = gc_sat_new(i % 2 ? GC_GALILEO : GC_GPS, (uint8_t)(1 + i)),
                                                .el_deg = el,
                                                .nondisp_m = horloge + (i % 2 ? 254.6 : 0.0) + (h[b] - h[a]) * se +
                                                             (zwd ? (zwd[b] - zwd[a]) / se : 0.0) + sigma * bruit(k, q, i)};
        }
    }
}

static const double ZERO[N_BASES] = {0};

static void une_hauteur_qui_change_se_lit_sur_sa_base_et_sur_elle_seule(void)
{
    reseau r;
    reseau_creer(&r);
    for (int libre = 0; libre < 2; libre++) {
        vp_reglages_hauteur rg;
        vp_reglages_hauteur_defaut(&rg);
        rg.tropo_libre = libre == 1;
        rg.lissage_s = 0.0; /* la valeur de l'époque */
        rg.memoire_s = 0.0; /* référence figée */
        vp_hauteur *v = nullptr;
        VERIFIER(vp_hauteur_creer(&rg, N_BASES, nullptr, &v) == GC_OK);
        double h[N_BASES] = {0}, zwd[N_BASES] = {0.012, -0.004, 0.02, 0.0, -0.015, 0.007, 0.003};
        for (size_t k = 0; k < 600; k++) {
            /* La base 3 monte de 10 cm d'un coup à 400 s. Sans bruit : la lecture est exacte. */
            h[3] = k >= 400 ? 0.10 : 0.0;
            epoque(&r, k, h, zwd, 0.0);
            VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, (double)k) == GC_OK);
            for (size_t b = 0; b < N_BASES; b++) {
                vp_hauteur_base e;
                VERIFIER(vp_hauteur_etat(v, b, &e));
                /* Les cinq premières minutes posent la référence de chaque liaison : rien n'est lu avant. */
                if (k < 300) VERIFIER(!e.lue && !e.etablie);
                if (k > 310) {
                    VERIFIER(e.lue && e.etablie && e.liaisons == (b == 0 ? 6u : 3u));
                    /* Écart troposphérique libre : la hauteur est lue exactement, quel que soit cet écart.
                     * Tenu pour constant : il ne compte que pour un niveau, que la référence retire. */
                    VERIFIER(fabs(e.ecart_m - (b == 3 && k >= 400 ? 0.10 : 0.0)) < (libre ? 1e-6 : 5e-3));
                }
            }
        }
        vp_hauteur_liberer(v);
    }
}

static void une_derive_lente_ecarte_la_base_avant_sept_centimetres(void)
{
    reseau r;
    reseau_creer(&r);
    vp_reglages_hauteur rg;
    vp_reglages_hauteur_defaut(&rg);
    rg.tropo_libre = false;
    vp_hauteur *v = nullptr;
    VERIFIER(vp_hauteur_creer(&rg, N_BASES, nullptr, &v) == GC_OK);
    double h[N_BASES] = {0}, ecartee_a = -1.0, pire_autre = 0.0;
    for (size_t k = 0; k < 3000; k++) {
        /* La base centrale monte de 6 mm par minute à partir de 900 s ; bruit de 2 cm par satellite. */
        h[0] = k > 900 ? 0.006 / 60.0 * (double)(k - 900) : 0.0;
        epoque(&r, k, h, nullptr, 0.02);
        VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, (double)k) == GC_OK);
        if (vp_hauteur_vient_d_ecarter(v, 0)) ecartee_a = h[0];
        for (size_t b = 1; b < N_BASES; b++) {
            vp_hauteur_base e;
            VERIFIER(vp_hauteur_etat(v, b, &e) && !e.ecartee && !vp_hauteur_ecartee(v, b));
            if (e.etablie) pire_autre = fmax(pire_autre, fabs(e.ecart_m));
        }
        VERIFIER(vp_hauteur_ecartee(v, 0) == (ecartee_a >= 0.0));
    }
    /* Écartée entre le seuil (4,5 cm) et 7 cm de déplacement vrai ; les autres bases restent sous 2 cm. */
    VERIFIER(ecartee_a > 0.045 && ecartee_a < 0.07);
    VERIFIER(pire_autre < 0.02);
    vp_hauteur_liberer(v);
}

static void ce_qui_est_commun_a_toutes_les_bases_ne_compte_pas(void)
{
    reseau r;
    reseau_creer(&r);
    vp_reglages_hauteur rg;
    vp_reglages_hauteur_defaut(&rg);
    rg.tropo_libre = false;
    vp_hauteur *v = nullptr;
    VERIFIER(vp_hauteur_creer(&rg, N_BASES, nullptr, &v) == GC_OK);
    for (size_t k = 0; k < 2400; k++) {
        /* Toute la région change de la même façon (20 cm de hauteur apparente et 5 cm de troposphère en une
         * demi-heure) : aucune liaison ne le voit, aucune base n'est suspecte. */
        double h[N_BASES], zwd[N_BASES];
        for (size_t b = 0; b < N_BASES; b++) {
            h[b] = 0.20 * (double)k / 1800.0;
            zwd[b] = 0.05 * (double)k / 1800.0;
        }
        epoque(&r, k, h, zwd, 0.02);
        VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, (double)k) == GC_OK);
        for (size_t b = 0; b < N_BASES; b++) {
            vp_hauteur_base e;
            VERIFIER(vp_hauteur_etat(v, b, &e) && !e.ecartee);
            if (e.etablie) VERIFIER(fabs(e.ecart_m) < 0.02);
        }
    }
    vp_hauteur_liberer(v);
}

static void sans_assez_de_satellites_ou_de_liaisons_rien_n_est_lu(void)
{
    reseau r;
    reseau_creer(&r);
    vp_hauteur *v = nullptr;
    vp_reglages_hauteur rg;
    vp_reglages_hauteur_defaut(&rg);
    rg.reference_s = 0.0; /* la première lecture d'une liaison est sa référence */
    VERIFIER(vp_hauteur_creer(&rg, N_BASES, nullptr, &v) == GC_OK);
    epoque(&r, 0, ZERO, nullptr, 0.0);
    /* Sept satellites par liaison : sous le minimum (huit). */
    for (size_t q = 0; q < N_LIENS; q++) r.le[q].n_corr = 7;
    VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, 0.0) == GC_OK);
    vp_hauteur_base e;
    for (size_t b = 0; b < N_BASES; b++) VERIFIER(vp_hauteur_etat(v, b, &e) && !e.lue);
    /* Une seule liaison lue : deux bases, pas de réseau à qui se comparer. */
    r.le[0].n_corr = N_SATS;
    VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, 1.0) == GC_OK);
    for (size_t b = 0; b < N_BASES; b++) VERIFIER(vp_hauteur_etat(v, b, &e) && !e.lue);
    /* Une part non dispersive non finie, une élévation sous le masque : le satellite ne compte pas. */
    for (size_t q = 0; q < N_LIENS; q++) r.le[q].n_corr = N_SATS;
    r.sats[3][5].nondisp_m = NAN;
    r.sats[3][6].el_deg = 5.0;
    VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, 2.0) == GC_OK);
    for (size_t b = 0; b < N_BASES; b++) VERIFIER(vp_hauteur_etat(v, b, &e) && e.lue && isfinite(e.brut_m) && fabs(e.brut_m) < 1e-6);
    /* Une liaison qui désigne une base qui n'existe pas est ignorée. */
    r.liens[4].b = 99;
    VERIFIER(vp_hauteur_epoque(v, &r.core, &r.ep, 3.0) == GC_OK);
    vp_hauteur_liberer(v);
    VERIFIER(vp_hauteur_creer(nullptr, 0, nullptr, &v) == GC_ERR_ARG && v == nullptr);
    VERIFIER(vp_hauteur_creer(nullptr, N_BASES, nullptr, nullptr) == GC_ERR_NULL);
    VERIFIER(vp_hauteur_epoque(nullptr, &r.core, &r.ep, 0.0) == GC_ERR_NULL);
    VERIFIER(!vp_hauteur_etat(nullptr, 0, &e) && !vp_hauteur_ecartee(nullptr, 0));
}

int main(void)
{
    ESSAI(une_hauteur_qui_change_se_lit_sur_sa_base_et_sur_elle_seule);
    ESSAI(une_derive_lente_ecarte_la_base_avant_sept_centimetres);
    ESSAI(ce_qui_est_commun_a_toutes_les_bases_ne_compte_pas);
    ESSAI(sans_assez_de_satellites_ou_de_liaisons_rien_n_est_lu);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
