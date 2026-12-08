/* Essais de la veille à seuils adaptatifs (src/vp_adapt.c). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "vbs_plus/vp_adapt.h"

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

#define N 7
#define PI 3.14159265358979323846

/* Bruit d'une base immobile, comme le multitrajet : une somme de quatre oscillations lentes (périodes de 6 à
 * 47 minutes, propres à chaque base et à chaque composante), d'écart-type `sigma`. Déterministe. */
static double errance(size_t base, int c, double t, double sigma)
{
    static const double periodes[4] = {360.0, 870.0, 1610.0, 2820.0};
    double v = 0.0;
    for (int i = 0; i < 4; i++) {
        double phase = 0.7 * (double)(base + 1) * (double)(i + 1) + 1.3 * (double)c;
        v += sin(2.0 * PI * t / (periodes[i] * (1.0 + 0.03 * (double)base + 0.05 * (double)c)) + phase);
    }
    return sigma * v / sqrt(2.0); /* quatre sinus d'amplitude 1 : variance 2 */
}

typedef struct {
    size_t base;      /* base en panne (N : aucune) */
    double debut_s;
    double saut[3];   /* déplacement brusque */
    double vitesse[3]; /* m/s */
    double duree_s;   /* durée de la dérive ou de l'excursion (0 : sans fin) */
    bool excursion;   /* le saut ne dure que duree_s */
    double commun[3]; /* déplacement de toutes les bases à partir de debut_s */
} panne;

/* Joue le détecteur de 0 à `fin_s` (une époque par seconde). `sigmas[b]` : bruit de chaque base. Rend l'instant du
 * premier signalement de chaque base (négatif : jamais). */
static void jouer(vp_adapt *a, double fin_s, const double *sigmas, const panne *p, double premier[N], size_t lues)
{
    for (size_t b = 0; b < N; b++) premier[b] = -1.0;
    for (double t = 0.0; t < fin_s; t += 1.0) {
        double enu[N][3];
        bool lue[N];
        for (size_t b = 0; b < N; b++) {
            lue[b] = b < lues;
            for (int c = 0; c < 3; c++) {
                enu[b][c] = errance(b, c, t, sigmas[b]);
                if (p && t >= p->debut_s) {
                    double dt = t - p->debut_s;
                    enu[b][c] += p->commun[c];
                    if (b == p->base) {
                        bool actif = !(p->excursion && dt >= p->duree_s);
                        if (actif) enu[b][c] += p->saut[c];
                        enu[b][c] += p->vitesse[c] * (p->duree_s > 0.0 && dt > p->duree_s && !p->excursion ? p->duree_s : dt);
                    }
                }
            }
        }
        size_t nouvelles = 99;
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, &nouvelles) == GC_OK);
        size_t vues = 0;
        for (size_t b = 0; b < N; b++)
            if (vp_adapt_vient_de_signaler(a, b)) {
                vues++;
                if (premier[b] < 0.0) premier[b] = t;
            }
        VERIFIER(nouvelles == vues);
    }
}

static const double CALME[N] = {0.006, 0.006, 0.006, 0.006, 0.006, 0.006, 0.006};

/* Réglages des essais, écrits ici pour que les essais ne dépendent pas des réglages livrés (qui sont mesurés sur le
 * réel) : un échantillon toutes les 10 s, fenêtre de deux heures arrêtée une heure avant l'instant jugé, marge de
 * trois écarts-types, seuil de 300 écarts-types × secondes, pas de retour (sauf dans l'essai du retour). */
static const vp_reglages_adapt ESSAI_R = {.pas_s = 10.0, .fenetre_s = 7200.0, .retard_s = 3600.0, .etabli_s = 3600.0, .plancher_m = 0.002, .kappa = 3.0, .seuil = 300.0,
                                          .retour_s = 0.0, .voisines_min = 3, .plan = true, .haut = true};

static void une_journee_calme_ne_signale_rien_et_le_bruit_mesure_est_le_bon(void)
{
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    /* Avant le retard (une heure) plus la durée d'établissement (une heure), rien n'est jugé. */
    jouer(a, 5000.0, CALME, nullptr, premier, N);
    vp_adapt_base e;
    VERIFIER(vp_adapt_etat(a, 0, &e) && e.lue && !e.etablie && e.echantillons > 100 && e.echantillons < 150 && e.cumul_plan == 0.0);
    vp_adapt_liberer(a);
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    jouer(a, 86400.0, CALME, nullptr, premier, N);
    for (size_t b = 0; b < N; b++) {
        VERIFIER(premier[b] < 0.0);
        VERIFIER(vp_adapt_etat(a, b, &e) && e.etablie && !e.signalee && e.cause == VP_ADAPT_RIEN);
        /* Le bruit mesuré est celui de la série (6 mm, moins le mouvement commun retiré), aux trois composantes. */
        for (int c = 0; c < 3; c++) VERIFIER(e.sigma_m[c] > 0.003 && e.sigma_m[c] < 0.010);
        VERIFIER(e.echantillons == 720); /* deux heures de fenêtre, à dix secondes */
    }
    VERIFIER(!vp_adapt_etat(a, N, &e) && !vp_adapt_etat(nullptr, 0, &e) && !vp_adapt_etat(a, 0, nullptr));
    vp_adapt_liberer(a);
}

static void un_saut_de_cinq_centimetres_est_signale_en_moins_de_deux_minutes(void)
{
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    panne p = {.base = 3, .debut_s = 10800.0, .saut = {0.03, -0.04, 0.0}};
    jouer(a, 12600.0, CALME, &p, premier, N);
    VERIFIER(premier[3] >= 10800.0 && premier[3] <= 10910.0);
    for (size_t b = 0; b < N; b++)
        if (b != 3) VERIFIER(premier[b] < 0.0);
    vp_adapt_base e;
    VERIFIER(vp_adapt_etat(a, 3, &e) && e.signalee && e.cause == VP_ADAPT_PLAN && hypot(e.ecart_m[0], e.ecart_m[1]) > 0.03);
    /* Un saut en hauteur : même chose, par la hauteur. */
    vp_adapt_liberer(a);
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    panne h = {.base = 5, .debut_s = 10800.0, .saut = {0.0, 0.0, -0.05}};
    jouer(a, 12600.0, CALME, &h, premier, N);
    VERIFIER(premier[5] >= 10800.0 && premier[5] <= 10910.0);
    VERIFIER(vp_adapt_etat(a, 5, &e) && e.cause == VP_ADAPT_HAUT);
    vp_adapt_liberer(a);
}

static void une_derive_de_deux_centimetres_par_heure_est_signalee_avant_quatre_centimetres(void)
{
    for (int haut = 0; haut < 2; haut++) {
        vp_adapt *a = nullptr;
        VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
        if (!a) return;
        double premier[N];
        panne p = {.base = 2, .debut_s = 10800.0};
        p.vitesse[haut ? 2 : 0] = 0.02 / 3600.0;
        jouer(a, 10800.0 + 3.0 * 3600.0, CALME, &p, premier, N);
        double cumule = (premier[2] - 10800.0) * 0.02 / 3600.0;
        VERIFIER(premier[2] > 10800.0 && cumule < 0.04);
        VERIFIER(cumule > 0.005); /* pas avant que la dérive sorte du bruit */
        for (size_t b = 0; b < N; b++)
            if (b != 2) VERIFIER(premier[b] < 0.0);
        vp_adapt_base e;
        VERIFIER(vp_adapt_etat(a, 2, &e) && e.cause == (haut ? VP_ADAPT_HAUT : VP_ADAPT_PLAN));
        /* Signalée, la base n'entre plus dans sa fenêtre : à la fin (6 cm de dérive), l'écart au niveau est au moins
         * celui du signalement et au plus la dérive entière, à l'errance près. */
        VERIFIER(fabs(e.ecart_m[haut ? 2 : 0]) > cumule - 0.012 && fabs(e.ecart_m[haut ? 2 : 0]) < 0.06 + 0.02);
        vp_adapt_liberer(a);
    }
}

static void sans_retard_et_avec_une_fenetre_courte_la_derive_entre_dans_le_niveau(void)
{
    /* Fenêtre d'une heure qui va jusqu'à l'instant jugé : la dérive lente déplace le niveau avec elle (il la suit
     * avec une demi-heure de retard, soit 1 cm), l'écart au niveau reste petit devant la dérive cumulée et rien
     * n'est signalé. C'est ce que le retard évite. */
    vp_reglages_adapt r = ESSAI_R;
    r.retard_s = 0.0;
    r.fenetre_s = 3600.0;
    r.etabli_s = 3600.0;
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    panne p = {.base = 2, .debut_s = 7200.0, .vitesse = {0.02 / 3600.0, 0.0, 0.0}};
    jouer(a, 7200.0 + 5.0 * 3600.0, CALME, &p, premier, N);
    vp_adapt_base e;
    VERIFIER(premier[2] < 0.0 && vp_adapt_etat(a, 2, &e) && fabs(e.ecart_m[0]) < 0.03); /* dérive cumulée : 10 cm */
    vp_adapt_liberer(a);
}

static void le_seuil_suit_le_bruit_de_chaque_base(void)
{
    /* Deux bases reçoivent le même écart de 2 cm pendant dix minutes : la base calme (3 mm) est signalée, la base
     * bruyante (12 mm) ne l'est pas. */
    const double sigmas[N] = {0.003, 0.012, 0.006, 0.006, 0.006, 0.006, 0.006};
    for (size_t cible = 0; cible < 2; cible++) {
        vp_adapt *a = nullptr;
        VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
        if (!a) return;
        double premier[N];
        panne p = {.base = cible, .debut_s = 12000.0, .saut = {0.02, 0.0, 0.0}, .duree_s = 600.0, .excursion = true};
        jouer(a, 15000.0, sigmas, &p, premier, N);
        if (cible == 0) VERIFIER(premier[0] >= 12000.0 && premier[0] < 12600.0);
        else VERIFIER(premier[1] < 0.0);
        vp_adapt_base e;
        VERIFIER(vp_adapt_etat(a, cible, &e));
        if (cible == 0) VERIFIER(e.sigma_m[0] < 0.006);
        else VERIFIER(e.sigma_m[0] > 0.008);
        vp_adapt_liberer(a);
    }
}

static void un_ecart_bref_ne_suffit_pas_et_le_cumul_retombe(void)
{
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    /* 5 cm pendant 20 secondes : deux échantillons au plus. */
    panne p = {.base = 4, .debut_s = 10805.0, .saut = {0.05, 0.0, 0.0}, .duree_s = 20.0, .excursion = true};
    jouer(a, 10830.0, CALME, &p, premier, N);
    vp_adapt_base e;
    VERIFIER(premier[4] < 0.0 && vp_adapt_etat(a, 4, &e) && e.cumul_plan > 20.0 && e.cumul_plan < 300.0);
    vp_adapt_liberer(a);
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    jouer(a, 12600.0, CALME, &p, premier, N);
    VERIFIER(premier[4] < 0.0 && vp_adapt_etat(a, 4, &e) && e.cumul_plan == 0.0 && !e.signalee);
    vp_adapt_liberer(a);
}

static void un_mouvement_commun_a_tout_le_reseau_n_est_pas_une_panne(void)
{
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    /* Toutes les bases se déplacent ensemble de 5 cm (la troposphère régionale, une erreur d'orbite) : rien. */
    panne p = {.base = N, .debut_s = 10800.0, .commun = {0.05, 0.0, 0.05}};
    jouer(a, 14400.0, CALME, &p, premier, N);
    vp_adapt_base e;
    for (size_t b = 0; b < N; b++) VERIFIER(premier[b] < 0.0);
    VERIFIER(vp_adapt_etat(a, 0, &e) && fabs(e.commun_m[0] - 0.05) < 0.02 && fabs(e.commun_m[2] - 0.05) < 0.02);
    vp_adapt_liberer(a);
    /* Avec trop peu de voisines lues (trois bases en tout, il en faut trois autres), le mouvement commun n'est pas
     * retiré : le même déplacement d'ensemble fait signaler les bases. */
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    jouer(a, 14400.0, CALME, &p, premier, 3);
    VERIFIER(premier[0] >= 10800.0 && premier[1] >= 10800.0 && premier[2] >= 10800.0 && premier[3] < 0.0);
    VERIFIER(vp_adapt_etat(a, 0, &e) && e.commun_m[0] == 0.0);
    VERIFIER(vp_adapt_etat(a, 5, &e) && !e.lue && e.echantillons == 0);
    vp_adapt_liberer(a);
}

static void une_seule_composante_peut_etre_jugee(void)
{
    /* Hauteur seule (c'est l'usage de la veille de hauteur à troposphère commune) : un saut en plan n'est pas vu, un
     * saut en hauteur l'est. */
    vp_reglages_adapt r = ESSAI_R;
    r.plan = false;
    for (int haut = 0; haut < 2; haut++) {
        vp_adapt *a = nullptr;
        VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
        if (!a) return;
        double premier[N];
        panne p = {.base = 1, .debut_s = 10800.0, .saut = {haut ? 0.0 : 0.08, 0.0, haut ? 0.05 : 0.0}};
        jouer(a, 12600.0, CALME, &p, premier, N);
        if (haut) VERIFIER(premier[1] >= 10800.0 && premier[1] <= 10910.0);
        else VERIFIER(premier[1] < 0.0);
        vp_adapt_base e;
        VERIFIER(vp_adapt_etat(a, 1, &e) && e.cumul_plan == 0.0);
        vp_adapt_liberer(a);
    }
}

static void une_base_oubliee_repart_de_zero_et_une_base_signalee_le_reste(void)
{
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&ESSAI_R, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    panne p = {.base = 6, .debut_s = 10800.0, .saut = {0.06, 0.0, 0.0}};
    jouer(a, 11600.0, CALME, &p, premier, N);
    vp_adapt_base e;
    VERIFIER(premier[6] > 0.0 && vp_adapt_etat(a, 6, &e) && e.signalee);
    size_t dans_la_fenetre = e.echantillons;
    /* Signalée, elle le reste et sa fenêtre ne bouge plus ; elle ne compte plus dans le mouvement commun. */
    double enu[N][3] = {{0}};
    bool lue[N] = {true, true, true, true, true, true, true};
    size_t nouvelles = 9;
    VERIFIER(vp_adapt_epoque(a, 11610.0, (const double (*)[3])enu, lue, &nouvelles) == GC_OK && nouvelles == 0);
    VERIFIER(vp_adapt_etat(a, 6, &e) && e.signalee && e.echantillons <= dans_la_fenetre && !vp_adapt_vient_de_signaler(a, 6));
    /* Bien plus tard (la fenêtre d'avant est sortie de l'anneau depuis longtemps), la base signalée est toujours
     * jugée contre son niveau d'avant : son écart reste celui du saut, à l'errance près, avec le même bruit. */
    double sigma_avant = e.sigma_m[0];
    for (double t = 11620.0; t < 11620.0 + 15000.0; t += 10.0) {
        for (size_t b = 0; b < N; b++)
            for (int c = 0; c < 3; c++) enu[b][c] = errance(b, c, t, 0.006) + (b == 6 && c == 0 ? 0.06 : 0.0);
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    }
    VERIFIER(vp_adapt_etat(a, 6, &e) && e.signalee && e.etablie && fabs(e.ecart_m[0] - 0.06) < 0.025 && e.sigma_m[0] == sigma_avant && e.r_plan > 4.0);
    /* Revenue à sa place, son écart retombe sous la marge : c'est ce que le banc attend pour la reprendre. */
    for (double t = 26620.0; t < 26620.0 + 600.0; t += 10.0) {
        for (size_t b = 0; b < N; b++)
            for (int c = 0; c < 3; c++) enu[b][c] = errance(b, c, t, 0.006);
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    }
    VERIFIER(vp_adapt_etat(a, 6, &e) && e.signalee && e.r_plan < 4.0);
    vp_adapt_oublier(a, 6);
    VERIFIER(vp_adapt_etat(a, 6, &e) && !e.signalee && !e.etablie && e.echantillons == 0 && e.cumul_plan == 0.0);
    /* Elle se rétablit sur sa nouvelle position et n'est plus signalée. */
    for (double t = 27220.0; t < 27220.0 + 7400.0; t += 10.0) {
        for (size_t b = 0; b < N; b++)
            for (int c = 0; c < 3; c++) enu[b][c] = errance(b, c, t, 0.006) + (b == 6 && c == 0 ? 0.06 : 0.0);
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    }
    VERIFIER(vp_adapt_etat(a, 6, &e) && e.etablie && !e.signalee && e.cumul_plan == 0.0);
    vp_adapt_oublier(a, N);
    vp_adapt_oublier(nullptr, 0);
    VERIFIER(!vp_adapt_vient_de_signaler(nullptr, 0) && !vp_adapt_vient_de_signaler(a, N));
    vp_adapt_liberer(a);
}

static void une_fausse_alerte_se_referme_seule_et_une_antenne_deplacee_ne_revient_pas(void)
{
    vp_reglages_adapt r = ESSAI_R;
    r.retour_s = 600.0;
    const double sigmas[N] = {0.003, 0.006, 0.006, 0.006, 0.006, 0.006, 0.006};
    /* Un écart de 3 cm pendant vingt minutes sur une base calme : signalée, puis revenue dix minutes après la fin de
     * l'écart, sans être signalée de nouveau ; sa fenêtre d'avant sert toujours. */
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
    if (!a) return;
    double signalee_a = -1.0, revenue_a = -1.0;
    size_t signalements = 0, retours = 0;
    for (double t = 0.0; t < 18000.0; t += 1.0) {
        double enu[N][3];
        bool lue[N];
        for (size_t b = 0; b < N; b++) {
            lue[b] = true;
            for (int c = 0; c < 3; c++) enu[b][c] = errance(b, c, t, sigmas[b]);
        }
        if (t >= 12000.0 && t < 13200.0) enu[0][0] += 0.03;
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
        if (vp_adapt_vient_de_signaler(a, 0)) {
            signalements++;
            signalee_a = t;
        }
        if (vp_adapt_vient_de_revenir(a, 0)) {
            retours++;
            revenue_a = t;
            vp_adapt_base e;
            VERIFIER(vp_adapt_etat(a, 0, &e) && !e.signalee && e.cumul_plan == 0.0 && e.cause == VP_ADAPT_RIEN);
        }
        for (size_t b = 1; b < N; b++) VERIFIER(!vp_adapt_vient_de_signaler(a, b) && !vp_adapt_vient_de_revenir(a, b));
    }
    VERIFIER(signalements == 1 && retours == 1 && signalee_a >= 12000.0 && signalee_a < 12300.0);
    VERIFIER(revenue_a >= 13200.0 + 590.0 && revenue_a <= 13200.0 + 900.0);
    vp_adapt_base e;
    VERIFIER(vp_adapt_etat(a, 0, &e) && e.etablie && !e.signalee && e.echantillons > 500);
    vp_adapt_liberer(a);
    /* Une antenne qui a sauté de 5 cm et reste là : signalée, jamais revenue. */
    VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
    if (!a) return;
    double premier[N];
    panne p = {.base = 0, .debut_s = 12000.0, .saut = {0.05, 0.0, 0.0}};
    jouer(a, 30000.0, sigmas, &p, premier, N);
    VERIFIER(premier[0] >= 12000.0 && vp_adapt_etat(a, 0, &e) && e.signalee && !vp_adapt_vient_de_revenir(a, 0));
    VERIFIER(!vp_adapt_vient_de_revenir(nullptr, 0) && !vp_adapt_vient_de_revenir(a, N));
    vp_adapt_liberer(a);
}

static void un_echantillon_est_la_moyenne_des_epoques_du_pas(void)
{
    /* Un bruit fort d'une époque à l'autre (2 cm, alterné) autour d'un niveau fixe : l'échantillon de dix secondes
     * n'en garde rien, le bruit mesuré reste au plancher, et un écart tenu de 1,5 cm, noyé dans ce bruit époque par
     * époque, est signalé. */
    vp_reglages_adapt r = ESSAI_R;
    vp_adapt *a = nullptr;
    VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
    if (!a) return;
    double signalee_a = -1.0;
    for (double t = 0.0; t < 12000.0; t += 1.0) {
        double enu[N][3];
        bool lue[N];
        for (size_t b = 0; b < N; b++) {
            lue[b] = true;
            for (int c = 0; c < 3; c++) enu[b][c] = 0.02 * (((long)t + (long)b + c) % 2 ? 1.0 : -1.0);
        }
        if (t >= 10800.0) enu[4][1] += 0.015;
        VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
        if (vp_adapt_vient_de_signaler(a, 4) && signalee_a < 0.0) signalee_a = t;
        if (t == 10790.0) {
            vp_adapt_base e;
            VERIFIER(vp_adapt_etat(a, 4, &e) && e.etablie && e.sigma_m[1] == 0.002 && fabs(e.ecart_m[1]) < 1e-9);
        }
    }
    VERIFIER(signalee_a >= 10800.0 && signalee_a < 11000.0);
    vp_adapt_liberer(a);
}

static void la_cadence_les_trous_et_les_valeurs_non_finies(void)
{
    vp_adapt *a = nullptr;
    vp_reglages_adapt r = ESSAI_R;
    r.retard_s = 0.0;
    r.etabli_s = 1800.0;
    VERIFIER(vp_adapt_creer(&r, N, &a) == GC_OK);
    if (!a) return;
    double enu[N][3] = {{0}};
    bool lue[N] = {true, true, true, true, true, true, true};
    vp_adapt_base e;
    /* Un échantillon toutes les dix secondes : les époques entre deux ne comptent pas. */
    for (double t = 0.0; t < 100.0; t += 1.0) VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    VERIFIER(vp_adapt_etat(a, 0, &e) && e.echantillons == 9); /* l'état est celui d'avant le dixième échantillon */
    /* Une valeur non finie vaut une époque sans mesure ; une base sans aucune mesure pendant tout un pas n'est pas lue ;
     * un instant non fini est ignoré. */
    enu[2][1] = NAN;
    VERIFIER(vp_adapt_epoque(a, 100.0, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    VERIFIER(vp_adapt_etat(a, 2, &e) && e.lue); /* les neuf époques d'avant comptent */
    for (double t = 101.0; t <= 110.0; t += 1.0) VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    VERIFIER(vp_adapt_etat(a, 2, &e) && !e.lue && vp_adapt_etat(a, 3, &e) && e.lue);
    VERIFIER(vp_adapt_epoque(a, NAN, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    enu[2][1] = 0.0;
    /* Un trou de mesures d'une heure n'accumule rien (le cumul ne compte que les échantillons), et il compte pour
     * une heure dans la fenêtre : 360 échantillons sans mesure. */
    for (double t = 120.0; t < 3000.0; t += 10.0) VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    enu[4][0] = 0.004; /* deux planchers : au-dessous de la marge */
    VERIFIER(vp_adapt_epoque(a, 6600.0, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    VERIFIER(vp_adapt_etat(a, 4, &e) && e.etablie && e.cumul_plan == 0.0 && e.sigma_m[0] == 0.002 && e.echantillons == 300);
    for (double t = 6610.0; t < 9000.0; t += 10.0) VERIFIER(vp_adapt_epoque(a, t, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    /* Deux heures de fenêtre avant 8990 s : de 1790 à 3000 s (121 mesures, puis le trou) et de 6600 à 8980 s (239). */
    VERIFIER(vp_adapt_etat(a, 4, &e) && e.echantillons == 121 + 239);
    /* Le temps qui recule (redémarrage) : un nouvel échantillon est pris, sans erreur. */
    VERIFIER(vp_adapt_epoque(a, 50.0, (const double (*)[3])enu, lue, nullptr) == GC_OK);
    VERIFIER(vp_adapt_epoque(nullptr, 0.0, (const double (*)[3])enu, lue, nullptr) == GC_ERR_NULL);
    VERIFIER(vp_adapt_epoque(a, 0.0, nullptr, lue, nullptr) == GC_ERR_NULL);
    VERIFIER(vp_adapt_epoque(a, 0.0, (const double (*)[3])enu, nullptr, nullptr) == GC_ERR_NULL);
    vp_adapt_liberer(a);
    vp_adapt_liberer(nullptr);
}

static void les_reglages_hors_domaine_sont_refuses(void)
{
    vp_adapt *a = nullptr;
    vp_reglages_adapt r;
    vp_reglages_adapt_defaut(&r);
    /* Réglages gelés (protocole-2-D.md) : cinq minutes, six heures de fenêtre, marge de six, le plan seul. */
    VERIFIER(r.pas_s == 300.0 && r.fenetre_s == 21600.0 && r.retard_s == 3600.0 && r.etabli_s == 7200.0 && r.kappa == 6.0 && r.seuil == 600.0 && r.retour_s == 1800.0 && r.plan && !r.haut);
    VERIFIER(vp_adapt_creer(&r, 0, &a) == GC_ERR_ARG && a == nullptr);
    VERIFIER(vp_adapt_creer(&r, VP_ADAPT_MAX_BASES + 1, &a) == GC_ERR_ARG);
    VERIFIER(vp_adapt_creer(&r, N, nullptr) == GC_ERR_NULL);
    VERIFIER(vp_adapt_creer(&r, VP_ADAPT_MAX_BASES, &a) == GC_OK);
    vp_adapt_liberer(a);
    a = nullptr;
    VERIFIER(vp_adapt_creer(nullptr, N, &a) == GC_OK && a != nullptr); /* réglages par défaut */
    vp_adapt_liberer(a);
    a = nullptr;
    const struct {
        double *champ;
        double valeur;
    } faux[] = {{&r.pas_s, 0.0}, {&r.pas_s, -1.0}, {&r.fenetre_s, 5.0}, {&r.etabli_s, -1.0}, {&r.etabli_s, 1e9}, {&r.plancher_m, 0.0},
                {&r.kappa, 0.0}, {&r.seuil, 0.0}, {&r.kappa, NAN}, {&r.fenetre_s, INFINITY}, {&r.pas_s, 1e-9}, {&r.retard_s, -1.0}, {&r.retard_s, INFINITY}, {&r.retour_s, -1.0}};
    for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++) {
        vp_reglages_adapt_defaut(&r);
        *faux[i].champ = faux[i].valeur;
        VERIFIER(vp_adapt_creer(&r, N, &a) == GC_ERR_ARG && a == nullptr);
    }
    vp_reglages_adapt_defaut(nullptr);
}

int main(void)
{
    ESSAI(une_journee_calme_ne_signale_rien_et_le_bruit_mesure_est_le_bon);
    ESSAI(un_saut_de_cinq_centimetres_est_signale_en_moins_de_deux_minutes);
    ESSAI(une_derive_de_deux_centimetres_par_heure_est_signalee_avant_quatre_centimetres);
    ESSAI(sans_retard_et_avec_une_fenetre_courte_la_derive_entre_dans_le_niveau);
    ESSAI(le_seuil_suit_le_bruit_de_chaque_base);
    ESSAI(un_ecart_bref_ne_suffit_pas_et_le_cumul_retombe);
    ESSAI(un_mouvement_commun_a_tout_le_reseau_n_est_pas_une_panne);
    ESSAI(une_seule_composante_peut_etre_jugee);
    ESSAI(une_base_oubliee_repart_de_zero_et_une_base_signalee_le_reste);
    ESSAI(une_fausse_alerte_se_referme_seule_et_une_antenne_deplacee_ne_revient_pas);
    ESSAI(un_echantillon_est_la_moyenne_des_epoques_du_pas);
    ESSAI(la_cadence_les_trous_et_les_valeurs_non_finies);
    ESSAI(les_reglages_hors_domaine_sont_refuses);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
