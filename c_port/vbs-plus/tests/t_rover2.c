/* Essais du second rover d'évaluation (banc/vp_rover2.c). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_models.h"
#include "vp_rover2.h"
#include "vp_scene.h"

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

static void les_entiers_sont_retrouves_sous_une_covariance_tres_correlee(void)
{
    /* Covariance typique d'ambiguïtés flottantes : une grande part commune (25 cycles²) et un petit bruit propre
     * (un centième de cycle d'écart-type). Le flottant est décalé d'un demi-cycle en bloc : sans décorrélation,
     * l'arrondi se tromperait ; les entiers vrais restent le meilleur candidat. */
    enum { N = 8 };
    const double vrai[N] = {3, -7, 12, 0, 5, -2, 40, -31};
    double a[N], q[N * N], z1[N], z2[N], om[2], ps;
    for (size_t i = 0; i < N; i++) {
        for (size_t j = 0; j < N; j++) q[i * N + j] = 25.0 + (i == j ? 1e-4 * (1.0 + (double)i) : 0.0);
        a[i] = vrai[i] + 0.5 + 0.004 * ((double)(i % 3) - 1.0);
    }
    VERIFIER(vp_rover2_entiers(N, a, q, z1, z2, om, &ps) == GC_OK);
    /* Le décalage commun n'est pas observable par les différences : les entiers retrouvés sont les vrais ou les vrais
     * plus un, tous ensemble ; le meilleur et le second sont ces deux jeux. */
    double d1 = z1[0] - vrai[0], d2 = z2[0] - vrai[0];
    VERIFIER((d1 == 0.0 || d1 == 1.0) && (d2 == 0.0 || d2 == 1.0) && d1 != d2);
    for (size_t i = 0; i < N; i++) VERIFIER(z1[i] - vrai[i] == d1 && z2[i] - vrai[i] == d2);
    VERIFIER(om[0] <= om[1] && om[0] >= 0.0);
    /* Sans la part commune : entiers vrais, ratio grand, taux de succès proche de un. */
    for (size_t i = 0; i < N; i++) {
        for (size_t j = 0; j < N; j++) q[i * N + j] = (i == j ? 4e-4 : 1e-4);
        a[i] = vrai[i] + 0.03 * ((double)(i % 3) - 1.0);
    }
    VERIFIER(vp_rover2_entiers(N, a, q, z1, z2, om, &ps) == GC_OK);
    for (size_t i = 0; i < N; i++) VERIFIER(z1[i] == vrai[i]);
    VERIFIER(om[1] / om[0] > 10.0 && ps > 0.999999);
    /* Refus. */
    VERIFIER(vp_rover2_entiers(0, a, q, z1, z2, om, &ps) == GC_ERR_ARG);
    VERIFIER(vp_rover2_entiers(VP_R2_AMB_MAX + 1, a, q, z1, z2, om, &ps) == GC_ERR_ARG);
    q[0] = -1.0;
    VERIFIER(vp_rover2_entiers(N, a, q, z1, z2, om, &ps) == GC_NONE);
    VERIFIER(vp_rover2_entiers(N, nullptr, q, z1, z2, om, &ps) == GC_ERR_NULL);
}

static void la_recherche_rend_les_deux_meilleurs_candidats_et_leurs_distances(void)
{
    /* Deux ambiguïtés indépendantes d'écart-type 0,2 cycle, à 0,10 et 0,45 d'un entier : le meilleur candidat est
     * (0, 0), le second (0, 1) ; distances (0,1² + 0,45²)/0,04 et (0,1² + 0,55²)/0,04. */
    double a[2] = {7.10, -3.55}, q[4] = {0.04, 0.0, 0.0, 0.04}, z1[2], z2[2], om[2], ps;
    VERIFIER(vp_rover2_entiers(2, a, q, z1, z2, om, &ps) == GC_OK);
    VERIFIER(z1[0] == 7.0 && z1[1] == -4.0 && z2[0] == 7.0 && z2[1] == -3.0);
    VERIFIER(fabs(om[0] - (0.01 + 0.2025) / 0.04) < 1e-9 && fabs(om[1] - (0.01 + 0.3025) / 0.04) < 1e-9);
    /* Taux de succès de l'amorçage : (2Φ(1/(2·0,2)) − 1)² = erf(2,5/√2)². */
    VERIFIER(fabs(ps - erf(2.5 / sqrt(2.0)) * erf(2.5 / sqrt(2.0))) < 1e-9);
}

typedef struct {
    size_t epoques, positions, fixees, tenues, fausses, premiere;
    double rms_plan, rms_haut;
} bilan;

/* Joue le rover 2 en base seule sur une scène simulée (rover 0, base la plus proche : la base centrale). */
static bool jouer(const vp_scene *s, vp_rover2 *rv, size_t debut, size_t fin, bilan *b)
{
    double base[3], h2 = 0.0, v2 = 0.0;
    ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES];
    memset(b, 0, sizeof *b);
    b->premiere = SIZE_MAX;
    for (size_t k = debut; k < fin && k < s->n; k++) {
        vp_rover2_solution sol;
        if (vp_rover2_epoque(rv, &s->run.receivers[0].obs[k], base, &rr->obs[k], &s->run.nav, rr->truth[k].t, &sol) != GC_OK) return false;
        b->epoques++;
        if (!sol.has_pos) continue;
        b->positions++;
        if (!sol.fixe) continue;
        double d[3], enu[3];
        for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k].pos[z];
        ge_geodetic_to_enu(&s->recepteurs[VP_N_BASES].marker, d, enu);
        if (b->premiere == SIZE_MAX) b->premiere = k - debut;
        b->fixees++;
        b->tenues += sol.tenue ? 1 : 0;
        h2 += enu[0] * enu[0] + enu[1] * enu[1];
        v2 += enu[2] * enu[2];
        if (hypot(enu[0], enu[1]) > 0.05 || fabs(enu[2]) > 0.10) b->fausses++;
    }
    if (b->fixees) {
        b->rms_plan = sqrt(h2 / (double)b->fixees);
        b->rms_haut = sqrt(v2 / (double)b->fixees);
    }
    return true;
}

static vp_scene *scene(double distance_km, uint64_t graine, double duree_s)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = graine, .chauffe_s = 0.0, .duree_s = duree_s, .distances_km = {distance_km}, .n_rovers = 1};
    vp_scene *s = calloc(1, sizeof *s);
    if (s && vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        s = nullptr;
    }
    return s;
}

static void sur_une_ligne_de_base_courte_il_fixe_vite_tient_et_ne_se_trompe_pas(void)
{
    vp_scene *s = scene(2.5, 2, 900.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        bilan b;
        VERIFIER(jouer(s, rv, 0, s->n, &b));
        VERIFIER(b.epoques == 900 && b.positions == 900);
        VERIFIER(b.premiere <= 20 && b.fixees >= 870 && b.fausses == 0);
        VERIFIER(b.rms_plan < 0.02 && b.rms_haut < 0.03);
        /* Départ à froid : tout est oublié, puis il refixe aussi vite. */
        vp_rover2_oublier(rv);
        VERIFIER(jouer(s, rv, 100, 400, &b));
        VERIFIER(b.premiere >= 3 && b.premiere <= 20 && b.fausses == 0);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void a_dix_sept_kilometres_il_fixe_encore_sans_fausse_fixation(void)
{
    vp_scene *s = scene(17.0, 1, 900.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        bilan b;
        VERIFIER(jouer(s, rv, 0, s->n, &b));
        VERIFIER(b.fixees >= 450 && b.fausses == 0);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

/* Satellite de la base le plus haut d'une constellation, par sa vérité. */
static bool plus_haut(const vp_scene *s, size_t k, gc_constellation sys, gc_sat *out)
{
    const ge_epoch_truth *t = &s->run.receivers[0].truth[k];
    double el = -1.0;
    for (size_t i = 0; i < t->n_sats; i++)
        if (t->sats[i].sat.sys == sys && t->sats[i].el > el) {
            el = t->sats[i].el;
            *out = t->sats[i].sat;
        }
    return el > 0.0;
}

static void un_saut_de_cycle_non_annonce_est_vu_et_ne_fait_pas_de_fausse_fixation(void)
{
    vp_scene *s = scene(2.5, 3, 900.0);
    vp_rover2 *rv = nullptr;
    gc_sat sat;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv && plus_haut(s, 300, GC_GPS, &sat)) {
        /* Un cycle sur la bande 2 du satellite GPS le plus haut de la base, à partir de 300 s, sans drapeau ; puis neuf
         * cycles sur L1 et sept sur L2 d'un satellite Galileo à 500 s (la combinaison sans géométrie n'y voit que
         * 4 mm : c'est le contrôle des résidus qui doit le voir). */
        for (size_t k = 300; k < s->n; k++) vp_ajouter_cycles(&s->run.receivers[0].obs[k], sat, 2, 1.0);
        gc_sat gal;
        VERIFIER(plus_haut(s, 500, GC_GALILEO, &gal));
        for (size_t k = 500; k < s->n; k++) {
            vp_ajouter_cycles(&s->run.receivers[0].obs[k], gal, 1, 9.0);
            vp_ajouter_cycles(&s->run.receivers[0].obs[k], gal, 7, 7.0);
        }
        bilan avant, apres;
        VERIFIER(jouer(s, rv, 0, 300, &avant));
        VERIFIER(avant.fixees >= 280 && avant.fausses == 0);
        VERIFIER(jouer(s, rv, 300, s->n, &apres));
        VERIFIER(apres.fausses == 0 && apres.fixees >= 540);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void un_demi_cycle_sur_un_satellite_ne_donne_pas_de_fausse_fixation(void)
{
    vp_scene *s = scene(2.5, 4, 600.0);
    vp_rover2 *rv = nullptr;
    gc_sat sat;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv && plus_haut(s, 0, GC_GALILEO, &sat)) {
        for (size_t k = 0; k < s->n; k++) vp_ajouter_cycles(&s->run.receivers[0].obs[k], sat, 1, 0.5);
        bilan b;
        VERIFIER(jouer(s, rv, 0, s->n, &b));
        /* Un demi-cycle n'est pas un entier : aucun jeu d'entiers ne passe les portes, ou alors sans erreur de
         * position au-delà des seuils. */
        VERIFIER(b.fausses == 0);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void avec_six_cents_metres_de_denivele_la_troposphere_du_modele_tient_la_hauteur(void)
{
    /* Le rover est 600 m plus haut que la base, à 2,5 km : l'écart de troposphère (une quinzaine de centimètres au
     * zénith, bien plus près de l'horizon) est celui du modèle, altitude de chaque extrémité comprise. S'il était
     * faux, la hauteur le serait et les entiers ne passeraient pas. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 5, .chauffe_s = 0.0, .duree_s = 600.0, .distances_km = {2.5}, .n_rovers = 1, .relief_rover_m = 600.0};
    vp_scene *s = calloc(1, sizeof *s);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_scene_creer(&r, s) == GC_OK && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        VERIFIER(fabs(s->recepteurs[VP_N_BASES].marker.h - s->recepteurs[0].marker.h - 600.0) < 1.0);
        bilan b;
        VERIFIER(jouer(s, rv, 0, s->n, &b));
        VERIFIER(b.fixees >= 540 && b.fausses == 0 && b.rms_plan < 0.02 && b.rms_haut < 0.035);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void les_ecarts_types_annonces_sont_ceux_de_l_erreur_et_la_hauteur_est_la_moins_sure(void)
{
    vp_scene *s = scene(2.5, 6, 600.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        double base[3];
        ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
        const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES];
        size_t fixes = 0, dans3 = 0, flottantes = 0;
        double somme[3] = {0.0, 0.0, 0.0}, flot_plan = 0.0;
        for (size_t k = 0; k < s->n; k++) {
            vp_rover2_solution sol;
            VERIFIER(vp_rover2_epoque(rv, &s->run.receivers[0].obs[k], base, &rr->obs[k], &s->run.nav, rr->truth[k].t, &sol) == GC_OK);
            if (!sol.has_pos) continue;
            double d[3], enu[3], df[3], enuf[3];
            for (int z = 0; z < 3; z++) {
                d[z] = sol.pos[z] - rr->truth[k].pos[z];
                df[z] = sol.flot[z] - rr->truth[k].pos[z];
            }
            ge_geodetic_to_enu(&s->recepteurs[VP_N_BASES].marker, d, enu);
            ge_geodetic_to_enu(&s->recepteurs[VP_N_BASES].marker, df, enuf);
            if (!sol.fixe) {
                /* Solution flottante : `pos` est `flot`, et l'écart-type annoncé est celui d'une solution flottante. */
                VERIFIER(sol.pos[0] == sol.flot[0] && sol.sigma_enu[0] > 0.02 && !sol.tenue);
                flottantes++;
                continue;
            }
            fixes++;
            flot_plan += hypot(enuf[0], enuf[1]);
            for (int z = 0; z < 3; z++) somme[z] += sol.sigma_enu[z];
            /* Fixée : quelques millimètres annoncés, la hauteur moins sûre que le plan, l'erreur vraie dedans. */
            VERIFIER(sol.sigma_enu[0] > 0.0005 && sol.sigma_enu[0] < 0.02 && sol.sigma_enu[1] > 0.0005 && sol.sigma_enu[1] < 0.02);
            VERIFIER(sol.sigma_enu[2] > sol.sigma_enu[0] && sol.sigma_enu[2] > sol.sigma_enu[1] && sol.sigma_enu[2] < 0.04);
            if (fabs(enu[0]) < 3.0 * sol.sigma_enu[0] + 0.01 && fabs(enu[1]) < 3.0 * sol.sigma_enu[1] + 0.01 && fabs(enu[2]) < 3.0 * sol.sigma_enu[2] + 0.02) dans3++;
            VERIFIER(sol.ratio >= 0.0 && sol.succes >= 0.0 && sol.succes <= 1.0 && sol.n_sat >= 6 && sol.n_amb >= 6);
        }
        VERIFIER(fixes >= 540 && dans3 * 100 >= fixes * 97 && flottantes >= 3);
        /* La solution flottante accompagne la solution fixée et reste à quelques décimètres au plus. */
        if (fixes) VERIFIER(flot_plan / (double)fixes < 0.5 && somme[2] / (double)fixes > somme[0] / (double)fixes);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void la_tenue_garde_la_fixation_quand_les_portes_ne_passent_plus(void)
{
    /* À 17 km, le ratio passe et repasse sous son seuil. Avec la tenue, une fixation validée est gardée tant que le
     * même jeu d'entiers reste le meilleur et que les phases s'accordent ; sans elle, seules les époques validées
     * sont fixées. */
    uint64_t fixes[2] = {0, 0}, tenues[2] = {0, 0};
    for (int tenir = 0; tenir < 2; tenir++) {
        vp_rover2_reglages rg;
        vp_rover2_reglages_defaut(&rg);
        rg.tenir = tenir == 1;
        vp_scene *s = scene(17.0, 1, 900.0);
        vp_rover2 *rv = nullptr;
        VERIFIER(s != nullptr && vp_rover2_new(&rg, &rv) == GC_OK);
        if (s && rv) {
            bilan b;
            VERIFIER(jouer(s, rv, 0, s->n, &b));
            VERIFIER(b.fausses == 0);
            fixes[tenir] = b.fixees;
            tenues[tenir] = b.tenues;
        }
        vp_rover2_free(rv);
        if (s) vp_scene_liberer(s);
        free(s);
    }
    if (!(tenues[0] == 0 && tenues[1] > 50 && fixes[1] >= fixes[0] + tenues[1] / 2 && fixes[0] > 0))
        fprintf(stderr, "  sans tenue : %llu fixées, %llu tenues ; avec : %llu fixées, %llu tenues\n", (unsigned long long)fixes[0], (unsigned long long)tenues[0],
                (unsigned long long)fixes[1], (unsigned long long)tenues[1]);
    VERIFIER(tenues[0] == 0 && tenues[1] > 50 && fixes[1] >= fixes[0] + tenues[1] / 2 && fixes[0] > 0);
}

static void apres_un_trou_de_mesures_il_repart_a_froid(void)
{
    vp_scene *s = scene(2.5, 2, 400.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        bilan avant, apres, suite;
        VERIFIER(jouer(s, rv, 0, 200, &avant));
        VERIFIER(avant.fixees >= 170);
        /* Trente secondes sans mesures : au retour, rien n'est gardé des ambiguïtés. Il lui faut de nouveau ses
         * époques de phase continue avant de fixer. */
        VERIFIER(jouer(s, rv, 230, 400, &apres));
        VERIFIER(apres.premiere >= 3 && apres.premiere <= 25 && apres.fausses == 0 && apres.fixees >= 140);
        /* Sans trou (époques qui se suivent), la fixation est tenue sans interruption. */
        vp_rover2_oublier(rv);
        VERIFIER(jouer(s, rv, 0, 200, &avant) && jouer(s, rv, 200, 400, &suite));
        VERIFIER(suite.premiere == 0 && suite.fixees >= 195);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

/* Ne garde, dans les mesures du rover, que les `n` satellites GPS les plus hauts à la première époque. */
static void garder_les_plus_hauts(vp_scene *s, size_t n)
{
    ge_receiver_run *rr = &s->run.receivers[VP_N_BASES];
    const ge_epoch_truth *t = &rr->truth[0];
    gc_sat gardes[32];
    size_t ng = 0;
    bool pris[64] = {false};
    while (ng < n && ng < 32) {
        size_t meilleur = SIZE_MAX;
        for (size_t i = 0; i < t->n_sats && i < 64; i++)
            if (!pris[i] && t->sats[i].sat.sys == GC_GPS && (meilleur == SIZE_MAX || t->sats[i].el > t->sats[meilleur].el)) meilleur = i;
        if (meilleur == SIZE_MAX) break;
        pris[meilleur] = true;
        gardes[ng++] = t->sats[meilleur].sat;
    }
    for (size_t k = 0; k < rr->n; k++) {
        ge_epoch_obs *e = &rr->obs[k];
        size_t garde = 0;
        for (size_t i = 0; i < e->n_sats; i++) {
            bool dedans = false;
            for (size_t q = 0; q < ng; q++) dedans = dedans || (gardes[q].sys == e->sats[i].sat.sys && gardes[q].prn == e->sats[i].sat.prn);
            if (!dedans) {
                ge_sat_obs_free(&e->sats[i]);
                continue;
            }
            if (garde != i) {
                e->sats[garde] = e->sats[i];
                memset(&e->sats[i], 0, sizeof e->sats[i]);
            }
            garde++;
        }
        e->n_sats = garde;
    }
}

static void avec_cinq_satellites_il_ne_fixe_pas_avec_six_il_fixe(void)
{
    /* Porte gelée sur le jeu de mise au point réel : six satellites au moins pour fixer. */
    for (size_t n = 5; n <= 6; n++) {
        vp_scene *s = scene(2.5, 2, 300.0);
        vp_rover2 *rv = nullptr;
        VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
        if (s && rv) {
            garder_les_plus_hauts(s, n);
            bilan b;
            VERIFIER(jouer(s, rv, 0, s->n, &b));
            VERIFIER(b.positions >= 290 && b.fausses == 0);
            if (n == 5) VERIFIER(b.fixees == 0);
            else VERIFIER(b.fixees >= 200);
        }
        vp_rover2_free(rv);
        if (s) vp_scene_liberer(s);
        free(s);
    }
    /* Le réglage se change : avec cinq satellites admis, il fixe. */
    vp_rover2_reglages rg;
    vp_rover2_reglages_defaut(&rg);
    VERIFIER(rg.sats_min == 6);
    rg.sats_min = 5;
    vp_scene *s = scene(2.5, 2, 300.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(&rg, &rv) == GC_OK);
    if (s && rv) {
        garder_les_plus_hauts(s, 5);
        bilan b;
        VERIFIER(jouer(s, rv, 0, s->n, &b));
        VERIFIER(b.fixees >= 100 && b.fausses == 0);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void sans_assez_de_satellites_il_ne_rend_rien_et_les_arguments_nuls_sont_refuses(void)
{
    vp_scene *s = scene(2.5, 2, 30.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        double base[3];
        ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
        const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES];
        vp_rover2_solution sol;
        ge_epoch_obs vide = {.t = rr->truth[0].t};
        VERIFIER(vp_rover2_epoque(rv, &vide, base, &rr->obs[0], &s->run.nav, rr->truth[0].t, &sol) == GC_OK && !sol.has_pos && !sol.fixe);
        VERIFIER(vp_rover2_epoque(rv, nullptr, base, &rr->obs[0], &s->run.nav, rr->truth[0].t, &sol) == GC_ERR_NULL);
        VERIFIER(vp_rover2_epoque(nullptr, &vide, base, &rr->obs[0], &s->run.nav, rr->truth[0].t, &sol) == GC_ERR_NULL);
        /* Quatre satellites seulement : pas de position. */
        ge_epoch_obs peu = s->run.receivers[0].obs[1];
        peu.n_sats = 4;
        VERIFIER(vp_rover2_epoque(rv, &peu, base, &rr->obs[1], &s->run.nav, rr->truth[1].t, &sol) == GC_OK && !sol.has_pos);
    }
    VERIFIER(vp_rover2_new(nullptr, nullptr) == GC_ERR_NULL);
    vp_rover2_free(rv);
    vp_rover2_free(nullptr);
    vp_rover2_oublier(nullptr);
    if (s) vp_scene_liberer(s);
    free(s);
}

/* Scène à quatre constellations, un rover sous trois profils (GE, GEC, GER) tirés des mêmes mesures. */
static vp_scene *scene_profils(double distance_km, uint64_t graine, double duree_s)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = graine, .chauffe_s = 0.0, .duree_s = duree_s, .distances_km = {distance_km}, .n_rovers = 1,
                           .systemes = VP_SYS_TOUT};
    if (vp_profils_lire("GE,GEC,GER", r.profils_liste, &r.n_profils) != GC_OK) return nullptr;
    vp_scene *s = calloc(1, sizeof *s);
    if (s && vp_scene_creer(&r, s) != GC_OK) {
        free(s);
        s = nullptr;
    }
    return s;
}

static void beidou_se_fixe_glonass_reste_flottant(void)
{
    vp_scene *s = scene_profils(2.5, 2, 600.0);
    vp_rover2 *rv[3] = {nullptr, nullptr, nullptr};
    VERIFIER(s != nullptr);
    for (int p = 0; p < 3; p++) VERIFIER(vp_rover2_new(nullptr, &rv[p]) == GC_OK);
    if (s && rv[0] && rv[1] && rv[2]) {
        double base[3];
        ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
        size_t fixees[3] = {0}, fausses = 0, plus_d_ambiguites = 0, plus_de_sats = 0, juges = 0;
        for (size_t k = 0; k < s->n; k++) {
            vp_rover2_solution sol[3];
            for (int p = 0; p < 3; p++) {
                const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + (size_t)p];
                VERIFIER(vp_rover2_epoque(rv[p], &s->run.receivers[0].obs[k], base, &rr->obs[k], &s->run.nav, rr->truth[k].t, &sol[p]) == GC_OK);
                VERIFIER(sol[p].has_pos);
                if (!sol[p].fixe) continue;
                fixees[p]++;
                double d[3], enu[3];
                for (int z = 0; z < 3; z++) d[z] = sol[p].pos[z] - rr->truth[k].pos[z];
                ge_geodetic_to_enu(&s->recepteurs[VP_N_BASES + (size_t)p].marker, d, enu);
                if (hypot(enu[0], enu[1]) > 0.05 || fabs(enu[2]) > 0.10) fausses++;
            }
            if (k < 30) continue; /* les arcs s'établissent */
            juges++;
            /* GLONASS : des satellites de plus, aucune ambiguïté candidate de plus. */
            VERIFIER(sol[2].n_amb == sol[0].n_amb);
            if (sol[2].n_sat >= sol[0].n_sat + 4) plus_de_sats++;
            /* BeiDou : des satellites et des ambiguïtés candidates de plus. */
            if (sol[1].n_amb >= sol[0].n_amb + 2 && sol[1].n_sat >= sol[0].n_sat + 4) plus_d_ambiguites++;
        }
        /* (Un satellite BeiDou qui passe sous le masque de fixation retire ses deux ambiguïtés : presque toutes les époques.) */
        VERIFIER(plus_de_sats == juges && plus_d_ambiguites * 100 >= juges * 95);
        VERIFIER(fausses == 0 && fixees[0] >= 570 && fixees[1] + 5 >= fixees[0] && fixees[2] + 5 >= fixees[0]);
    }
    for (int p = 0; p < 3; p++) vp_rover2_free(rv[p]);
    if (s) vp_scene_liberer(s);
    free(s);
}

/* Fixées et fausses du rover GEC (récepteur 1 de la scène à profils) avec les réglages donnés. */
static bool jouer_gec(const vp_scene *s, const vp_rover2_reglages *rg, size_t *fixees, size_t *fausses)
{
    vp_rover2 *rv = nullptr;
    if (vp_rover2_new(rg, &rv) != GC_OK) return false;
    double base[3];
    ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + 1];
    *fixees = *fausses = 0;
    bool ok = true;
    for (size_t k = 0; k < s->n && ok; k++) {
        vp_rover2_solution sol;
        ok = vp_rover2_epoque(rv, &s->run.receivers[0].obs[k], base, &rr->obs[k], &s->run.nav, rr->truth[k].t, &sol) == GC_OK;
        if (!ok || !sol.fixe) continue;
        (*fixees)++;
        double d[3], enu[3];
        for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k].pos[z];
        ge_geodetic_to_enu(&s->recepteurs[VP_N_BASES + 1].marker, d, enu);
        if (hypot(enu[0], enu[1]) > 0.05 || fabs(enu[2]) > 0.10) (*fausses)++;
    }
    vp_rover2_free(rv);
    return ok;
}

static void si_beidou_empeche_la_fixation_le_repli_sur_gps_et_galileo_fixe_quand_meme(void)
{
    /* Les phases BeiDou du rover sont décalées de 0,4 cycle sur un satellite sur deux (un récepteur qui suivrait mal
     * ce signal) : leurs ambiguïtés ne sont plus entières entre elles. L'essai avec BeiDou ne passe pas les portes ;
     * le repli sur les seules ambiguïtés du GPS et de Galileo fixe, sans fausse fixation. Sans le repli, le rover
     * fixe bien moins. */
    vp_scene *s = scene_profils(2.5, 2, 600.0);
    VERIFIER(s != nullptr);
    if (s) {
        ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + 1];
        size_t touches = 0;
        for (size_t k = 0; k < s->n; k++)
            for (size_t i = 0; i < rr->obs[k].n_sats; i++) {
                ge_sat_obs *so = &rr->obs[k].sats[i];
                if (so->sat.sys != GC_BEIDOU || so->sat.prn % 2 == 0) continue;
                for (size_t q = 0; q < so->n_signals; q++)
                    if (so->signals[q].has_phase) so->signals[q].phase += 0.4;
                touches++;
            }
        VERIFIER(touches > 1000);
        vp_rover2_reglages avec, sans;
        vp_rover2_reglages_defaut(&avec);
        vp_rover2_reglages_defaut(&sans);
        sans.beidou_repli = false;
        VERIFIER(avec.beidou_entiers && avec.beidou_repli && !avec.beidou_geo_entiers && avec.glonass_code_facteur == 2.0);
        size_t fa, xa, fs, xs;
        VERIFIER(jouer_gec(s, &avec, &fa, &xa) && jouer_gec(s, &sans, &fs, &xs));
        if (!(fa >= 500 && xa == 0 && fs + 100 < fa)) fprintf(stderr, "  avec le repli : %zu fixées, %zu fausses ; sans : %zu fixées, %zu fausses\n", fa, xa, fs, xs);
        VERIFIER(fa >= 500 && xa == 0 && fs + 100 < fa);
        /* Entiers de BeiDou non cherchés du tout : comme un rover GPS + Galileo aidé par des phases flottantes. */
        vp_rover2_reglages flot;
        vp_rover2_reglages_defaut(&flot);
        flot.beidou_entiers = false;
        size_t ff, xf;
        VERIFIER(jouer_gec(s, &flot, &ff, &xf) && ff >= 500 && xf == 0);
        vp_scene_liberer(s);
    }
    free(s);
}

static void glonass_sans_canal_de_frequence_est_ecarte(void)
{
    /* Sans canal de fréquence, la longueur d'onde d'un satellite GLONASS est inconnue : il n'entre pas dans le calcul. */
    vp_scene *s = scene_profils(2.5, 2, 120.0);
    vp_rover2 *ra = nullptr, *rb = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &ra) == GC_OK && vp_rover2_new(nullptr, &rb) == GC_OK);
    if (s && ra && rb) {
        double base[3];
        ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
        ge_receiver_run *ge = &s->run.receivers[VP_N_BASES], *ger = &s->run.receivers[VP_N_BASES + 2];
        for (size_t k = 0; k < s->n; k++) {
            for (size_t i = 0; i < ger->obs[k].n_sats; i++) ger->obs[k].sats[i].has_glo_channel = false;
            for (size_t i = 0; i < s->run.receivers[0].obs[k].n_sats; i++) s->run.receivers[0].obs[k].sats[i].has_glo_channel = false;
            vp_rover2_solution a, b;
            VERIFIER(vp_rover2_epoque(ra, &s->run.receivers[0].obs[k], base, &ge->obs[k], &s->run.nav, ge->truth[k].t, &a) == GC_OK);
            VERIFIER(vp_rover2_epoque(rb, &s->run.receivers[0].obs[k], base, &ger->obs[k], &s->run.nav, ger->truth[k].t, &b) == GC_OK);
            /* Le rover GER sans canal vaut le rover GE, exactement. */
            VERIFIER(a.has_pos == b.has_pos && a.n_sat == b.n_sat && a.fixe == b.fixe && memcmp(a.pos, b.pos, sizeof a.pos) == 0);
        }
    }
    vp_rover2_free(ra);
    vp_rover2_free(rb);
    if (s) vp_scene_liberer(s);
    free(s);
}

static void une_pseudo_distance_demesuree_est_ecartee_sans_bloquer_le_calcul(void)
{
    /* Trouvé par le fuzz (29/11/2026) : une pseudo-distance GLONASS de −1e300 m mettait l'instant d'émission à
     * des années de l'éphéméride, et l'intégration pas à pas de l'orbite GLONASS ne finissait jamais. Sans la
     * garde de distance_sat, cet essai ne rend pas la main. */
    static const double folles[] = {-1e300, 1e300, INFINITY, -INFINITY, NAN, 4.0e9};
    vp_scene *s = scene_profils(2.5, 2, 60.0);
    vp_rover2 *rv = nullptr;
    VERIFIER(s != nullptr && vp_rover2_new(nullptr, &rv) == GC_OK);
    if (s && rv) {
        double base[3];
        ge_geodetic_to_ecef(s->recepteurs[0].marker, base);
        ge_receiver_run *ger = &s->run.receivers[VP_N_BASES + 2];
        size_t touches = 0;
        for (size_t k = 0; k < s->n; k++) {
            /* À chaque époque, un satellite de chaque constellation reçoit une pseudo-distance folle, tour à tour
             * au rover et à la base. */
            ge_epoch_obs *o = k % 2 ? &ger->obs[k] : &s->run.receivers[0].obs[k];
            bool vu[8] = {false};
            for (size_t i = 0; i < o->n_sats; i++) {
                unsigned sys = (unsigned)o->sats[i].sat.sys % 8u;
                if (vu[sys] || o->sats[i].n_signals == 0) continue;
                vu[sys] = true;
                for (size_t q = 0; q < o->sats[i].n_signals; q++) o->sats[i].signals[q].code = folles[(k / 2 + sys) % 6];
                touches++;
            }
            vp_rover2_solution sol;
            VERIFIER(vp_rover2_epoque(rv, &s->run.receivers[0].obs[k], base, &ger->obs[k], &s->run.nav, ger->truth[k].t, &sol) == GC_OK);
            if (sol.has_pos) VERIFIER(isfinite(sol.pos[0]) && isfinite(sol.pos[1]) && isfinite(sol.pos[2]));
            /* Les autres satellites suffisent : le rover continue de rendre une position, à moins de 5 m du vrai. */
            if (k >= 5) {
                VERIFIER(sol.has_pos);
                double d = 0.0;
                for (int c = 0; c < 3; c++) d += (sol.pos[c] - ger->truth[k].pos[c]) * (sol.pos[c] - ger->truth[k].pos[c]);
                if (sol.has_pos) VERIFIER(sqrt(d) < 5.0);
            }
        }
        VERIFIER(touches >= 3 * s->n);
    }
    vp_rover2_free(rv);
    if (s) vp_scene_liberer(s);
    free(s);
}

int main(void)
{
    ESSAI(les_entiers_sont_retrouves_sous_une_covariance_tres_correlee);
    ESSAI(la_recherche_rend_les_deux_meilleurs_candidats_et_leurs_distances);
    ESSAI(sur_une_ligne_de_base_courte_il_fixe_vite_tient_et_ne_se_trompe_pas);
    ESSAI(a_dix_sept_kilometres_il_fixe_encore_sans_fausse_fixation);
    ESSAI(un_saut_de_cycle_non_annonce_est_vu_et_ne_fait_pas_de_fausse_fixation);
    ESSAI(un_demi_cycle_sur_un_satellite_ne_donne_pas_de_fausse_fixation);
    ESSAI(avec_six_cents_metres_de_denivele_la_troposphere_du_modele_tient_la_hauteur);
    ESSAI(les_ecarts_types_annonces_sont_ceux_de_l_erreur_et_la_hauteur_est_la_moins_sure);
    ESSAI(la_tenue_garde_la_fixation_quand_les_portes_ne_passent_plus);
    ESSAI(apres_un_trou_de_mesures_il_repart_a_froid);
    ESSAI(avec_cinq_satellites_il_ne_fixe_pas_avec_six_il_fixe);
    ESSAI(sans_assez_de_satellites_il_ne_rend_rien_et_les_arguments_nuls_sont_refuses);
    ESSAI(beidou_se_fixe_glonass_reste_flottant);
    ESSAI(si_beidou_empeche_la_fixation_le_repli_sur_gps_et_galileo_fixe_quand_meme);
    ESSAI(glonass_sans_canal_de_frequence_est_ecarte);
    ESSAI(une_pseudo_distance_demesuree_est_ecartee_sans_bloquer_le_calcul);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
