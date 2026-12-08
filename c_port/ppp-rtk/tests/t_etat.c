/* Essais de bout en bout de l'état du réseau et de la station virtuelle d'état (pr_etat), sur la scène
 * simulée du banc de VBS+ : sept bases, un rover dont la position vraie est connue. Les mesures des bases
 * passent par le cœur réseau et le niveau commun des ambiguïtés ; l'état est estimé à chaque époque ; la
 * station virtuelle d'état est fabriquée à la position du rover et passée à la session, puis au rover
 * d'évaluation (la ligne de base du dépôt), comme dans le banc. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_netrtk.h"
#include "ppp_rtk/pr_etat.h"
#include "ppp_rtk/pr_message.h"
#include "vbs_plus/vp_niveau.h"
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

typedef struct {
    size_t epoques, servies, fixees, fausses;
    double pire_plan_m, pire_haut_m, sigma_iono_max_m, hors_km;
    size_t sats_min, sats_max;
    /* Passage par les messages. */
    size_t octets, epoques_relues, refiges, hors_champ;
    double ecart_phase_cycles, ecart_code_m; /* station relue contre station directe : part non entière de la phase, code */
    uint64_t defauts;
} bilan;

/* Joue la scène : de `debut` à la fin, le rover reçoit la station virtuelle d'état. `sans` : base tenue
 * hors de l'état (SIZE_MAX : aucune). `messages` : l'état passe par les messages du flux (encodés, puis
 * relus), et c'est de l'état relu que la station du rover est fabriquée. */
static bool jouer(const vp_reglages_scene *rs, size_t debut, size_t sans, bool messages, bilan *out)
{
    *out = (bilan){.sats_min = 999};
    static vp_scene s;
    if (vp_scene_creer(rs, &s) != GC_OK) return false;
    double reperes[VP_N_BASES][3], rover[3];
    ge_net_station st[VP_N_BASES];
    for (size_t k = 0; k < VP_N_BASES; k++) {
        ge_geodetic_to_ecef(s.recepteurs[k].marker, reperes[k]);
        ge_net_station_new(&st[k], s.recepteurs[k].name.s, s.recepteurs[k].name.len, reperes[k]);
    }
    ge_geodetic geo = s.recepteurs[VP_N_BASES].marker;
    ge_geodetic_to_ecef(geo, rover);
    ge_net_config ncfg;
    ge_net_config_default(&ncfg);
    ge_net_core core;
    vp_niveau *niveau = nullptr;
    vp_session *session = nullptr;
    vp_reglages_niveau rn;
    vp_reglages_niveau_defaut(&rn);
    pr_reglages_etat re;
    pr_reglages_modele rm;
    pr_reglages_etat_defaut(&re);
    pr_reglages_modele_defaut(&rm);
    bool ok = ge_net_core_new(&core, &ncfg, st, VP_N_BASES) == GC_OK;
    ok = ok && vp_niveau_creer(&niveau, &rn, VP_N_BASES) == GC_OK && vp_session_creer(&session) == GC_OK;
    pr_etat *etat = malloc(sizeof *etat), *relu = malloc(sizeof *relu);
    pr_diffusion *diffusion = nullptr;
    pr_reception *reception = nullptr;
    ok = ok && relu && pr_diffusion_creer(&diffusion) == GC_OK && pr_reception_creer(&reception) == GC_OK;
    /* Écart entier (cycles) entre la station relue et la station directe, par satellite et signal : il doit
     * rester le même tant que le compteur de discontinuité ne bouge pas. */
    struct {
        gc_sat sat;
        gc_signal sig;
        double entier;
        uint32_t serie;
    } suivi[256];
    size_t n_suivi = 0;
    ge_baseline ligne;
    bool has_ligne = false;
    const ge_receiver_run *rr = &s.run.receivers[VP_N_BASES];
    for (size_t k = 0; ok && etat && k < s.n; k++) {
        const ge_epoch_obs *bases[VP_N_BASES];
        bool utiles[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) {
            bases[q] = q == sans ? nullptr : vp_scene_base(&s, q, k);
            utiles[q] = bases[q] != nullptr;
        }
        ge_epoch te = rr->truth[k].t;
        ge_net_epoch ep = {0};
        ok = ge_net_core_process(&core, te, bases, VP_N_BASES, &s.run.nav, &ep) == GC_OK;
        ok = ok && vp_niveau_epoque(niveau, &core, &ep, bases, VP_N_BASES, &s.run.nav, (double)k) == GC_OK;
        if (ok && k >= debut) {
            out->epoques++;
            size_t pivot = sans == 1 ? 2 : 1;
            int rc = pr_etat_estimer(&re, &rm, &core, bases, utiles, VP_N_BASES, niveau, &s.run.nav, pivot, etat);
            ge_epoch_obs station = {0};
            pr_station_info info = {0};
            if (rc == GC_OK) rc = pr_etat_station(&re, &rm, etat, &s.run.nav, niveau, rover, &station, &info);
            if (rc < 0) ok = false;
            if (rc == GC_OK && messages) {
                uint8_t *octets = nullptr;
                size_t n_octets = 0;
                pr_diffusion_bilan bd;
                ok = pr_diffusion_encoder(diffusion, etat, &octets, &n_octets, &bd) == GC_OK;
                ok = ok && pr_reception_pousser(reception, octets, n_octets) == GC_OK;
                free(octets);
                out->octets += n_octets;
                out->refiges += bd.n_refiges;
                out->hors_champ += bd.n_hors_champ;
                ge_epoch_obs relue = {0};
                if (ok && pr_reception_etat(reception, relu)) {
                    out->epoques_relues++;
                    int rr2 = pr_etat_station(&re, &rm, relu, &s.run.nav, niveau, rover, &relue, nullptr);
                    if (rr2 < 0) ok = false;
                    if (rr2 == GC_OK) {
                        for (size_t i = 0; i < relue.n_sats; i++) {
                            const ge_sat_obs *dir = ge_epoch_obs_sat(&station, relue.sats[i].sat);
                            size_t ks = 0;
                            while (ks < relu->n_sats && gc_sat_cmp(relu->sats[ks].sat, relue.sats[i].sat) != 0) ks++;
                            for (size_t q = 0; dir && ks < relu->n_sats && q < relue.sats[i].n_signals; q++) {
                                const ge_obs_signal *v = &relue.sats[i].signals[q], *x = ge_sat_obs_signal(dir, v->sig);
                                if (!x) continue;
                                double d = v->phase - x->phase, n = round(d);
                                out->ecart_phase_cycles = fmax(out->ecart_phase_cycles, fabs(d - n));
                                if (v->has_code && x->has_code) out->ecart_code_m = fmax(out->ecart_code_m, fabs(v->code - x->code));
                                uint32_t serie = 0;
                                for (size_t k = 0; k < relu->sats[ks].n_sig; k++)
                                    if (gc_signal_eq(relu->sats[ks].sig[k], v->sig)) serie = relu->sats[ks].serie[k];
                                size_t z = 0;
                                while (z < n_suivi && !(gc_sat_cmp(suivi[z].sat, relue.sats[i].sat) == 0 && gc_signal_eq(suivi[z].sig, v->sig))) z++;
                                if (z == n_suivi && n_suivi < 256) {
                                    suivi[n_suivi].sat = relue.sats[i].sat;
                                    suivi[n_suivi].sig = v->sig;
                                    suivi[n_suivi].entier = n;
                                    suivi[n_suivi].serie = serie;
                                    n_suivi++;
                                } else if (z < n_suivi) {
                                    /* Même compteur : le même entier, sinon la phase relue a sauté sans le dire. */
                                    if (suivi[z].serie == serie && suivi[z].entier != n) out->defauts++;
                                    suivi[z].entier = n;
                                    suivi[z].serie = serie;
                                }
                            }
                        }
                        /* Le rover reçoit la station fabriquée depuis l'état relu. */
                        ge_epoch_obs_free(&station);
                        station = relue;
                        relue = (ge_epoch_obs){0};
                    } else {
                        rc = GC_NONE;
                    }
                } else {
                    rc = GC_NONE;
                }
                ge_epoch_obs_free(&relue);
                if (rc != GC_OK) ge_epoch_obs_free(&station);
            }
            if (rc == GC_OK) {
                vp_emission em;
                ok = vp_session_emettre(session, niveau, pivot, 4, (double)k, &station, &em) == GC_OK;
                if (ok && station.n_sats >= 5) {
                    out->servies++;
                    out->sats_min = station.n_sats < out->sats_min ? station.n_sats : out->sats_min;
                    out->sats_max = station.n_sats > out->sats_max ? station.n_sats : out->sats_max;
                    out->sigma_iono_max_m = fmax(out->sigma_iono_max_m, info.sigma_iono_max_m);
                    out->hors_km = fmax(out->hors_km, info.hors_km);
                    if (!has_ligne) {
                        ge_baseline_config cfg;
                        ge_baseline_config_default(&cfg);
                        cfg.ppp.mode = (ge_pos_mode){.kind = GE_POS_KINEMATIC, .q = 1500.0};
                        if (cfg.ppp.has_ar) {
                            cfg.ppp.ar.min_arc_epochs = 10;
                            cfg.ppp.ar.max_var_cycles2 = 1.0;
                        }
                        has_ligne = ge_baseline_new(&ligne, &cfg, rover) == GC_OK;
                        ok = has_ligne;
                    }
                    ge_ppp_solution sol;
                    ge_ppp_error err;
                    int rb = ok ? ge_baseline_process_pair(&ligne, &station, &rr->obs[k], &s.run.nav, &sol, &err) : GC_NONE;
                    if (rb == GC_OK) {
                        double d[3], enu[3];
                        for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k].pos[z];
                        ge_geodetic_to_enu(&geo, d, enu);
                        if (sol.fixed) {
                            out->fixees++;
                            double plan = hypot(enu[0], enu[1]);
                            out->pire_plan_m = fmax(out->pire_plan_m, plan);
                            out->pire_haut_m = fmax(out->pire_haut_m, fabs(enu[2]));
                            if (plan > 0.05 || fabs(enu[2]) > 0.10) out->fausses++;
                        }
                        ge_ppp_solution_free(&sol);
                    } else if (rb != GC_ERR_DOMAIN) {
                        ok = rb == GC_NONE;
                    }
                }
                ge_epoch_obs_free(&station);
            }
        }
        ge_net_epoch_free(&ep);
    }
    if (has_ligne) ge_baseline_free(&ligne);
    free(etat);
    free(relu);
    if (reception) out->defauts += pr_reception_cumuls(reception)->crc_faux + pr_reception_cumuls(reception)->illisibles + pr_reception_cumuls(reception)->epoques_incompletes;
    pr_diffusion_liberer(diffusion);
    pr_reception_liberer(reception);
    vp_session_liberer(session);
    vp_niveau_liberer(niveau);
    ge_net_core_free(&core);
    vp_scene_liberer(&s);
    if (getenv("PR_DEBUG"))
        fprintf(stderr, "    %zu époques, %zu servies, %zu fixées, %zu fausses ; pire %.3f m en plan, %.3f m en hauteur ; satellites %zu à %zu ; sigma iono max %.4f m ; hors du réseau %.1f km\n",
                out->epoques, out->servies, out->fixees, out->fausses, out->pire_plan_m, out->pire_haut_m, out->sats_min, out->sats_max,
                out->sigma_iono_max_m, out->hors_km);
    if (getenv("PR_DEBUG") && messages)
        fprintf(stderr, "    messages : %zu octets en %zu époques relues (%.0f octets/s) ; %zu satellites refigés, %zu hors champ ; écart de phase %.5f cycle, de code %.4f m ; défauts %llu\n",
                out->octets, out->epoques_relues, out->epoques_relues ? (double)out->octets / (double)out->epoques_relues : 0.0, out->refiges, out->hors_champ,
                out->ecart_phase_cycles, out->ecart_code_m, (unsigned long long)out->defauts);
    return ok;
}

/* Dans le réseau, par temps calme : la station d'état sert le rover et il fixe juste. */
static void dans_le_reseau_la_station_d_etat_sert_le_rover_et_il_fixe_juste(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 1500.0,
                           .distances_km = {12.5}, .n_rovers = 1};
    bilan b;
    VERIFIER(jouer(&r, 900, SIZE_MAX, false, &b));
    /* Le rover part à 900 s (à froid) : il fixe après une à deux minutes, et ne se trompe pas. */
    VERIFIER(b.epoques == 600 && b.servies == 600 && b.fixees > 350 && b.fausses == 0);
    VERIFIER(b.pire_plan_m < 0.03 && b.pire_haut_m < 0.05 && b.sats_min >= 10 && b.hors_km == 0.0);
}

/* Dans un trou du réseau, à plus de 50 km de toute base (la base centrale n'existe pas, maille de 95 km) :
 * le VBS+ n'y sert que le code. La station d'état, elle, existe. */
static void dans_un_trou_a_plus_de_50_km_de_toute_base_la_station_d_etat_existe(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 95.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 1500.0,
                           .distances_km = {5.0}, .n_rovers = 1, .sans_centre = true};
    bilan b;
    VERIFIER(jouer(&r, 900, SIZE_MAX, false, &b));
    VERIFIER(b.epoques == 600 && b.servies == 600 && b.fixees > 350 && b.fausses == 0);
    /* L'incertitude annoncée de l'ionosphère y est plus grande qu'au milieu de bases proches, mais sous la limite. */
    VERIFIER(b.pire_plan_m < 0.04 && b.pire_haut_m < 0.06 && b.sigma_iono_max_m > 0.02 && b.sigma_iono_max_m < 0.049);
}

/* L'état passe par les messages du flux (IGS SSR pour les horloges et les biais, messages privés pour
 * l'atmosphère) : relu, il redonne la même station virtuelle, à un nombre entier de cycles près par signal
 * (constant tant que le compteur de discontinuité ne bouge pas) et à la résolution des champs. Le rover
 * servi par l'état relu fixe comme avec l'état direct. */
static void l_etat_passe_par_les_messages_du_flux_et_sert_le_rover_de_la_meme_facon(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 1, .chauffe_s = 0.0, .duree_s = 1500.0,
                           .distances_km = {12.5}, .n_rovers = 1};
    bilan direct, relu;
    VERIFIER(jouer(&r, 900, SIZE_MAX, false, &direct));
    VERIFIER(jouer(&r, 900, SIZE_MAX, true, &relu));
    VERIFIER(relu.epoques_relues == 600 && relu.defauts == 0 && relu.hors_champ == 0);
    /* Phase : 0,1 mm de résolution sur l'horloge, le biais et l'ionosphère ; code : 1 cm sur le biais. */
    VERIFIER(relu.ecart_phase_cycles < 0.005 && relu.ecart_code_m < 0.02);
    VERIFIER(relu.servies == direct.servies && relu.fausses == 0);
    VERIFIER(relu.fixees + 30 > direct.fixees && relu.fixees < direct.fixees + 30);
    /* Débit : quelques centaines d'octets par seconde pour toute la région. */
    VERIFIER(relu.octets / relu.epoques_relues > 300 && relu.octets / relu.epoques_relues < 2500);
}

int main(void)
{
    ESSAI(dans_le_reseau_la_station_d_etat_sert_le_rover_et_il_fixe_juste);
    ESSAI(dans_un_trou_a_plus_de_50_km_de_toute_base_la_station_d_etat_existe);
    ESSAI(l_etat_passe_par_les_messages_du_flux_et_sert_le_rover_de_la_meme_facon);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
