/* Essais propres au C du banc VBS+ (pas d'oracle Rust : ce code n'existe pas en Rust). */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vp_mesures.h"
#include "vp_reseau.h"
#include "vp_scene.h"
#include "vbs_plus/vp_champ.h"
#include "vp_voies.h"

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

static bool proche(double a, double b, double tol) { return fabs(a - b) <= tol; }

static void les_tranches_suivent_la_mission(void)
{
    VERIFIER(vp_tranche(0.0) == 0 && vp_tranche(4.99) == 0);
    VERIFIER(vp_tranche(5.0) == 1 && vp_tranche(9.9) == 1);
    VERIFIER(vp_tranche(12.0) == 2 && vp_tranche(17.0) == 3);
    VERIFIER(vp_tranche(20.0) == 4 && vp_tranche(29.9) == 4);
    VERIFIER(vp_tranche(35.0) == 5 && vp_tranche(45.0) == 6);
    VERIFIER(vp_tranche(50.0) == 7 && vp_tranche(74.9) == 7 && vp_tranche(75.0) == 8 && vp_tranche(99.0) == 8);
    VERIFIER(vp_tranche(100.0) == 9 && vp_tranche(500.0) == 9);
    VERIFIER(vp_tranche(-1.0) == 0 && vp_tranche(NAN) == 0);
    VERIFIER(strcmp(vp_tranche_nom(7), "50–75 km") == 0 && strcmp(vp_tranche_nom(9), "> 100 km") == 0 && vp_tranche_nom(10) == nullptr);
}

static void une_fausse_fixation_est_a_plus_de_5_cm_en_plan_ou_10_en_hauteur(void)
{
    vp_mesure m = {0};
    const double s[3] = {0.01, 0.01, 0.02};
    vp_noter_solution(&m, true, (double[3]){0.03, 0.03, 0.0}, s);   /* 4,2 cm en plan : juste */
    vp_noter_solution(&m, true, (double[3]){0.04, 0.04, 0.0}, s);   /* 5,7 cm en plan : fausse */
    vp_noter_solution(&m, true, (double[3]){0.0, 0.0, -0.09}, s);   /* 9 cm en hauteur : juste */
    vp_noter_solution(&m, true, (double[3]){0.0, 0.0, 0.11}, s);    /* 11 cm en hauteur : fausse */
    vp_noter_solution(&m, false, (double[3]){1.0, 1.0, 1.0}, s);    /* flottante : jamais fausse */
    vp_noter_solution(&m, true, (double[3]){NAN, 0.0, 0.0}, s);     /* illisible : fausse */
    VERIFIER(m.epoques == 6 && m.solutions == 6 && m.fixees == 5);
    VERIFIER(m.fausses == 3);
    /* Hors 3 sigma : tout sauf la troisième (9 cm > 3 × 2 cm aussi) : comptons à la main.
     * 1 : 3 cm = 3 σ (dedans) ; 2 : 4 cm > 3 cm ; 3 : 9 cm > 6 cm ; 4 : 11 > 6 ; 6 : NaN. */
    VERIFIER(m.hors_sigma == 4);
}

static void rms_et_centiles_sur_les_epoques_fixees(void)
{
    vp_mesure m = {0};
    const double s[3] = {1.0, 1.0, 1.0};
    /* 100 époques fixées : erreur en plan de 0,5 à 99,5 mm, hauteur du double. */
    for (int k = 0; k < 100; k++) {
        double h = (k + 0.5) * 1e-3;
        vp_noter_solution(&m, true, (double[3]){h, 0.0, 2.0 * h}, s);
    }
    for (int k = 0; k < 100; k++) vp_noter_sans_solution(&m);
    vp_resume r;
    vp_resumer(&m, &r);
    VERIFIER(proche(r.taux_fix, 0.5, 1e-12));
    /* RMS de (k + 0,5) mm, k = 0…99 : sqrt(Σ(k+0,5)²/100) = 57,7343 mm. */
    VERIFIER(proche(r.rms_h_m, 0.0577343, 1e-6));
    VERIFIER(proche(r.rms_v_m, 2.0 * 0.0577343, 2e-6));
    /* 95e centile : la 95e valeur (94,5 mm) est dans la case 94, borne haute 95 mm. */
    VERIFIER(r.has_erreurs && proche(r.p95_h_m, 0.095, 1e-12));
    VERIFIER(proche(r.p95_v_m, 0.190, 1e-12));
    double p;
    VERIFIER(vp_centile(m.hist_h, VP_HIST_MM, 1e-3, 0.5, &p) == GC_OK && proche(p, 0.050, 1e-12));
    vp_mesure vide = {0};
    VERIFIER(vp_centile(vide.hist_h, VP_HIST_MM, 1e-3, 0.5, &p) == GC_NONE);
}

static void la_premiere_fixation_compte_les_departs_sans_fixation(void)
{
    vp_mesure m = {0};
    vp_noter_depart(&m, true, 10.0);
    vp_noter_depart(&m, true, 20.0);
    vp_noter_depart(&m, true, 30.0);
    vp_resume r;
    vp_resumer(&m, &r);
    VERIFIER(r.has_ttff && proche(r.ttff_median_s, 20.0, 1e-12));
    /* Trois départs sans fixation de plus : la médiane des six n'est plus une fixation. */
    for (int k = 0; k < 3; k++) vp_noter_depart(&m, false, 0.0);
    vp_resumer(&m, &r);
    VERIFIER(m.departs == 6 && m.departs_sans_fix == 3);
    VERIFIER(r.has_ttff && proche(r.ttff_median_s, 30.0, 1e-12));
    vp_noter_depart(&m, false, 0.0);
    vp_resumer(&m, &r);
    VERIFIER(!r.has_ttff);
}

static void les_coupures_se_comptent_une_fois(void)
{
    vp_mesure m = {0};
    vp_noter_sans_correction(&m, true);
    vp_noter_sans_correction(&m, false);
    vp_noter_sans_correction(&m, false);
    vp_noter_sans_solution(&m);
    vp_noter_sans_correction(&m, true);
    VERIFIER(m.epoques == 5 && m.sans_correction == 4 && m.trous == 2);
}

static void les_compteurs_se_relisent_et_s_additionnent(void)
{
    vp_table *a = calloc(1, sizeof *a), *b = calloc(1, sizeof *b);
    VERIFIER(a && b);
    if (!a || !b) {
        free(a);
        free(b);
        return;
    }
    vp_mesure *m = &a->m[VP_SC_DERIVE][VP_VOIE_VRS][4];
    const double s[3] = {0.01, 0.01, 0.01};
    vp_noter_solution(m, true, (double[3]){0.012, 0.0, 0.02}, s);
    vp_noter_solution(m, true, (double[3]){0.2, 0.0, 2.0}, s);
    vp_noter_sans_correction(m, true);
    vp_noter_depart(m, true, 42.0);
    vp_noter_depart(m, false, 0.0);
    m->bascules = 3;
    FILE *f = tmpfile();
    VERIFIER(f != nullptr);
    if (f) {
        VERIFIER(vp_table_ecrire(a, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) == GC_OK);
        rewind(f);
        VERIFIER(vp_table_lire(b, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) == GC_OK);
        VERIFIER(memcmp(a, b, sizeof *a) == 0);
        /* Relu une seconde fois : tout double. */
        rewind(f);
        VERIFIER(vp_table_lire(b, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) == GC_OK);
        const vp_mesure *d = &b->m[VP_SC_DERIVE][VP_VOIE_VRS][4];
        VERIFIER(d->epoques == 6 && d->fixees == 4 && d->fausses == 2 && d->bascules == 6 && d->departs == 4);
        VERIFIER(d->hist_h[12] == 2 && d->hist_h[200] == 2 && d->hist_v[VP_HIST_MM] == 2 && d->hist_ttff[42] == 2);
        fclose(f);
    }
    /* Un fichier d'un autre format est refusé. */
    f = tmpfile();
    if (f) {
        fputs("autre-chose/1\ncalme base 0 1\n", f);
        rewind(f);
        VERIFIER(vp_table_lire(b, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) == GC_ERR_DOMAIN);
        fclose(f);
    }
    f = tmpfile();
    if (f) {
        fputs("vbs-plus-banc/1\ninconnu base 0 1 0 0 0 0 0 0 0 0 0 0 0 h 0 v 0 t 0\n", f);
        rewind(f);
        VERIFIER(vp_table_lire(b, VP_SCENARIOS, VP_N_SCENARIOS, VP_VOIES, VP_N_VOIES, f) == GC_ERR_DOMAIN);
        fclose(f);
    }
    free(a);
    free(b);
}

static void un_deplacement_vers_le_satellite_raccourcit_la_distance(void)
{
    ge_sat_truth zenith = {.az = 0.0, .el = acos(0.0)};
    VERIFIER(proche(vp_ecart_deplacement(&zenith, (double[3]){0.0, 0.0, 0.10}), -0.10, 1e-12));
    VERIFIER(proche(vp_ecart_deplacement(&zenith, (double[3]){0.10, 0.10, 0.0}), 0.0, 1e-12));
    /* Satellite à l'est, à 30° : un pas d'un mètre vers l'est raccourcit de cos 30°. */
    ge_sat_truth est = {.az = acos(0.0), .el = acos(0.0) / 3.0};
    VERIFIER(proche(vp_ecart_deplacement(&est, (double[3]){1.0, 0.0, 0.0}), -cos(acos(0.0) / 3.0), 1e-12));
    VERIFIER(proche(vp_ecart_deplacement(&est, (double[3]){0.0, 1.0, 0.0}), 0.0, 1e-12));
}

static void le_multitrajet_est_borne_et_reproductible(void)
{
    gc_sat g5 = gc_sat_new(GC_GPS, 5);
    double c1, p1, c2, p2, cmax = 0.0, pmax = 0.0;
    for (int t = 0; t < 2000; t++) {
        vp_multitrajet(0, g5, 1, (double)t, 0.2, &c1, &p1);
        vp_multitrajet(0, g5, 1, (double)t, 0.2, &c2, &p2);
        VERIFIER(c1 == c2 && p1 == p2);
        if (fabs(c1) > cmax) cmax = fabs(c1);
        if (fabs(p1) > pmax) pmax = fabs(p1);
    }
    double poids = cos(0.2) * cos(0.2);
    VERIFIER(cmax <= 0.8 * poids + 1e-12 && cmax > 0.7 * poids);
    VERIFIER(pmax <= 0.012 * poids + 1e-12 && pmax > 0.010 * poids);
    /* Nul au zénith ; différent d'un récepteur et d'une bande à l'autre. */
    vp_multitrajet(0, g5, 1, 100.0, acos(0.0), &c1, &p1);
    VERIFIER(fabs(c1) < 1e-12 && fabs(p1) < 1e-12);
    vp_multitrajet(0, g5, 1, 100.0, 0.2, &c1, &p1);
    vp_multitrajet(1, g5, 1, 100.0, 0.2, &c2, &p2);
    VERIFIER(c1 != c2);
    vp_multitrajet(0, g5, 2, 100.0, 0.2, &c2, &p2);
    VERIFIER(c1 != c2);
}

/* Somme de contrôle des mesures d'un récepteur (code et phase). */
static double somme(const ge_receiver_run *r, size_t k0, size_t k1)
{
    double s = 0.0;
    for (size_t k = k0; k < k1 && k < r->n; k++)
        for (size_t i = 0; i < r->obs[k].n_sats; i++)
            for (size_t q = 0; q < r->obs[k].sats[i].n_signals; q++)
                s += r->obs[k].sats[i].signals[q].code + r->obs[k].sats[i].signals[q].phase;
    return s;
}

static void la_scene_est_reproductible_et_le_scenario_ne_touche_que_sa_cible(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 7, .chauffe_s = 20.0, .duree_s = 40.0,
                           .distances_km = {2.5, 12.5}, .n_rovers = 2};
    vp_scene *a = malloc(sizeof *a), *b = malloc(sizeof *b), *c = malloc(sizeof *c);
    VERIFIER(a && b && c);
    if (!a || !b || !c) {
        free(a);
        free(b);
        free(c);
        return;
    }
    int ra = vp_scene_creer(&r, a), rb = vp_scene_creer(&r, b);
    r.scenario = VP_SC_COUPURE;
    r.chauffe_s = 0.0;
    r.duree_s = 950.0;
    int rc = vp_scene_creer(&r, c);
    VERIFIER(ra == GC_OK && rb == GC_OK && rc == GC_OK);
    if (ra == GC_OK && rb == GC_OK) {
        VERIFIER(a->n == 60 && a->chauffe == 20 && a->run.n_receivers == VP_N_BASES + 2);
        for (size_t q = 0; q < a->run.n_receivers; q++)
            VERIFIER(somme(&a->run.receivers[q], 0, a->n) == somme(&b->run.receivers[q], 0, b->n));
        /* Distance du premier rover à la base centrale : 2,5 km ; aux autres : plus. */
        double d0 = ge_simnet_distance_km(&a->recepteurs[VP_N_BASES].marker, &a->recepteurs[0].marker);
        VERIFIER(proche(d0, 2.5, 0.01));
        for (size_t q = 1; q < VP_N_BASES; q++)
            VERIFIER(ge_simnet_distance_km(&a->recepteurs[VP_N_BASES].marker, &a->recepteurs[q].marker) > d0);
        VERIFIER(vp_scene_base(a, 0, 0) != nullptr && vp_scene_base(a, VP_N_BASES, 0) == nullptr &&
                 vp_scene_base(a, 0, a->n) == nullptr);
    }
    if (rc == GC_OK) {
        /* Coupure : la base centrale seule se tait, de 900 à 929 s. */
        VERIFIER(vp_scene_base(c, 0, 899) != nullptr && vp_scene_base(c, 0, 900) == nullptr &&
                 vp_scene_base(c, 0, 929) == nullptr && vp_scene_base(c, 0, 930) != nullptr);
        VERIFIER(vp_scene_base(c, 1, 910) != nullptr);
    }
    /* Réglages refusés : rover plus loin que le centre d'un triangle, aucun rover. */
    vp_reglages_scene m = r;
    m.distances_km[0] = 18.0;
    vp_scene *d = malloc(sizeof *d);
    if (d) {
        VERIFIER(vp_scene_creer(&m, d) == GC_ERR_ARG);
        m.n_rovers = 0;
        VERIFIER(vp_scene_creer(&m, d) == GC_ERR_ARG);
        free(d);
    }
    if (ra == GC_OK) vp_scene_liberer(a);
    if (rb == GC_OK) vp_scene_liberer(b);
    if (rc == GC_OK) vp_scene_liberer(c);
    free(a);
    free(b);
    free(c);
}

static void le_saut_de_base_deplace_les_mesures_de_la_seule_base_visee(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 0.0, .duree_s = 1210.0,
                           .distances_km = {5.0}, .n_rovers = 1};
    vp_scene *a = malloc(sizeof *a), *b = malloc(sizeof *b);
    VERIFIER(a && b);
    if (!a || !b) {
        free(a);
        free(b);
        return;
    }
    int ra = vp_scene_creer(&r, a);
    r.scenario = VP_SC_BASE_SAUTE;
    int rb = vp_scene_creer(&r, b);
    VERIFIER(ra == GC_OK && rb == GC_OK);
    if (ra == GC_OK && rb == GC_OK) {
        /* Avant 1200 s : rien ne change ; les autres récepteurs : jamais. */
        VERIFIER(somme(&a->run.receivers[0], 0, 1200) == somme(&b->run.receivers[0], 0, 1200));
        for (size_t q = 1; q < a->run.n_receivers; q++)
            VERIFIER(somme(&a->run.receivers[q], 0, a->n) == somme(&b->run.receivers[q], 0, b->n));
        /* À 1205 s, chaque code a bougé de −(visée · saut), 17,5 cm au plus. */
        const ge_epoch_obs *ea = &a->run.receivers[0].obs[1205], *eb = &b->run.receivers[0].obs[1205];
        const ge_epoch_truth *t = &a->run.receivers[0].truth[1205];
        VERIFIER(ea->n_sats == eb->n_sats && ea->n_sats >= 8);
        size_t vus = 0;
        for (size_t i = 0; i < ea->n_sats && i < eb->n_sats; i++)
            for (size_t j = 0; j < t->n_sats; j++) {
                if (t->sats[j].sat.sys != ea->sats[i].sat.sys || t->sats[j].sat.prn != ea->sats[i].sat.prn) continue;
                double attendu = vp_ecart_deplacement(&t->sats[j], (double[3]){0.10, 0.08, 0.12});
                double d = eb->sats[i].signals[0].code - ea->sats[i].signals[0].code;
                VERIFIER(proche(d, attendu, 1e-6) && fabs(d) < 0.176);
                double f;
                if (gc_frequency(ea->sats[i].sat.sys, ea->sats[i].signals[0].sig.band, false, 0, &f) == GC_OK) {
                    double dp = eb->sats[i].signals[0].phase - ea->sats[i].signals[0].phase;
                    VERIFIER(proche(dp, attendu * f / GC_C, 1e-4));
                }
                vus++;
            }
        VERIFIER(vus >= 8);
    }
    if (ra == GC_OK) vp_scene_liberer(a);
    if (rb == GC_OK) vp_scene_liberer(b);
    free(a);
    free(b);
}

static void un_passage_court_fixe_sans_fausse_fixation_a_courte_distance(void)
{
    /* Réseau de 30 km, rover à 2,5 km, atmosphère calme : après 5 minutes de réseau, les trois
     * voies donnent une position au rover, la base seule fixe, et rien n'est faux. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 300.0, .duree_s = 600.0,
                           .distances_km = {2.5}, .n_rovers = 1};
    vp_scene *s = malloc(sizeof *s);
    vp_table *t = calloc(1, sizeof *t);
    VERIFIER(s && t);
    if (!s || !t) {
        free(s);
        free(t);
        return;
    }
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(vp_jouer(s, t, nullptr) == GC_OK);
        for (size_t v = 0; v < VP_N_VOIES; v++) {
            const vp_mesure *m = &t->m[VP_SC_CALME][v][0];
            VERIFIER(m->epoques == 600 && m->departs == 1);
            VERIFIER(m->sans_correction == 0 && m->solutions >= 590);
            VERIFIER(m->fausses == 0);
        }
        const vp_mesure *base = &t->m[VP_SC_CALME][VP_VOIE_BASE][0];
        VERIFIER(base->fixees > 500 && base->departs_sans_fix == 0 && base->bascules == 0);
        vp_resume res;
        vp_resumer(base, &res);
        VERIFIER(res.has_erreurs && res.rms_h_m < 0.02 && res.rms_v_m < 0.04);
        /* Rien dans les autres tranches ni les autres scénarios. */
        VERIFIER(t->m[VP_SC_CALME][VP_VOIE_BASE][1].epoques == 0 && t->m[VP_SC_AGITEE][VP_VOIE_BASE][0].epoques == 0);
        vp_scene_liberer(s);
    }
    free(s);
    free(t);
}

static void un_saut_en_hauteur_seule_a_la_meme_longueur_sur_un_seul_axe(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 0.0, .duree_s = 1210.0,
                           .distances_km = {5.0}, .n_rovers = 1};
    vp_scene *a = malloc(sizeof *a), *b = malloc(sizeof *b);
    VERIFIER(a && b);
    if (!a || !b) {
        free(a);
        free(b);
        return;
    }
    int ra = vp_scene_creer(&r, a);
    r.scenario = VP_SC_BASE_SAUTE;
    r.direction = 3;
    int rb = vp_scene_creer(&r, b);
    VERIFIER(ra == GC_OK && rb == GC_OK);
    if (ra == GC_OK && rb == GC_OK) {
        const ge_epoch_obs *ea = &a->run.receivers[0].obs[1205], *eb = &b->run.receivers[0].obs[1205];
        const ge_epoch_truth *t = &a->run.receivers[0].truth[1205];
        /* 17,55 cm (la longueur du saut du scénario), vers le haut seulement : chaque code
         * raccourcit de 17,55 cm × sin(élévation). */
        double longueur = sqrt(0.10 * 0.10 + 0.08 * 0.08 + 0.12 * 0.12);
        size_t vus = 0;
        for (size_t i = 0; i < ea->n_sats && i < eb->n_sats; i++)
            for (size_t j = 0; j < t->n_sats; j++) {
                if (t->sats[j].sat.sys != ea->sats[i].sat.sys || t->sats[j].sat.prn != ea->sats[i].sat.prn) continue;
                double d = eb->sats[i].signals[0].code - ea->sats[i].signals[0].code;
                VERIFIER(proche(d, -longueur * sin(t->sats[j].el), 1e-6) && d < 0.0);
                vus++;
            }
        VERIFIER(vus >= 8);
    }
    if (ra == GC_OK) vp_scene_liberer(a);
    if (rb == GC_OK) vp_scene_liberer(b);
    free(a);
    free(b);
}

/* Vrai si une ligne du journal contient `motif`. */
static bool journal_contient(FILE *f, const char *motif)
{
    char ligne[1024];
    rewind(f);
    while (fgets(ligne, sizeof ligne, f))
        if (strstr(ligne, motif)) return true;
    return false;
}

static void la_station_temoin_ne_derange_personne_et_retire_sa_zone_quand_elle_se_trompe(void)
{
    /* Réseau de 30 km, un rover à 2,5 km ; puis le même avec une station témoin à 15 km. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 300.0, .duree_s = 600.0,
                           .distances_km = {2.5, 15.0}, .n_rovers = 1};
    vp_scene *s = malloc(sizeof *s);
    vp_table *sans = calloc(1, sizeof *sans), *avec = calloc(1, sizeof *avec), *forcee = calloc(1, sizeof *forcee);
    FILE *journal = tmpfile();
    VERIFIER(s && sans && avec && forcee && journal);
    if (s && sans && avec && forcee && journal) {
        int rc = vp_scene_creer(&r, s);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            VERIFIER(vp_jouer(s, sans, nullptr) == GC_OK);
            vp_scene_liberer(s);
        }
        r.n_rovers = 2;
        r.temoin = true;
        rc = vp_scene_creer(&r, s);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            /* La station témoin est une base : à 15 km du centre, hors de la ligne des rovers,
             * avec sa troisième fréquence (le rover ne l'a pas). */
            const ge_net_receiver *rov = &s->recepteurs[VP_N_BASES], *tem = &s->recepteurs[VP_N_BASES + 1];
            VERIFIER(proche(ge_simnet_distance_km(&tem->marker, &s->recepteurs[0].marker), 15.0, 0.1));
            VERIFIER(ge_simnet_distance_km(&tem->marker, &rov->marker) > 12.0);
            bool bande5_rover = false, bande5_temoin = false;
            const ge_epoch_obs *er = &s->run.receivers[VP_N_BASES].obs[300], *et = &s->run.receivers[VP_N_BASES + 1].obs[300];
            for (size_t i = 0; i < er->n_sats; i++)
                for (size_t q = 0; q < er->sats[i].n_signals; q++)
                    if (er->sats[i].signals[q].sig.band == 5) bande5_rover = true;
            for (size_t i = 0; i < et->n_sats; i++)
                for (size_t q = 0; q < et->sats[i].n_signals; q++)
                    if (et->sats[i].signals[q].sig.band == 5) bande5_temoin = true;
            VERIFIER(!bande5_rover && bande5_temoin);

            /* Garde aux réglages du module porté, temps calme : la zone n'est pas retirée, et le
             * rover a exactement les mêmes résultats que sans station témoin, dans les quatre voies. */
            vp_options_jeu o = {.journal = journal, VP_OPTIONS_LIVREES};
            VERIFIER(vp_jouer_avec(s, avec, &o) == GC_OK);
            VERIFIER(memcmp(sans, avec, sizeof *sans) == 0);
            VERIFIER(journal_contient(journal, "station témoin : ") && !journal_contient(journal, "zone retirée"));
            VERIFIER(journal_contient(journal, "0 retraits de la zone ; 0 époques-rover"));

            /* Seuils à zéro : toute époque fixée de la station témoin compte pour fausse. La zone
             * est retirée ; le rover VBS+ repasse en proximité, les autres voies ne changent pas. */
            gv_reglages_temoin rt;
            gv_reglages_temoin_default(&rt);
            rt.seuil_plan_m = 0.0;
            rt.seuil_haut_m = 0.0;
            FILE *j2 = tmpfile();
            VERIFIER(j2 != nullptr);
            if (j2) {
                vp_options_jeu o2 = {.journal = j2, .temoin = &rt, VP_OPTIONS_LIVREES};
                VERIFIER(vp_jouer_avec(s, forcee, &o2) == GC_OK);
                VERIFIER(journal_contient(j2, "station témoin : zone retirée : 3 époques fixées fausses sur les 10 dernières"));
                VERIFIER(!journal_contient(j2, "0 époques-rover repassées"));
                for (size_t v = 0; v < VP_VOIE_PLUS; v++)
                    VERIFIER(memcmp(&sans->m[VP_SC_CALME][v][0], &forcee->m[VP_SC_CALME][v][0], sizeof(vp_mesure)) == 0);
                /* Le rover est à 2,5 km d'une base : il passe en proximité (cette base, vue de sa
                 * position), sans repartir. */
                VERIFIER(forcee->m[VP_SC_CALME][VP_VOIE_PLUS][0].bascules == sans->m[VP_SC_CALME][VP_VOIE_PLUS][0].bascules);
                VERIFIER(journal_contient(j2, "servies en proximité") && !journal_contient(j2, " 0 époques-rover servies en proximité"));
                VERIFIER(forcee->m[VP_SC_CALME][VP_VOIE_PLUS][0].fausses == 0);

                /* Garde éteinte : la station témoin calcule, rien n'est retiré. */
                vp_table *eteinte = calloc(1, sizeof *eteinte);
                VERIFIER(eteinte != nullptr);
                if (eteinte) {
                    vp_options_jeu o3 = {.temoin = &rt, .temoin_sans_garde = true, VP_OPTIONS_LIVREES};
                    VERIFIER(vp_jouer_avec(s, eteinte, &o3) == GC_OK);
                    VERIFIER(memcmp(sans, eteinte, sizeof *sans) == 0);
                    free(eteinte);
                }
                fclose(j2);
            }
            vp_scene_liberer(s);
        }
        /* Une station témoin seule, ou sur un réseau réel : refusé. */
        r.n_rovers = 1;
        VERIFIER(vp_scene_creer(&r, s) == GC_ERR_ARG);
    }
    if (journal) fclose(journal);
    free(s);
    free(sans);
    free(avec);
    free(forcee);
}

static void la_garde_de_courbure_ne_prend_pas_un_signal_faux_pour_de_la_courbure(void)
{
    /* Un signal de la base centrale glisse jusqu'à 8 cm à partir de 800 s. Vu du réseau, ce
     * satellite a l'air d'un champ courbe ; la garde de courbure renvoyait alors le rover sur la
     * base la plus proche, la base fautive (87 époques dans ce passage, et 11 fausses fixations de
     * plus sur le banc). La veille met le signal en quarantaine : la garde ne le compte plus. */
    vp_reglages_scene r = {.scenario = VP_SC_SIGNAL_FAUX, .maille_km = 30.0, .graine = 3, .chauffe_s = 900.0, .duree_s = 2900.0,
                           .distances_km = {12.5}, .n_rovers = 1};
    vp_scene *s = malloc(sizeof *s);
    vp_table *t = calloc(1, sizeof *t);
    FILE *journal = tmpfile();
    VERIFIER(s && t && journal);
    if (s && t && journal) {
        int rc = vp_scene_creer(&r, s);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            vp_options_jeu o = {.journal = journal, VP_OPTIONS_LIVREES};
            VERIFIER(vp_jouer_avec(s, t, &o) == GC_OK);
            VERIFIER(journal_contient(journal, "bande 1 : quarantaine (biais lent"));
            VERIFIER(journal_contient(journal, "mode dégradé (courbure) : 0\n"));
            vp_scene_liberer(s);
        }
    }
    if (journal) fclose(journal);
    free(s);
    free(t);
}

static void la_garde_de_courbure_ne_se_declenche_pas_sur_une_geometrie_qui_amplifie_le_bruit(void)
{
    /* Sept bases mal réparties autour du rover (deux presque confondues au sud, une seule au
     * nord : la géométrie du centre dense des stations officielles M³G, Observatoire royal de
     * Belgique, CC BY 4.0). La surface du second degré y amplifie le bruit des bases 28 fois :
     * par temps calme, la garde voyait une courbure qui n'existe pas (7 époques dégradées dans ce
     * passage, 5 points d'époques fixées perdus sur une heure). Elle passe à la surface à
     * courbure égale, dont le gain reste sous 1. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .graine = 1, .chauffe_s = 600.0, .duree_s = 600.0, .n_rovers = 1, .reel = true,
                           .bases_km = {{1.39, 2.00}, {16.45, -6.23}, {12.87, -14.01}, {-3.51, -21.35}, {-4.97, -21.46},
                                        {-15.86, -15.46}, {0.44, 22.68}}};
    vp_scene *s = malloc(sizeof *s);
    vp_table *t = calloc(1, sizeof *t);
    FILE *journal = tmpfile();
    VERIFIER(s && t && journal);
    if (s && t && journal) {
        int rc = vp_scene_creer(&r, s);
        VERIFIER(rc == GC_OK);
        if (rc == GC_OK) {
            vp_options_jeu o = {.journal = journal, VP_OPTIONS_LIVREES};
            VERIFIER(vp_jouer_avec(s, t, &o) == GC_OK);
            VERIFIER(journal_contient(journal, "mode dégradé (courbure) : 0\n"));
            /* Le gain de bruit de la mesure est écrit au journal : mesuré, et sous la limite. */
            char ligne[1024];
            double gain = -1.0;
            rewind(journal);
            while (fgets(ligne, sizeof ligne, journal)) {
                const char *ou = strstr(ligne, "gain de bruit de la mesure par rover (géométrie) :");
                if (ou) gain = strtod(strchr(ou, ':') + 1, nullptr);
            }
            VERIFIER(gain > 0.0 && gain <= VP_CHAMP_GAIN_MAX);
            VERIFIER(t->m[VP_SC_CALME][VP_VOIE_PLUS][0].fausses == 0 && t->m[VP_SC_CALME][VP_VOIE_PLUS][0].fixees > 400);
            vp_scene_liberer(s);
        }
    }
    if (journal) fclose(journal);
    free(s);
    free(t);
}

/* ---- Réseaux réels (données synthétiques : la vraie sourcetable n'est jamais dans Git) ---- */

/* Joue une scène avec les réglages donnés ; rend le journal (à fermer) ou nullptr. */
static FILE *jouer_avec_journal(const vp_reglages_scene *r, vp_options_jeu o, vp_table *t)
{
    vp_scene *s = malloc(sizeof *s);
    FILE *journal = tmpfile();
    bool ok = s && journal && vp_scene_creer(r, s) == GC_OK;
    if (ok) {
        o.journal = journal;
        ok = vp_jouer_avec(s, t, &o) == GC_OK;
        vp_scene_liberer(s);
    }
    free(s);
    if (!ok && journal) {
        fclose(journal);
        journal = nullptr;
    }
    return journal;
}

/* Troisième régime : un réseau troué de 95 km, un rover à 55 km de la base la plus proche. Tant que
 * le réseau n'a pas fixé ses entiers, la voie VBS+ n'a qu'une base seule à proposer : à plus de
 * 50 km, elle n'en donne que le code, et le rover ne fixe pas. */
static void au_dela_de_50_km_une_base_seule_n_est_plus_servie_en_phase(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 95.0, .graine = 1, .chauffe_s = 60.0, .duree_s = 200.0,
                           .distances_km = {53.0}, .n_rovers = 1, .sans_centre = true};
    vp_table *t = calloc(1, sizeof *t), *u = calloc(1, sizeof *u);
    VERIFIER(t && u);
    if (t && u) {
        vp_options_jeu livre = {VP_OPTIONS_LIVREES};
        FILE *j = jouer_avec_journal(&r, livre, t);
        VERIFIER(j != nullptr);
        if (j) {
            /* Tranche 50–75 km (rang 7). */
            const vp_mesure *m = &t->m[VP_SC_CALME][VP_VOIE_PLUS][7];
            VERIFIER(m->epoques == 200 && m->fixees == 0 && m->sans_correction == 0);
            VERIFIER(journal_contient(j, "; 200 sans phase (base seule trop loin)"));
            fclose(j);
        }
        /* L'ancien comportement (la base seule, phase comprise), pour comparaison. */
        vp_options_jeu avant = {VP_OPTIONS_LIVREES};
        avant.loin_mode = 0;
        j = jouer_avec_journal(&r, avant, u);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(journal_contient(j, "; 0 sans phase (base seule trop loin)"));
            fclose(j);
        }
    }
    free(t);
    free(u);
}

/* Sortie RTCM (étape 4) : le rover qui ne reçoit que les trames (position du 1005/1006, mesures des
 * MSM7, sauts par les temps de verrouillage) fait la même chose que celui qui reçoit les structures du
 * service ; le flux relu n'a aucun défaut de cohérence ni d'horodatage. Scénario « coupure » : les bases
 * se taisent tour à tour, la référence et l'ancre changent. */
static void la_sortie_rtcm_sert_le_rover_comme_le_service_et_son_flux_est_coherent(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_COUPURE, .maille_km = 30.0, .graine = 1, .chauffe_s = 700.0, .duree_s = 900.0,
                           .distances_km = {2.5, 12.5}, .n_rovers = 2};
    vp_table *t = calloc(1, sizeof *t), *u = calloc(1, sizeof *u);
    VERIFIER(t && u);
    if (t && u) {
        vp_options_jeu direct = {VP_OPTIONS_LIVREES};
        direct.rtcm = false;
        FILE *j = jouer_avec_journal(&r, direct, t);
        VERIFIER(j != nullptr);
        if (j) fclose(j);
        vp_sortie_compteurs emis = {0};
        vp_flux_compteurs lu = {0};
        vp_options_jeu rtcm = {VP_OPTIONS_LIVREES};
        rtcm.rtcm = true;
        rtcm.bilan_sortie = &emis;
        rtcm.bilan_flux = &lu;
        j = jouer_avec_journal(&r, rtcm, u);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(journal_contient(j, "  sortie RTCM : "));
            VERIFIER(journal_contient(j, "défauts : 0 ("));
            fclose(j);
        }
        /* Tout ce qui est émis est relu, sur la grille, sans répétition. */
        VERIFIER(emis.emises > 3000 && emis.emises == lu.epoques);
        VERIFIER(emis.hors_grille == 0 && emis.retours == 0 && emis.ecart_grille_max_s == 0.0);
        VERIFIER(vp_flux_defauts(&lu) == 0);
        VERIFIER(emis.trous == lu.trous && emis.epoques_manquantes == lu.epoques_manquantes);
        VERIFIER(emis.changements_reference == lu.references && lu.references >= 2);
        /* Les messages de station reviennent toutes les 10 s (au premier envoi qui suit, après un trou). */
        VERIFIER(lu.station_max_s >= 10.0 && lu.station_max_s <= 10.0 + emis.plus_long_trou_s);
        /* Même service au rover : aucune fausse fixation de plus, et le même nombre d'époques fixées à 2 % près. */
        for (size_t tr = 0; tr < VP_N_TRANCHES; tr++) {
            const vp_mesure *a = &t->m[VP_SC_COUPURE][VP_VOIE_PLUS][tr], *b = &u->m[VP_SC_COUPURE][VP_VOIE_PLUS][tr];
            VERIFIER(a->epoques == b->epoques && b->fausses <= a->fausses);
            VERIFIER(a->sans_correction == b->sans_correction);
            double ecart = (double)a->fixees - (double)b->fixees;
            VERIFIER(ecart <= 0.02 * (double)a->epoques && ecart >= -0.02 * (double)a->epoques);
        }
    }
    free(t);
    free(u);
}

/* PPP-RTK (c_port/ppp-rtk) : la station virtuelle d'état en secours. Réseau de 95 km sans base centrale,
 * rover au milieu du trou, à 53 km de toute base : le VBS+ livré ne lui sert que le code ; la station
 * d'état, fabriquée depuis l'état de tout le réseau, le fait fixer, sans fausse fixation. */
static void dans_un_trou_au_dela_de_50_km_la_station_d_etat_fait_fixer_le_rover(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 95.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 600.0,
                           .distances_km = {5.0}, .n_rovers = 1, .sans_centre = true};
    vp_table *t = calloc(1, sizeof *t);
    VERIFIER(t != nullptr);
    if (t) {
        vp_options_jeu o = {VP_OPTIONS_LIVREES};
        o.etat_mode = 1;
        FILE *j = jouer_avec_journal(&r, o, t);
        VERIFIER(j != nullptr);
        if (j) {
            /* Tranche 75–100 km (rang 8) : le rover est à 90 km de la base la plus proche. */
            const vp_mesure *m = &t->m[VP_SC_CALME][VP_VOIE_PLUS][8];
            VERIFIER(m->epoques == 600 && m->fixees > 350 && m->fausses == 0 && m->sans_correction == 0);
            VERIFIER(journal_contient(j, "PPP-RTK (station d'état, mode secours) : état estimé à 600 époques, pas d'état à 0 ; 600 époques-rover servies par la station d'état"));
            VERIFIER(journal_contient(j, "; 0 sans phase (base seule trop loin)"));
            fclose(j);
        }
    }
    free(t);
}

/* Continuité au changement de régime : rover dans un réseau de 95 km, à 53 km de la base centrale. Elle se
 * tait 200 s ; les bases qui restent sont à plus de 50 km, donc le VBS+ livré n'a plus que le code à
 * servir (le rover change de référence et ne fixe plus). Avec la station d'état en secours, le rover passe
 * du triangle à la station d'état puis revient, à la même position annoncée et au même niveau de phase :
 * il ne redémarre pas et reste fixé. */
static void du_triangle_a_la_station_d_etat_et_retour_le_rover_reste_fixe(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 95.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 600.0,
                           .distances_km = {53.0}, .n_rovers = 1, .has_silence = true, .silence_base = 0, .silence_debut_s = 250.0,
                           .silence_duree_s = 200.0};
    vp_table *t = calloc(1, sizeof *t), *u = calloc(1, sizeof *u);
    VERIFIER(t && u);
    if (t && u) {
        vp_options_jeu livre = {VP_OPTIONS_LIVREES};
        FILE *j = jouer_avec_journal(&r, livre, t);
        VERIFIER(j != nullptr);
        if (j) fclose(j);
        vp_options_jeu etat = {VP_OPTIONS_LIVREES};
        etat.etat_mode = 1;
        j = jouer_avec_journal(&r, etat, u);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(journal_contient(j, "PPP-RTK (station d'état, mode secours)"));
            fclose(j);
        }
        /* Tranche 50–75 km (rang 7). */
        const vp_mesure *a = &t->m[VP_SC_CALME][VP_VOIE_PLUS][7], *b = &u->m[VP_SC_CALME][VP_VOIE_PLUS][7];
        VERIFIER(a->epoques == 600 && b->epoques == 600 && a->fausses == 0 && b->fausses == 0);
        /* Livré : le rover change de référence au début et à la fin du silence, et perd ses époques fixées. */
        VERIFIER(a->bascules >= 1);
        /* Avec la station d'état : aucun redémarrage, et au moins 150 époques fixées de plus. */
        VERIFIER(b->bascules == 0 && b->fixees >= a->fixees + 150 && b->sans_correction == 0);
    }
    free(t);
    free(u);
}

/* Niveau de protection du rover (c_port/rover-integrite) : sur un passage calme, le rayon annoncé borne
 * l'erreur vraie à toutes les époques, il est utilisable (sans alerte) à presque toutes les époques fixées,
 * et le calculer ne change rien au passage. */
static void le_rayon_annonce_par_le_rover_borne_son_erreur_vraie(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 600.0,
                           .distances_km = {2.5, 12.5}, .n_rovers = 2};
    vp_table *t = calloc(1, sizeof *t), *u = calloc(1, sizeof *u);
    VERIFIER(t && u);
    if (t && u) {
        vp_options_jeu livre = {VP_OPTIONS_LIVREES};
        FILE *j = jouer_avec_journal(&r, livre, t);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(!journal_contient(j, "niveau de protection"));
            fclose(j);
        }
        ri_reglages rp;
        ri_reglages_defaut(&rp);
        ri_bilan bl;
        ri_bilan_init(&bl, 1.0);
        vp_options_jeu avec = {VP_OPTIONS_LIVREES};
        avec.protection = &rp;
        avec.protection_bilan = &bl;
        j = jouer_avec_journal(&r, avec, u);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(journal_contient(j, "niveau de protection (risque 1e-03 par époque, limites d'alerte 10 cm en plan et 20 cm en hauteur)"));
            fclose(j);
        }
        VERIFIER(bl.epoques == 1200 && bl.fixees >= 800);
        /* Jamais d'erreur vraie au-delà du rayon, ni au-delà de la limite d'alerte sans alerte. */
        VERIFIER(bl.depassements == 0 && bl.trompeuses == 0 && bl.episodes == 0 && bl.pire_rapport < 0.7);
        /* Le rayon est utilisable à plus de 95 % des époques fixées, et jamais à une époque non fixée. */
        VERIFIER(bl.utiles <= bl.fixees && bl.utiles * 100 >= bl.fixees * 95);
        /* Sa taille : la moitié des époques sous 8 cm en plan. */
        VERIFIER(ri_bilan_rayon_plan(&bl, 50.0) <= 0.08);
        /* Calculer le rayon ne change pas le passage. */
        for (int d = 0; d < VP_N_TRANCHES; d++) {
            const vp_mesure *a = &t->m[VP_SC_CALME][VP_VOIE_PLUS][d], *b = &u->m[VP_SC_CALME][VP_VOIE_PLUS][d];
            VERIFIER(a->epoques == b->epoques && a->fixees == b->fixees && a->fausses == b->fausses);
        }
    }
    free(t);
    free(u);
}

/* Bord du réseau : deux rovers hors d'un réseau de 30 km, à 10 et 19 km de son bord. Le plus
 * proche est servi par le plan des bases en extrapolation, sans changer de position de référence ;
 * le plus lointain est refusé (gain d'extrapolation au-dessus de 0,40) et garde la base seule. */
static void au_bord_du_reseau_le_plan_sert_pres_et_se_refuse_loin(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 1800.0, .duree_s = 600.0,
                           .distances_km = {36.0, 45.0}, .n_rovers = 2, .hors_reseau = true};
    vp_table *t = calloc(1, sizeof *t);
    VERIFIER(t != nullptr);
    if (t) {
        vp_options_jeu livre = {VP_OPTIONS_LIVREES};
        FILE *j = jouer_avec_journal(&r, livre, t);
        VERIFIER(j != nullptr);
        if (j) {
            /* Le rover proche (tranche 15–20 km, rang 3) : toutes ses époques au bord. */
            const vp_mesure *pres = &t->m[VP_SC_CALME][VP_VOIE_PLUS][3], *loin = &t->m[VP_SC_CALME][VP_VOIE_PLUS][4];
            const vp_mesure *base_loin = &t->m[VP_SC_CALME][VP_VOIE_BASE][4];
            VERIFIER(pres->epoques == 600 && pres->fixees > 300 && pres->fausses == 0 && pres->bascules == 0);
            VERIFIER(journal_contient(j, "; 600 au bord (plan en extrapolation)"));
            /* Le rover lointain : refusé, donc la base seule, comme la voie « base ». */
            VERIFIER(loin->epoques == 600 && loin->fixees == base_loin->fixees && loin->fausses == base_loin->fausses);
            VERIFIER(journal_contient(j, "époques-rover refusées pour extrapolation trop lointaine"));
            VERIFIER(!journal_contient(j, "; 0 époques-rover refusées pour extrapolation trop lointaine"));
            fclose(j);
        }
    }
    free(t);
}

/* Trouvé sur données réelles : hors de tout triangle mais tout près d'une base, le plan en extrapolation ne passe pas
 * par cette base. Réglage livré : à moins de VP_PROCHE_KM d'une base qui parle, la proximité. */
static void au_bord_du_reseau_tout_pres_d_une_base_la_proximite_remplace_le_plan(void)
{
    /* Réseau serré de 8 km de côté : à 9 km du centre, le rover est hors du réseau et à 4,5 km de deux bases. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 8.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 300.0,
                           .distances_km = {9.0}, .n_rovers = 1, .hors_reseau = true};
    vp_table *t = calloc(1, sizeof *t), *t0 = calloc(1, sizeof *t0);
    VERIFIER(t != nullptr && t0 != nullptr);
    if (t && t0) {
        vp_options_jeu livre = {VP_OPTIONS_LIVREES};
        FILE *j = jouer_avec_journal(&r, livre, t);
        VERIFIER(j != nullptr);
        if (j) {
            const vp_mesure *m = &t->m[VP_SC_CALME][VP_VOIE_PLUS][0];
            VERIFIER(m->epoques == 300 && m->fausses == 0);
            VERIFIER(journal_contient(j, "; 300 époques-rover servies en proximité"));
            VERIFIER(journal_contient(j, "; 0 au bord (plan en extrapolation)"));
            fclose(j);
        }
        /* Sans la règle : le plan en extrapolation, comme avant. */
        vp_options_jeu avant = {VP_OPTIONS_LIVREES};
        avant.bord_proche_km = 0.0;
        j = jouer_avec_journal(&r, avant, t0);
        VERIFIER(j != nullptr);
        if (j) {
            VERIFIER(!journal_contient(j, "; 300 époques-rover servies en proximité"));
            VERIFIER(!journal_contient(j, "; 0 au bord (plan en extrapolation)"));
            fclose(j);
        }
    }
    free(t);
    free(t0);
}

static void la_sourcetable_est_lue_arrondie_et_filtree(void)
{
    const char texte[] =
        "CAS;caster.exemple;2101;Exemple;X;0;FRA;0;0\r\n"
        "NET;EXEMPLE;X;B;N;none;none;none;none\r\n"
        "STR;AAAA;Lieu;RTCM3;1004,1005,1006,1077,1087,1097;2;GLO+GAL+GPS;NONE;FRA;45.123456;3.654321;0;0;NTRIP x;none;N;N;15200;Exemple\r\n"
        "STR;BBBB;Lieu;RTCM 3.2 MSM7;1077(1),1087(1),1230(10);2;GPS;NONE;HUN;47.496;19.995;0;0;x;none;N;N;1;\n"
        "STR;SSRA00;Lieu;RTCM 3.3;4076;2;GPS;NONE;FRA;45.0;3.0;0;0;x;none;N;N;1;\n"       /* corrections : pas d'observations */
        "STR;CCCC_C;Lieu;RTCM3;1077;2;GPS;NONE;FRA;45.0;3.1;0;0;x;none;N;N;1;\n"          /* point de montage en _C */
        "STR;DDDD;Lieu;RTCM3;1077;2;GPS;NONE;FRA;45.0;3.2;0;0;x;none;N;N;1;no-near\n"    /* marqué no-near */
        "STR;EEEE;Lieu;RTCM3;1077;2;GPS;NONE;FRA;0.00;0.00;0;0;x;none;N;N;1;\n"           /* sans position */
        "STR;FFFF;Lieu;RTCM3;1077;2;GPS;NONE;FRA;abc;3.0;0;0;x;none;N;N;1;\n"             /* latitude illisible */
        "STR;GGGG;trop court\n"
        "STR;HHHH;Lieu;RTCM3;;2;GPS;NONE;FRA;-21.115;55.536;0;0;x;none;N;N;1;\n"          /* messages non détaillés : gardé */
        "STR;IIII;Lieu;RTCM3;1005(10),1230(10);2;GPS;NONE;FRA;45.0;3.3;0;0;x;none;N;N;1;\n" /* position seule : pas d'observations */
        "ENDSOURCETABLE\r\n";
    vp_reseau r;
    VERIFIER(vp_reseau_lire_sourcetable((const uint8_t *)texte, sizeof texte - 1, &r) == GC_OK);
    VERIFIER(r.lues == 10 && r.ecartees == 7 && r.n == 3);
    if (r.n == 3) {
        /* Arrondi à 0,01° dès la lecture. */
        VERIFIER(proche(r.s[0].lat_deg, 45.12, 1e-9) && proche(r.s[0].lon_deg, 3.65, 1e-9) && strcmp(r.s[0].pays, "FRA") == 0);
        VERIFIER(proche(r.s[1].lat_deg, 47.50, 1e-9) && proche(r.s[1].lon_deg, 20.00, 1e-9) && strcmp(r.s[1].pays, "HUN") == 0);
        VERIFIER(proche(r.s[2].lat_deg, -21.12, 1e-9) && proche(r.s[2].lon_deg, 55.54, 1e-9));
    }
    vp_reseau_liberer(&r);
    VERIFIER(vp_reseau_lire_sourcetable(nullptr, 0, &r) == GC_OK && r.n == 0 && r.lues == 0);
    VERIFIER(vp_reseau_lire_sourcetable((const uint8_t *)texte, 10, nullptr) == GC_ERR_NULL);
    vp_reseau_liberer(&r);
}

static void le_fichier_m3g_ecarte_les_stations_sans_equipement(void)
{
    const char texte[] = "id,pays,lat_deg,lon_deg,hauteur_ellips_m,recepteur_actuel,antenne_actuelle\n"
                         "AAAA00FRA,FRA,49.782,4.643,199.3,SEPT POLARX5,TRM57971.00     NONE\n"
                         "BBBB00FRA,FRA,45.229,2.932,1048.0,,\n"                 /* équipement retiré */
                         "CCCC00BEL,BEL,50.963,4.836,104.7,SEPT POLARX5,\n"      /* antenne retirée */
                         "DDDD00DEU,DEU,52.1,x,10.0,A,B\n"                       /* longitude illisible */
                         "EEEE00CHE,CHE,46.877,7.465,575.2,TRIMBLE ALLOY,TRM59800.00     NONE\n";
    vp_reseau r;
    VERIFIER(vp_reseau_lire_m3g((const uint8_t *)texte, sizeof texte - 1, &r) == GC_OK);
    VERIFIER(r.lues == 5 && r.ecartees == 3 && r.n == 2);
    if (r.n == 2) {
        /* Positions gardées au millième (données publiques, CC BY 4.0). */
        VERIFIER(proche(r.s[0].lat_deg, 49.782, 1e-9) && proche(r.s[0].lon_deg, 4.643, 1e-9) && strcmp(r.s[0].pays, "FRA") == 0);
        VERIFIER(strcmp(r.s[1].pays, "CHE") == 0);
    }
    vp_reseau_liberer(&r);
}

static void distances_contour_et_couverture(void)
{
    /* Paris – Lyon : 392 km. */
    VERIFIER(proche(vp_reseau_distance_km(48.8566, 2.3522, 45.7640, 4.8357), 392.0, 1.5));
    VERIFIER(proche(vp_reseau_distance_km(45.0, 3.0, 45.0, 3.0), 0.0, 1e-9));
    /* Paris, Toulouse, Strasbourg sont dans le contour ; Londres, Madrid, Turin, la Corse non. */
    VERIFIER(vp_reseau_en_france(48.86, 2.35) && vp_reseau_en_france(43.60, 1.44) && vp_reseau_en_france(48.58, 7.75));
    VERIFIER(!vp_reseau_en_france(51.51, -0.13) && !vp_reseau_en_france(40.42, -3.70) && !vp_reseau_en_france(45.07, 7.69) &&
             !vp_reseau_en_france(42.15, 9.10));
    /* Marseille est sur la côte ; Paris en est loin. */
    VERIFIER(vp_reseau_distance_cote_km(43.30, 5.37) < 15.0 && vp_reseau_distance_cote_km(48.86, 2.35) > 100.0);

    /* Une seule base, à Paris : presque tout le territoire est à plus de 50 km. */
    vp_reseau seule = {.s = &(vp_station){.pays = "FRA", .lat_deg = 48.86, .lon_deg = 2.35}, .n = 1};
    vp_couverture c;
    VERIFIER(vp_reseau_couverture(&seule, &c) == GC_OK);
    VERIFIER(c.cellules > 20000 && c.part_loin > 0.95 && c.part_proche < 0.01 && c.bases_du_pays == 1);
    VERIFIER(proche(c.part_proche + c.part_moyenne + c.part_loin, 1.0, 1e-9));
    /* Part à moins de 15 km d'un point : un disque de 707 km² sur 540 000 km² environ. */
    VERIFIER(c.part_proche > 0.0009 && c.part_proche < 0.0018);

    /* Une base tous les 0,2° : tout le territoire est à moins de 15 km. */
    size_t n = 0;
    vp_station *g = malloc(60 * 80 * sizeof *g);
    VERIFIER(g != nullptr);
    if (g) {
        for (int a = 0; a < 50; a++)
            for (int o = 0; o < 72; o++) g[n++] = (vp_station){.pays = "FRA", .lat_deg = 42.0 + 0.2 * a, .lon_deg = -5.2 + 0.2 * o};
        vp_reseau dense = {.s = g, .n = n};
        VERIFIER(vp_reseau_couverture(&dense, &c) == GC_OK);
        VERIFIER(c.part_proche > 0.999 && c.part_loin == 0.0 && c.distance_max_km < 15.0);
        /* Voisine la plus proche : 0,2° de longitude à 46° de latitude, soit 14 à 16 km. */
        VERIFIER(c.voisine_mediane_km > 13.0 && c.voisine_mediane_km < 17.0);
        free(g);
    }
    vp_reseau vide = {0};
    VERIFIER(vp_reseau_couverture(&vide, &c) == GC_NONE && vp_reseau_couverture(nullptr, &c) == GC_ERR_NULL);
}

static void les_trois_sites_types_sont_trouves(void)
{
    /* Un réseau régulier (une base tous les 0,4°), un amas serré près de Bourges, et un trou
     * creusé autour de Dijon. */
    vp_station *g = malloc(2000 * sizeof *g);
    VERIFIER(g != nullptr);
    if (!g) return;
    size_t n = 0;
    for (int a = 0; a < 24; a++)
        for (int o = 0; o < 34; o++) {
            double lat = 42.2 + 0.4 * a, lon = -5.0 + 0.4 * o;
            if (!vp_reseau_en_france(lat, lon)) continue;
            if (vp_reseau_distance_km(lat, lon, 47.3, 5.0) < 60.0) continue; /* le trou */
            g[n++] = (vp_station){.pays = "FRA", .lat_deg = lat, .lon_deg = lon};
        }
    for (int k = 0; k < 20; k++) g[n++] = (vp_station){.pays = "FRA", .lat_deg = 47.0 + 0.03 * (k % 5), .lon_deg = 2.4 + 0.04 * (k / 5)};
    vp_reseau r = {.s = g, .n = n};
    vp_site s[VP_N_SITES];
    VERIFIER(vp_reseau_sites(&r, s) == GC_OK);
    VERIFIER(s[VP_SITE_CENTRE].trouve && s[VP_SITE_BORD].trouve && s[VP_SITE_TROU].trouve);
    /* Le centre dense tombe sur l'amas. */
    VERIFIER(vp_reseau_distance_km(s[VP_SITE_CENTRE].lat_deg, s[VP_SITE_CENTRE].lon_deg, 47.06, 2.48) < 25.0);
    VERIFIER(s[VP_SITE_CENTRE].bases_30km >= 15 && s[VP_SITE_CENTRE].proche_km < 10.0);
    /* Le trou tombe près de Dijon, à plus de 50 km de toute base, entouré. */
    VERIFIER(vp_reseau_distance_km(s[VP_SITE_TROU].lat_deg, s[VP_SITE_TROU].lon_deg, 47.3, 5.0) < 30.0);
    VERIFIER(s[VP_SITE_TROU].proche_km > 50.0 && s[VP_SITE_TROU].secteur_vide_deg < 120.0);
    /* Le bord est sur la côte, sans base sur plus de 180°. */
    VERIFIER(vp_reseau_distance_cote_km(s[VP_SITE_BORD].lat_deg, s[VP_SITE_BORD].lon_deg) < 10.0 && s[VP_SITE_BORD].secteur_vide_deg > 180.0);
    /* Sept bases, de la plus proche à la plus lointaine, à la bonne distance de leurs écarts. */
    for (int k = 0; k < VP_N_SITES; k++)
        for (int q = 0; q < VP_SITE_BASES; q++) {
            VERIFIER(q == 0 || s[k].distance_km[q] >= s[k].distance_km[q - 1]);
            VERIFIER(proche(hypot(s[k].est_km[q], s[k].nord_km[q]), s[k].distance_km[q], 0.02 * s[k].distance_km[q] + 0.2));
        }
    VERIFIER(proche(s[VP_SITE_TROU].proche_km, s[VP_SITE_TROU].distance_km[0], 1e-9));
    /* Trop peu de bases : pas de site. */
    vp_reseau petit = {.s = g, .n = 5};
    VERIFIER(vp_reseau_sites(&petit, s) == GC_NONE);
    free(g);
}

static void les_stations_temoins_sont_les_bases_libres_et_leurs_zones_se_comptent(void)
{
    /* Un réseau régulier (une base tous les 0,4°, environ 31 × 44 km), plus dix bases à 3 km d'un
     * nœud, loin les unes des autres : ce sont les seules bases « libres ». */
    vp_station *g = malloc(2000 * sizeof *g);
    VERIFIER(g != nullptr);
    if (!g) return;
    size_t n = 0, ajoutees = 0;
    for (int a = 0; a < 24; a++)
        for (int o = 0; o < 34; o++) {
            double lat = 42.2 + 0.4 * a, lon = -5.0 + 0.4 * o;
            if (!vp_reseau_en_france(lat, lon)) continue;
            g[n++] = (vp_station){.pays = "FRA", .lat_deg = lat, .lon_deg = lon};
            /* Une base de plus, 3 km au nord-est, près d'un nœud sur cinq en latitude et en longitude, à l'intérieur du pays. */
            if (a % 5 == 2 && o % 5 == 2 && ajoutees < 10 && vp_reseau_distance_cote_km(lat, lon) > 80.0 &&
                vp_reseau_en_france(lat + 0.8, lon + 0.8) && vp_reseau_en_france(lat - 0.8, lon - 0.8)) {
                g[n++] = (vp_station){.pays = "FRA", .lat_deg = lat + 0.02, .lon_deg = lon + 0.025};
                ajoutees++;
            }
        }
    VERIFIER(ajoutees >= 5);
    vp_reseau r = {.s = g, .n = n};
    vp_temoins t;
    /* À moins de 5 km : chaque base ajoutée est un témoin, dans sa propre zone ; ses trois sommets
     * sont surveillés ; la couverture à 15 km ne change pas (la voisine à 3 km reste). */
    VERIFIER(vp_reseau_temoins(&r, 5.0, &t) == GC_OK);
    VERIFIER(t.bases == n && t.temoins == ajoutees && t.zones_avec_temoin == ajoutees);
    VERIFIER(t.bases_gardees == n - ajoutees && t.bases_surveillees == 3 * ajoutees);
    VERIFIER(t.zones > 300 && t.zones_voisines > t.zones_avec_temoin && t.zones_voisines <= 20 * ajoutees);
    VERIFIER(t.part_zones > 0.85 && t.part_avec_temoin > 0.0 && t.part_avec_temoin < t.part_voisines && t.part_voisines < 0.2);
    VERIFIER(proche(t.part_proche_avant, t.part_proche_apres, 0.002));
    /* À moins de 2 km : aucune base n'est libre. */
    VERIFIER(vp_reseau_temoins(&r, 2.0, &t) == GC_OK);
    VERIFIER(t.temoins == 0 && t.zones_avec_temoin == 0 && t.bases_surveillees == 0 && t.part_avec_temoin == 0.0);
    /* À moins de 50 km : une base sur deux environ devient témoin, et la couverture à 15 km baisse. */
    VERIFIER(vp_reseau_temoins(&r, 50.0, &t) == GC_OK);
    VERIFIER(t.temoins > n / 4 && t.part_proche_apres < t.part_proche_avant - 0.05);
    vp_reseau petit = {.s = g, .n = 3};
    VERIFIER(vp_reseau_temoins(&petit, 5.0, &t) == GC_NONE && vp_reseau_temoins(nullptr, 5.0, &t) == GC_ERR_NULL);
    free(g);
}

static void une_scene_sur_des_bases_donnees_se_joue(void)
{
    /* Sept bases à des positions données (un « réseau réel »), le rover à l'origine. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .graine = 1, .chauffe_s = 20.0, .duree_s = 40.0, .n_rovers = 1, .reel = true,
                           .bases_km = {{4.0, 3.0}, {-12.0, 6.0}, {10.0, -14.0}, {-15.0, -16.0}, {22.0, 12.0}, {-3.0, 27.0}, {30.0, -8.0}}};
    vp_scene *s = malloc(sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(s->run.n_receivers == VP_N_BASES + 1 && s->n == 60);
        /* La base 0 est à 5 km du rover, la base 6 à 31 km. */
        VERIFIER(proche(ge_simnet_distance_km(&s->recepteurs[VP_N_BASES].marker, &s->recepteurs[0].marker), 5.0, 0.05));
        VERIFIER(proche(ge_simnet_distance_km(&s->recepteurs[VP_N_BASES].marker, &s->recepteurs[6].marker), hypot(30.0, 8.0), 0.3));
        vp_scene_liberer(s);
    }
    /* Deux rovers sur des bases données : refusé. */
    r.n_rovers = 2;
    VERIFIER(vp_scene_creer(&r, s) == GC_ERR_ARG);
    free(s);
}

static void le_second_rover_est_note_a_part_les_fausses_fixations_sont_listees_et_la_cadence_ecrite(void)
{
    /* La base centrale saute de 17 cm à 1200 s : en base seule, les deux rovers d'évaluation se trompent. */
    vp_reglages_scene r = {.scenario = VP_SC_BASE_SAUTE, .maille_km = 30.0, .graine = 2, .chauffe_s = 300.0, .duree_s = 1500.0, .distances_km = {7.5}, .n_rovers = 1};
    vp_scene *s = malloc(sizeof *s);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2), *t3 = calloc(1, sizeof *t3), *t4 = calloc(1, sizeof *t4);
    VERIFIER(s && t1 && t2 && t3 && t4);
    if (!s || !t1 || !t2 || !t3 || !t4) return;
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        FILE *fausses = tmpfile(), *cadence = tmpfile();
        VERIFIER(fausses != nullptr && cadence != nullptr);
        vp_options_jeu o = {.table2 = t2, .fausses = fausses, .cadence = cadence, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t1, &o) == GC_OK);
        uint64_t f1 = 0, f2 = 0, base1 = 0, base2 = 0;
        for (size_t v = 0; v < VP_N_VOIES; v++)
            for (size_t k = 0; k < VP_N_TRANCHES; k++) {
                const vp_mesure *a = &t1->m[VP_SC_BASE_SAUTE][v][k], *b = &t2->m[VP_SC_BASE_SAUTE][v][k];
                /* Mêmes époques notées pour les deux rovers ; le second fixe aussi. */
                VERIFIER(a->epoques == b->epoques);
                if (a->epoques) VERIFIER(a->epoques == 1500 && b->fixees > 700 && b->departs == a->departs);
                f1 += a->fausses;
                f2 += b->fausses;
                if (v == VP_VOIE_BASE) {
                    base1 += a->fausses;
                    base2 += b->fausses;
                }
            }
        VERIFIER(base1 > 50 && base2 > 50);
        /* Le VBS+ écarte la base : aucun des deux rovers ne s'y trompe. */
        for (size_t k = 0; k < VP_N_TRANCHES; k++) VERIFIER(t1->m[VP_SC_BASE_SAUTE][VP_VOIE_PLUS][k].fausses == 0 && t2->m[VP_SC_BASE_SAUTE][VP_VOIE_PLUS][k].fausses == 0);
        /* Une ligne par époque fixée fausse, par rover d'évaluation : mêmes comptes que les tableaux, après le saut. */
        if (fausses) {
            rewind(fausses);
            char l[200];
            uint64_t n1 = 0, n2 = 0;
            bool ordre = true;
            while (fgets(l, sizeof l, fausses)) {
                int ev = 0;
                unsigned long t = 0, ir = 9, tr = 9;
                char voie[16];
                double e, n, u;
                VERIFIER(sscanf(l, "%d,%lu,%lu,%lu,%15[^,],%lf,%lf,%lf", &ev, &t, &ir, &tr, voie, &e, &n, &u) == 8);
                VERIFIER((ev == 1 || ev == 2) && ir == 0 && tr < VP_N_TRANCHES);
                VERIFIER(hypot(e, n) > VP_FAUSSE_PLAN_M || fabs(u) > VP_FAUSSE_HAUT_M);
                if (t < 1200) ordre = false;
                if (ev == 1) n1++;
                else n2++;
            }
            VERIFIER(n1 == f1 && n2 == f2 && ordre);
            fclose(fausses);
        }
        /* Une ligne par époque dans le fichier de cadence, la mémoire une fois par minute. */
        if (cadence) {
            rewind(cadence);
            char l[200];
            size_t lignes = 0, memoires = 0;
            while (fgets(l, sizeof l, cadence)) {
                unsigned long k = 0, rss = 0, max = 0;
                double total = -1.0, rovers = -1.0;
                int lus = sscanf(l, "%lu,%lf,%lf,%lu,%lu", &k, &total, &rovers, &rss, &max);
                VERIFIER(lus >= 3 && k == lignes && total >= rovers && rovers >= 0.0);
                if (lus == 5) {
                    memoires++;
                    VERIFIER(k % 60 == 0 && max >= rss);
                }
                lignes++;
            }
            VERIFIER(lignes == s->n && memoires == s->n / 60);
            fclose(cadence);
        }
        /* Second rover seul : le tableau du premier reste vide, celui du second ne change pas. */
        vp_options_jeu seul = {.table2 = t4, .sans_rover1 = true, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t3, &seul) == GC_OK);
        VERIFIER(memcmp(t2, t4, sizeof *t2) == 0);
        for (size_t v = 0; v < VP_N_VOIES; v++)
            for (size_t k = 0; k < VP_N_TRANCHES; k++) VERIFIER(t3->m[VP_SC_BASE_SAUTE][v][k].solutions == 0);
        vp_scene_liberer(s);
    }
    free(s);
    free(t1);
    free(t2);
    free(t3);
    free(t4);
}

static void la_veille_adaptative_ecarte_la_base_qui_derive_et_ecrit_ses_series(void)
{
    /* La base centrale dérive de 3 mm par minute à partir de 600 s (6 cm en tout). Le détecteur adaptatif, avec des
     * fenêtres raccourcies pour l'essai, mesure le bruit de chaque base (quelques millimètres en simulation) et
     * signale la base bien avant les 2,5 cm du seuil fixe livré ; la veille des liaisons ne garde qu'une garde de
     * 10 cm. */
    vp_reglages_scene r = {.scenario = VP_SC_DERIVE, .maille_km = 30.0, .graine = 2, .chauffe_s = 300.0, .duree_s = 1500.0, .distances_km = {7.5}, .n_rovers = 1};
    vp_reglages_adapt ra;
    vp_reglages_adapt_defaut(&ra);
    ra.pas_s = 5.0;
    ra.fenetre_s = 300.0;
    ra.retard_s = 120.0;
    ra.etabli_s = 120.0;
    ra.kappa = 4.0;
    ra.seuil = 100.0;
    vp_scene *s = malloc(sizeof *s);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2), *t3 = calloc(1, sizeof *t3);
    VERIFIER(s && t1 && t2 && t3);
    if (!s || !t1 || !t2 || !t3) return;
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        FILE *journal = tmpfile(), *series = tmpfile(), *j2 = tmpfile(), *j3 = tmpfile();
        VERIFIER(journal && series && j2 && j3);
        vp_options_jeu o = {.journal = journal, .adapt = &ra, .adapt_haut = &ra, .adapt_garde_plan_m = 0.10, .adapt_garde_haut_m = 0.15, .deplacements = series, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t1, &o) == GC_OK);
        /* Signalée par le détecteur (en plan) après le début de la dérive (600 s de la fenêtre notée) et avant
         * qu'elle n'atteigne les 2,5 cm du seuil fixe (1 100 s) ; jamais écartée par le seuil fixe, relevé à 10 cm. */
        double t_signal = -1.0;
        size_t base = 99;
        char cause[16] = "";
        bool par_la_veille = false;
        if (journal) {
            rewind(journal);
            char l[600];
            while (fgets(l, sizeof l, journal)) {
                const char *p = strstr(l, "veille adaptative, base ");
                if (p && strstr(l, "signalée") && t_signal < 0.0) VERIFIER(sscanf(l, " %lf s : veille adaptative, base %zu : signalée (%15[a-z]", &t_signal, &base, cause) == 3);
                if (strstr(l, "veille, base 0 : base écartée")) par_la_veille = true;
            }
        }
        VERIFIER(t_signal > 600.0 && t_signal < 1100.0 && base == 0 && strcmp(cause, "plan") == 0 && !par_la_veille);
        VERIFIER(journal_contient(journal, "veille adaptative : 1 bases signalées, 0 revenues"));
        VERIFIER(journal_contient(journal, "veille de hauteur à troposphère commune : 0 bases signalées"));
        uint64_t fausses = 0, fixees = 0;
        for (size_t k = 0; k < VP_N_TRANCHES; k++) {
            fausses += t1->m[VP_SC_DERIVE][VP_VOIE_PLUS][k].fausses;
            fixees += t1->m[VP_SC_DERIVE][VP_VOIE_PLUS][k].fixees;
        }
        VERIFIER(fausses == 0 && fixees > 900);
        /* Séries : sept lignes toutes les dix secondes, la base 0 lue, son déplacement vers l'est qui grandit (avec le
         * retard du filtre de la veille : 3,3 cm estimés pour 4,4 cm vrais), la hauteur à troposphère commune lue
         * elle aussi. */
        if (series) {
            rewind(series);
            char l[300];
            size_t lignes = 0, communes = 0;
            double est_fin = 0.0, reseau_est_fin = 0.0;
            size_t reseau_n = 0;
            VERIFIER(fgets(l, sizeof l, series) && strncmp(l, "t_s,base,lue,", 13) == 0);
            while (fgets(l, sizeof l, series)) {
                double t, e, n, u, re, rn, ru, hs;
                unsigned long b;
                int lue, ecartee, hc_lue;
                VERIFIER(sscanf(l, "%lf,%lu,%d,%lf,%lf,%lf,%d,%d,%lf,%lf,%lf,%lf", &t, &b, &lue, &e, &n, &u, &ecartee, &hc_lue, &re, &rn, &ru, &hs) == 12 && b == lignes % VP_N_BASES);
                if (b == 0 && hc_lue && t > 1300.0) {
                    reseau_est_fin += re;
                    reseau_n++;
                }
                if (b == 0 && lue && t > 1400.0) est_fin = e;
                if (hc_lue) communes++;
                lignes++;
            }
            VERIFIER(lignes == VP_N_BASES * (s->n / 10) && est_fin > 0.025 && communes > lignes / 2);
            /* Le réseau à ambiguïtés fixées lit la même dérive vers l'est, sans le retard du filtre de la veille : en
             * moyenne sur les 200 dernières secondes, 4,1 cm vrais moins la part commune (un septième). */
            VERIFIER(reseau_n >= 15 && reseau_est_fin / (double)reseau_n > 0.028 && reseau_est_fin / (double)reseau_n < 0.045);
            fclose(series);
        }
        /* Sans effet : la base est signalée de la même façon mais reste en service ; et sans détecteur du tout, avec
         * la seule garde de 10 cm, personne ne l'écarte. Le VBS+ se trompe alors, ou la veille livrée l'aurait
         * écartée : dans les deux cas le résultat diffère de celui du détecteur en service. */
        vp_options_jeu sans = {.journal = j2, .adapt = &ra, .adapt_garde_plan_m = 0.10, .adapt_garde_haut_m = 0.15, .adapt_sans_effet = true, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t2, &sans) == GC_OK);
        VERIFIER(journal_contient(j2, "veille adaptative, base 0 : signalée"));
        /* Sans effet, la garde n'est pas posée non plus : la veille livrée écarte la base à son seuil fixe. */
        VERIFIER(journal_contient(j2, "veille, base 0 : base écartée (dérive"));
        vp_options_jeu livre = {.journal = j3, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t3, &livre) == GC_OK);
        VERIFIER(memcmp(t2, t3, sizeof *t2) == 0 && !journal_contient(j3, "veille adaptative"));
        if (journal) fclose(journal);
        if (j2) fclose(j2);
        if (j3) fclose(j3);
        vp_scene_liberer(s);
    }
    free(s);
    free(t1);
    free(t2);
    free(t3);
}

static void les_constellations_et_les_profils_se_lisent_en_lettres(void)
{
    unsigned m = 99;
    VERIFIER(vp_sys_lire("G", &m) == GC_OK && m == VP_SYS_G);
    VERIFIER(vp_sys_lire("GERC", &m) == GC_OK && m == VP_SYS_TOUT);
    VERIFIER(vp_sys_lire("CG", &m) == GC_OK && m == (VP_SYS_G | VP_SYS_C));
    m = 99;
    VERIFIER(vp_sys_lire("", &m) == GC_ERR_ARG && vp_sys_lire("GG", &m) == GC_ERR_ARG && vp_sys_lire("GX", &m) == GC_ERR_ARG && vp_sys_lire("GERCG", &m) == GC_ERR_ARG);
    VERIFIER(vp_sys_lire("g", &m) == GC_ERR_ARG && m == 99 && vp_sys_lire(nullptr, &m) == GC_ERR_NULL && vp_sys_lire("G", nullptr) == GC_ERR_NULL);
    char nom[8];
    vp_sys_nom(VP_SYS_TOUT, nom);
    VERIFIER(strcmp(nom, "GECR") == 0);
    vp_sys_nom(VP_SYS_G | VP_SYS_R, nom);
    VERIFIER(strcmp(nom, "GR") == 0);
    vp_sys_nom(0, nom);
    VERIFIER(nom[0] == '\0');
    VERIFIER(vp_sys_bit(GC_GPS) == VP_SYS_G && vp_sys_bit(GC_GALILEO) == VP_SYS_E && vp_sys_bit(GC_BEIDOU) == VP_SYS_C && vp_sys_bit(GC_GLONASS) == VP_SYS_R && vp_sys_bit(GC_QZSS) == 0);
    unsigned p[VP_MAX_PROFILS];
    size_t n = 9;
    VERIFIER(vp_profils_lire("G,GE,GEC,GER", p, &n) == GC_OK && n == 4 && p[0] == VP_SYS_G && p[2] == (VP_SYS_G | VP_SYS_E | VP_SYS_C) && p[3] == (VP_SYS_G | VP_SYS_E | VP_SYS_R));
    VERIFIER(vp_profils_lire("GE", p, &n) == GC_OK && n == 1);
    VERIFIER(vp_profils_lire("", p, &n) == GC_ERR_ARG && vp_profils_lire("G,", p, &n) == GC_ERR_ARG && vp_profils_lire(",G", p, &n) == GC_ERR_ARG);
    VERIFIER(vp_profils_lire("G,E,C,R,GE", p, &n) == GC_ERR_ARG && vp_profils_lire("G,Z", p, &n) == GC_ERR_ARG && vp_profils_lire(nullptr, p, &n) == GC_ERR_NULL);
    char st[5];
    unsigned pr = 99;
    VERIFIER(vp_rover_lire("MELS,LIL2", 4, st, &pr) == GC_OK && strcmp(st, "MELS") == 0 && pr == 0);
    VERIFIER(vp_rover_lire("MELS:GEC,LIL2", 8, st, &pr) == GC_OK && strcmp(st, "MELS") == 0 && pr == (VP_SYS_G | VP_SYS_E | VP_SYS_C));
    VERIFIER(vp_rover_lire("MEL", 3, st, &pr) == GC_ERR_ARG && vp_rover_lire("MELSX", 5, st, &pr) == GC_ERR_ARG && vp_rover_lire("MELS:", 5, st, &pr) == GC_ERR_ARG);
    VERIFIER(vp_rover_lire("MELS:GZ", 7, st, &pr) == GC_ERR_ARG && vp_rover_lire("MELS:GERCG", 10, st, &pr) == GC_ERR_ARG && vp_rover_lire("ME:S:G", 6, st, &pr) == GC_ERR_ARG);
    VERIFIER(vp_rover_lire(nullptr, 4, st, &pr) == GC_ERR_NULL);
}

static size_t sats_de(const ge_epoch_obs *e, gc_constellation sys)
{
    size_t n = 0;
    for (size_t i = 0; i < e->n_sats; i++) n += e->sats[i].sat.sys == sys ? 1 : 0;
    return n;
}

static void une_scene_a_quatre_constellations_porte_beidou_et_glonass_et_les_profils_partagent_les_mesures(void)
{
    /* Par défaut, la scène reste GPS + Galileo. */
    vp_reglages_scene r0 = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 60.0, .distances_km = {7.5}, .n_rovers = 1};
    vp_scene *s = malloc(sizeof *s);
    VERIFIER(s != nullptr);
    if (!s) return;
    int rc = vp_scene_creer(&r0, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(s->reglages.systemes == VP_SYS_DEFAUT && s->reglages.profils[0] == VP_SYS_DEFAUT && s->reglages.n_rovers == 1);
        for (size_t q = 0; q < s->run.n_receivers; q++)
            VERIFIER(sats_de(&s->run.receivers[q].obs[30], GC_BEIDOU) == 0 && sats_de(&s->run.receivers[q].obs[30], GC_GLONASS) == 0 && sats_de(&s->run.receivers[q].obs[30], GC_GPS) >= 5);
        vp_scene_liberer(s);
    }
    /* Quatre constellations, quatre profils par distance. */
    vp_reglages_scene r = r0;
    r.systemes = VP_SYS_TOUT;
    r.distances_km[1] = 17.0;
    r.n_rovers = 2;
    VERIFIER(vp_profils_lire("G,GE,GEC,GER", r.profils_liste, &r.n_profils) == GC_OK);
    rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        VERIFIER(s->reglages.n_rovers == 8 && s->run.n_receivers == VP_N_BASES + 8 && s->n_recepteurs == VP_N_BASES + 8);
        VERIFIER(s->reglages.distances_km[3] == 7.5 && s->reglages.distances_km[4] == 17.0 && s->reglages.profils[0] == VP_SYS_G && s->reglages.profils[6] == (VP_SYS_G | VP_SYS_E | VP_SYS_C));
        /* Les bases portent les quatre constellations : trois fréquences pour BeiDou, deux pour GLONASS avec son canal. */
        const ge_epoch_obs *b0 = &s->run.receivers[0].obs[30];
        VERIFIER(sats_de(b0, GC_GPS) >= 5 && sats_de(b0, GC_GALILEO) >= 4 && sats_de(b0, GC_BEIDOU) >= 4 && sats_de(b0, GC_GLONASS) >= 4);
        for (size_t i = 0; i < b0->n_sats; i++) {
            if (b0->sats[i].sat.sys == GC_BEIDOU) VERIFIER(b0->sats[i].n_signals == 3);
            if (b0->sats[i].sat.sys == GC_GLONASS) VERIFIER(b0->sats[i].n_signals == 2 && b0->sats[i].has_glo_channel);
        }
        /* Chaque profil ne garde que ses constellations ; le rover a deux fréquences (B1I et B3I pour BeiDou). */
        static const gc_constellation SYS[4] = {GC_GPS, GC_GALILEO, GC_BEIDOU, GC_GLONASS};
        for (size_t k = 0; k < 8; k++) {
            const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + k];
            VERIFIER(rr->n >= s->n && s->recepteurs[VP_N_BASES + k].name.len == 4);
            for (size_t j = 0; j < s->n; j += 20) {
                for (int y = 0; y < 4; y++) {
                    bool garde = (vp_sys_bit(SYS[y]) & s->reglages.profils[k]) != 0;
                    VERIFIER((sats_de(&rr->obs[j], SYS[y]) > 0) == garde);
                }
                VERIFIER(rr->truth[j].n_sats == rr->obs[j].n_sats);
                for (size_t i = 0; i < rr->obs[j].n_sats; i++) {
                    const ge_sat_obs *so = &rr->obs[j].sats[i];
                    VERIFIER(so->n_signals == 2);
                    if (so->sat.sys == GC_BEIDOU) VERIFIER(so->signals[0].sig.band == 2 && so->signals[1].sig.band == 6);
                }
            }
        }
        /* Mêmes mesures d'un profil à l'autre : le GPS du profil GEC est celui du profil G, au bit près ; le rover à
         * 17 km n'est pas celui à 7,5 km. */
        size_t compares = 0;
        for (size_t j = 0; j < s->n; j += 10) {
            const ge_epoch_obs *g = &s->run.receivers[VP_N_BASES + 0].obs[j], *gec = &s->run.receivers[VP_N_BASES + 2].obs[j], *loin = &s->run.receivers[VP_N_BASES + 4].obs[j];
            for (size_t i = 0; i < g->n_sats; i++) {
                const ge_sat_obs *x = &g->sats[i], *y = ge_epoch_obs_sat(gec, x->sat), *z = ge_epoch_obs_sat(loin, x->sat);
                VERIFIER(y != nullptr && y->n_signals == x->n_signals);
                if (!y) continue;
                for (size_t q = 0; q < x->n_signals; q++) {
                    VERIFIER(x->signals[q].code == y->signals[q].code && x->signals[q].phase == y->signals[q].phase);
                    if (z) VERIFIER(x->signals[q].code != z->signals[q].code);
                    compares++;
                }
            }
        }
        VERIFIER(compares > 50);
        vp_scene_liberer(s);
    }
    /* Refus : profil hors de la scène, trop de rovers, profils avec des sondes ou une station témoin, masque inconnu. */
    vp_reglages_scene f = r0;
    f.n_profils = 1;
    f.profils_liste[0] = VP_SYS_G | VP_SYS_C;
    VERIFIER(vp_scene_creer(&f, s) == GC_ERR_ARG);
    f = r;
    f.n_rovers = 6;
    for (size_t k = 0; k < 6; k++) f.distances_km[k] = 5.0 + (double)k;
    VERIFIER(vp_scene_creer(&f, s) == GC_ERR_ARG);
    f = r;
    f.sondes = true;
    VERIFIER(vp_scene_creer(&f, s) == GC_ERR_ARG);
    f = r0;
    f.systemes = 16;
    VERIFIER(vp_scene_creer(&f, s) == GC_ERR_ARG);
    free(s);
}

/* Lit dans le journal la ligne des satellites servis : quatre moyennes (GPS, Galileo, BeiDou, GLONASS) par voie. */
static bool servis_du_journal(FILE *journal, double servis[VP_N_VOIES][4])
{
    char l[1024];
    rewind(journal);
    while (fgets(l, sizeof l, journal)) {
        const char *p = strstr(l, "(GPS/Galileo/BeiDou/GLONASS) :");
        if (!p) continue;
        return sscanf(p, "(GPS/Galileo/BeiDou/GLONASS) : base %lf/%lf/%lf/%lf ; vrs %lf/%lf/%lf/%lf ; vbs %lf/%lf/%lf/%lf ; vbs+ %lf/%lf/%lf/%lf", &servis[0][0], &servis[0][1],
                      &servis[0][2], &servis[0][3], &servis[1][0], &servis[1][1], &servis[1][2], &servis[1][3], &servis[2][0], &servis[2][1], &servis[2][2], &servis[2][3],
                      &servis[3][0], &servis[3][1], &servis[3][2], &servis[3][3]) == 16;
    }
    return false;
}

/* Lit un fichier « erreurs1 » (voie base seule) : par rover, époques fixées, plus grand nombre de satellites et plus
 * grand nombre d'ambiguïtés fixées. */
static bool lire_erreurs1(FILE *f, uint64_t fixees[2], unsigned long n_sat[2], unsigned long n_amb[2])
{
    if (!f) return false;
    rewind(f);
    char l[300]; /* pas de ligne d'en-tête : c'est la ligne de commande du banc qui l'écrit */
    size_t lignes = 0;
    while (fgets(l, sizeof l, f)) {
        unsigned long t, ir, ns, na;
        int pos, fixe, tenue;
        double e[3], ratio, succes;
        char voie[8];
        if (sscanf(l, "%lu,%lu,%7[^,],%d,%d,%d,%lf,%lf,%lf,%lf,%lf,%lu,%lu", &t, &ir, voie, &pos, &fixe, &tenue, &e[0], &e[1], &e[2], &ratio, &succes, &ns, &na) != 13 || ir >= 2)
            return false;
        if (fixe) fixees[ir]++;
        if (ns > n_sat[ir]) n_sat[ir] = ns;
        if (fixe && na > n_amb[ir]) n_amb[ir] = na;
        lignes++;
    }
    return lignes > 0;
}

static void le_premier_rover_porte_beidou_sans_chercher_ses_entiers_sauf_si_on_le_demande(void)
{
    /* Un rover à 7,5 km sous deux profils (GE, GEC), mêmes mesures. Réglage du banc : avec BeiDou, le premier rover
     * mesure ses satellites mais ne cherche que les entiers de GPS et de Galileo ; « rover1_entiers » le change. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 3, .chauffe_s = 0.0, .duree_s = 300.0, .distances_km = {7.5}, .n_rovers = 1, .systemes = VP_SYS_TOUT};
    VERIFIER(vp_profils_lire("GE,GEC", r.profils_liste, &r.n_profils) == GC_OK);
    vp_scene *s = malloc(sizeof *s);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2);
    VERIFIER(s && t1 && t2);
    if (!s || !t1 || !t2) return;
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        FILE *fa = tmpfile(), *fb = tmpfile();
        VERIFIER(fa && fb);
        vp_options_jeu defaut = {.erreurs1 = fa, .erreurs_base_seule = true, VP_OPTIONS_LIVREES};
        vp_options_jeu avec = {.erreurs1 = fb, .erreurs_base_seule = true, .rover1_entiers = VP_SYS_G | VP_SYS_E | VP_SYS_C, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t1, &defaut) == GC_OK && vp_jouer_avec(s, t2, &avec) == GC_OK);
        uint64_t fx[2][2] = {{0}};
        unsigned long ns[2][2] = {{0}}, na[2][2] = {{0}};
        bool lu = lire_erreurs1(fa, fx[0], ns[0], na[0]) && lire_erreurs1(fb, fx[1], ns[1], na[1]);
        VERIFIER(lu);
        if (lu) {
            printf("  premier rover, base seule, 300 s : GE %llu fixées (%lu sat., %lu amb.) ; GEC par défaut %llu (%lu, %lu) ; GEC avec les entiers BeiDou %llu (%lu, %lu)\n",
                   (unsigned long long)fx[0][0], ns[0][0], na[0][0], (unsigned long long)fx[0][1], ns[0][1], na[0][1], (unsigned long long)fx[1][1], ns[1][1], na[1][1]);
            /* Le profil GEC voit plus de satellites que le profil GE, dans les deux réglages. */
            VERIFIER(ns[0][1] >= ns[0][0] + 4 && ns[1][1] == ns[0][1]);
            /* Par défaut : pas un entier de plus que le profil GE. Entiers BeiDou demandés : il en fixe davantage. */
            VERIFIER(na[0][0] >= 8 && na[0][1] <= na[0][0]);
            VERIFIER(na[1][1] >= na[0][0] + 4);
            /* Le profil GE ne dépend pas du réglage : mêmes époques fixées, mêmes ambiguïtés. */
            VERIFIER(fx[0][0] == fx[1][0] && na[0][0] == na[1][0] && fx[0][0] > 150);
            /* Dans ce monde simulé propre, porter BeiDou en flottant ne fait pas fixer moins que sans BeiDou
             * (à 3 époques près sur 300). */
            VERIFIER(fx[0][1] + 3 >= fx[0][0]);
        }
        if (fa) fclose(fa);
        if (fb) fclose(fb);
        vp_scene_liberer(s);
    }
    free(s);
    free(t1);
    free(t2);
}

static void le_reseau_sert_beidou_le_vbs_plus_sert_glonass_depuis_l_ancre_et_les_compteurs_sont_ranges_par_rover(void)
{
    /* Quatre constellations, un rover à 7,5 km sous trois profils, quinze minutes de chauffe. Le cœur réseau du dépôt
     * sert BeiDou aux trois voies de réseau et ne sert GLONASS à aucune ; le VBS+ ajoute GLONASS depuis sa base
     * d'ancrage ; la base seule sert tout. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 900.0, .duree_s = 300.0, .distances_km = {7.5}, .n_rovers = 1, .systemes = VP_SYS_TOUT};
    VERIFIER(vp_profils_lire("GE,GEC,GER", r.profils_liste, &r.n_profils) == GC_OK);
    vp_scene *s = malloc(sizeof *s);
    vp_table *t1 = calloc(1, sizeof *t1), *t2 = calloc(1, sizeof *t2), *t3 = calloc(1, sizeof *t3);
    VERIFIER(s && t1 && t2 && t3);
    if (!s || !t1 || !t2 || !t3) return;
    int rc = vp_scene_creer(&r, s);
    VERIFIER(rc == GC_OK);
    if (rc == GC_OK) {
        FILE *journal = tmpfile(), *par_rover = tmpfile(), *j2 = tmpfile();
        VERIFIER(journal && par_rover && j2);
        vp_options_jeu o = {.journal = journal, .table2 = t2, .par_rover = par_rover, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t1, &o) == GC_OK);
        double sv[VP_N_VOIES][4];
        bool lu = journal && servis_du_journal(journal, sv);
        VERIFIER(lu);
        if (lu) {
            /* Base seule : tout. Réseau : BeiDou oui, GLONASS non. VBS+ : GLONASS depuis l'ancre. */
            VERIFIER(sv[VP_VOIE_BASE][0] > 5.0 && sv[VP_VOIE_BASE][2] > 4.0 && sv[VP_VOIE_BASE][3] > 4.0);
            VERIFIER(sv[VP_VOIE_VRS][2] > 4.0 && sv[VP_VOIE_VBS][2] > 4.0 && sv[VP_VOIE_PLUS][2] > 4.0);
            VERIFIER(sv[VP_VOIE_VRS][3] == 0.0 && sv[VP_VOIE_VBS][3] == 0.0);
            VERIFIER(sv[VP_VOIE_PLUS][3] > 4.0 && fabs(sv[VP_VOIE_PLUS][3] - sv[VP_VOIE_BASE][3]) < 0.5);
        }
        /* Compteurs par rover : deux rovers d'évaluation × trois profils × quatre voies ; chaque ligne a ses 300
         * époques ; aucune fausse fixation ; leur somme est le tableau par tranche. */
        size_t lignes = 0;
        uint64_t fixees[3][VP_N_VOIES][3] = {{{0}}}, somme_fixees[3] = {0};
        if (par_rover) {
            rewind(par_rover);
            char l[400];
            VERIFIER(fgets(l, sizeof l, par_rover) && strncmp(l, "evaluateur,rover,nom,profil,base_km,tranche,voie,", 49) == 0);
            while (fgets(l, sizeof l, par_rover)) {
                int ev;
                size_t ir, tranche;
                char nom[8], profil[8], voie[8];
                double km, h2, v2;
                unsigned long long c[10];
                int lus = sscanf(l, "%d,%zu,%7[^,],%7[^,],%lf,%zu,%7[^,],%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%lf,%lf", &ev, &ir, nom, profil, &km, &tranche, voie, &c[0],
                                 &c[1], &c[2], &c[3], &c[4], &c[5], &c[6], &c[7], &c[8], &c[9], &h2, &v2);
                VERIFIER(lus == 19 && (ev == 1 || ev == 2) && ir < 3 && c[0] == 300 && c[5] == 0 && km > 7.0 && km < 8.0);
                if (lus != 19 || ir >= 3) continue;
                VERIFIER(strcmp(profil, ir == 0 ? "GE" : ir == 1 ? "GEC" : "GER") == 0 && nom[0] == 'R');
                size_t v = 0;
                while (v < VP_N_VOIES && strcmp(voie, VP_VOIES[v]) != 0) v++;
                VERIFIER(v < VP_N_VOIES);
                if (v < VP_N_VOIES) fixees[ev][v][ir] = c[4];
                somme_fixees[ev] += c[4];
                lignes++;
            }
        }
        VERIFIER(lignes == 2 * 3 * VP_N_VOIES);
        uint64_t f1 = 0, f2 = 0;
        for (size_t v = 0; v < VP_N_VOIES; v++)
            for (size_t k = 0; k < VP_N_TRANCHES; k++) {
                f1 += t1->m[VP_SC_CALME][v][k].fixees;
                f2 += t2->m[VP_SC_CALME][v][k].fixees;
                VERIFIER(t1->m[VP_SC_CALME][v][k].fausses == 0 && t2->m[VP_SC_CALME][v][k].fausses == 0);
            }
        VERIFIER(somme_fixees[1] == f1 && somme_fixees[2] == f2 && f2 > 3000);
        /* Second rover d'évaluation, dans ce monde simulé propre : une constellation de plus ne lui fait pas fixer
         * moins (à 3 époques près sur 300), sur aucune voie. */
        for (size_t v = 0; v < VP_N_VOIES; v++) VERIFIER(fixees[2][v][1] + 3 >= fixees[2][v][0] && fixees[2][v][2] + 3 >= fixees[2][v][0] && fixees[2][v][0] > 250);
        /* GLONASS coupé pour le VBS+ (distance négative) : il n'en sert plus que pendant ses replis sur une base. */
        vp_options_jeu sans = {.journal = j2, .glonass_ancre_km = -1.0, VP_OPTIONS_LIVREES};
        VERIFIER(vp_jouer_avec(s, t3, &sans) == GC_OK);
        double sv2[VP_N_VOIES][4];
        bool lu2 = j2 && servis_du_journal(j2, sv2);
        VERIFIER(lu2);
        if (lu2 && lu) VERIFIER(sv2[VP_VOIE_PLUS][3] < 0.5 && sv2[VP_VOIE_PLUS][2] == sv[VP_VOIE_PLUS][2] && sv2[VP_VOIE_BASE][3] == sv[VP_VOIE_BASE][3]);
        if (journal) fclose(journal);
        if (par_rover) fclose(par_rover);
        if (j2) fclose(j2);
        vp_scene_liberer(s);
    }
    free(s);
    free(t1);
    free(t2);
    free(t3);
}

int main(void)
{
    ESSAI(les_tranches_suivent_la_mission);
    ESSAI(une_fausse_fixation_est_a_plus_de_5_cm_en_plan_ou_10_en_hauteur);
    ESSAI(rms_et_centiles_sur_les_epoques_fixees);
    ESSAI(la_premiere_fixation_compte_les_departs_sans_fixation);
    ESSAI(les_coupures_se_comptent_une_fois);
    ESSAI(les_compteurs_se_relisent_et_s_additionnent);
    ESSAI(un_deplacement_vers_le_satellite_raccourcit_la_distance);
    ESSAI(le_multitrajet_est_borne_et_reproductible);
    ESSAI(la_scene_est_reproductible_et_le_scenario_ne_touche_que_sa_cible);
    ESSAI(le_saut_de_base_deplace_les_mesures_de_la_seule_base_visee);
    ESSAI(un_passage_court_fixe_sans_fausse_fixation_a_courte_distance);
    ESSAI(un_saut_en_hauteur_seule_a_la_meme_longueur_sur_un_seul_axe);
    ESSAI(la_station_temoin_ne_derange_personne_et_retire_sa_zone_quand_elle_se_trompe);
    ESSAI(la_garde_de_courbure_ne_prend_pas_un_signal_faux_pour_de_la_courbure);
    ESSAI(la_garde_de_courbure_ne_se_declenche_pas_sur_une_geometrie_qui_amplifie_le_bruit);
    ESSAI(la_sourcetable_est_lue_arrondie_et_filtree);
    ESSAI(le_fichier_m3g_ecarte_les_stations_sans_equipement);
    ESSAI(distances_contour_et_couverture);
    ESSAI(au_dela_de_50_km_une_base_seule_n_est_plus_servie_en_phase);
    ESSAI(au_bord_du_reseau_le_plan_sert_pres_et_se_refuse_loin);
    ESSAI(au_bord_du_reseau_tout_pres_d_une_base_la_proximite_remplace_le_plan);
    ESSAI(la_sortie_rtcm_sert_le_rover_comme_le_service_et_son_flux_est_coherent);
    ESSAI(dans_un_trou_au_dela_de_50_km_la_station_d_etat_fait_fixer_le_rover);
    ESSAI(du_triangle_a_la_station_d_etat_et_retour_le_rover_reste_fixe);
    ESSAI(le_rayon_annonce_par_le_rover_borne_son_erreur_vraie);
    ESSAI(les_trois_sites_types_sont_trouves);
    ESSAI(les_stations_temoins_sont_les_bases_libres_et_leurs_zones_se_comptent);
    ESSAI(une_scene_sur_des_bases_donnees_se_joue);
    ESSAI(le_second_rover_est_note_a_part_les_fausses_fixations_sont_listees_et_la_cadence_ecrite);
    ESSAI(la_veille_adaptative_ecarte_la_base_qui_derive_et_ecrit_ses_series);
    ESSAI(les_constellations_et_les_profils_se_lisent_en_lettres);
    ESSAI(une_scene_a_quatre_constellations_porte_beidou_et_glonass_et_les_profils_partagent_les_mesures);
    ESSAI(le_reseau_sert_beidou_le_vbs_plus_sert_glonass_depuis_l_ancre_et_les_compteurs_sont_ranges_par_rover);
    ESSAI(le_premier_rover_porte_beidou_sans_chercher_ses_entiers_sauf_si_on_le_demande);
    printf("%d essais, %d vérifications en échec\n", essais, echecs);
    return echecs == 0 ? 0 : 1;
}
