/* Essais de la sortie RTCM (vp_sortie) et du lecteur-contrôleur de flux (vp_flux). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_codec/gc_station.h"
#include "vbs_plus/vp_flux.h"
#include "vbs_plus/vp_sortie.h"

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

#define T0 INT64_C(1447000000)

static ge_epoch a(double s)
{
    double e = floor(s);
    return (ge_epoch){.sec = T0 + (int64_t)e, .frac = s - e};
}

/* Une époque de mesures plausibles : `n_gps` GPS (L1C, L2L) et `n_gal` Galileo (E1C, E5Q), à l'instant `s`
 * (secondes après T0). Les codes et les phases avancent à la vitesse radiale de chaque satellite. */
static void epoque(double s, int n_gps, int n_gal, ge_epoch_obs *e)
{
    *e = (ge_epoch_obs){.t = a(s), .station_id = 7};
    for (int k = 0; k < n_gps + n_gal; k++) {
        bool gal = k >= n_gps;
        gc_sat sat = gc_sat_new(gal ? GC_GALILEO : GC_GPS, (uint8_t)(gal ? k - n_gps + 2 : k + 3));
        ge_sat_obs so = {.sat = sat};
        double vitesse = -600.0 + 150.0 * k;
        double portee = 21.0e6 + 3.1e5 * k + vitesse * s;
        const gc_signal sig[2] = {gc_signal_new(1, 'C'), gal ? gc_signal_new(5, 'Q') : gc_signal_new(2, 'L')};
        for (int q = 0; q < 2; q++) {
            double f = 0.0;
            VERIFIER(gc_frequency(sat.sys, sig[q].band, false, 0, &f) == GC_OK);
            VERIFIER(ge_msm_signal_ok(sat.sys, sig[q]));
            ge_obs_signal g = {.sig = sig[q],
                               .has_code = true,
                               .code = portee + 2.0 * q,
                               .has_phase = true,
                               .phase = (portee - 1.5 * q) * f / GC_C + 10.0 * k + 7.0,
                               .has_doppler = true,
                               .doppler = -vitesse * f / GC_C,
                               .has_cnr = true,
                               .cnr = 44.0 - k};
            VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK);
        }
        VERIFIER(ge_epoch_obs_push(e, &so) == GC_OK);
        ge_sat_obs_free(&so);
    }
}

static vp_reference virtuelle(uint16_t id, double x)
{
    return (vp_reference){.virtuelle = true, .station_id = id, .position = {x, 432100.1234, 4400000.5}};
}

/* Émet une époque et la pousse au lecteur. Rend le verdict. */
static vp_sortie_verdict passer(vp_sortie *s, vp_flux *f, const vp_reference *ref, const ge_epoch_obs *e, bool repartir,
                                vp_sortie_bilan *bilan)
{
    static uint8_t tampon[VP_SORTIE_MAX_OCTETS];
    size_t n = 0;
    vp_sortie_bilan b;
    int rc = vp_sortie_emettre(s, ref, e, repartir, tampon, sizeof tampon, &n, &b);
    VERIFIER(rc == GC_OK);
    if (bilan) *bilan = b;
    if (rc == GC_OK && n > 0 && f) VERIFIER(vp_flux_pousser(f, tampon, n, e ? e->t : a(0.0)) == GC_OK);
    VERIFIER((n > 0) == (b.verdict == VP_SORTIE_EMISE));
    return b.verdict;
}

static void une_epoque_donne_des_messages_coherents(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.25);
    ge_epoch_obs e;
    epoque(0.0, 6, 5, &e);
    vp_sortie_bilan b;
    VERIFIER(passer(s, f, &ref, &e, false, &b) == VP_SORTIE_EMISE);
    VERIFIER(b.station && b.reference_changee && b.n_sat == 11 && b.n_signaux == 22);
    /* 1005, 1006, 1033, 1008, puis un MSM7 par constellation. */
    VERIFIER(b.n_trames == 6);
    vp_flux_epoque lu;
    VERIFIER(vp_flux_prendre(f, &lu));
    VERIFIER(lu.has_position && lu.reference_changee && lu.station_id == 2101);
    for (int z = 0; z < 3; z++) VERIFIER(fabs(lu.position[z] - ref.position[z]) < 1e-4);
    VERIFIER(lu.hauteur_antenne_m == 0.0);
    VERIFIER(strcmp(lu.antenne, "ADVNULLANTENNA  NONE") == 0);
    VERIFIER(lu.obs.n_sats == 11);
    VERIFIER(ge_epoch_diff(lu.obs.t, e.t) == 0.0);
    /* Les mesures reviennent à la résolution du MSM7 ; la phase à un nombre entier de cycles près. */
    for (size_t i = 0; i < e.n_sats; i++) {
        const ge_sat_obs *r = ge_epoch_obs_sat(&lu.obs, e.sats[i].sat);
        VERIFIER(r != nullptr);
        for (size_t q = 0; r && q < e.sats[i].n_signals; q++) {
            const ge_obs_signal *g = &e.sats[i].signals[q], *d = ge_sat_obs_signal(r, g->sig);
            VERIFIER(d && d->has_code && d->has_phase && d->has_doppler && d->has_cnr);
            if (!d) continue;
            VERIFIER(fabs(d->code - g->code) < 4e-4);
            double dp = d->phase - g->phase;
            VERIFIER(fabs(dp - round(dp)) < 1e-3);
            VERIFIER(fabs(d->doppler - g->doppler) < 1e-3);
            VERIFIER(fabs(d->cnr - g->cnr) < 0.07);
        }
    }
    const vp_flux_compteurs *c = vp_flux_cumuls(f);
    VERIFIER(vp_flux_defauts(c) == 0 && c->epoques == 1 && c->references == 1);
    VERIFIER(c->messages_station == 2 && c->messages_antenne == 2 && c->messages_mesures == 2);
    ge_epoch_obs_free(&lu.obs);
    ge_epoch_obs_free(&e);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

static void la_cadence_est_tenue_sans_repetition_ni_retour(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    const struct {
        double t;
        vp_sortie_verdict attendu;
    } suite[] = {{0.0, VP_SORTIE_EMISE},        {1.0, VP_SORTIE_EMISE},  {2.0, VP_SORTIE_EMISE},
                 {2.0, VP_SORTIE_RETOUR},       {1.0, VP_SORTIE_RETOUR}, {3.3, VP_SORTIE_HORS_GRILLE},
                 {3.002, VP_SORTIE_HORS_GRILLE}, {3.0004, VP_SORTIE_EMISE}, {4.0, VP_SORTIE_EMISE},
                 /* Deux époques manquent : 5 et 6. */
                 {7.0, VP_SORTIE_EMISE}};
    for (size_t k = 0; k < sizeof suite / sizeof suite[0]; k++) {
        ge_epoch_obs e;
        epoque(suite[k].t, 5, 4, &e);
        vp_sortie_bilan b;
        VERIFIER(passer(s, f, &ref, &e, false, &b) == suite[k].attendu);
        if (suite[k].t == 7.0) VERIFIER(b.epoques_manquantes == 2);
        ge_epoch_obs_free(&e);
    }
    /* Rien à servir : aucun octet, et le trou se voit à l'époque suivante. */
    VERIFIER(passer(s, f, &ref, nullptr, false, nullptr) == VP_SORTIE_RIEN);
    ge_epoch_obs e;
    epoque(9.0, 5, 4, &e);
    VERIFIER(passer(s, f, &ref, &e, false, nullptr) == VP_SORTIE_EMISE);
    ge_epoch_obs_free(&e);
    const vp_sortie_compteurs *c = vp_sortie_cumuls(s);
    VERIFIER(c->emises == 7 && c->retours == 2 && c->hors_grille == 2 && c->rien == 1);
    VERIFIER(c->trous == 2 && c->epoques_manquantes == 3 && c->plus_long_trou_s == 2.0);
    VERIFIER(c->ecart_grille_max_s > 0.00039 && c->ecart_grille_max_s < 0.00041);
    /* Le lecteur, qui ne voit que les octets, compte les mêmes trous et aucun défaut. */
    const vp_flux_compteurs *l = vp_flux_cumuls(f);
    VERIFIER(l->epoques == 7 && l->trous == 2 && l->epoques_manquantes == 3 && l->plus_long_trou_s == 2.0);
    VERIFIER(vp_flux_defauts(l) == 0);
    double precedent = -1.0;
    vp_flux_epoque lu;
    while (vp_flux_prendre(f, &lu)) {
        double t = ge_epoch_diff(lu.obs.t, a(0.0));
        VERIFIER(t > precedent && t == floor(t));
        precedent = t;
        ge_epoch_obs_free(&lu.obs);
    }
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

static void les_messages_de_station_reviennent_toutes_les_dix_secondes_et_au_changement(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference r1 = virtuelle(2101, 4500000.0), r2 = virtuelle(2101, 4500012.0);
    for (int k = 0; k < 30; k++) {
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        vp_sortie_bilan b;
        VERIFIER(passer(s, f, k < 13 ? &r1 : &r2, &e, false, &b) == VP_SORTIE_EMISE);
        VERIFIER(b.station == (k == 0 || k == 10 || k == 13 || k == 23));
        VERIFIER(b.reference_changee == (k == 0 || k == 13));
        /* À la nouvelle référence, tous les signaux repartent. */
        if (k == 13) VERIFIER(b.n_nouveaux == b.n_signaux && b.n_sauts == 0);
        if (k != 0 && k != 13) VERIFIER(b.n_nouveaux == 0 && b.n_sauts == 0);
        ge_epoch_obs_free(&e);
    }
    const vp_sortie_compteurs *c = vp_sortie_cumuls(s);
    VERIFIER(c->messages_station == 4 && c->changements_reference == 2 && c->station_max_s == 10.0);
    const vp_flux_compteurs *l = vp_flux_cumuls(f);
    VERIFIER(vp_flux_defauts(l) == 0 && l->references == 2 && l->station_max_s == 10.0);
    VERIFIER(l->messages_station == 8 && l->messages_antenne == 8);
    int k = 0;
    vp_flux_epoque lu;
    while (vp_flux_prendre(f, &lu)) {
        VERIFIER(lu.reference_changee == (k == 0 || k == 13));
        VERIFIER(fabs(lu.position[0] - (k < 13 ? r1.position[0] : r2.position[0])) < 1e-4);
        ge_epoch_obs_free(&lu.obs);
        k++;
    }
    VERIFIER(k == 30);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* Le temps de verrouillage lu, pour un signal. */
static double verrou(const vp_flux_epoque *lu, gc_sat sat, gc_signal sig)
{
    const ge_sat_obs *r = ge_epoch_obs_sat(&lu->obs, sat);
    const ge_obs_signal *d = r ? ge_sat_obs_signal(r, sig) : nullptr;
    VERIFIER(d && d->has_lock);
    return d ? (double)d->lock_ms : -1.0;
}

static void un_saut_declare_remet_le_verrouillage_a_zero_et_le_rover_le_voit(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    gc_sat g5 = gc_sat_new(GC_GPS, 5), g6 = gc_sat_new(GC_GPS, 6);
    gc_signal l1 = gc_signal_new(1, 'C'), l2 = gc_signal_new(2, 'L');
    double avant5 = -1.0, avant6 = -1.0, t_avant = 0.0;
    for (int k = 0; k < 40; k++) {
        /* Une époque manque (k = 20) : le temps de verrouillage doit couvrir le trou. */
        if (k == 20) continue;
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        /* G05 L1 : saut déclaré à 8, puis à 9 (deux de suite), puis à 30. Les mesures d'entrée n'ont pas de
         * temps de verrouillage : seul le drapeau le dit. */
        bool saut = k == 8 || k == 9 || k == 30;
        for (size_t i = 0; i < e.n_sats; i++)
            for (size_t q = 0; q < e.sats[i].n_signals; q++) {
                ge_obs_signal *g = &e.sats[i].signals[q];
                if (gc_sat_cmp(e.sats[i].sat, g5) == 0 && gc_signal_eq(g->sig, l1)) g->slip = saut;
                /* G06 L2 : la base annonce elle-même un verrouillage qui retombe à 15, sans drapeau. */
                if (gc_sat_cmp(e.sats[i].sat, g6) == 0 && gc_signal_eq(g->sig, l2)) {
                    g->has_lock = true;
                    g->lock_ms = (uint64_t)(k < 15 ? 5000 + 1000 * k : 1000 * (k - 15));
                }
            }
        vp_sortie_bilan b;
        /* À 25, le service demande au rover de repartir : tout repart. */
        VERIFIER(passer(s, f, &ref, &e, k == 25, &b) == VP_SORTIE_EMISE);
        size_t attendus = (saut ? 1u : 0u) + (k == 15 ? 1u : 0u);
        /* Le nouveau départ change le numéro de station : c'est une nouvelle référence, tout y est nouveau. */
        if (k == 25) VERIFIER(b.reference_changee && b.station && b.n_nouveaux == b.n_signaux && b.station_id == 2101 + VP_SORTIE_ID_ALTERNE);
        if (k > 0 && k != 25) VERIFIER(b.n_sauts == attendus && !b.reference_changee);
        vp_flux_epoque lu;
        VERIFIER(vp_flux_prendre(f, &lu));
        VERIFIER(lu.reference_changee == (k == 0 || k == 25) && lu.station_id == (k < 25 ? 2101 : 2101 + VP_SORTIE_ID_ALTERNE));
        double v5 = verrou(&lu, g5, l1), v6 = verrou(&lu, g6, l2), dt = (k - t_avant) * 1e3;
        if (k > 0) {
            /* La règle du rover (ge_ppp) : saut si le temps recule, ou s'il est plus court que l'intervalle. */
            bool vu5 = v5 < avant5 || v5 < 0.9 * dt, vu6 = v6 < avant6 || v6 < 0.9 * dt;
            VERIFIER(vu5 == (saut || k == 25));
            VERIFIER(vu6 == (k == 15 || k == 25));
            /* Un signal sans histoire n'est jamais vu comme rompu. */
            double v = verrou(&lu, gc_sat_new(GC_GALILEO, 3), l1);
            VERIFIER((v < 0.9 * dt) == (k == 25));
        }
        avant5 = v5;
        avant6 = v6;
        t_avant = k;
        ge_epoch_obs_free(&lu.obs);
        ge_epoch_obs_free(&e);
    }
    VERIFIER(vp_flux_defauts(vp_flux_cumuls(f)) == 0);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* Sans changement de numéro (réglage `id_alterne` à 0), le nouveau départ ne se dit que par les temps de
 * verrouillage ; un second nouveau départ revient au premier numéro. */
static void le_nouveau_depart_change_le_numero_de_station_ou_seulement_les_verrouillages(void)
{
    for (int mode = 0; mode < 2; mode++) {
        vp_sortie *s = nullptr;
        vp_flux *f = nullptr;
        vp_reglages_sortie r;
        vp_reglages_sortie_defaut(&r);
        VERIFIER(r.id_alterne == VP_SORTIE_ID_ALTERNE);
        if (mode == 1) r.id_alterne = 0;
        VERIFIER(vp_sortie_creer(&r, &s) == GC_OK);
        VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
        vp_reference ref = virtuelle(2101, 4500000.0);
        for (int k = 0; k < 20; k++) {
            ge_epoch_obs e;
            epoque(k, 5, 4, &e);
            vp_sortie_bilan b;
            VERIFIER(passer(s, f, &ref, &e, k == 5 || k == 12, &b) == VP_SORTIE_EMISE);
            uint16_t attendu = mode == 0 && k >= 5 && k < 12 ? 2101 + VP_SORTIE_ID_ALTERNE : 2101;
            VERIFIER(b.station_id == attendu);
            if (mode == 0) VERIFIER(b.reference_changee == (k == 0 || k == 5 || k == 12));
            if (mode == 1) VERIFIER(b.reference_changee == (k == 0) && b.n_sauts == (k == 5 || k == 12 ? b.n_signaux : 0));
            vp_flux_epoque lu;
            VERIFIER(vp_flux_prendre(f, &lu));
            VERIFIER(lu.station_id == attendu);
            /* Dans les deux cas, chaque phase annonce un verrouillage plus court que l'intervalle. */
            for (size_t i = 0; i < lu.obs.n_sats; i++)
                for (size_t q = 0; q < lu.obs.sats[i].n_signals; q++)
                    VERIFIER(((double)lu.obs.sats[i].signals[q].lock_ms < 900.0) == (k == 0 || k == 5 || k == 12));
            ge_epoch_obs_free(&lu.obs);
            ge_epoch_obs_free(&e);
        }
        VERIFIER(vp_flux_defauts(vp_flux_cumuls(f)) == 0);
        VERIFIER(vp_flux_cumuls(f)->references == (mode == 0 ? 3u : 1u));
        vp_flux_liberer(f);
        vp_sortie_liberer(s);
    }
}

static void une_base_reelle_annonce_son_antenne_et_la_reference_qui_change_remet_tout_a_zero(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference v = virtuelle(2101, 4500000.0);
    vp_reference base = {.virtuelle = false, .station_id = 17, .position = {4512345.678, 430000.0, 4401000.0}, .hauteur_antenne_m = 1.234};
    snprintf(base.antenne, sizeof base.antenne, "TRM57971.00     NONE");
    snprintf(base.recepteur, sizeof base.recepteur, "RECEPTEUR D'ESSAI");
    for (int k = 0; k < 12; k++) {
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        /* Les mesures d'entrée annoncent un long verrouillage : à la nouvelle référence, le flux ne le redit pas. */
        for (size_t i = 0; i < e.n_sats; i++)
            for (size_t q = 0; q < e.sats[i].n_signals; q++) {
                e.sats[i].signals[q].has_lock = true;
                e.sats[i].signals[q].lock_ms = 600000 + 1000 * (uint64_t)k;
            }
        vp_sortie_bilan b;
        VERIFIER(passer(s, f, k < 6 ? &v : &base, &e, false, &b) == VP_SORTIE_EMISE);
        vp_flux_epoque lu;
        VERIFIER(vp_flux_prendre(f, &lu));
        VERIFIER(lu.station_id == (k < 6 ? 2101 : 17));
        VERIFIER(lu.reference_changee == (k == 0 || k == 6));
        if (k >= 6) {
            VERIFIER(strcmp(lu.antenne, "TRM57971.00     NONE") == 0);
            VERIFIER(fabs(lu.hauteur_antenne_m - 1.234) < 1e-4);
            VERIFIER(fabs(lu.position[0] - base.position[0]) < 1e-4);
        }
        for (size_t i = 0; i < lu.obs.n_sats; i++)
            for (size_t q = 0; q < lu.obs.sats[i].n_signals; q++) {
                double attendu = k < 6 ? 1000.0 * k : 1000.0 * (k - 6);
                VERIFIER((double)lu.obs.sats[i].signals[q].lock_ms <= attendu);
                VERIFIER((double)lu.obs.sats[i].signals[q].lock_ms >= 0.95 * attendu);
            }
        ge_epoch_obs_free(&lu.obs);
        ge_epoch_obs_free(&e);
    }
    const vp_flux_compteurs *l = vp_flux_cumuls(f);
    VERIFIER(vp_flux_defauts(l) == 0 && l->references == 2);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

static void un_satellite_que_le_msm_ne_porte_pas_ne_laisse_pas_l_epoque_ouverte(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    for (int k = 0; k < 3; k++) {
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        /* Un satellite NavIC (pas de MSM7 pour lui ici) et un signal sans code ni phase. */
        ge_sat_obs so = {.sat = gc_sat_new(GC_NAVIC, 4)};
        ge_obs_signal g = {.sig = gc_signal_new(5, 'A'), .has_code = true, .code = 3.6e7, .has_phase = true, .phase = 1.4e8};
        VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK);
        VERIFIER(ge_epoch_obs_push(&e, &so) == GC_OK);
        ge_sat_obs_free(&so);
        e.sats[0].signals[1].has_code = false;
        e.sats[0].signals[1].has_phase = false;
        vp_sortie_bilan b;
        VERIFIER(passer(s, f, &ref, &e, false, &b) == VP_SORTIE_EMISE);
        VERIFIER(b.n_non_emis == 2 && b.n_sat == 9 && b.n_signaux == 17);
        vp_flux_epoque lu;
        /* L'époque est rendue tout de suite : son dernier message la ferme. */
        VERIFIER(vp_flux_prendre(f, &lu));
        VERIFIER(lu.obs.n_sats == 9);
        ge_epoch_obs_free(&lu.obs);
        ge_epoch_obs_free(&e);
    }
    VERIFIER(vp_flux_defauts(vp_flux_cumuls(f)) == 0);
    /* Une époque faite seulement de ce que le MSM7 ne porte pas : rien n'est émis. */
    ge_epoch_obs e = {.t = a(3.0)};
    ge_sat_obs so = {.sat = gc_sat_new(GC_NAVIC, 4)};
    ge_obs_signal g = {.sig = gc_signal_new(5, 'A'), .has_code = true, .code = 3.6e7};
    VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK);
    VERIFIER(ge_epoch_obs_push(&e, &so) == GC_OK);
    ge_sat_obs_free(&so);
    VERIFIER(passer(s, f, &ref, &e, false, nullptr) == VP_SORTIE_VIDE);
    ge_epoch_obs_free(&e);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* La demande de nouveau départ faite à une époque qui n'est pas émise est due à la suivante, une seule fois. */
static void un_nouveau_depart_demande_a_une_epoque_non_emise_n_est_pas_perdu(void)
{
    for (int cas = 0; cas < 4; cas++) {
        vp_sortie *s = nullptr;
        vp_reglages_sortie r;
        vp_reglages_sortie_defaut(&r);
        if (cas == 1) r.id_alterne = 0;
        VERIFIER(vp_sortie_creer(&r, &s) == GC_OK);
        uint16_t id = cas == 2 ? 3500 : 2101; /* 3500 + 1000 ne tient pas dans un numéro de station */
        vp_reference ref = virtuelle(id, 4500000.0);
        ge_epoch_obs e;
        vp_sortie_bilan b;
        for (int k = 0; k < 3; k++) {
            epoque(k, 5, 4, &e);
            VERIFIER(passer(s, nullptr, &ref, &e, false, nullptr) == VP_SORTIE_EMISE);
            ge_epoch_obs_free(&e);
        }
        if (cas == 0) {
            VERIFIER(passer(s, nullptr, &ref, nullptr, true, nullptr) == VP_SORTIE_RIEN);
        } else {
            /* Hors grille ; au dernier cas, la demande est répétée. */
            for (int q = 0; q < (cas == 3 ? 2 : 1); q++) {
                epoque(2.3 + 0.2 * q, 5, 4, &e);
                VERIFIER(passer(s, nullptr, &ref, &e, true, nullptr) == VP_SORTIE_HORS_GRILLE);
                ge_epoch_obs_free(&e);
            }
        }
        bool change = cas == 0 || cas == 3;
        for (int k = 3; k < 5; k++) {
            epoque(k, 5, 4, &e);
            VERIFIER(passer(s, nullptr, &ref, &e, false, &b) == VP_SORTIE_EMISE);
            VERIFIER(b.station_id == (change ? id + VP_SORTIE_ID_ALTERNE : id));
            VERIFIER(b.reference_changee == (change && k == 3));
            VERIFIER(b.n_sauts == (!change && k == 3 ? b.n_signaux : 0));
            ge_epoch_obs_free(&e);
        }
        vp_sortie_liberer(s);
    }
}

/* Un saut reçu à une époque hors grille, ou sur une mesure sans phase, se voit à la prochaine phase émise. */
static void un_saut_recu_sans_etre_emis_se_voit_a_la_phase_suivante(void)
{
    for (int cas = 0; cas < 2; cas++) {
        vp_sortie *s = nullptr;
        vp_flux *f = nullptr;
        VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
        VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
        vp_reference ref = virtuelle(2101, 4500000.0);
        ge_epoch_obs e;
        for (int k = 0; k < 8; k++) {
            epoque(k, 5, 4, &e);
            gc_sat sat = e.sats[2].sat;
            gc_signal sig = e.sats[2].signals[0].sig;
            if (cas == 1 && k == 4) {
                e.sats[2].signals[0].has_phase = false;
                e.sats[2].signals[0].slip = true;
            }
            vp_sortie_bilan b;
            VERIFIER(passer(s, f, &ref, &e, false, &b) == VP_SORTIE_EMISE);
            VERIFIER(b.n_sauts == (k == 5 ? 1 : 0));
            ge_epoch_obs_free(&e);
            vp_flux_epoque lu;
            VERIFIER(vp_flux_prendre(f, &lu));
            const ge_sat_obs *so = ge_epoch_obs_sat(&lu.obs, sat);
            const ge_obs_signal *g = so ? ge_sat_obs_signal(so, sig) : nullptr;
            VERIFIER(g && g->has_lock);
            if (g && k >= 5) VERIFIER(g->lock_ms <= 1000u * (unsigned)(k - 5));
            ge_epoch_obs_free(&lu.obs);
            if (cas == 0 && k == 4) {
                epoque(4.3, 5, 4, &e);
                e.sats[2].signals[0].slip = true;
                VERIFIER(passer(s, f, &ref, &e, false, nullptr) == VP_SORTIE_HORS_GRILLE);
                ge_epoch_obs_free(&e);
            }
        }
        VERIFIER(vp_sortie_cumuls(s)->sauts == 1);
        vp_flux_liberer(f);
        vp_sortie_liberer(s);
    }
}

/* Ajoute à l'époque un satellite GLONASS à deux fréquences (L1 et L2, C/A), avec le canal `k`. */
static void ajouter_glonass(ge_epoch_obs *e, double s, uint8_t prn, int8_t k)
{
    ge_sat_obs so = {.sat = gc_sat_new(GC_GLONASS, prn), .has_glo_channel = true, .glo_channel = k};
    double portee = 20.0e6 + 2.0e5 * prn + 300.0 * s;
    for (uint8_t bande = 1; bande <= 2; bande++) {
        double f = 0.0;
        VERIFIER(gc_frequency(GC_GLONASS, bande, true, k, &f) == GC_OK);
        ge_obs_signal g = {.sig = gc_signal_new(bande, 'C'), .has_code = true, .code = portee, .has_phase = true, .phase = portee * f / GC_C};
        VERIFIER(ge_sat_obs_push(&so, &g) == GC_OK);
    }
    VERIFIER(ge_epoch_obs_push(e, &so) == GC_OK);
    ge_sat_obs_free(&so);
}

/* GLONASS ne date que dans le jour : au-delà de 12 heures de l'heure donnée, le jour se lit dans le flux. */
static void un_flux_glonass_passe_minuit_loin_de_l_heure_donnee(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    vp_reglages_sortie r;
    vp_reglages_sortie_defaut(&r);
    r.cadence_s = 60.0;
    VERIFIER(vp_sortie_creer(&r, &s) == GC_OK);
    VERIFIER(vp_flux_creer(60.0, &f) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    double minuit = (double)(86400 - T0 % 86400);
    ge_epoch midi = a(minuit - 43200.0);
    static uint8_t tampon[VP_SORTIE_MAX_OCTETS];
    /* De 23 h 50 à 0 h 10. */
    for (int k = -10; k <= 10; k++) {
        ge_epoch_obs e;
        double t = minuit + 60.0 * k;
        epoque(t, 5, 0, &e);
        for (uint8_t q = 0; q < 5; q++) ajouter_glonass(&e, t, (uint8_t)(q + 1), (int8_t)(q - 2));
        size_t n = 0;
        vp_sortie_bilan b;
        VERIFIER(vp_sortie_emettre(s, &ref, &e, false, tampon, sizeof tampon, &n, &b) == GC_OK && b.verdict == VP_SORTIE_EMISE);
        VERIFIER(vp_flux_pousser(f, tampon, n, midi) == GC_OK);
        vp_flux_epoque lu;
        bool rendue = vp_flux_prendre(f, &lu);
        VERIFIER(rendue && lu.obs.n_sats == 10 && ge_epoch_diff(lu.obs.t, e.t) == 0.0);
        if (rendue) ge_epoch_obs_free(&lu.obs);
        ge_epoch_obs_free(&e);
    }
    VERIFIER(vp_flux_cumuls(f)->epoques == 21 && vp_flux_defauts(vp_flux_cumuls(f)) == 0);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* Début de la trame de rang `rang` dans une suite de trames, et sa taille. */
static size_t trame_de_rang(const uint8_t *p, size_t rang, size_t *taille)
{
    size_t i = 0;
    for (;; rang--) {
        *taille = ((((size_t)p[i + 1] & 3u) << 8) | p[i + 2]) + 6;
        if (rang == 0) return i;
        i += *taille;
    }
}

static void les_annonces_d_antenne_sont_comparees_une_fois_le_groupe_complet(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    vp_reference ra = {.station_id = 17, .position = {4512345.678, 430000.0, 4401000.0}}, rb = ra;
    snprintf(ra.antenne, sizeof ra.antenne, "TRM57971.00     NONE");
    snprintf(rb.antenne, sizeof rb.antenne, "AS-ANT2BCAL     NONE");
    uint8_t ta[512], tb[512];
    size_t na = 0, nb = 0, taille = 0;
    VERIFIER(vp_sortie_trames_station(&ra, true, false, true, ta, sizeof ta, &na) == GC_OK);
    VERIFIER(vp_sortie_trames_station(&rb, true, false, true, tb, sizeof tb, &nb) == GC_OK);
    for (int k = 0; k < 4; k++) {
        /* À 1 s, la base change d'antenne (1033 puis 1008) ; à 2 s, un 1033 revient seul à l'ancien nom. */
        if (k == 1) VERIFIER(vp_flux_pousser(f, tb, nb, a(0.0)) == GC_OK);
        if (k == 2) {
            size_t i = trame_de_rang(ta, 2, &taille);
            VERIFIER(vp_flux_pousser(f, ta + i, taille, a(0.0)) == GC_OK);
        }
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        VERIFIER(passer(s, f, &ra, &e, false, nullptr) == VP_SORTIE_EMISE);
        ge_epoch_obs_free(&e);
        vp_flux_epoque lu;
        VERIFIER(vp_flux_prendre(f, &lu));
        VERIFIER(strcmp(lu.antenne, k == 1 ? rb.antenne : ra.antenne) == 0);
        ge_epoch_obs_free(&lu.obs);
        VERIFIER(vp_flux_cumuls(f)->antennes_incoherentes == (k >= 2 ? 1u : 0u));
    }
    vp_flux_liberer(f);
    /* Une base qui n'envoie que le 1008 : son antenne est rendue aussi. */
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    (void)trame_de_rang(ta, 0, &taille);
    VERIFIER(vp_flux_pousser(f, ta, taille, a(0.0)) == GC_OK);
    size_t i = trame_de_rang(ta, 3, &taille);
    VERIFIER(vp_flux_pousser(f, ta + i, taille, a(0.0)) == GC_OK);
    ge_epoch_obs e;
    epoque(4.0, 5, 4, &e);
    VERIFIER(passer(s, f, &ra, &e, false, nullptr) == VP_SORTIE_EMISE);
    ge_epoch_obs_free(&e);
    vp_flux_epoque lu;
    VERIFIER(vp_flux_prendre(f, &lu));
    VERIFIER(strcmp(lu.antenne, ra.antenne) == 0);
    ge_epoch_obs_free(&lu.obs);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* Trop d'époques d'un coup : les plus anciennes sont perdues, mais comptées, et le changement de référence que
 * l'une d'elles annonçait passe à la première qui reste. */
static void les_epoques_perdues_se_comptent_et_ne_cachent_pas_la_reference(void)
{
    vp_sortie *s = nullptr;
    vp_flux *f = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    size_t cap = 300u * 1024u + VP_SORTIE_MAX_OCTETS, w = 0;
    uint8_t *tout = malloc(cap);
    VERIFIER(tout != nullptr);
    for (int k = 0; tout && k < 300; k++) {
        vp_reference ref = virtuelle(2101, k < 20 ? 4500000.0 : 4500010.0);
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        size_t n = 0;
        vp_sortie_bilan b;
        VERIFIER(cap - w >= VP_SORTIE_MAX_OCTETS && vp_sortie_emettre(s, &ref, &e, false, tout + w, cap - w, &n, &b) == GC_OK);
        w += n;
        ge_epoch_obs_free(&e);
    }
    if (tout) VERIFIER(vp_flux_pousser(f, tout, w, a(0.0)) == GC_OK);
    vp_flux_epoque lu;
    size_t rendues = 0;
    while (vp_flux_prendre(f, &lu)) {
        VERIFIER(ge_epoch_diff(lu.obs.t, a(44.0 + (double)rendues)) == 0.0);
        VERIFIER(lu.reference_changee == (rendues == 0));
        rendues++;
        ge_epoch_obs_free(&lu.obs);
    }
    VERIFIER(rendues == 256 && vp_flux_cumuls(f)->epoques == 300);
    VERIFIER(vp_flux_cumuls(f)->epoques_perdues == 44);
    VERIFIER(vp_flux_defauts(vp_flux_cumuls(f)) == 0);
    free(tout);
    vp_flux_liberer(f);
    vp_sortie_liberer(s);
}

/* Une trame à partir d'une charge. */
static size_t trame(const uint8_t *charge, size_t len, uint8_t *out, size_t cap)
{
    size_t n = 0;
    gc_frame_error fe;
    VERIFIER(gc_try_encode_frame(charge, len, out, cap, &n, &fe) == GC_OK);
    return n;
}

static void le_controleur_voit_un_flux_incoherent(void)
{
    static uint8_t bon[3][VP_SORTIE_MAX_OCTETS];
    size_t n_bon[3];
    vp_sortie *s = nullptr;
    VERIFIER(vp_sortie_creer(nullptr, &s) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    for (int k = 0; k < 3; k++) {
        ge_epoch_obs e;
        epoque(k, 5, 4, &e);
        vp_sortie_bilan b;
        VERIFIER(vp_sortie_emettre(s, &ref, &e, false, bon[k], sizeof bon[k], &n_bon[k], &b) == GC_OK);
        ge_epoch_obs_free(&e);
    }
    vp_sortie_liberer(s);
    /* Taille des messages de station de la première époque. */
    uint8_t st[512];
    size_t n_st = 0;
    VERIFIER(vp_sortie_trames_station(&ref, true, false, true, st, sizeof st, &n_st) == GC_OK);
    VERIFIER(n_st < n_bon[0] && memcmp(st, bon[0], n_st) == 0);

    vp_flux *f = nullptr;
    /* 1. Des mesures sans station. */
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    VERIFIER(vp_flux_pousser(f, bon[0] + n_st, n_bon[0] - n_st, a(0.0)) == GC_OK);
    VERIFIER(vp_flux_cumuls(f)->mesures_sans_station == 2 && vp_flux_cumuls(f)->epoques == 1);
    vp_flux_liberer(f);
    /* 2. La même époque deux fois, puis un octet abîmé. */
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    VERIFIER(vp_flux_pousser(f, bon[0], n_bon[0], a(0.0)) == GC_OK);
    VERIFIER(vp_flux_pousser(f, bon[0], n_bon[0], a(0.0)) == GC_OK);
    VERIFIER(vp_flux_cumuls(f)->retours == 1 && vp_flux_cumuls(f)->epoques == 1);
    bon[1][n_bon[1] - 10] ^= 0x40;
    VERIFIER(vp_flux_pousser(f, bon[1], n_bon[1], a(0.0)) == GC_OK);
    bon[1][n_bon[1] - 10] ^= 0x40;
    VERIFIER(vp_flux_cumuls(f)->crc_faux == 1);
    /* L'époque 1 a perdu son dernier message : elle reste ouverte jusqu'à l'époque 2. */
    VERIFIER(vp_flux_pousser(f, bon[2], n_bon[2], a(0.0)) == GC_OK);
    VERIFIER(vp_flux_cumuls(f)->epoques_ouvertes == 1 && vp_flux_cumuls(f)->epoques == 3);
    vp_flux_liberer(f);
    /* 3. Un 1006 qui ne dit pas la même position que le 1005, et un autre numéro de station. */
    VERIFIER(vp_flux_creer(1.0, &f) == GC_OK);
    gc_station_position p = {.msg_type = 1005, .station_id = 2101, .gps = true, .x = 4500000.0, .y = 432100.0, .z = 4400000.0};
    uint8_t charge[64], t[80];
    size_t len = 0;
    VERIFIER(gc_encode_1005(&p, charge, sizeof charge, &len) == GC_OK);
    VERIFIER(vp_flux_pousser(f, t, trame(charge, len, t, sizeof t), a(0.0)) == GC_OK);
    p.msg_type = 1006;
    p.has_antenna_height = true;
    p.x += 0.5;
    VERIFIER(gc_encode_1005(&p, charge, sizeof charge, &len) == GC_OK);
    VERIFIER(vp_flux_pousser(f, t, trame(charge, len, t, sizeof t), a(0.0)) == GC_OK);
    VERIFIER(vp_flux_cumuls(f)->positions_incoherentes == 1);
    p.station_id = 9;
    p.msg_type = 1005;
    VERIFIER(gc_encode_1005(&p, charge, sizeof charge, &len) == GC_OK);
    VERIFIER(vp_flux_pousser(f, t, trame(charge, len, t, sizeof t), a(0.0)) == GC_OK);
    VERIFIER(vp_flux_pousser(f, bon[0] + n_st, n_bon[0] - n_st, a(0.0)) == GC_OK);
    VERIFIER(vp_flux_cumuls(f)->numeros_meles == 2);
    VERIFIER(vp_flux_defauts(vp_flux_cumuls(f)) == 3);
    vp_flux_liberer(f);
}

static void les_reglages_et_les_tampons_impossibles_sont_refuses(void)
{
    vp_sortie *s = nullptr;
    vp_reglages_sortie r;
    vp_reglages_sortie_defaut(&r);
    r.cadence_s = 0.0003;
    VERIFIER(vp_sortie_creer(&r, &s) == GC_ERR_DOMAIN && s == nullptr);
    r.cadence_s = 0.2;
    VERIFIER(vp_sortie_creer(&r, &s) == GC_OK);
    vp_reference ref = virtuelle(2101, 4500000.0);
    ge_epoch_obs e;
    epoque(0.2, 5, 4, &e);
    uint8_t petit[100];
    size_t n = 0;
    vp_sortie_bilan b;
    VERIFIER(vp_sortie_emettre(s, &ref, &e, false, petit, sizeof petit, &n, &b) == GC_ERR_BUF);
    VERIFIER(n == VP_SORTIE_MAX_OCTETS && vp_sortie_cumuls(s)->emises == 0);
    static uint8_t tampon[VP_SORTIE_MAX_OCTETS];
    /* À 5 Hz, 0,2 s est sur la grille ; 0,3 s ne l'est pas. */
    VERIFIER(vp_sortie_emettre(s, &ref, &e, false, tampon, sizeof tampon, &n, &b) == GC_OK && b.verdict == VP_SORTIE_EMISE);
    ge_epoch_obs_free(&e);
    epoque(0.3, 5, 4, &e);
    VERIFIER(vp_sortie_emettre(s, &ref, &e, false, tampon, sizeof tampon, &n, &b) == GC_OK && b.verdict == VP_SORTIE_HORS_GRILLE);
    ge_epoch_obs_free(&e);
    /* Position impossible : rien n'est émis. */
    ref.position[0] = NAN;
    epoque(0.4, 5, 4, &e);
    VERIFIER(vp_sortie_emettre(s, &ref, &e, false, tampon, sizeof tampon, &n, &b) == GC_ERR_DOMAIN && n == 0);
    ge_epoch_obs_free(&e);
    VERIFIER(vp_sortie_emettre(nullptr, &ref, nullptr, false, tampon, sizeof tampon, &n, &b) == GC_ERR_NULL);
    vp_sortie_liberer(s);
    vp_flux *f = nullptr;
    VERIFIER(vp_flux_creer(0.0, &f) == GC_ERR_DOMAIN && f == nullptr);
    VERIFIER(vp_flux_pousser(nullptr, petit, 1, a(0.0)) == GC_ERR_NULL);
}

int main(void)
{
    ESSAI(une_epoque_donne_des_messages_coherents);
    ESSAI(la_cadence_est_tenue_sans_repetition_ni_retour);
    ESSAI(les_messages_de_station_reviennent_toutes_les_dix_secondes_et_au_changement);
    ESSAI(un_saut_declare_remet_le_verrouillage_a_zero_et_le_rover_le_voit);
    ESSAI(le_nouveau_depart_change_le_numero_de_station_ou_seulement_les_verrouillages);
    ESSAI(une_base_reelle_annonce_son_antenne_et_la_reference_qui_change_remet_tout_a_zero);
    ESSAI(un_satellite_que_le_msm_ne_porte_pas_ne_laisse_pas_l_epoque_ouverte);
    ESSAI(un_nouveau_depart_demande_a_une_epoque_non_emise_n_est_pas_perdu);
    ESSAI(un_saut_recu_sans_etre_emis_se_voit_a_la_phase_suivante);
    ESSAI(un_flux_glonass_passe_minuit_loin_de_l_heure_donnee);
    ESSAI(les_annonces_d_antenne_sont_comparees_une_fois_le_groupe_complet);
    ESSAI(les_epoques_perdues_se_comptent_et_ne_cachent_pas_la_reference);
    ESSAI(le_controleur_voit_un_flux_incoherent);
    ESSAI(les_reglages_et_les_tampons_impossibles_sont_refuses);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
