/* Essais du détecteur d'interférences et de leurres (src/vp_brouillage.c) et des scénarios posés sur les mesures
 * (banc/vp_perturber.c). Tout est simulé : aucune émission radio, aucun récepteur réel. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "vbs_plus/vp_brouillage.h"
#include "vp_perturber.h"
#include "vp_scene.h"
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

#define PI 3.14159265358979323846
#define N_EPOQUES 4800 /* quatre-vingts minutes : soixante-dix avant l'événement (le détecteur a fini d'apprendre), puis dix */
#define DEBUT 4200

/* Une station simulée calme, partagée par tous les essais (elle n'est jamais modifiée : chaque essai en prend une copie). */
static vp_scene *scene;
static const ge_epoch_obs *origine;
static const ge_epoch_truth *verite;
static double position[3];

static bool copier_epoque(const ge_epoch_obs *e, ge_epoch_obs *out)
{
    *out = (ge_epoch_obs){.t = e->t, .station_id = e->station_id};
    for (size_t i = 0; i < e->n_sats; i++) {
        ge_sat_obs so = {.sat = e->sats[i].sat, .has_glo_channel = e->sats[i].has_glo_channel, .glo_channel = e->sats[i].glo_channel};
        bool ok = true;
        for (size_t q = 0; q < e->sats[i].n_signals && ok; q++) ok = ge_sat_obs_push(&so, &e->sats[i].signals[q]) == GC_OK;
        if (ok) ok = ge_epoch_obs_push(out, &so) == GC_OK;
        ge_sat_obs_free(&so);
        if (!ok) return false;
    }
    return true;
}

static ge_epoch_obs *copie(void)
{
    ge_epoch_obs *c = calloc(N_EPOQUES, sizeof *c);
    if (!c) return nullptr;
    for (size_t k = 0; k < N_EPOQUES; k++)
        if (!copier_epoque(&origine[k], &c[k])) {
            for (size_t j = 0; j <= k; j++) ge_epoch_obs_free(&c[j]);
            free(c);
            return nullptr;
        }
    return c;
}

static void liberer(ge_epoch_obs *c)
{
    if (!c) return;
    for (size_t k = 0; k < N_EPOQUES; k++) ge_epoch_obs_free(&c[k]);
    free(c);
}

/* Ce que le détecteur a dit d'un passage. */
typedef struct {
    bool alarme_avant;    /* état non sain avant le début de l'événement */
    size_t k_detecte;     /* première époque non saine à partir du début (SIZE_MAX : jamais) */
    vp_br_cause cause;    /* à cette époque */
    vp_br_etat etat_max;  /* pire état à partir du début */
    size_t k_retour;      /* première époque saine après la fin de l'événement (SIZE_MAX : jamais) */
    bool milliseconde;    /* un saut d'une milliseconde entière a été reconnu */
    size_t tenue;         /* époques non saines entre le début et la fin de l'événement */
    double s_min, cp_max, h_max, r_code_max, r_phase_max; /* extrêmes des indicateurs à partir du début */
} passage;

/* Change l'horloge de toutes les éphémérides d'un satellite (une autre éphéméride, qui déplace la distance calculée
 * de `marche_m`) ; `sauve` garde les valeurs d'origine, ou les rend si `rendre`. */
#define N_EPH_MAX 64
static void changer_ephemerides(gc_sat sat, double marche_m, double sauve[N_EPH_MAX], bool rendre)
{
    size_t n = 0;
    for (size_t i = 0; i < scene->run.nav.n_lists; i++) {
        ge_nav_list *l = &scene->run.nav.lists[i];
        if (gc_sat_cmp(l->sat, sat) != 0) continue;
        for (size_t j = 0; j < l->n && n < N_EPH_MAX; j++, n++) {
            double *horloge = l->list[j].glonass ? &l->list[j].g.taun : &l->list[j].k.af0;
            if (rendre) {
                *horloge = sauve[n];
            } else {
                sauve[n] = *horloge;
                *horloge += (l->list[j].glonass ? 1.0 : -1.0) * marche_m / GC_C;
            }
        }
    }
}
/* Si `eph_k` est une époque du passage, l'éphéméride de `eph_sat` change à cette époque (marche de 2 m). */
static size_t eph_k = SIZE_MAX;
static gc_sat eph_sat;
/* Réglages du passage, si l'essai ne veut pas ceux par défaut. */
static const vp_reglages_brouillage *reglages_essai = nullptr;

static passage jouer(const ge_epoch_obs *obs, size_t debut, size_t fin)
{
    passage p = {.k_detecte = SIZE_MAX, .k_retour = SIZE_MAX, .s_min = 0.0};
    double eph_sauve[N_EPH_MAX];
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    if (reglages_essai) r = *reglages_essai;
    /* Réglages par défaut : le code et la phase du simulateur sont plus bruités que ceux d'un récepteur géodésique
     * réel (code 1,0 à 1,4 m d'une époque à l'autre, phase sans géométrie 5 à 13 mm), au-dessus des minimums. C'est
     * le niveau appris sur la station avant l'événement qui porte les seuils. */
    vp_brouillage *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK);
    if (!b) return p;
    for (size_t k = 0; k < N_EPOQUES; k++) {
        vp_br_sortie s;
        if (k == eph_k) changer_ephemerides(eph_sat, 2.0, eph_sauve, false);
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &obs[k], &scene->run.nav, &s) == GC_OK);
        if (k < debut) {
            if (s.etat != VP_BR_SAIN) {
                if (!p.alarme_avant && getenv("VP_ESSAI_BAVARD"))
                    fprintf(stderr, "  alarme à l'époque %zu : %s ; dépassements %#x ; S %.2f ; perdus %.2f ; sauts %.2f ; bruit code %.3f, phase %.4f ; commun %.3f ; horloge %.3f ; résidu code %.3f, phase %.3f ; %zu satellites\n",
                            k, VP_BR_CAUSES[s.cause], s.depassements, s.s_chute_db, s.n_perdus_part, s.n_sauts_part, s.c_bruit_code_m, s.c_bruit_phase_m, s.c_commun_m, s.h_saut_m, s.r_code_m, s.r_phase_m, s.n_sats);
                p.alarme_avant = true;
            }
            continue;
        }
        if (s.etat != VP_BR_SAIN && p.k_detecte == SIZE_MAX) {
            p.k_detecte = k;
            p.cause = s.cause;
        }
        if (s.etat > p.etat_max) p.etat_max = s.etat;
        if (s.etat != VP_BR_SAIN && k < fin) p.tenue++;
        if (k >= fin && s.etat == VP_BR_SAIN && p.k_retour == SIZE_MAX && p.k_detecte != SIZE_MAX) p.k_retour = k;
        if (getenv("VP_ESSAI_BAVARD") && k >= fin && k < fin + 200 && ((k - fin) % 50 == 0 || s.depassements) && p.k_retour == SIZE_MAX)
            fprintf(stderr, "  %zu s après la fin : %s, dépassements %#x, S %.2f, perdus %.2f, sauts %.2f, bruit %.2f/%.4f, commun %.3f, horloge %.2f, résidus %.2f/%.2f, %zu satellites\n", k - fin,
                    VP_BR_CAUSES[s.cause], s.depassements, s.s_chute_db, s.n_perdus_part, s.n_sauts_part, s.c_bruit_code_m, s.c_bruit_phase_m, s.c_commun_m, s.h_saut_m, s.r_code_m, s.r_phase_m, s.n_sats);
        if (s.h_milliseconde) p.milliseconde = true;
        if (s.s_chute_db < p.s_min) p.s_min = s.s_chute_db;
        if (fabs(s.c_commun_m) > p.cp_max) p.cp_max = fabs(s.c_commun_m);
        if (fabs(s.h_saut_m) > p.h_max) p.h_max = fabs(s.h_saut_m);
        if (s.r_code_m > p.r_code_max) p.r_code_max = s.r_code_m;
        if (s.r_phase_m > p.r_phase_max) p.r_phase_max = s.r_phase_m;
    }
    if (eph_k < N_EPOQUES) changer_ephemerides(eph_sat, 2.0, eph_sauve, true);
    vp_brouillage_liberer(b);
    return p;
}

/* Pose un scénario sur une copie de la station et rend ce que le détecteur en dit. */
static passage scenario(vp_pert_genre genre, double intensite, size_t duree, uint64_t graine, vp_pert_bilan *bilan)
{
    passage p = {.k_detecte = SIZE_MAX, .k_retour = SIZE_MAX};
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return p;
    vp_perturbation pert = {.genre = genre, .debut = DEBUT, .duree = duree, .intensite = intensite, .azimut_rad = 0.7, .graine = graine};
    VERIFIER(vp_perturber(&pert, c, verite, N_EPOQUES, 1.0, bilan) == GC_OK);
    p = jouer(c, DEBUT, genre == VP_PERT_L2 ? DEBUT + 1 : DEBUT + duree);
    liberer(c);
    return p;
}

/* ---- Détecteur ----------------------------------------------------------------------------- */

static void une_station_calme_reste_saine(void)
{
    passage p = jouer(origine, DEBUT, DEBUT);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.etat_max == VP_BR_SAIN && !p.milliseconde);
    /* Les indicateurs sont calculés et restent loin de leurs seuils. */
    VERIFIER(p.s_min > -2.0 && p.cp_max < 0.15 && p.h_max < 0.5 && p.r_code_max < 1.5);
    if (!(p.s_min > -2.0 && p.cp_max < 0.15 && p.h_max < 0.5 && p.r_code_max < 1.5))
        fprintf(stderr, "  S %.2f dB, code contre phase %.3f m, horloge %.3f m, résidu de code %.3f m\n", p.s_min, p.cp_max, p.h_max, p.r_code_max);
}

static void une_chute_du_rapport_signal_bruit_est_vue_en_quelques_secondes(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_J1, 12.0, 120, 1, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10);
    VERIFIER(p.etat_max == VP_BR_DEGRADE && p.s_min < -10.0);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 120) <= 60);
    /* Chute plus forte : des signaux tombent sous 25 dB-Hz et sont perdus. */
    p = scenario(VP_PERT_J1, 25.0, 60, 2, &b);
    VERIFIER(b.perdus > 100 && b.sauts > 0 && b.sauts == b.sauts_annonces);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10);
    /* Le rapport annoncé seul chute de 15 dB d'un coup, rien d'autre ne change : l'alarme attend sa durée de
     * confirmation (cinq secondes de dépassement, soit la cinquième époque) et pas une époque de plus. */
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    for (size_t k = DEBUT; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++)
            for (size_t q = 0; q < c[k].sats[i].n_signals; q++) c[k].sats[i].signals[q].cnr -= 15.0;
    p = jouer(c, DEBUT, N_EPOQUES);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT + 4 && p.cause == VP_BR_SNR);
    if (p.k_detecte != DEBUT + 4) fprintf(stderr, "  chute seule : vue après %ld s\n", p.k_detecte == SIZE_MAX ? -1L : (long)p.k_detecte - (long)DEBUT);
    liberer(c);
}

static void une_rafale_de_bruit_sans_chute_du_rapport_est_vue(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_J2, 3.0, 30, 3, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10);
    if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  rafale de bruit : vue après %zu s, cause « %s »\n", p.k_detecte - DEBUT, VP_BR_CAUSES[p.cause]);
    VERIFIER(p.s_min > -2.0); /* le rapport annoncé n'a pas bougé */
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 30) <= 60);
}

/* Une rafale franche (plus de deux fois le seuil) sonne dès sa première époque : c'est elle qui fausse la position.
 * Sans cette règle, le bruit attend sa durée de confirmation. */
static void une_rafale_de_bruit_franche_est_vue_des_la_premiere_epoque(void)
{
    vp_pert_bilan b;
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    /* Seuils fixes, au-dessus du bruit du simulateur ; les sauts de cycle ne déclenchent rien : seul le bruit parle. */
    r.multiple[VP_BR_A_BRUIT_CODE] = r.multiple[VP_BR_A_BRUIT_PHASE] = 0.0;
    r.bruit_code_m = 1.8;
    r.bruit_phase_m = 0.06;
    r.sauts_part = 1.0;
    r.multiple[VP_BR_A_SAUTS] = 0.0;
    reglages_essai = &r;
    passage calme = jouer(origine, DEBUT, DEBUT);
    VERIFIER(!calme.alarme_avant && calme.k_detecte == SIZE_MAX);
    passage p = scenario(VP_PERT_J2, 5.0, 30, 3, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT && p.cause == VP_BR_BRUIT);
    if (p.k_detecte != DEBUT && p.k_detecte != SIZE_MAX) fprintf(stderr, "  rafale franche vue après %zu s, cause « %s »\n", p.k_detecte - DEBUT, VP_BR_CAUSES[p.cause]);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 30) <= 60);
    /* La règle retirée (multiple nul) : la même rafale n'est plus vue à sa première époque (le bruit attend sa
     * durée de confirmation ; ici ce sont les sauts de cycle, une fois tous les satellites touchés, qui parlent). */
    r.bruit_franc = 0.0;
    r.bruit_ensemble = 0.0;
    p = scenario(VP_PERT_J2, 5.0, 30, 3, &b);
    VERIFIER(p.k_detecte == SIZE_MAX || p.k_detecte >= DEBUT + 2);
    if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  sans la règle : vue après %ld s, cause « %s »\n", p.k_detecte == SIZE_MAX ? -1L : (long)p.k_detecte - (long)DEBUT, VP_BR_CAUSES[p.cause]);
    reglages_essai = nullptr;
}

/* Une rafale plus faible, qui n'atteint pas le double d'un seuil mais dépasse à la fois celui du code et celui de la
 * phase, sonne aussi dès sa première époque ; le code seul au-dessus de son seuil attend sa durée de confirmation. */
static void une_rafale_qui_monte_code_et_phase_ensemble_est_vue_des_la_premiere_epoque(void)
{
    vp_pert_bilan b;
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    r.multiple[VP_BR_A_BRUIT_CODE] = r.multiple[VP_BR_A_BRUIT_PHASE] = 0.0;
    r.bruit_code_m = 1.8;
    r.bruit_phase_m = 0.02;
    r.sauts_part = 1.0;
    r.multiple[VP_BR_A_SAUTS] = 0.0;
    r.bruit_franc = 0.0; /* la règle du double seuil retirée : seule celle-ci parle */
    reglages_essai = &r;
    passage calme = jouer(origine, DEBUT, DEBUT);
    VERIFIER(!calme.alarme_avant && calme.k_detecte == SIZE_MAX);
    passage p = scenario(VP_PERT_J2, 3.0, 30, 3, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT && p.cause == VP_BR_BRUIT);
    if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  ensemble : vue après %ld s, cause « %s »\n", p.k_detecte == SIZE_MAX ? -1L : (long)p.k_detecte - (long)DEBUT, VP_BR_CAUSES[p.cause]);
    /* Le seuil de la phase hors d'atteinte : le code seul dépasse le sien, et attend. */
    r.bruit_phase_m = 1.0;
    p = scenario(VP_PERT_J2, 3.0, 30, 3, &b);
    VERIFIER(p.k_detecte != SIZE_MAX && p.k_detecte >= DEBUT + 2 && p.cause == VP_BR_BRUIT);
    if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  code seul : vue après %ld s, cause « %s »\n", p.k_detecte == SIZE_MAX ? -1L : (long)p.k_detecte - (long)DEBUT, VP_BR_CAUSES[p.cause]);
    /* La règle retirée : même attente. */
    r.bruit_phase_m = 0.02;
    r.bruit_ensemble = 0.0;
    p = scenario(VP_PERT_J2, 3.0, 30, 3, &b);
    VERIFIER(p.k_detecte != SIZE_MAX && p.k_detecte >= DEBUT + 2);
    reglages_essai = nullptr;
}

static void la_perte_de_la_moitie_ou_de_tous_les_satellites_est_vue(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_J3, 0.5, 60, 4, &b);
    VERIFIER(b.n_sats >= 4 && b.perdus > 0);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10 && p.cause == VP_BR_PERTES);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 60) <= 60);
    /* L'alarme tient tant que la moitié des satellites manque (leur nombre comparé à celui d'avant), pas seulement à
     * l'époque où ils partent. */
    VERIFIER(p.tenue >= 58);
    if (p.tenue < 58) fprintf(stderr, "  alarme tenue %zu s sur 60\n", p.tenue);
    p = scenario(VP_PERT_J3, 1.0, 30, 5, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10 && p.cause == VP_BR_PERTES);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 30) <= 60);
}

static void une_rafale_de_sauts_de_cycle_est_vue(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_J4, 0.0, 30, 6, &b);
    VERIFIER(b.sauts >= 30 && b.sauts_annonces > 5 && b.sauts_annonces < b.sauts - 5);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 10);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour - (DEBUT + 30) <= 60);
}

static void un_code_qui_derive_sans_la_phase_est_vu(void)
{
    vp_pert_bilan b;
    /* 20 cm par minute pendant dix minutes : 2 m à la fin. */
    passage p = scenario(VP_PERT_L1, 0.20, 600, 7, &b);
    VERIFIER(fabs(b.erreur_fin_m - 2.0) < 1e-9);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.cause == VP_BR_CODE_PHASE && p.etat_max == VP_BR_INCOHERENT);
    /* Vu en six minutes au plus : le seuil est trois fois le niveau propre de la station, et l'écart commun est
     * une moyenne d'une minute comparée à une référence vieille de vingt minutes. */
    if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  code qui dérive : vu après %zu s, cause « %s », écart commun au plus %.3f m, résidu de code au plus %.3f m\n", p.k_detecte - DEBUT, VP_BR_CAUSES[p.cause], p.cp_max, p.r_code_max);
    VERIFIER(p.k_detecte - DEBUT <= 360);
    if (p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT > 360) fprintf(stderr, "  vu après %zu s\n", p.k_detecte - DEBUT);
    /* Le code de tous les satellites décalé d'un bloc de 5 m : c'est encore le code contre la phase, pas un
     * satellite en désaccord avec les autres (la part commune est retirée des résidus de code). */
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    for (size_t k = DEBUT; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++)
            for (size_t q = 0; q < c[k].sats[i].n_signals; q++) c[k].sats[i].signals[q].code += 5.0;
    p = jouer(c, DEBUT, N_EPOQUES);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 90 && p.cause == VP_BR_CODE_PHASE);
    VERIFIER(p.r_code_max < 2.0 && p.cp_max > 4.0);
    if (!(p.r_code_max < 2.0 && p.cp_max > 4.0)) fprintf(stderr, "  résidu de code %.3f m, écart commun %.3f m\n", p.r_code_max, p.cp_max);
    liberer(c);
}

static void un_saut_d_horloge_est_vu_et_une_milliseconde_entiere_est_toleree(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_L2, 100.0, 1, 8, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT && p.cause == VP_BR_HORLOGE && p.etat_max == VP_BR_INCOHERENT);
    p = scenario(VP_PERT_L2, -3.0, 1, 9, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT && p.cause == VP_BR_HORLOGE);
    /* Un récepteur dont l'horloge saute d'une milliseconde entière (les récepteurs à bas coût le font d'eux-mêmes). */
    p = scenario(VP_PERT_L2, GC_C * 1.0e-3, 1, 10, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.milliseconde);
    p = scenario(VP_PERT_L2, -2.0 * GC_C * 1.0e-3, 1, 11, &b);
    VERIFIER(p.k_detecte == SIZE_MAX && p.milliseconde);
}

/* Longueur d'onde d'un signal (0 si inconnue). */
static double longueur_d_onde(const ge_sat_obs *o, const ge_obs_signal *g)
{
    double f;
    return gc_frequency(o->sat.sys, g->sig.band, o->has_glo_channel, o->glo_channel, &f) == GC_OK && f > 0.0 ? GC_C / f : 0.0;
}

/* Copie où, à partir de l'époque `debut`, l'horloge du récepteur a sauté de `saut_ms` millisecondes (300 km par
 * milliseconde, code et phase) et où l'instant de mesure s'est déplacé de `instant_ms` : chaque satellite bouge de sa
 * vitesse × ce temps, code et phase ensemble. `plus_grand` : le plus grand de ces déplacements (m). */
static ge_epoch_obs *copie_milliseconde(double saut_ms, double instant_ms, size_t debut, double *plus_grand)
{
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return nullptr;
    *plus_grand = 0.0;
    for (size_t k = debut; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++) {
            ge_sat_obs *o = &c[k].sats[i];
            const ge_sat_obs *avant = ge_epoch_obs_sat(&origine[k - 1], o->sat), *ici = ge_epoch_obs_sat(&origine[k], o->sat);
            if (!avant && k + 1 < N_EPOQUES) { /* satellite qui se lève : sa vitesse se lit sur l'époque suivante */
                avant = ici;
                ici = ge_epoch_obs_sat(&origine[k + 1], o->sat);
            }
            VERIFIER(avant && ici && avant->n_signals > 0 && ici->n_signals > 0);
            if (!avant || !ici || avant->n_signals == 0 || ici->n_signals == 0) continue;
            double vitesse = ici->signals[0].code - avant->signals[0].code; /* m/s, horloge du récepteur comprise */
            double ajout = saut_ms * GC_C * 1.0e-3 + instant_ms * vitesse * 1.0e-3;
            if (fabs(vitesse * 1.0e-3) > *plus_grand) *plus_grand = fabs(vitesse * 1.0e-3);
            for (size_t q = 0; q < o->n_signals; q++) {
                double l = longueur_d_onde(o, &o->signals[q]);
                o->signals[q].code += ajout;
                if (l > 0.0) o->signals[q].phase += ajout / l;
            }
        }
    return c;
}

static void un_saut_d_une_milliseconde_d_un_recepteur_reel_est_tolere(void)
{
    /* Un récepteur réel dont l'horloge saute d'une milliseconde mesure aussi une milliseconde plus tôt ou plus tard :
     * chaque satellite bouge en plus de sa vitesse × 1 ms (jusqu'à près d'un mètre), code et phase ensemble. Vu sur
     * les Septentrio du jour de réglage, où le détecteur prenait cela pour un satellite faux. Quatre cas : le saut de
     * 300 km et le déplacement de l'instant, dans un sens et dans l'autre ; puis le déplacement seul, dans un sens
     * et dans l'autre (c'est ainsi que les Septentrio du jour de réglage se présentent : leur fichier a retiré le
     * saut de 300 km). Dans chacun, il ne reste rien : l'écart de phase d'un satellite aux autres reste celui d'une
     * station calme (quelques centimètres), loin des décimètres du déplacement. */
    const double cas[4][2] = {{1.0, 1.0}, {-1.0, -1.0}, {0.0, -1.0}, {0.0, 1.0}};
    passage calme = jouer(origine, DEBUT, DEBUT + 1);
    for (size_t n = 0; n < 4; n++) {
        double plus_grand;
        ge_epoch_obs *c = copie_milliseconde(cas[n][0], cas[n][1], DEBUT, &plus_grand);
        if (!c) return;
        VERIFIER(plus_grand > 0.3); /* l'essai déplace bien les satellites les uns par rapport aux autres */
        passage p = jouer(c, DEBUT, DEBUT + 1);
        VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.etat_max == VP_BR_SAIN && p.milliseconde);
        VERIFIER(p.h_max < 0.5 && p.r_phase_max < calme.r_phase_max + 0.02);
        if (!(p.h_max < 0.5 && p.r_phase_max < calme.r_phase_max + 0.02))
            fprintf(stderr, "  saut %.0f ms, instant %.0f ms : horloge %.3f m, écart de phase d'un satellite %.3f m (station calme : %.3f m)\n", cas[n][0], cas[n][1], p.h_max, p.r_phase_max, calme.r_phase_max);
        liberer(c);
    }
    /* Le code seul saute d'une milliseconde, la phase reste continue (d'autres récepteurs le font) : toléré aussi. */
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    for (size_t k = DEBUT; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++)
            for (size_t q = 0; q < c[k].sats[i].n_signals; q++) c[k].sats[i].signals[q].code -= GC_C * 1.0e-3;
    passage p = jouer(c, DEBUT, DEBUT + 1);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.etat_max == VP_BR_SAIN && p.milliseconde);
    liberer(c);
}

static void un_saut_de_cycle_ne_fausse_pas_l_epoque_suivante(void)
{
    /* Le code et la phase de la première fréquence d'un satellite se décalent de 1,7 m et y restent (un récepteur qui
     * raccroche un signal). La combinaison sans géométrie le montre : c'est un saut de cycle, un seul, compté comme
     * tel. Avant correction, la variation de l'époque du saut servait de référence à l'époque suivante, qui passait
     * pour un satellite faux (vu sur deux stations du jour de réglage). */
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    gc_sat sat = c[DEBUT].sats[2].sat;
    for (size_t k = DEBUT; k < N_EPOQUES; k++) {
        ge_sat_obs *o = nullptr;
        for (size_t i = 0; i < c[k].n_sats; i++)
            if (gc_sat_cmp(c[k].sats[i].sat, sat) == 0) o = &c[k].sats[i];
        if (!o || o->n_signals == 0) continue;
        double l = longueur_d_onde(o, &o->signals[0]);
        VERIFIER(l > 0.0);
        o->signals[0].code += 1.7;
        if (l > 0.0) o->signals[0].phase += 1.7 / l;
    }
    passage p = jouer(c, DEBUT, DEBUT + 1);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.etat_max == VP_BR_SAIN);
    VERIFIER(p.r_phase_max < 0.5);
    liberer(c);
}

static void une_epoque_manquante_ne_fait_pas_un_saut_d_horloge(void)
{
    /* Le flux saute une époque de temps en temps (deux secondes entre deux mesures) : la seconde différence de la
     * phase n'a de sens qu'entre deux pas égaux. Sans cette précaution, la vitesse des satellites passe pour un saut
     * d'horloge de plusieurs centaines de mètres. */
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    vp_brouillage *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK);
    if (!b) return;
    double h_max = 0.0, r_max = 0.0;
    size_t sautees = 0;
    for (size_t k = 0; k < N_EPOQUES; k++) {
        if (k > DEBUT && k % 37 == 0) { /* époque non reçue */
            sautees++;
            continue;
        }
        vp_br_sortie s;
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &origine[k], &scene->run.nav, &s) == GC_OK);
        VERIFIER(s.etat == VP_BR_SAIN);
        if (fabs(s.h_saut_m) > h_max) h_max = fabs(s.h_saut_m);
        if (s.r_phase_m > r_max) r_max = s.r_phase_m;
    }
    VERIFIER(sautees >= 10 && h_max < 0.5 && r_max < 0.5);
    if (!(h_max < 0.5 && r_max < 0.5)) fprintf(stderr, "  horloge %.3f m, écart de phase d'un satellite %.3f m\n", h_max, r_max);
    vp_brouillage_liberer(b);
}

static void un_retard_sur_un_ou_plusieurs_satellites_est_vu(void)
{
    vp_pert_bilan b;
    passage p = scenario(VP_PERT_L3, 10.0, 120, 12, &b);
    VERIFIER(b.n_sats == 1 && fabs(b.retards_m[0] - 10.0) < 1e-12);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 30 && p.cause == VP_BR_RESIDUS && p.etat_max == VP_BR_INCOHERENT);
    /* L'alarme tient tant que le retard dure (le résidu de code du satellite le montre), et cesse moins d'une minute
     * après son retrait. */
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour >= DEBUT + 120 && p.k_retour - (DEBUT + 120) <= 60);
    if (p.k_retour != SIZE_MAX) fprintf(stderr, "%s", p.k_retour >= DEBUT + 120 && p.k_retour - (DEBUT + 120) <= 60 ? "" : "  retour hors délai\n");
    VERIFIER(p.tenue >= 115);
    if (p.tenue < 115) fprintf(stderr, "  alarme tenue %zu s sur 120\n", p.tenue);
    p = scenario(VP_PERT_L4, 10.0, 120, 13, &b);
    VERIFIER(b.n_sats >= 2 && b.n_sats <= 4);
    for (size_t q = 0; q < b.n_sats; q++) VERIFIER(b.retards_m[q] >= 4.0 - 1e-9 && b.retards_m[q] <= 10.0 + 1e-9);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 30 && p.cause == VP_BR_RESIDUS);
}

/* Vu sur les stations réelles (réglage, passe 7) : un retard de 3 m reste sous le seuil du résidu de code de bien des
 * stations, et l'alarme retombait 20 s après son arrivée. La phase a mesuré le retard à son arrivée : l'alarme tient
 * tant que le résidu de code du satellite en montre la moitié, et cesse quand il repart. */
static void l_alarme_tient_pendant_un_retard_reste_sous_le_seuil_du_residu_de_code(void)
{
    vp_pert_bilan b;
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    r.residu_code_m = 50.0; /* le résidu de code seul ne peut plus rien tenir */
    reglages_essai = &r;
    for (int genre = VP_PERT_L3; genre <= VP_PERT_L4; genre++) {
        passage p = scenario((vp_pert_genre)genre, 3.0, 240, 12, &b);
        VERIFIER(b.n_sats >= 1);
        VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 1 && p.cause == VP_BR_RESIDUS);
        VERIFIER(p.tenue >= 235);
        VERIFIER(p.k_retour != SIZE_MAX && p.k_retour >= DEBUT + 240 && p.k_retour - (DEBUT + 240) <= 60);
        if (p.tenue < 235 || p.k_retour == SIZE_MAX || p.k_retour - (DEBUT + 240) > 60)
            fprintf(stderr, "  %s : alarme tenue %zu s sur 240, retour après %ld s\n", VP_PERT_NOMS[genre], p.tenue, p.k_retour == SIZE_MAX ? -1L : (long)p.k_retour - (long)(DEBUT + 240));
    }
    reglages_essai = nullptr;
}

/* Vu sur les stations réelles (réglage, passe 8) : quand une base qui a dérivé revient d'un coup à sa place, tous ses
 * satellites sautent, chacun selon sa direction. Ce ne sont pas des retards posés sur quelques satellites : rien
 * n'est noté, et l'alarme du retour cesse en moins d'une minute. */
static void le_retour_d_une_base_qui_a_derive_ne_tient_pas_l_alarme(void)
{
    vp_pert_bilan b;
    size_t lents = 0, vus = 0;
    for (uint64_t graine = 21; graine < 27; graine++) {
        passage p = scenario(VP_PERT_L5, 0.2, 480, graine, &b);
        VERIFIER(!p.alarme_avant);
        if (p.k_detecte == SIZE_MAX) continue;
        vus++;
        if (p.k_retour == SIZE_MAX || p.k_retour > DEBUT + 480 + 60) lents++;
        if (getenv("VP_ESSAI_BAVARD")) fprintf(stderr, "  graine %llu : vue à %ld s, retour %ld s après la fin\n", (unsigned long long)graine, (long)p.k_detecte - (long)DEBUT, p.k_retour == SIZE_MAX ? -1L : (long)p.k_retour - (long)(DEBUT + 480));
    }
    VERIFIER(vus >= 3 && lents == 0);
    if (!(vus >= 3 && lents == 0)) fprintf(stderr, "  %zu retours vus, %zu lents\n", vus, lents);
}

/* Vu sur les stations réelles (réglage, passe 5) : les éphémérides de Galileo changent toutes les dix minutes, et
 * la distance calculée fait alors une marche. Les références du satellite doivent la traverser : sinon un retard
 * posé au même instant n'est pas tenu en alarme, puis entre dans la référence, et c'est son retrait qui sonne. */
static void un_changement_d_ephemeride_ne_cache_pas_un_retard_et_ne_sonne_pas(void)
{
    vp_pert_bilan b;
    (void)scenario(VP_PERT_L3, 10.0, 120, 12, &b); /* le satellite que ce tirage retarde */
    VERIFIER(b.n_sats == 1);
    eph_sat = b.sats[0];
    eph_k = DEBUT;
    passage p = scenario(VP_PERT_L3, 10.0, 120, 12, &b);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 30 && p.cause == VP_BR_RESIDUS);
    VERIFIER(p.tenue >= 115);
    if (p.tenue < 115) fprintf(stderr, "  alarme tenue %zu s sur 120\n", p.tenue);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour >= DEBUT + 120 && p.k_retour - (DEBUT + 120) <= 60);
    /* Le changement seul, sans retard : rien. */
    p = jouer(origine, DEBUT, DEBUT);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.r_code_max < 2.0);
    if (p.k_detecte != SIZE_MAX || p.r_code_max >= 2.0) fprintf(stderr, "  changement seul : résidu de code %.2f m\n", p.r_code_max);
    eph_k = SIZE_MAX;
}

/* Vu sur une station réelle (MAKS, réglage, passe 5) : ses satellites Galileo n'arrivent que sur une fréquence. Le
 * détecteur ne les suivait pas, et un retard posé sur l'un d'eux passait sans alarme. */
static void un_retard_sur_un_satellite_a_une_seule_frequence_est_vu(void)
{
    vp_pert_bilan b;
    (void)scenario(VP_PERT_L3, 10.0, 120, 12, &b);
    VERIFIER(b.n_sats == 1);
    gc_sat sat = b.sats[0];
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    /* Ce satellite et un sur trois des autres : une seule fréquence, du début à la fin. Sur lui, un retard
     * ionosphérique qui grandit de 2 cm par seconde (le code retardé, la phase avancée d'autant) : sans seconde
     * fréquence pour le mesurer, le résidu de code ne doit pas le prendre pour un retard du satellite. */
    size_t reduits = 0;
    for (size_t k = 0; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++) {
            ge_sat_obs *o = &c[k].sats[i];
            if ((gc_sat_cmp(o->sat, sat) != 0 && o->sat.prn % 3 != 0) || o->n_signals < 2) continue;
            o->n_signals = 1;
            double l = longueur_d_onde(o, &o->signals[0]);
            VERIFIER(l > 0.0);
            if (!(l > 0.0)) continue;
            reduits++;
            if (gc_sat_cmp(o->sat, sat) != 0) continue;
            o->signals[0].code += 0.02 * (double)k;
            o->signals[0].phase -= 0.02 * (double)k / l;
        }
    VERIFIER(reduits >= N_EPOQUES);
    passage calme = jouer(c, DEBUT, DEBUT);
    VERIFIER(!calme.alarme_avant && calme.k_detecte == SIZE_MAX && calme.r_code_max < 2.0);
    if (calme.r_code_max >= 2.0) fprintf(stderr, "  station calme : résidu de code %.2f m\n", calme.r_code_max);
    vp_perturbation pert = {.genre = VP_PERT_L3, .debut = DEBUT, .duree = 120, .intensite = 10.0, .azimut_rad = 0.7, .graine = 12};
    VERIFIER(vp_perturber(&pert, c, verite, N_EPOQUES, 1.0, &b) == GC_OK);
    VERIFIER(b.n_sats == 1 && gc_sat_cmp(b.sats[0], sat) == 0);
    passage p = jouer(c, DEBUT, DEBUT + 120);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.k_detecte - DEBUT <= 30 && p.cause == VP_BR_RESIDUS && p.etat_max == VP_BR_INCOHERENT);
    VERIFIER(p.tenue >= 115);
    if (p.tenue < 115) fprintf(stderr, "  alarme tenue %zu s sur 120 ; résidu de code %.2f m\n", p.tenue, p.r_code_max);
    VERIFIER(p.k_retour != SIZE_MAX && p.k_retour >= DEBUT + 120 && p.k_retour - (DEBUT + 120) <= 60);
    liberer(c);
}

static void les_seuils_s_apprennent_sur_la_station_et_ne_descendent_pas_sous_le_minimum(void)
{
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    vp_brouillage *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK);
    if (!b) return;
    vp_br_sortie s = {0};
    bool appris_a_9_min = false, etabli_a_11_min = false;
    for (size_t k = 0; k < 1500; k++) {
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &origine[k], &scene->run.nav, &s) == GC_OK);
        VERIFIER(s.etat == VP_BR_SAIN);
        if (k == 540) appris_a_9_min = s.apprend;
        if (k == 680) etabli_a_11_min = !s.apprend || isnan(s.c_commun_m);
        /* Jamais sous le minimum. */
        VERIFIER(s.seuil[VP_BR_A_BRUIT_CODE] >= r.bruit_code_m && s.seuil[VP_BR_A_SNR] >= r.snr_chute_db && s.seuil[VP_BR_A_HORLOGE] >= r.horloge_saut_m);
    }
    /* Pendant les dix premières minutes, les indicateurs appris ne déclenchent rien et le détecteur le dit. */
    VERIFIER(appris_a_9_min && etabli_a_11_min);
    /* Le code du simulateur est bruité (1,0 à 1,4 m d'une époque à l'autre) : son seuil est monté au-dessus du
     * minimum de 1 m, à trois fois le niveau de la station ; l'horloge, calme, est restée à son minimum. */
    VERIFIER(s.seuil[VP_BR_A_BRUIT_CODE] > 2.0 && s.seuil[VP_BR_A_BRUIT_CODE] < 6.0);
    VERIFIER(s.seuil[VP_BR_A_HORLOGE] == r.horloge_saut_m);
    vp_brouillage_liberer(b);
    /* Multiples nuls : seuils fixes, aucun apprentissage, et le code bruité du simulateur déclenche le bruit. */
    for (int j = 0; j < VP_BR_N_APPRIS; j++) r.multiple[j] = 0.0;
    b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK);
    if (!b) return;
    bool alarme = false;
    for (size_t k = 0; k < 1500; k++) {
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &origine[k], &scene->run.nav, &s) == GC_OK);
        VERIFIER(!s.apprend && s.seuil[VP_BR_A_BRUIT_CODE] == r.bruit_code_m);
        if (s.etat != VP_BR_SAIN) alarme = true;
    }
    VERIFIER(alarme);
    vp_brouillage_liberer(b);
    /* Réglages d'apprentissage refusés. */
    vp_reglages_brouillage_defaut(&r);
    r.multiple[VP_BR_A_SNR] = -1.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.appris_tranche_s = 0.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.appris_fenetre_s = 30.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.appris_tranches_min = 0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
}

static void les_reglages_faux_et_les_epoques_en_arriere_sont_refuses(void)
{
    vp_reglages_brouillage r;
    vp_brouillage *b = nullptr;
    vp_reglages_brouillage_defaut(&r);
    VERIFIER(vp_brouillage_creer(nullptr, position, &b) == GC_ERR_NULL && vp_brouillage_creer(&r, position, nullptr) == GC_ERR_NULL);
    r.snr_chute_db = NAN;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG && b == nullptr);
    vp_reglages_brouillage_defaut(&r);
    r.retour_s = -1.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.bruit_franc = -2.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.bruit_ensemble = -1.0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.pertes_part = 1.5;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    r.sats_min = 0;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
    vp_reglages_brouillage_defaut(&r);
    double faux[3] = {NAN, 0.0, 0.0};
    VERIFIER(vp_brouillage_creer(&r, faux, &b) == GC_ERR_ARG);
    /* Sans position ni éphémérides : le détecteur marche, sans l'indicateur des résidus de code. */
    VERIFIER(vp_brouillage_creer(&r, nullptr, &b) == GC_OK && b != nullptr);
    if (!b) return;
    vp_br_sortie s;
    VERIFIER(vp_brouillage_epoque(nullptr, origine[0].t, &origine[0], nullptr, &s) == GC_ERR_NULL);
    VERIFIER(vp_brouillage_epoque(b, origine[0].t, &origine[0], nullptr, nullptr) == GC_ERR_NULL);
    for (size_t k = 0; k < 400; k++) {
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &origine[k], nullptr, &s) == GC_OK);
        VERIFIER(s.etat == VP_BR_SAIN && isnan(s.r_code_m));
    }
    VERIFIER(s.n_sats >= 6 && isfinite(s.s_chute_db) && isfinite(s.c_bruit_code_m));
    /* Une époque qui n'avance pas, ou qui recule, est refusée et ne change rien. */
    VERIFIER(vp_brouillage_epoque(b, origine[399].t, &origine[399], nullptr, &s) == GC_ERR_ARG);
    VERIFIER(vp_brouillage_epoque(b, origine[100].t, &origine[100], nullptr, &s) == GC_ERR_ARG);
    /* Un récepteur qui ne rend plus rien : tous ses satellites sont perdus. */
    VERIFIER(vp_brouillage_epoque(b, origine[400].t, nullptr, nullptr, &s) == GC_OK);
    VERIFIER(s.n_sats == 0 && s.n_perdus_part == 1.0 && s.etat == VP_BR_DEGRADE && s.cause == VP_BR_PERTES);
    VERIFIER((s.depassements & (1u << VP_BR_PERTES)) != 0);
    vp_brouillage_liberer(b);
    vp_brouillage_liberer(nullptr);
    VERIFIER(strcmp(VP_BR_CAUSES[VP_BR_HORLOGE], "horloge") == 0 && strcmp(VP_BR_CAUSES[VP_BR_AUCUNE], "aucune") == 0);
}

/* ---- Précisions demandées par la passe de mutation du 28/11/2026 ------------------------------ */

/* Toutes les sorties d'un passage, pour les essais qui regardent une époque précise. Les époques de `trou_de` à
 * `trou_a` (exclu) ne sont pas données au détecteur. */
static vp_br_sortie sorties[N_EPOQUES];
static vp_br_sortie calmes[N_EPOQUES]; /* le même passage sans la modification de l'essai, quand il s'y compare */

/* Satellites en saut de cycle à cette époque (les satellites bas de la station simulée en font en temps calme). */
static long en_saut(const vp_br_sortie *s) { return lround(s->n_sauts_part * (double)s->n_sats); }

static bool suivre(const ge_epoch_obs *obs, const vp_reglages_brouillage *reglages, size_t trou_de, size_t trou_a)
{
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    if (reglages) r = *reglages;
    vp_brouillage *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK);
    if (!b) return false;
    bool ok = true;
    for (size_t k = 0; k < N_EPOQUES; k++) {
        sorties[k] = (vp_br_sortie){0};
        if (k >= trou_de && k < trou_a) continue;
        if (vp_brouillage_epoque(b, origine[k].t, &obs[k], &scene->run.nav, &sorties[k]) != GC_OK) ok = false;
    }
    VERIFIER(ok);
    vp_brouillage_liberer(b);
    return ok;
}

static ge_sat_obs *sat_de(ge_epoch_obs *e, gc_sat sat)
{
    for (size_t i = 0; i < e->n_sats; i++)
        if (gc_sat_cmp(e->sats[i].sat, sat) == 0) return &e->sats[i];
    return nullptr;
}

/* Satellites vus à toutes les époques sur deux fréquences au moins et toujours au-dessus de 25° (le masque du détecteur est
 * à 15°) ; `kepler` : sans ceux de GLONASS. */
static size_t satellites_hauts(gc_sat *out, size_t cap, bool kepler)
{
    size_t n = 0;
    for (size_t i = 0; i < origine[0].n_sats && n < cap; i++) {
        gc_sat sat = origine[0].sats[i].sat;
        bool bon = !(kepler && sat.sys == GC_GLONASS);
        for (size_t k = 0; k < N_EPOQUES && bon; k++) {
            const ge_sat_obs *o = ge_epoch_obs_sat(&origine[k], sat);
            bool haut = false;
            for (size_t q = 0; q < verite[k].n_sats; q++)
                if (gc_sat_cmp(verite[k].sats[q].sat, sat) == 0) haut = verite[k].sats[q].el > 25.0 * PI / 180.0;
            bon = o && o->n_signals >= 2 && haut;
        }
        if (bon) out[n++] = sat;
    }
    return n;
}

static int comparer(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Le niveau propre de la station, tel que l'en-tête le décrit : le rang demandé (interpolé) des maximums par tranche
 * sur la fenêtre, les tranches plus jeunes que le retard laissées de côté, rien avant le minimum de tranches. L'essai
 * refait le calcul à partir des sorties et compare le seuil en service à chaque époque. */
static void comparer_le_niveau(double fenetre_s, size_t tranches_min, double retard_s, double rang)
{
    enum { TRANCHE = 60, N_TRANCHES = N_EPOQUES / TRANCHE };
    const int j = VP_BR_A_BRUIT_CODE;
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    /* Un seul indicateur appris, le bruit du code ; les autres sont fixes et hors d'atteinte (aucune alarme ne doit
     * interrompre l'apprentissage). Le retard du code − phase reste à 900 s : sans multiple, il ne compte pas. */
    for (int q = 0; q < VP_BR_N_APPRIS; q++) r.multiple[q] = 0.0;
    r.snr_chute_db = 100.0;
    r.sauts_part = 1.0;
    r.bruit_phase_m = 100.0;
    r.cp_commun_m = r.horloge_saut_m = r.residu_code_m = r.residu_phase_m = 1.0e6;
    r.bruit_code_m = 0.0;
    r.multiple[j] = 10.0;
    r.rang[j] = rang;
    r.retard_s[j] = retard_s;
    r.appris_fenetre_s = fenetre_s;
    r.appris_tranche_s = (double)TRANCHE;
    r.appris_tranches_min = tranches_min;
    if (!suivre(origine, &r, 0, 0)) return;
    size_t cap = (size_t)((fenetre_s + retard_s) / (double)TRANCHE), besoin = tranches_min + (size_t)(retard_s / (double)TRANCHE) + 1;
    if (cap < besoin) cap = besoin;
    double maxi[N_TRANCHES];
    size_t faux = 0, alarmes = 0, appris = 0;
    for (size_t k = 0; k < N_EPOQUES; k++) {
        if (sorties[k].etat != VP_BR_SAIN) alarmes++;
        size_t n = k / TRANCHE, gardees = n < cap ? n : cap; /* tranches finies avant cette époque, et gardées */
        double attendu = 0.0;
        if (gardees >= tranches_min) {
            size_t saute = (size_t)(retard_s / (double)TRANCHE);
            if (saute > gardees - tranches_min) saute = gardees - tranches_min;
            size_t m = gardees - saute;
            double v[N_TRANCHES];
            for (size_t q = 0; q < m; q++) v[q] = maxi[n - 1 - saute - q];
            qsort(v, m, sizeof v[0], comparer);
            double pos = rang * (double)(m - 1);
            size_t bas = (size_t)pos;
            attendu = 10.0 * (bas + 1 < m ? v[bas] + (pos - (double)bas) * (v[bas + 1] - v[bas]) : v[m - 1]);
            appris++;
        }
        if (!(fabs(sorties[k].seuil[j] - attendu) <= 1e-12 * (1.0 + attendu))) {
            if (faux == 0) fprintf(stderr, "  époque %zu : seuil %.6f, attendu %.6f\n", k, sorties[k].seuil[j], attendu);
            faux++;
        }
        if (k % TRANCHE == 0) maxi[n] = -INFINITY;
        if (isfinite(sorties[k].c_bruit_code_m) && sorties[k].c_bruit_code_m > maxi[n]) maxi[n] = sorties[k].c_bruit_code_m;
    }
    VERIFIER(alarmes == 0 && faux == 0 && appris == N_EPOQUES - tranches_min * TRANCHE);
}

static void le_niveau_appris_est_le_rang_demande_des_tranches_de_la_fenetre(void)
{
    comparer_le_niveau(600.0, 2, 300.0, 0.7); /* quinze tranches gardées, les cinq plus jeunes laissées de côté */
    comparer_le_niveau(60.0, 2, 300.0, 0.7);  /* fenêtre plus courte que le retard : le strict nécessaire est gardé */
    comparer_le_niveau(600.0, 2, 0.0, 1.0);   /* le maximum de la fenêtre, sans retard */
    comparer_le_niveau(1200.0, 10, 0.0, 0.5); /* la médiane */
    /* Une tranche d'une seconde est la plus courte admise. */
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    for (int q = 0; q < VP_BR_N_APPRIS; q++) r.retard_s[q] = 0.0;
    r.appris_tranche_s = 1.0;
    vp_brouillage *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_OK && b != nullptr);
    vp_brouillage_liberer(b);
    r.appris_tranche_s = 0.5;
    VERIFIER(vp_brouillage_creer(&r, position, &b) == GC_ERR_ARG);
}

/* Une alarme n'entre pas dans le niveau appris : après une rafale de bruit, le seuil du bruit est celui d'avant
 * (ici le niveau est le maximum de la fenêtre : une seule tranche apprise pendant la rafale se verrait). */
static void une_alarme_n_entre_pas_dans_le_niveau_appris(void)
{
    vp_pert_bilan bilan;
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    r.rang[VP_BR_A_BRUIT_CODE] = 1.0;
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    vp_perturbation pert = {.genre = VP_PERT_J2, .debut = DEBUT, .duree = 120, .intensite = 5.0, .azimut_rad = 0.7, .graine = 3};
    VERIFIER(vp_perturber(&pert, c, verite, N_EPOQUES, 1.0, &bilan) == GC_OK);
    if (suivre(c, &r, 0, 0)) {
        size_t en_alarme = 0;
        double bruit_max = 0.0;
        for (size_t k = DEBUT; k < DEBUT + 120; k++) {
            if (sorties[k].etat != VP_BR_SAIN) en_alarme++;
            if (sorties[k].c_bruit_code_m > bruit_max) bruit_max = sorties[k].c_bruit_code_m;
        }
        double avant = sorties[DEBUT - 1].seuil[VP_BR_A_BRUIT_CODE], apres = sorties[N_EPOQUES - 1].seuil[VP_BR_A_BRUIT_CODE];
        VERIFIER(sorties[DEBUT - 1].etat == VP_BR_SAIN && en_alarme >= 115 && sorties[N_EPOQUES - 1].etat == VP_BR_SAIN);
        VERIFIER(3.0 * bruit_max > 2.0 * avant); /* la rafale apprise aurait au moins doublé le seuil */
        VERIFIER(apres < 1.2 * avant);
        if (!(apres < 1.2 * avant)) fprintf(stderr, "  seuil du bruit du code : %.2f m avant, %.2f m après\n", avant, apres);
    }
    liberer(c);
}

/* Une époque abîmée où le même satellite est donné deux cents fois : il compte une fois, sans déborder des tableaux. */
static void un_satellite_donne_plusieurs_fois_ne_compte_qu_une_fois(void)
{
    vp_reglages_brouillage r;
    vp_reglages_brouillage_defaut(&r);
    vp_brouillage *a = nullptr, *b = nullptr;
    VERIFIER(vp_brouillage_creer(&r, position, &a) == GC_OK && vp_brouillage_creer(&r, position, &b) == GC_OK);
    for (size_t k = 0; a && b && k < 3; k++) {
        ge_epoch_obs e;
        bool ok = copier_epoque(&origine[k], &e);
        for (size_t i = 0; i < 200 && ok; i++) {
            ge_sat_obs so = {.sat = origine[k].sats[0].sat, .has_glo_channel = origine[k].sats[0].has_glo_channel, .glo_channel = origine[k].sats[0].glo_channel};
            for (size_t q = 0; q < origine[k].sats[0].n_signals && ok; q++) ok = ge_sat_obs_push(&so, &origine[k].sats[0].signals[q]) == GC_OK;
            if (ok) ok = ge_epoch_obs_push(&e, &so) == GC_OK;
            ge_sat_obs_free(&so);
        }
        VERIFIER(ok);
        vp_br_sortie sa, sb;
        VERIFIER(vp_brouillage_epoque(a, origine[k].t, &origine[k], &scene->run.nav, &sa) == GC_OK);
        VERIFIER(vp_brouillage_epoque(b, origine[k].t, &e, &scene->run.nav, &sb) == GC_OK);
        VERIFIER(sa.n_sats == sb.n_sats && sa.etat == sb.etat && sa.depassements == sb.depassements);
        ge_epoch_obs_free(&e);
    }
    vp_brouillage_liberer(a);
    vp_brouillage_liberer(b);
}

/* Ce que le détecteur compte comme perdu, époque par époque : un signal sans phase, ou dont le code ou la phase
 * n'est pas un nombre, est ignoré (une fréquence perdue) ; un satellite parti est compté une fois, pas à chaque
 * époque ; un satellite qui revient après une absence n'est pas un saut de cycle, même si sa phase a changé. */
static void les_signaux_inutilisables_sont_ignores_et_les_pertes_comptees_une_fois(void)
{
    gc_sat h[4];
    VERIFIER(satellites_hauts(h, 4, false) == 4);
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    const size_t K = DEBUT;
    /* Un récepteur à deux fréquences (la station simulée en donne trois : la troisième prendrait la place de la
     * deuxième, et rien ne serait perdu). */
    for (size_t k = 0; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++) {
            VERIFIER(c[k].sats[i].n_signals >= 2);
            if (c[k].sats[i].n_signals > 2) c[k].sats[i].n_signals = 2;
        }
    size_t n_avant = c[K - 1].n_sats;
    VERIFIER(n_avant >= 8 && c[K].n_sats == n_avant && c[K + 10].n_sats == n_avant && c[K + 40].n_sats == n_avant);
    if (!suivre(c, nullptr, 0, 0)) {
        liberer(c);
        return;
    }
    memcpy(calmes, sorties, sizeof calmes);
    for (size_t k = K; k < K + 6; k++) {
        ge_sat_obs *o0 = sat_de(&c[k], h[0]), *o1 = sat_de(&c[k], h[1]), *o2 = sat_de(&c[k], h[2]);
        VERIFIER(o0 && o1 && o2);
        if (!o0 || !o1 || !o2) continue;
        o0->signals[1].has_phase = false;
        o1->signals[1].phase = NAN;
        o2->signals[1].code = NAN;
    }
    /* Le quatrième s'en va à K + 10, revient à K + 40 avec une autre ambiguïté sur sa première fréquence. */
    for (size_t k = K + 10; k < N_EPOQUES; k++) {
        ge_sat_obs *o3 = sat_de(&c[k], h[3]);
        VERIFIER(o3 != nullptr);
        if (!o3) continue;
        if (k < K + 40) {
            o3->n_signals = 0;
        } else {
            double l = longueur_d_onde(o3, &o3->signals[0]);
            VERIFIER(l > 0.0);
            if (l > 0.0) o3->signals[0].phase += 1.0 / l;
        }
    }
    if (suivre(c, nullptr, 0, 0)) {
        double n_prec = 2.0 * (double)n_avant;
        VERIFIER(calmes[K].n_perdus_part == 0.0 && calmes[K + 10].n_perdus_part == 0.0);
        VERIFIER(sorties[K - 1].n_sats == n_avant && sorties[K - 1].n_perdus_part == 0.0);
        VERIFIER(sorties[K].n_sats == n_avant && fabs(sorties[K].n_perdus_part - 3.0 / n_prec) < 1e-12);
        VERIFIER(sorties[K + 1].n_perdus_part == 0.0 && sorties[K + 6].n_perdus_part == 0.0);
        VERIFIER(sorties[K + 10].n_sats == n_avant - 1 && fabs(sorties[K + 10].n_perdus_part - 2.0 / n_prec) < 1e-12);
        VERIFIER(sorties[K + 11].n_perdus_part == 0.0 && sorties[K + 39].n_perdus_part == 0.0);
        /* Les fréquences revenues à K + 6 et le satellite revenu à K + 40 ne sont pas des sauts de cycle. */
        VERIFIER(en_saut(&sorties[K + 6]) == en_saut(&calmes[K + 6]));
        VERIFIER(sorties[K + 40].n_sats == n_avant && en_saut(&sorties[K + 40]) == en_saut(&calmes[K + 40]) && en_saut(&sorties[K + 41]) == en_saut(&calmes[K + 41]));
        bool sain = true;
        for (size_t k = K - 1; k < K + 100; k++) sain = sain && sorties[k].etat == VP_BR_SAIN;
        VERIFIER(sain);
    }
    liberer(c);
}

/* Deux époques séparées de cinq secondes se comparent encore ; au-delà, non : aucun indicateur d'une époque à
 * l'autre n'est calculé à la reprise. */
static void au_dela_de_cinq_secondes_de_trou_deux_epoques_ne_se_comparent_plus(void)
{
    const size_t K = DEBUT;
    if (suivre(origine, nullptr, K, K + 4)) { /* quatre époques non reçues : cinq secondes entre deux mesures */
        VERIFIER(sorties[K + 4].n_perdus_part == 0.0 && isfinite(sorties[K + 4].c_bruit_code_m) && sorties[K + 4].etat == VP_BR_SAIN);
    }
    if (suivre(origine, nullptr, K, K + 5)) { /* six secondes */
        VERIFIER(isnan(sorties[K + 5].n_perdus_part) && isnan(sorties[K + 5].c_bruit_code_m) && isnan(sorties[K + 5].h_saut_m));
        VERIFIER(sorties[K + 5].n_sats == sorties[K - 1].n_sats && sorties[K + 5].etat == VP_BR_SAIN);
        VERIFIER(isfinite(sorties[K + 6].c_bruit_code_m) && sorties[K + 6].n_perdus_part == 0.0);
    }
}

/* Un saut de cycle que le récepteur annonce compte même si la phase ne le montre pas, pendant la fenêtre des sauts
 * (dix secondes) et pas une de plus ; un saut que le récepteur n'annonce pas et qui déplace la phase des deux
 * fréquences de la même longueur (la combinaison sans géométrie ne bouge pas) compte aussi, sans alarme. */
static void un_saut_annonce_ou_realigne_compte_dans_les_sauts(void)
{
    gc_sat h[2];
    VERIFIER(satellites_hauts(h, 2, false) == 2);
    if (!suivre(origine, nullptr, 0, 0)) return;
    memcpy(calmes, sorties, sizeof calmes);
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    const size_t K = DEBUT, K2 = DEBUT + 100;
    ge_sat_obs *oa = sat_de(&c[K], h[0]);
    VERIFIER(oa && oa->n_signals >= 2);
    if (oa && oa->n_signals > 0) oa->signals[0].slip = true;
    for (size_t k = K2; k < N_EPOQUES; k++) {
        ge_sat_obs *ob = sat_de(&c[k], h[1]);
        VERIFIER(ob != nullptr);
        if (!ob) continue;
        for (size_t q = 0; q < ob->n_signals; q++) {
            double l = longueur_d_onde(ob, &ob->signals[q]);
            VERIFIER(l > 0.0);
            if (l > 0.0) ob->signals[q].phase += 20.0 / l;
        }
    }
    if (suivre(c, nullptr, 0, 0)) {
        /* Un satellite de plus en saut pendant dix époques, pas une de plus. */
        VERIFIER(en_saut(&sorties[K - 1]) == en_saut(&calmes[K - 1]));
        for (size_t k = K; k < K + 10; k++) VERIFIER(en_saut(&sorties[k]) == en_saut(&calmes[k]) + 1);
        VERIFIER(en_saut(&sorties[K + 10]) == en_saut(&calmes[K + 10]));
        VERIFIER(en_saut(&sorties[K2 - 1]) == en_saut(&calmes[K2 - 1]) && en_saut(&sorties[K2]) == en_saut(&calmes[K2]) + 1);
        VERIFIER(en_saut(&sorties[K2 + 9]) == en_saut(&calmes[K2 + 9]) + 1 && en_saut(&sorties[K2 + 10]) == en_saut(&calmes[K2 + 10]));
        bool sain = true;
        for (size_t k = K - 1; k < K2 + 100; k++) sain = sain && sorties[k].etat == VP_BR_SAIN && sorties[k].n_sats == calmes[k].n_sats;
        VERIFIER(sain);
    }
    liberer(c);
}

/* Marque malsaines (ou rend saines) toutes les éphémérides d'un satellite. */
static void changer_sante(gc_sat sat, bool sain)
{
    for (size_t i = 0; i < scene->run.nav.n_lists; i++) {
        ge_nav_list *l = &scene->run.nav.lists[i];
        if (gc_sat_cmp(l->sat, sat) != 0) continue;
        for (size_t q = 0; q < l->n; q++) {
            if (l->list[q].glonass) l->list[q].g.healthy = sain;
            else l->list[q].k.healthy = sain;
        }
    }
}

/* Un satellite que son éphéméride déclare malsain n'entre pas dans les résidus de code : son code peut être faux
 * de 30 m sans alarme. Le même décalage sur un satellite sain est vu. */
static void un_satellite_declare_malsain_n_entre_pas_dans_les_residus(void)
{
    gc_sat hauts[1];
    VERIFIER(satellites_hauts(hauts, 1, false) == 1);
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    for (size_t k = DEBUT; k < N_EPOQUES; k++) {
        ge_sat_obs *o = sat_de(&c[k], hauts[0]);
        if (!o) continue;
        for (size_t q = 0; q < o->n_signals; q++) o->signals[q].code += 30.0;
    }
    passage p = jouer(c, DEBUT, N_EPOQUES);
    VERIFIER(!p.alarme_avant && p.k_detecte != SIZE_MAX && p.cause == VP_BR_RESIDUS && p.r_code_max > 20.0);
    changer_sante(hauts[0], false);
    p = jouer(c, DEBUT, N_EPOQUES);
    changer_sante(hauts[0], true);
    VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.r_code_max < 2.0);
    if (p.k_detecte != SIZE_MAX) fprintf(stderr, "  satellite malsain : alarme « %s » après %zu s, résidu de code %.2f m\n", VP_BR_CAUSES[p.cause], p.k_detecte - DEBUT, p.r_code_max);
    liberer(c);
}

/* L'horloge du satellite donnée par l'éphéméride est retirée de la distance calculée, dérive comprise : un satellite
 * dont l'horloge dérive de 0,3 m par seconde (éphéméride et mesures d'accord) ne montre aucun résidu. */
static void l_horloge_du_satellite_est_retiree_derive_comprise(void)
{
    gc_sat hauts[1];
    VERIFIER(satellites_hauts(hauts, 1, true) == 1);
    const double derive = 1.0e-9; /* s/s */
    double sauve[N_EPH_MAX];
    size_t n = 0;
    for (size_t i = 0; i < scene->run.nav.n_lists; i++) {
        ge_nav_list *l = &scene->run.nav.lists[i];
        if (gc_sat_cmp(l->sat, hauts[0]) != 0) continue;
        for (size_t q = 0; q < l->n && n < N_EPH_MAX; q++, n++) {
            sauve[n] = l->list[q].k.af1;
            l->list[q].k.af1 += derive;
        }
    }
    VERIFIER(n > 0);
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (c) {
        double plus_grand = 0.0;
        for (size_t k = 0; k < N_EPOQUES; k++) {
            ge_sat_obs *o = sat_de(&c[k], hauts[0]);
            const ge_ephemeris *e = ge_nav_store_select(&scene->run.nav, hauts[0], c[k].t);
            VERIFIER(o && e && !e->glonass);
            if (!o || !e || e->glonass) continue;
            double ajout = -GC_C * derive * ge_epoch_diff(c[k].t, e->k.toc);
            if (fabs(ajout) > plus_grand) plus_grand = fabs(ajout);
            for (size_t q = 0; q < o->n_signals; q++) {
                double l = longueur_d_onde(o, &o->signals[q]);
                VERIFIER(l > 0.0);
                o->signals[q].code += ajout;
                if (l > 0.0) o->signals[q].phase += ajout / l;
            }
        }
        VERIFIER(plus_grand > 100.0); /* l'essai déplace bien le satellite de centaines de mètres */
        passage p = jouer(c, DEBUT, DEBUT);
        VERIFIER(!p.alarme_avant && p.k_detecte == SIZE_MAX && p.r_code_max < 2.0);
        if (p.alarme_avant || p.k_detecte != SIZE_MAX || p.r_code_max >= 2.0) fprintf(stderr, "  horloge du satellite : résidu de code %.2f m\n", p.r_code_max);
        liberer(c);
    }
    n = 0;
    for (size_t i = 0; i < scene->run.nav.n_lists; i++) {
        ge_nav_list *l = &scene->run.nav.lists[i];
        if (gc_sat_cmp(l->sat, hauts[0]) != 0) continue;
        for (size_t q = 0; q < l->n && n < N_EPH_MAX; q++, n++) l->list[q].k.af1 = sauve[n];
    }
}

/* Avec cinq satellites exactement, les bruits, la chute du signal et l'écart commun code − phase sont calculés ;
 * avec quatre, ils ne le sont plus, mais l'horloge est encore suivie et les résidus de code calculés. */
static void cinq_satellites_suffisent_aux_indicateurs_et_quatre_aux_residus(void)
{
    gc_sat hauts[5];
    VERIFIER(satellites_hauts(hauts, 5, false) == 5);
    for (size_t garde = 5; garde >= 4; garde--) {
        ge_epoch_obs *c = copie();
        VERIFIER(c != nullptr);
        if (!c) return;
        for (size_t k = 0; k < N_EPOQUES; k++)
            for (size_t i = 0; i < c[k].n_sats; i++) {
                bool garder = false;
                for (size_t q = 0; q < garde; q++) garder = garder || gc_sat_cmp(c[k].sats[i].sat, hauts[q]) == 0;
                if (!garder) c[k].sats[i].n_signals = 0;
            }
        if (suivre(c, nullptr, 0, 0)) {
            const vp_br_sortie *s = &sorties[N_EPOQUES - 1];
            VERIFIER(s->n_sats == garde && isfinite(s->r_code_m));
            if (garde == 5) VERIFIER(isfinite(s->c_bruit_code_m) && isfinite(s->c_bruit_phase_m) && isfinite(s->c_commun_m) && isfinite(s->s_chute_db));
            else VERIFIER(isnan(s->c_bruit_code_m) && isnan(s->c_bruit_phase_m) && isnan(s->c_commun_m));
        }
        liberer(c);
    }
}

/* Un leurre qui décale d'un bloc le code de tous les satellites et retarde l'un d'eux au même instant : le retard
 * est encore reconnu (le saut de son code est comparé à la part commune du code, pas à celle de la phase). */
static void un_retard_est_reconnu_meme_si_tous_les_codes_sautent_au_meme_instant(void)
{
    vp_pert_bilan bilan;
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    vp_perturbation pert = {.genre = VP_PERT_L3, .debut = DEBUT, .duree = 120, .intensite = 10.0, .azimut_rad = 0.7, .graine = 12};
    VERIFIER(vp_perturber(&pert, c, verite, N_EPOQUES, 1.0, &bilan) == GC_OK);
    for (size_t k = DEBUT; k < N_EPOQUES; k++)
        for (size_t i = 0; i < c[k].n_sats; i++)
            for (size_t q = 0; q < c[k].sats[i].n_signals; q++) c[k].sats[i].signals[q].code += 8.0;
    passage p = jouer(c, DEBUT, DEBUT + 120);
    VERIFIER(!p.alarme_avant && p.k_detecte == DEBUT && p.cause == VP_BR_RESIDUS);
    if (p.k_detecte != DEBUT) fprintf(stderr, "  vu après %ld s, cause « %s »\n", p.k_detecte == SIZE_MAX ? -1L : (long)p.k_detecte - (long)DEBUT, VP_BR_CAUSES[p.cause]);
    liberer(c);
}

/* Le saut d'une milliseconde juste après un trou dans les époques : trop peu de satellites ont une variation
 * précédente pour juger du déplacement de l'instant de mesure ; il est retiré d'après le saut de 300 km (le cas des
 * récepteurs réels), et l'époque suivante ne montre rien. */
static void un_saut_d_une_milliseconde_juste_apres_un_trou_est_tolere(void)
{
    const size_t G = DEBUT;
    double plus_grand;
    ge_epoch_obs *c = copie_milliseconde(1.0, 1.0, G + 7, &plus_grand);
    if (!c) return;
    VERIFIER(plus_grand > 0.3);
    if (suivre(origine, nullptr, G, G + 6)) {
        double calme = sorties[G + 8].r_phase_m;
        VERIFIER(isfinite(calme));
        if (suivre(c, nullptr, G, G + 6)) {
            VERIFIER(isnan(sorties[G + 6].h_saut_m) && isnan(sorties[G + 7].h_saut_m)); /* pas encore de seconde différence */
            VERIFIER(sorties[G + 7].h_milliseconde);
            VERIFIER(isfinite(sorties[G + 8].r_phase_m) && sorties[G + 8].r_phase_m < calme + 0.02 && fabs(sorties[G + 8].h_saut_m) < 0.5);
            if (!(sorties[G + 8].r_phase_m < calme + 0.02)) fprintf(stderr, "  écart de phase d'un satellite %.3f m (sans le saut : %.3f m)\n", sorties[G + 8].r_phase_m, calme);
            /* Un seul saut, reconnu une seule fois : rien n'est plus retiré aux époques suivantes (un déplacement mal
             * retiré à l'époque du saut se « rattraperait » à chacune des suivantes). */
            bool sain = true, une_fois = true;
            for (size_t k = G + 6; k < G + 100; k++) sain = sain && sorties[k].etat == VP_BR_SAIN;
            for (size_t k = G + 8; k < G + 100; k++) une_fois = une_fois && !sorties[k].h_milliseconde;
            VERIFIER(sain && une_fois);
        }
    }
    liberer(c);
}

/* ---- Détecteur branché dans le banc complet ------------------------------------------------- */

/* Compte les lignes « t,role,rang,… » du fichier d'états pour ce récepteur, et rend la première et la dernière époque. */
static size_t lignes_d_etat(FILE *f, const char *role, size_t rang, size_t *premiere, size_t *derniere)
{
    char ligne[160];
    size_t n = 0;
    rewind(f);
    while (fgets(ligne, sizeof ligne, f)) {
        size_t t, q;
        char r[8];
        if (sscanf(ligne, "%zu,%7[a-z],%zu,", &t, r, &q) != 3 || strcmp(r, role) != 0 || q != rang) continue;
        if (n == 0) *premiere = t;
        *derniere = t;
        n++;
    }
    return n;
}

static void dans_le_banc_une_base_brouillee_se_tait_pour_le_vbs_plus_et_le_rover_est_signale(void)
{
    /* Un petit réseau calme, un rover à 7,5 km. La base centrale perd tous ses satellites pendant 100 s ; puis le
     * rover subit une chute de 15 dB pendant 60 s. */
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 5, .chauffe_s = 900.0, .duree_s = 600.0, .distances_km = {7.5}, .n_rovers = 1};
    vp_scene *s = calloc(1, sizeof *s);
    vp_table *t = calloc(1, sizeof *t);
    FILE *etats = tmpfile(), *journal = tmpfile();
    VERIFIER(s && t && etats && journal);
    if (!s || !t || !etats || !journal || vp_scene_creer(&r, s) != GC_OK) {
        VERIFIER(false);
        free(s);
        free(t);
        return;
    }
    vp_pert_bilan bilan;
    vp_perturbation p = {.genre = VP_PERT_J3, .debut = s->chauffe + 200, .duree = 100, .intensite = 1.0, .graine = 21};
    VERIFIER(vp_perturber(&p, s->run.receivers[0].obs, s->run.receivers[0].truth, s->n, 1.0, &bilan) == GC_OK);
    p = (vp_perturbation){.genre = VP_PERT_J1, .debut = s->chauffe + 400, .duree = 60, .intensite = 15.0, .graine = 22};
    VERIFIER(vp_perturber(&p, s->run.receivers[VP_N_BASES].obs, s->run.receivers[VP_N_BASES].truth, s->n, 1.0, &bilan) == GC_OK);
    vp_brouillage *det[VP_N_BASES + VP_MAX_ROVERS] = {nullptr};
    vp_reglages_brouillage rb;
    vp_reglages_brouillage_defaut(&rb);
    for (size_t q = 0; q < VP_N_BASES + 1; q++) {
        double pos[3];
        ge_geodetic_to_ecef(s->recepteurs[q].marker, pos);
        VERIFIER(vp_brouillage_creer(&rb, pos, &det[q]) == GC_OK);
    }
    vp_options_jeu o = {.journal = journal, VP_OPTIONS_LIVREES};
    o.brouillage = det;
    o.brouillage_etats = etats;
    VERIFIER(vp_jouer_avec(s, t, &o) == GC_OK);
    /* La base centrale : non saine pendant l'événement, et de nouveau saine moins d'une minute après. */
    size_t a = 0, z = 0, n = lignes_d_etat(etats, "base", 0, &a, &z);
    VERIFIER(n >= 100 && a >= 200 && a <= 202 && z >= 299 && z < 360);
    if (!(n >= 100 && a >= 200 && a <= 202 && z >= 299 && z < 360)) fprintf(stderr, "  base 0 : %zu époques non saines, de %zu à %zu s\n", n, a, z);
    /* Les autres bases ne sont pas signalées. */
    for (size_t q = 1; q < VP_N_BASES; q++) VERIFIER(lignes_d_etat(etats, "base", q, &a, &z) == 0);
    /* Le rover : signalé pendant sa chute de signal. */
    n = lignes_d_etat(etats, "rover", 0, &a, &z);
    VERIFIER(n >= 55 && a >= 400 && a <= 410 && z >= 455 && z < 520);
    if (!(n >= 55 && a >= 400 && a <= 410 && z >= 455 && z < 520)) fprintf(stderr, "  rover : %zu époques non saines, de %zu à %zu s\n", n, a, z);
    /* Le journal le dit, et le rover a reçu une correction du VBS+ à toutes les époques (les six autres bases servent). */
    char ligne[400];
    bool dit = false, revenu = false;
    rewind(journal);
    while (fgets(ligne, sizeof ligne, journal)) {
        if (strstr(ligne, "base 0 : mesures dégradées (satellites perdus)")) dit = true;
        if (strstr(ligne, "base 0 : mesures de nouveau saines")) revenu = true;
    }
    VERIFIER(dit && revenu);
    vp_mesure plus = {0};
    for (size_t q = 0; q < VP_N_TRANCHES; q++) vp_ajouter(&plus, &t->m[VP_SC_CALME][VP_VOIE_PLUS][q]);
    VERIFIER(plus.epoques == 600 && plus.sans_correction == 0);
    if (!(plus.epoques == 600 && plus.sans_correction == 0)) fprintf(stderr, "  vbs+ : %llu époques, %llu sans correction\n", (unsigned long long)plus.epoques, (unsigned long long)plus.sans_correction);
    for (size_t q = 0; q < VP_N_BASES + 1; q++) vp_brouillage_liberer(det[q]);
    fclose(etats);
    fclose(journal);
    vp_scene_liberer(s);
    free(s);
    free(t);
}
/* ---- Scénarios posés sur les mesures ----------------------------------------------------------- */

static const ge_obs_signal *signal_de(const ge_epoch_obs *e, gc_sat sat, gc_signal sig)
{
    const ge_sat_obs *so = ge_epoch_obs_sat(e, sat);
    return so ? ge_sat_obs_signal(so, sig) : nullptr;
}

/* Vrai si l'époque `k` de la copie est restée celle d'origine. */
static bool intacte(const ge_epoch_obs *c, size_t k)
{
    const ge_epoch_obs *a = &origine[k], *b = &c[k];
    if (a->n_sats != b->n_sats) return false;
    for (size_t i = 0; i < a->n_sats; i++)
        for (size_t q = 0; q < a->sats[i].n_signals; q++) {
            const ge_obs_signal *x = &a->sats[i].signals[q], *y = signal_de(b, a->sats[i].sat, x->sig);
            if (!y || x->code != y->code || x->phase != y->phase || x->cnr != y->cnr || x->slip != y->slip || x->lock_ms != y->lock_ms) return false;
        }
    return true;
}

static void chaque_scenario_change_ce_qu_il_dit_et_rien_d_autre(void)
{
    static const struct {
        vp_pert_genre genre;
        double x;
        bool dure; /* laisse une trace après la fin (saut de cycle, saut d'horloge) */
    } cas[] = {{VP_PERT_J1, 6.0, false}, {VP_PERT_J2, 2.0, false}, {VP_PERT_J3, 0.5, true}, {VP_PERT_J4, 0.0, true}, {VP_PERT_L1, 0.05, false},
               {VP_PERT_L2, 30.0, true}, {VP_PERT_L3, 3.0, false}, {VP_PERT_L4, 30.0, false}, {VP_PERT_L5, 0.05, false}};
    for (size_t z = 0; z < sizeof cas / sizeof cas[0]; z++) {
        ge_epoch_obs *c = copie();
        VERIFIER(c != nullptr);
        if (!c) return;
        vp_perturbation p = {.genre = cas[z].genre, .debut = 500, .duree = 100, .intensite = cas[z].x, .azimut_rad = PI / 2.0, .graine = 20 + z};
        vp_pert_bilan b;
        VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_OK);
        VERIFIER(strlen(VP_PERT_NOMS[cas[z].genre]) == 2);
        /* Rien avant le début ; rien après la fin pour les scénarios qui ne laissent pas de trace. */
        for (size_t k = 0; k < 500; k += 7) VERIFIER(intacte(c, k));
        VERIFIER(intacte(c, 499) && !intacte(c, 500) && !intacte(c, 599));
        if (!cas[z].dure)
            for (size_t k = 600; k < N_EPOQUES; k += 11) VERIFIER(intacte(c, k));
        VERIFIER(b.epoques >= 100 && (cas[z].dure || b.epoques == 100));
        const ge_epoch_obs *a = &origine[550], *m = &c[550];
        size_t touches = 0;
        for (size_t i = 0; i < a->n_sats; i++) {
            const ge_sat_truth *v = nullptr;
            for (size_t q = 0; q < verite[550].n_sats; q++)
                if (gc_sat_cmp(verite[550].sats[q].sat, a->sats[i].sat) == 0) v = &verite[550].sats[q];
            for (size_t q = 0; q < a->sats[i].n_signals; q++) {
                const ge_obs_signal *x = &a->sats[i].signals[q], *y = signal_de(m, a->sats[i].sat, x->sig);
                double lambda = 1.0;
                VERIFIER(gc_wavelength(a->sats[i].sat.sys, x->sig.band, false, 0, &lambda) == GC_OK);
                if (!y) {
                    VERIFIER(cas[z].genre == VP_PERT_J3);
                    touches++;
                    continue;
                }
                double dc = y->code - x->code, dp = (y->phase - x->phase) * lambda;
                bool retarde = false;
                size_t rang = 0;
                if (cas[z].genre == VP_PERT_L3 || cas[z].genre == VP_PERT_L4)
                    for (size_t w = 0; w < b.n_sats && w < 4; w++)
                        if (gc_sat_cmp(b.sats[w], a->sats[i].sat) == 0) retarde = true, rang = w;
                switch (cas[z].genre) {
                case VP_PERT_J1: /* 6 dB de moins, un bruit de quelques décimètres au plus sur le code */
                    VERIFIER(fabs((y->cnr - x->cnr) + 6.0) < 1e-9 && fabs(dc) < 5.0 && fabs(dp) < 0.03 && dc != 0.0 && dp != 0.0);
                    break;
                case VP_PERT_J2:
                    VERIFIER(y->cnr == x->cnr && fabs(dc) < 12.0 && fabs(dp) < 0.12 && dc != 0.0 && dp != 0.0);
                    break;
                case VP_PERT_J3: VERIFIER(dc == 0.0 && dp == 0.0); break;
                case VP_PERT_J4: /* la phase a sauté d'un nombre entier de cycles, ou pas du tout ; le code n'a pas bougé */
                    VERIFIER(dc == 0.0 && fabs(dp / lambda - round(dp / lambda)) < 1e-6 && fabs(dp / lambda) <= 400.0);
                    break;
                case VP_PERT_L1: /* 5 cm par minute, 51 s après le début : le code seul */
                    VERIFIER(fabs(dc - 0.05 / 60.0 * 51.0) < 1e-6 && dp == 0.0);
                    break;
                case VP_PERT_L2: VERIFIER(fabs(dc - 30.0) < 1e-6 && fabs(dp - 30.0) < 1e-6); break;
                case VP_PERT_L3:
                case VP_PERT_L4:
                    if (retarde) VERIFIER(fabs(dc - b.retards_m[rang]) < 1e-6 && fabs(dp - b.retards_m[rang]) < 1e-6 && v && v->el >= 20.0 * PI / 180.0);
                    else VERIFIER(dc == 0.0 && dp == 0.0);
                    break;
                case VP_PERT_L5: /* antenne partie vers l'est : la distance diminue pour un satellite à l'est */
                    VERIFIER(v != nullptr);
                    if (v) VERIFIER(fabs(dc + cos(v->el) * sin(v->az) * 0.05 / 60.0 * 51.0) < 1e-6 && fabs(dp - dc) < 1e-6);
                    break;
                default: break;
                }
                if (dc != 0.0 || dp != 0.0 || y->cnr != x->cnr) touches++;
            }
        }
        VERIFIER(touches > 0);
        if (cas[z].genre == VP_PERT_L3) VERIFIER(b.n_sats == 1 && touches >= 2 && touches <= 3);
        if (cas[z].genre == VP_PERT_L5) VERIFIER(fabs(b.erreur_fin_m - 0.05 / 60.0 * 100.0) < 1e-9);
        if (cas[z].genre == VP_PERT_J3) {
            /* À la reprise : les satellites retirés reviennent avec un saut de cycle annoncé. */
            size_t annonces = 0;
            for (size_t i = 0; i < c[600].n_sats; i++)
                for (size_t q = 0; q < c[600].sats[i].n_signals; q++)
                    if (c[600].sats[i].signals[q].slip && c[600].sats[i].signals[q].lock_ms == 0) annonces++;
            VERIFIER(b.n_sats == (origine[500].n_sats + 1) / 2 && annonces >= b.n_sats && b.sauts == b.sauts_annonces && b.sauts >= b.n_sats);
            VERIFIER(c[550].n_sats == origine[550].n_sats - b.n_sats || c[550].n_sats + b.n_sats >= origine[550].n_sats);
        }
        liberer(c);
    }
    /* Le même tirage rend les mêmes mesures ; une autre graine, d'autres. */
    ge_epoch_obs *c1 = copie(), *c2 = copie(), *c3 = copie();
    VERIFIER(c1 && c2 && c3);
    if (c1 && c2 && c3) {
        vp_perturbation p = {.genre = VP_PERT_J2, .debut = 100, .duree = 10, .intensite = 1.0, .graine = 77};
        VERIFIER(vp_perturber(&p, c1, nullptr, N_EPOQUES, 1.0, nullptr) == GC_OK && vp_perturber(&p, c2, nullptr, N_EPOQUES, 1.0, nullptr) == GC_OK);
        p.graine = 78;
        VERIFIER(vp_perturber(&p, c3, nullptr, N_EPOQUES, 1.0, nullptr) == GC_OK);
        VERIFIER(c1[105].sats[0].signals[0].code == c2[105].sats[0].signals[0].code && c1[105].sats[0].signals[0].code != c3[105].sats[0].signals[0].code);
    }
    liberer(c1);
    liberer(c2);
    liberer(c3);
}

static void les_scenarios_impossibles_sont_refuses(void)
{
    ge_epoch_obs *c = copie();
    VERIFIER(c != nullptr);
    if (!c) return;
    vp_perturbation p = {.genre = VP_PERT_J2, .debut = 100, .duree = 10, .intensite = 1.0};
    vp_pert_bilan b;
    VERIFIER(vp_perturber(nullptr, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_NULL && vp_perturber(&p, nullptr, verite, N_EPOQUES, 1.0, &b) == GC_ERR_NULL);
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 0.0, &b) == GC_ERR_ARG);
    p.genre = VP_PERT_N;
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    p.genre = VP_PERT_J2;
    p.intensite = NAN;
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    p.intensite = 0.0;
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    p.intensite = -1.0;
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    p = (vp_perturbation){.genre = VP_PERT_J3, .debut = 100, .duree = 10, .intensite = 1.5};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    p = (vp_perturbation){.genre = VP_PERT_L1, .debut = 100, .duree = 0, .intensite = 0.1};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_ERR_ARG);
    /* Les scénarios qui ont besoin de l'azimut et de l'élévation des satellites les réclament. */
    p = (vp_perturbation){.genre = VP_PERT_L3, .debut = 100, .duree = 10, .intensite = 3.0};
    VERIFIER(vp_perturber(&p, c, nullptr, N_EPOQUES, 1.0, &b) == GC_ERR_NULL);
    p.genre = VP_PERT_L5;
    VERIFIER(vp_perturber(&p, c, nullptr, N_EPOQUES, 1.0, &b) == GC_ERR_NULL);
    /* Début au-delà des mesures : rien n'est posé, et c'est dit. */
    p = (vp_perturbation){.genre = VP_PERT_J2, .debut = N_EPOQUES, .duree = 10, .intensite = 1.0};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_NONE && b.epoques == 0);
    /* De même pour les scénarios qui choisissent leurs satellites à la première époque touchée : ils ne lisent pas
     * l'époque qui suivrait la dernière (ce tableau-ci s'arrête juste après elle : ASan le verrait). */
    p = (vp_perturbation){.genre = VP_PERT_L3, .debut = N_EPOQUES, .duree = 10, .intensite = 3.0};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_NONE && b.epoques == 0);
    p = (vp_perturbation){.genre = VP_PERT_J3, .debut = N_EPOQUES, .duree = 10, .intensite = 0.5};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_NONE && b.epoques == 0);
    /* Rien n'a été modifié par les appels refusés. */
    for (size_t k = 0; k < N_EPOQUES; k += 13) VERIFIER(intacte(c, k));
    /* Une durée qui dépasse la fin des mesures s'arrête à la fin. */
    p = (vp_perturbation){.genre = VP_PERT_L1, .debut = N_EPOQUES - 5, .duree = 100, .intensite = 0.6};
    VERIFIER(vp_perturber(&p, c, verite, N_EPOQUES, 1.0, &b) == GC_OK && b.epoques == 5 && fabs(b.erreur_fin_m - 0.05) < 1e-9);
    liberer(c);
}

/* ---- Bornes de l'injecteur, sur une petite scène faite à la main ---------------------------------
 * Essais ajoutés le 04/12/2026 après la passe de mutation de banc/vp_perturber.c : chacun regarde une ligne que
 * les deux essais ci-dessus ne regardaient pas (quel signal reçoit un saut, combien de satellites sont choisis,
 * le niveau du bruit ajouté, le pas de temps, le temps de verrouillage…). L'injecteur n'a pas changé. */

#define PETITE_N 40
#define PETITE_SATS_MAX 80
typedef struct {
    ge_epoch_obs obs[PETITE_N];
    ge_epoch_truth verite[PETITE_N];
} petite;

static void petite_liberer(petite *p)
{
    if (!p) return;
    for (size_t k = 0; k < PETITE_N; k++) {
        ge_epoch_obs_free(&p->obs[k]);
        ge_epoch_truth_free(&p->verite[k]);
    }
    free(p);
}

/* `ns` satellites GPS (PRN 1 à ns), deux signaux chacun (bandes 1 et 2), code et phase lisses, rapport signal/bruit
 * `cnr`, temps de verrouillage de dix minutes ; la bande 2 porte une phase si `phase2`. Vérité : élévation
 * `el_deg[i]` (45° si `el_deg` est nul), azimut 30° × rang. */
static petite *petite_scene(size_t ns, const double *el_deg, double cnr, bool phase2)
{
    petite *p = calloc(1, sizeof *p);
    if (!p || ns > PETITE_SATS_MAX) {
        free(p);
        return nullptr;
    }
    bool ok = true;
    for (size_t k = 0; k < PETITE_N && ok; k++) {
        p->obs[k].t = (ge_epoch){.sec = 1480000000 + (int64_t)k};
        p->verite[k].t = p->obs[k].t;
        p->verite[k].sats = calloc(ns ? ns : 1, sizeof *p->verite[k].sats);
        ok = p->verite[k].sats != nullptr;
        for (size_t i = 0; i < ns && ok; i++) {
            ge_sat_obs so = {.sat = {.sys = GC_GPS, .prn = (uint8_t)(i + 1)}};
            for (uint8_t bande = 1; bande <= 2 && ok; bande++) {
                ge_obs_signal x = {.sig = {.band = bande, .attr = 'C'}, .has_code = true, .has_phase = bande == 1 || phase2, .has_cnr = true, .has_lock = true,
                                   .code = 2.0e7 + 1000.0 * (double)i + (double)k, .phase = 1.0e8 + 10.0 * (double)i + (double)k + 0.25 * (double)bande,
                                   .cnr = cnr, .lock_ms = 600000};
                ok = ge_sat_obs_push(&so, &x) == GC_OK;
            }
            if (ok) ok = ge_epoch_obs_push(&p->obs[k], &so) == GC_OK;
            ge_sat_obs_free(&so);
            p->verite[k].sats[i] = (ge_sat_truth){.sat = {.sys = GC_GPS, .prn = (uint8_t)(i + 1)}, .el = (el_deg ? el_deg[i] : 45.0) * PI / 180.0, .az = 30.0 * (double)i * PI / 180.0};
            p->verite[k].n_sats = i + 1;
        }
    }
    if (!ok) {
        petite_liberer(p);
        return nullptr;
    }
    return p;
}

static const ge_obs_signal *petit_signal(const petite *p, size_t k, size_t i, uint8_t bande)
{
    return signal_de(&p->obs[k], (gc_sat){.sys = GC_GPS, .prn = (uint8_t)(i + 1)}, (gc_signal){.band = bande, .attr = 'C'});
}

static void un_saut_de_cycle_touche_le_signal_tire_et_lui_seul(void)
{
    /* J4 sur une seule époque, 80 tirages, deux scènes : la bande 2 sans phase, puis avec. Un saut est un nombre
     * entier de cycles, de 1 à 20, posé sur UN signal qui a une phase, à partir de son époque et jusqu'à la fin ;
     * le code ne bouge pas ; il y a de 1 à 4 tirages par époque. */
    size_t plus_de_sauts = 0, un_seul = 0;
    for (int avec_phase2 = 0; avec_phase2 < 2; avec_phase2++)
        for (uint64_t g = 1; g <= 80; g++) {
            petite *ref = petite_scene(8, nullptr, 45.0, avec_phase2 != 0), *c = petite_scene(8, nullptr, 45.0, avec_phase2 != 0);
            VERIFIER(ref && c);
            if (ref && c) {
                vp_perturbation p = {.genre = VP_PERT_J4, .debut = 10, .duree = 1, .graine = g};
                vp_pert_bilan b;
                int rc = vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b);
                VERIFIER(rc == GC_OK || rc == GC_NONE);
                VERIFIER(b.sauts <= 4 && b.sauts_annonces <= b.sauts && (rc == GC_OK) == (b.sauts > 0));
                if (b.sauts > plus_de_sauts) plus_de_sauts = b.sauts;
                size_t changes = 0, annonces = 0;
                for (size_t i = 0; i < 8; i++)
                    for (uint8_t bande = 1; bande <= 2; bande++) {
                        const ge_obs_signal *x = petit_signal(ref, 10, i, bande), *y = petit_signal(c, 10, i, bande);
                        VERIFIER(x && y);
                        if (!x || !y) continue;
                        double d = y->phase - x->phase;
                        VERIFIER(y->code == x->code && d == round(d) && fabs(d) <= 80.0);
                        if (bande == 2 && !avec_phase2) VERIFIER(d == 0.0 && !y->slip);
                        if (d != 0.0) {
                            changes++;
                            /* Le décalage dure : même écart à la dernière époque, rien à l'époque d'avant. */
                            const ge_obs_signal *xf = petit_signal(ref, PETITE_N - 1, i, bande), *yf = petit_signal(c, PETITE_N - 1, i, bande);
                            const ge_obs_signal *xa = petit_signal(ref, 9, i, bande), *ya = petit_signal(c, 9, i, bande);
                            VERIFIER(xf && yf && yf->phase - xf->phase == d && xa && ya && ya->phase == xa->phase);
                        }
                        if (y->slip) {
                            annonces++;
                            VERIFIER(d != 0.0 && y->has_lock && y->lock_ms == 0);
                        }
                    }
                /* Autant de signaux changés que de sauts (moins si deux tirages tombent sur le même signal). */
                VERIFIER(changes <= b.sauts && (b.sauts == 0 || changes >= 1) && annonces <= b.sauts_annonces);
                if (b.sauts == 1) {
                    un_seul++;
                    VERIFIER(changes == 1);
                }
            }
            petite_liberer(ref);
            petite_liberer(c);
        }
    VERIFIER(plus_de_sauts == 4 && un_seul >= 10);
}

static void apres_une_perte_chaque_signal_revient_avec_un_seul_saut_annonce(void)
{
    /* J1 de 30 dB sur des signaux à 45 dB-Hz : tous perdus pendant cinq époques. À la reprise, chaque phase a UN
     * saut entier, annoncé (drapeau, temps de verrouillage reparti de zéro et compté ensuite en millisecondes,
     * au pas de la grille). Puis J3 : la moitié des satellites, exactement. */
    for (int tour = 0; tour < 2; tour++) {
        double pas = tour == 0 ? 1.0 : 2.0;
        petite *ref = petite_scene(8, nullptr, 45.0, true), *c = petite_scene(8, nullptr, 45.0, true);
        VERIFIER(ref && c);
        if (ref && c) {
            vp_perturbation p = {.genre = VP_PERT_J1, .debut = 10, .duree = 5, .intensite = 30.0, .graine = 3};
            vp_pert_bilan b;
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, pas, &b) == GC_OK);
            VERIFIER(b.perdus == 8 * 2 * 5 && b.sauts == 16 && b.sauts_annonces == 16);
            for (size_t k = 10; k < 15; k++) VERIFIER(c->obs[k].n_sats == 0);
            VERIFIER(c->obs[9].n_sats == 8 && c->obs[15].n_sats == 8);
            for (size_t i = 0; i < 8; i++)
                for (uint8_t bande = 1; bande <= 2; bande++) {
                    const ge_obs_signal *x = petit_signal(ref, 15, i, bande), *y = petit_signal(c, 15, i, bande), *y3 = petit_signal(c, 18, i, bande), *x3 = petit_signal(ref, 18, i, bande);
                    VERIFIER(x && y && y3 && x3);
                    if (!x || !y || !y3 || !x3) continue;
                    double d = y->phase - x->phase;
                    VERIFIER(d != 0.0 && d == round(d) && fabs(d) <= 20.0 && y->code == x->code);
                    VERIFIER(y->slip && y->has_lock && y->lock_ms == 0);
                    VERIFIER(!y3->slip && y3->has_lock && y3->lock_ms == (uint64_t)(3.0 * pas * 1000.0) && y3->phase - x3->phase == d);
                }
        }
        petite_liberer(ref);
        petite_liberer(c);
    }
    for (uint64_t g = 1; g <= 12; g++) {
        petite *c = petite_scene(10, nullptr, 45.0, true);
        VERIFIER(c != nullptr);
        if (c) {
            vp_perturbation p = {.genre = VP_PERT_J3, .debut = 10, .duree = 5, .intensite = 0.5, .graine = g};
            vp_pert_bilan b;
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b) == GC_OK);
            VERIFIER(b.n_sats == 5 && b.perdus == 5 * 2 * 5 && b.sauts == 10 && b.sauts_annonces == 10);
            for (size_t k = 10; k < 15; k++) VERIFIER(c->obs[k].n_sats == 5);
            size_t annonces = 0;
            for (size_t i = 0; i < 10; i++)
                for (uint8_t bande = 1; bande <= 2; bande++) {
                    const ge_obs_signal *y = petit_signal(c, 15, i, bande);
                    VERIFIER(y != nullptr);
                    if (y && y->slip && y->lock_ms == 0) annonces++;
                }
            VERIFIER(c->obs[15].n_sats == 10 && annonces == 10);
        }
        petite_liberer(c);
    }
}

static void les_satellites_retardes_sont_hauts_distincts_et_en_nombre_voulu(void)
{
    vp_pert_bilan b;
    /* Aucun satellite au-dessus de 20° : rien à poser, pour L3 comme pour L4. */
    double bas[6] = {10.0, 12.0, 15.0, 19.0, 5.0, 8.0};
    petite *c = petite_scene(6, bas, 45.0, true);
    VERIFIER(c != nullptr);
    if (c) {
        vp_perturbation p = {.genre = VP_PERT_L3, .debut = 10, .duree = 5, .intensite = 3.0, .graine = 1};
        VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_NONE && b.epoques == 0);
        p.genre = VP_PERT_L4;
        VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_NONE && b.epoques == 0);
    }
    petite_liberer(c);
    /* Un seul satellite haut (le quatrième) : L3 le prend, L4 (qui en veut deux au moins) ne pose rien. */
    double un[6] = {10.0, 12.0, 15.0, 50.0, 5.0, 8.0};
    for (uint64_t g = 1; g <= 6; g++) {
        petite *ref = petite_scene(6, un, 45.0, true);
        c = petite_scene(6, un, 45.0, true);
        VERIFIER(ref && c);
        if (ref && c) {
            vp_perturbation p = {.genre = VP_PERT_L4, .debut = 10, .duree = 5, .intensite = 3.0, .graine = g};
            VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_NONE && b.epoques == 0);
            p.genre = VP_PERT_L3;
            VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_OK && b.n_sats == 1 && b.sats[0].prn == 4 && b.retards_m[0] == 3.0 && b.epoques == 5);
            for (size_t i = 0; i < 6; i++) {
                const ge_obs_signal *x = petit_signal(ref, 12, i, 1), *y = petit_signal(c, 12, i, 1);
                VERIFIER(x && y);
                if (x && y) VERIFIER(fabs((y->code - x->code) - (i == 3 ? 3.0 : 0.0)) < 1e-6);
            }
        }
        petite_liberer(ref);
        petite_liberer(c);
    }
    /* Deux satellites hauts : L4 les prend tous les deux. */
    double deux[6] = {10.0, 60.0, 15.0, 50.0, 5.0, 8.0};
    c = petite_scene(6, deux, 45.0, true);
    VERIFIER(c != nullptr);
    if (c) {
        vp_perturbation p = {.genre = VP_PERT_L4, .debut = 10, .duree = 5, .intensite = 3.0, .graine = 9};
        VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_OK && b.n_sats == 2 && b.sats[0].prn != b.sats[1].prn);
        VERIFIER((b.sats[0].prn == 2 || b.sats[0].prn == 4) && (b.sats[1].prn == 2 || b.sats[1].prn == 4));
    }
    petite_liberer(c);
    /* Huit hauts et quatre bas, 40 tirages : L4 en retarde 2, 3 ou 4 (les trois nombres sortent), tous hauts, tous
     * différents, chacun de 0,4 à 1 fois l'intensité. */
    double mele[12] = {45.0, 10.0, 50.0, 30.0, 15.0, 70.0, 25.0, 5.0, 80.0, 35.0, 18.0, 22.0};
    bool vu[5] = {false};
    for (uint64_t g = 1; g <= 40; g++) {
        petite *ref = petite_scene(12, mele, 45.0, true);
        c = petite_scene(12, mele, 45.0, true);
        VERIFIER(ref && c);
        if (ref && c) {
            vp_perturbation p = {.genre = VP_PERT_L4, .debut = 10, .duree = 5, .intensite = 10.0, .graine = g};
            VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_OK && b.n_sats >= 2 && b.n_sats <= 4);
            if (b.n_sats <= 4) vu[b.n_sats] = true;
            for (size_t w = 0; w < b.n_sats && w < 4; w++) {
                VERIFIER(b.sats[w].prn >= 1 && b.sats[w].prn <= 12 && mele[b.sats[w].prn - 1] >= 20.0 && b.retards_m[w] >= 4.0 && b.retards_m[w] <= 10.0);
                for (size_t y = 0; y < w; y++) VERIFIER(b.sats[y].prn != b.sats[w].prn);
            }
            /* Chaque satellite retardé l'est de son retard, les autres de rien. */
            for (size_t i = 0; i < 12; i++) {
                double attendu = 0.0;
                for (size_t w = 0; w < b.n_sats && w < 4; w++)
                    if (b.sats[w].prn == i + 1) attendu = b.retards_m[w];
                const ge_obs_signal *x = petit_signal(ref, 12, i, 2), *y = petit_signal(c, 12, i, 2);
                VERIFIER(x && y);
                if (x && y) VERIFIER(fabs((y->code - x->code) - attendu) < 1e-6); /* un code de 20 000 km ne porte pas mieux */
            }
        }
        petite_liberer(ref);
        petite_liberer(c);
    }
    VERIFIER(vu[2] && vu[3] && vu[4]);
    /* Soixante-dix satellites, tous hauts (plus que les 64 que l'injecteur retient) : rien ne déborde. */
    for (int genre = 0; genre < 3; genre++) {
        c = petite_scene(70, nullptr, 45.0, true);
        VERIFIER(c != nullptr);
        if (c) {
            vp_perturbation p = {.genre = genre == 0 ? VP_PERT_L3 : genre == 1 ? VP_PERT_L4 : VP_PERT_J3, .debut = 10, .duree = 5, .intensite = genre == 2 ? 0.5 : 3.0, .graine = 5};
            VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_OK);
            if (genre == 2) VERIFIER(b.n_sats == 35 && c->obs[12].n_sats == 35);
            else VERIFIER(b.n_sats >= 1 && b.n_sats <= 4);
        }
        petite_liberer(c);
    }
    /* Début juste après la dernière époque : rien n'est posé, pour les scénarios qui choisissent des satellites aussi. */
    c = petite_scene(8, nullptr, 45.0, true);
    VERIFIER(c != nullptr);
    if (c) {
        vp_perturbation p = {.genre = VP_PERT_L3, .debut = PETITE_N, .duree = 5, .intensite = 3.0, .graine = 1};
        VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_NONE);
        p.genre = VP_PERT_J3;
        p.intensite = 0.5;
        VERIFIER(vp_perturber(&p, c->obs, c->verite, PETITE_N, 1.0, &b) == GC_NONE);
    }
    petite_liberer(c);
}

static void le_bruit_d_une_chute_suit_la_loi_du_bruit_thermique(void)
{
    /* Signaux à 40 dB-Hz, chute de 10 dB : le bruit ajouté a pour écart-type 0,3 m × √(b(30)² − b(40)²) sur le code
     * et 1 mm × la même racine sur la phase, avec b(r) = 10^((45 − r)/20). 60 tirages, 43 200 mesures : l'écart-type
     * mesuré est à 2 % près celui de la loi, la moyenne est nulle. */
    double s0 = pow(10.0, 5.0 / 20.0), s1 = pow(10.0, 15.0 / 20.0), plus = sqrt(s1 * s1 - s0 * s0);
    double sc = 0.0, sc2 = 0.0, sp = 0.0, sp2 = 0.0, lambda1 = 0.0, lambda2 = 0.0;
    size_t n = 0;
    VERIFIER(gc_wavelength(GC_GPS, 1, false, 0, &lambda1) == GC_OK && gc_wavelength(GC_GPS, 2, false, 0, &lambda2) == GC_OK);
    for (uint64_t g = 1; g <= 60; g++) {
        petite *ref = petite_scene(12, nullptr, 40.0, true), *c = petite_scene(12, nullptr, 40.0, true);
        VERIFIER(ref && c);
        if (ref && c) {
            vp_perturbation p = {.genre = VP_PERT_J1, .debut = 5, .duree = 30, .intensite = 10.0, .graine = g};
            vp_pert_bilan b;
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b) == GC_OK && b.perdus == 0 && b.mesures == 12 * 2 * 30);
            for (size_t k = 5; k < 35; k++)
                for (size_t i = 0; i < 12; i++)
                    for (uint8_t bande = 1; bande <= 2; bande++) {
                        const ge_obs_signal *x = petit_signal(ref, k, i, bande), *y = petit_signal(c, k, i, bande);
                        VERIFIER(x && y);
                        if (!x || !y) continue;
                        double dc = y->code - x->code, dp = (y->phase - x->phase) * (bande == 1 ? lambda1 : lambda2);
                        VERIFIER(y->cnr == 30.0);
                        sc += dc, sc2 += dc * dc, sp += dp, sp2 += dp * dp, n++;
                    }
        }
        petite_liberer(ref);
        petite_liberer(c);
    }
    VERIFIER(n == 43200);
    if (n > 0) {
        double mc = sc / (double)n, ec = sqrt(sc2 / (double)n - mc * mc), mp = sp / (double)n, ep = sqrt(sp2 / (double)n - mp * mp);
        VERIFIER(fabs(ec / (0.3 * plus) - 1.0) < 0.02 && fabs(mc) < 0.03);
        VERIFIER(fabs(ep / (0.001 * plus) - 1.0) < 0.02 && fabs(mp) < 0.0001);
    }
    /* Le seuil de perte est à 25 dB-Hz : à 25 juste le signal est gardé, à 24,5 il est perdu. */
    for (int perdu = 0; perdu < 2; perdu++) {
        petite *c = petite_scene(6, nullptr, 45.0, true);
        VERIFIER(c != nullptr);
        if (c) {
            vp_perturbation p = {.genre = VP_PERT_J1, .debut = 5, .duree = 3, .intensite = perdu ? 20.5 : 20.0, .graine = 2};
            vp_pert_bilan b;
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b) == GC_OK);
            VERIFIER(perdu ? (b.perdus == 6 * 2 * 3 && c->obs[6].n_sats == 0) : (b.perdus == 0 && c->obs[6].n_sats == 6 && c->obs[6].sats[0].signals[0].cnr == 25.0));
        }
        petite_liberer(c);
    }
}

static void le_pas_de_la_grille_compte_et_ce_qui_ne_peut_pas_etre_change_ne_l_est_pas(void)
{
    vp_pert_bilan b;
    /* Rampe de 0,6 m par minute sur le code, cinq époques d'une grille à 2 s : 6 cm à la troisième, 10 cm à la fin. */
    petite *ref = petite_scene(6, nullptr, 45.0, true), *c = petite_scene(6, nullptr, 45.0, true);
    VERIFIER(ref && c);
    if (ref && c) {
        vp_perturbation p = {.genre = VP_PERT_L1, .debut = 10, .duree = 5, .intensite = 0.6, .graine = 1};
        VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 2.0, &b) == GC_OK && fabs(b.erreur_fin_m - 0.10) < 1e-12 && b.epoques == 5);
        const ge_obs_signal *x = petit_signal(ref, 12, 0, 1), *y = petit_signal(c, 12, 0, 1);
        VERIFIER(x && y);
        if (x && y) VERIFIER(fabs((y->code - x->code) - 0.06) < 1e-6 && y->phase == x->phase);
    }
    petite_liberer(ref);
    petite_liberer(c);
    /* Un signal sans code garde son champ de code ; un signal dont la longueur d'onde est inconnue garde sa phase. */
    for (int genre = 0; genre < 2; genre++) {
        c = petite_scene(6, nullptr, 45.0, true);
        VERIFIER(c != nullptr);
        if (c) {
            for (size_t k = 0; k < PETITE_N; k++) {
                c->obs[k].sats[0].signals[0].has_code = false;
                c->obs[k].sats[0].signals[0].code = 123.0;
                c->obs[k].sats[1].signals[1].sig.band = 7; /* pas de bande 7 pour le GPS */
                c->obs[k].sats[1].signals[1].phase = 456.0;
            }
            vp_perturbation p = {.genre = genre == 0 ? VP_PERT_L2 : VP_PERT_J2, .debut = 10, .duree = 5, .intensite = 30.0, .graine = 4};
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b) == GC_OK);
            for (size_t k = 10; k < 15; k++) {
                VERIFIER(c->obs[k].sats[0].signals[0].code == 123.0 && c->obs[k].sats[0].signals[0].phase != 1.0e8 + (double)k + 0.25);
                VERIFIER(c->obs[k].sats[1].signals[1].phase == 456.0 && c->obs[k].sats[1].signals[1].code != 2.0e7 + 1000.0 + (double)k);
            }
        }
        petite_liberer(c);
    }
    /* Des époques sans aucun satellite : rien n'est changé, et c'est dit (GC_NONE), pour chaque scénario sans vérité. */
    c = petite_scene(0, nullptr, 45.0, true);
    VERIFIER(c != nullptr);
    if (c) {
        static const vp_pert_genre genres[] = {VP_PERT_J1, VP_PERT_J2, VP_PERT_J3, VP_PERT_J4, VP_PERT_L1, VP_PERT_L2};
        for (size_t z = 0; z < sizeof genres / sizeof genres[0]; z++) {
            vp_perturbation p = {.genre = genres[z], .debut = 10, .duree = 5, .intensite = 0.5, .graine = 1};
            VERIFIER(vp_perturber(&p, c->obs, nullptr, PETITE_N, 1.0, &b) == GC_NONE && b.epoques == 0 && b.mesures == 0);
        }
    }
    petite_liberer(c);
}

int main(void)
{
    vp_reglages_scene r = {.scenario = VP_SC_CALME, .maille_km = 30.0, .graine = 11, .chauffe_s = 4200.0, .duree_s = 600.0, .distances_km = {7.5}, .n_rovers = 1, .sans_multitrajet = true};
    scene = calloc(1, sizeof *scene);
    if (!scene || vp_scene_creer(&r, scene) != GC_OK || scene->n != N_EPOQUES) {
        fprintf(stderr, "scène d'essai impossible\n");
        return 1;
    }
    origine = scene->run.receivers[0].obs;
    verite = scene->run.receivers[0].truth;
    ge_geodetic_to_ecef(scene->recepteurs[0].marker, position);
    ESSAI(une_station_calme_reste_saine);
    ESSAI(une_chute_du_rapport_signal_bruit_est_vue_en_quelques_secondes);
    ESSAI(une_rafale_de_bruit_sans_chute_du_rapport_est_vue);
    ESSAI(une_rafale_de_bruit_franche_est_vue_des_la_premiere_epoque);
    ESSAI(une_rafale_qui_monte_code_et_phase_ensemble_est_vue_des_la_premiere_epoque);
    ESSAI(la_perte_de_la_moitie_ou_de_tous_les_satellites_est_vue);
    ESSAI(une_rafale_de_sauts_de_cycle_est_vue);
    ESSAI(un_code_qui_derive_sans_la_phase_est_vu);
    ESSAI(un_saut_d_horloge_est_vu_et_une_milliseconde_entiere_est_toleree);
    ESSAI(un_saut_d_une_milliseconde_d_un_recepteur_reel_est_tolere);
    ESSAI(un_saut_de_cycle_ne_fausse_pas_l_epoque_suivante);
    ESSAI(une_epoque_manquante_ne_fait_pas_un_saut_d_horloge);
    ESSAI(un_retard_sur_un_ou_plusieurs_satellites_est_vu);
    ESSAI(l_alarme_tient_pendant_un_retard_reste_sous_le_seuil_du_residu_de_code);
    ESSAI(le_retour_d_une_base_qui_a_derive_ne_tient_pas_l_alarme);
    ESSAI(un_changement_d_ephemeride_ne_cache_pas_un_retard_et_ne_sonne_pas);
    ESSAI(un_retard_sur_un_satellite_a_une_seule_frequence_est_vu);
    ESSAI(les_seuils_s_apprennent_sur_la_station_et_ne_descendent_pas_sous_le_minimum);
    ESSAI(les_reglages_faux_et_les_epoques_en_arriere_sont_refuses);
    ESSAI(le_niveau_appris_est_le_rang_demande_des_tranches_de_la_fenetre);
    ESSAI(une_alarme_n_entre_pas_dans_le_niveau_appris);
    ESSAI(un_satellite_donne_plusieurs_fois_ne_compte_qu_une_fois);
    ESSAI(les_signaux_inutilisables_sont_ignores_et_les_pertes_comptees_une_fois);
    ESSAI(au_dela_de_cinq_secondes_de_trou_deux_epoques_ne_se_comparent_plus);
    ESSAI(un_saut_annonce_ou_realigne_compte_dans_les_sauts);
    ESSAI(un_satellite_declare_malsain_n_entre_pas_dans_les_residus);
    ESSAI(l_horloge_du_satellite_est_retiree_derive_comprise);
    ESSAI(cinq_satellites_suffisent_aux_indicateurs_et_quatre_aux_residus);
    ESSAI(un_retard_est_reconnu_meme_si_tous_les_codes_sautent_au_meme_instant);
    ESSAI(un_saut_d_une_milliseconde_juste_apres_un_trou_est_tolere);
    ESSAI(dans_le_banc_une_base_brouillee_se_tait_pour_le_vbs_plus_et_le_rover_est_signale);
    ESSAI(chaque_scenario_change_ce_qu_il_dit_et_rien_d_autre);
    ESSAI(les_scenarios_impossibles_sont_refuses);
    ESSAI(un_saut_de_cycle_touche_le_signal_tire_et_lui_seul);
    ESSAI(apres_une_perte_chaque_signal_revient_avec_un_seul_saut_annonce);
    ESSAI(les_satellites_retardes_sont_hauts_distincts_et_en_nombre_voulu);
    ESSAI(le_bruit_d_une_chute_suit_la_loi_du_bruit_thermique);
    ESSAI(le_pas_de_la_grille_compte_et_ce_qui_ne_peut_pas_etre_change_ne_l_est_pas);
    vp_scene_liberer(scene);
    free(scene);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
