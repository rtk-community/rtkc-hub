/* Essais du modèle régional d'atmosphère (pr_modele) : réseau de sept stations (une au centre, six autour
 * à 30 km), champs posés à la main. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "ppp_rtk/pr_modele.h"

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
#define N_ST 7
#define N_SAT 8
#define LAT0 (43.6 * PI / 180.0)
#define LON0 (1.4 * PI / 180.0)
#define R_KM 6371.0

/* Position d'une station : (nord, est) en km autour du centre. */
static void position(size_t i, double *nord, double *est)
{
    if (i == 0) {
        *nord = *est = 0.0;
        return;
    }
    *nord = 30.0 * sin((double)(i - 1) * PI / 3.0);
    *est = 30.0 * cos((double)(i - 1) * PI / 3.0);
}

static void geo(double nord, double est, double *lat, double *lon)
{
    *lat = LAT0 + nord / R_KM;
    *lon = LON0 + est / (R_KM * cos(LAT0));
}

/* Champ ionosphérique vrai d'un satellite au point (nord, est), en m : un plan propre à chaque satellite,
 * et (si `bosse`) une bosse de 3 cm au nord-est sur le seul satellite 4 (une bosse commune à tous les
 * satellites se confondrait avec le biais du récepteur, et ne gênerait personne). */
static double iono_vrai(size_t k, double nord, double est, bool bosse)
{
    double v = 2.0 + 0.3 * (double)k + (0.0004 * (double)k - 0.001) * nord + (0.0007 - 0.0002 * (double)k) * est;
    if (bosse && k == 4) v += 0.03 * exp(-((nord - 15.0) * (nord - 15.0) + (est - 20.0) * (est - 20.0)) / (2.0 * 15.0 * 15.0));
    return v;
}

typedef struct {
    pr_oblique obliques[N_ST][N_SAT];
    pr_station st[N_ST];
} reseau;

static void reseau_creer(reseau *r, size_t n_stations, bool bosse)
{
    memset(r, 0, sizeof *r);
    for (size_t i = 0; i < n_stations; i++) {
        double nord, est;
        position(i, &nord, &est);
        geo(nord, est, &r->st[i].lat, &r->st[i].lon);
        r->st[i].h_m = 150.0 + 40.0 * (double)i;
        for (size_t k = 0; k < N_SAT; k++)
            /* Un décalage par station (biais du récepteur), commun à tous ses satellites GPS. */
            r->obliques[i][k] = (pr_oblique){.sat = gc_sat_new(GC_GPS, (uint8_t)(k + 1)), .el_rad = (25.0 + 7.0 * (double)k) * PI / 180.0,
                                             .iono_m = iono_vrai(k, nord, est, bosse) + 1.7 * (double)i - 3.0};
        r->st[i].obliques = r->obliques[i];
        r->st[i].n_obliques = N_SAT;
        /* Retard humide : un plan, à la hauteur de la station (hauteur d'échelle de 2 000 m). */
        r->st[i].has_zwd = true;
        r->st[i].zwd_m = (0.12 + 0.0004 * nord - 0.0003 * est) * exp(-(r->st[i].h_m - 300.0) / 2000.0);
        r->st[i].sigma_zwd_m = 0.003;
    }
}

/* Différence entre deux satellites du retard rendu au point, moins la même différence du champ vrai : le
 * décalage commun (biais de récepteur) s'en va, comme chez l'utilisateur. */
static double erreur_iono(const pr_corrections *c, const pr_reglages_modele *r, double nord, double est, size_t k, bool bosse, double *sigma)
{
    double lat, lon, a, b, sa, sb;
    geo(nord, est, &lat, &lon);
    VERIFIER(pr_modele_iono(c, r, gc_sat_new(GC_GPS, (uint8_t)(k + 1)), lat, lon, &a, &sa) == GC_OK);
    VERIFIER(pr_modele_iono(c, r, gc_sat_new(GC_GPS, 1), lat, lon, &b, &sb) == GC_OK);
    if (sigma) *sigma = sa;
    return (a - b) - (iono_vrai(k, nord, est, bosse) - iono_vrai(0, nord, est, bosse));
}

static const ge_epoch T = {.sec = 1447000000};

static void un_champ_plan_est_rendu_exactement_et_son_incertitude_suit_la_distance(void)
{
    reseau r;
    reseau_creer(&r, N_ST, false);
    pr_reglages_modele rg;
    pr_reglages_modele_defaut(&rg);
    static pr_corrections c;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK);
    VERIFIER(c.n_stations == N_ST && c.n_iono == N_SAT && c.n_ecartes == 0 && c.has_tropo);
    for (size_t k = 0; k < c.n_iono; k++) {
        VERIFIER(c.iono[k].n == N_ST && c.iono[k].has_fermeture && c.iono[k].fermeture_m < 1e-3);
        for (size_t i = 0; i < c.iono[k].n; i++) VERIFIER(fabs(c.iono[k].residu_m[i]) < 1e-3);
    }
    /* Dedans, près d'une station, dans un trou entre stations : le plan est rendu au dixième de millimètre. */
    const double points[4][2] = {{0.5, 0.3}, {12.0, -9.0}, {-20.0, 14.0}, {26.0, 3.0}};
    double sigma_pres = 0.0, sigma_loin = 0.0;
    for (int q = 0; q < 4; q++)
        for (size_t k = 1; k < N_SAT; k++) {
            double s;
            VERIFIER(fabs(erreur_iono(&c, &rg, points[q][0], points[q][1], k, false, &s)) < 2e-4);
            /* Avec une fermeture presque nulle, l'incertitude annoncée l'est aussi. */
            VERIFIER(s < 1e-3);
        }
    /* Hors de l'enveloppe : la valeur reste celle du plan, l'incertitude grandit avec la distance. */
    VERIFIER(fabs(erreur_iono(&c, &rg, 0.0, 40.0, 3, false, &sigma_pres)) < 1e-3);
    VERIFIER(fabs(erreur_iono(&c, &rg, 0.0, 80.0, 3, false, &sigma_loin)) < 2e-3);
    VERIFIER(sigma_pres > 0.005 && sigma_loin > 3.0 * sigma_pres);
    /* Un satellite que le message ne porte pas. */
    double v, s;
    VERIFIER(pr_modele_iono(&c, &rg, gc_sat_new(GC_GALILEO, 4), LAT0, LON0, &v, &s) == GC_NONE);
}

static void une_bosse_passe_dans_les_residus_et_la_fermeture_la_mesure(void)
{
    reseau r;
    reseau_creer(&r, N_ST, true);
    pr_reglages_modele rg;
    pr_reglages_modele_defaut(&rg);
    static pr_corrections c;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK);
    /* Aux stations, plan plus résidu redonnent la mesure (au lissage de l'interpolation près). */
    for (size_t i = 1; i < N_ST; i++) {
        double nord, est;
        position(i, &nord, &est);
        VERIFIER(fabs(erreur_iono(&c, &rg, nord, est, 4, true, nullptr)) < 3e-3);
    }
    /* La bosse (3 cm) n'est pas un plan : la fermeture le dit, et l'incertitude au cœur de la bosse couvre l'erreur. */
    double s, e = erreur_iono(&c, &rg, 15.0, 20.0, 4, true, &s);
    VERIFIER(c.iono[4].has_fermeture && c.iono[4].fermeture_m > 0.003);
    VERIFIER(fabs(e) < 0.02 && s > 0.3 * fabs(e));
}

static void une_station_fautive_est_ecartee_pour_son_satellite(void)
{
    pr_reglages_modele rg;
    pr_reglages_modele_defaut(&rg);
    static pr_corrections c;
    /* Sept stations : la station 3 a 10 cm de trop sur le satellite 5. Elle est écartée pour lui seul. */
    reseau r;
    reseau_creer(&r, N_ST, false);
    r.obliques[3][5].iono_m += 0.10;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK);
    VERIFIER(c.n_ecartes == 1 && c.n_iono == N_SAT);
    for (size_t k = 0; k < c.n_iono; k++) VERIFIER(c.iono[k].n == (c.iono[k].sat.prn == 6 ? N_ST - 1u : (size_t)N_ST));
    VERIFIER(fabs(erreur_iono(&c, &rg, 5.0, 5.0, 5, false, nullptr)) < 1e-3);
    /* Quatre stations : on sait qu'il y a une faute sans pouvoir dire où ; le satellite n'est pas servi. */
    reseau_creer(&r, 4, false);
    r.obliques[2][5].iono_m += 0.50;
    VERIFIER(pr_modele_ajuster(r.st, 4, &rg, T, &c) == GC_OK);
    VERIFIER(c.n_iono == N_SAT - 1 && c.n_ecartes == 4);
    double v, s;
    VERIFIER(pr_modele_iono(&c, &rg, gc_sat_new(GC_GPS, 6), LAT0, LON0, &v, &s) == GC_NONE);
}

static void la_troposphere_est_un_plan_local_ramene_a_la_hauteur_de_l_utilisateur(void)
{
    reseau r;
    reseau_creer(&r, N_ST, false);
    pr_reglages_modele rg;
    pr_reglages_modele_defaut(&rg);
    static pr_corrections c;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK);
    VERIFIER(c.has_tropo && c.tropo.n == N_ST && c.tropo.has_fermeture && c.tropo.fermeture_m < 2e-3);
    double lat, lon, z, s, s_haut, s_dehors;
    geo(8.0, -11.0, &lat, &lon);
    VERIFIER(pr_modele_tropo(&c, &rg, lat, lon, 420.0, &z, &s) == GC_OK);
    double vrai = (0.12 + 0.0004 * 8.0 - 0.0003 * -11.0) * exp(-(420.0 - 300.0) / 2000.0);
    VERIFIER(fabs(z - vrai) < 1e-3 && s < 3e-3);
    /* Bien plus haut que toutes les stations, ou hors de leur enveloppe : l'incertitude grandit. */
    VERIFIER(pr_modele_tropo(&c, &rg, lat, lon, 1900.0, &z, &s_haut) == GC_OK && s_haut > 0.02);
    geo(0.0, 90.0, &lat, &lon);
    VERIFIER(pr_modele_tropo(&c, &rg, lat, lon, 300.0, &z, &s_dehors) == GC_OK && s_dehors > 0.05);
    /* Une station dont le retard humide est trop incertain n'entre pas dans le modèle. */
    r.st[4].sigma_zwd_m = 0.05;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK && c.tropo.n == N_ST - 1);
}

static void l_enveloppe_et_les_cas_limites(void)
{
    double n[4] = {0.0, 10.0, 10.0, 0.0}, e[4] = {0.0, 0.0, 10.0, 10.0};
    VERIFIER(pr_hors_du_reseau_km(n, e, 4, 5.0, 5.0) == 0.0);
    VERIFIER(fabs(pr_hors_du_reseau_km(n, e, 4, 5.0, 13.0) - 3.0) < 1e-9);
    VERIFIER(fabs(pr_hors_du_reseau_km(n, e, 4, 13.0, 14.0) - 5.0) < 1e-9);
    /* Une station : le point ; deux : le segment. */
    VERIFIER(fabs(pr_hors_du_reseau_km(n, e, 1, 3.0, 4.0) - 5.0) < 1e-9);
    VERIFIER(fabs(pr_hors_du_reseau_km(n, e, 2, 5.0, 2.0) - 2.0) < 1e-9);
    VERIFIER(isinf(pr_hors_du_reseau_km(n, e, 0, 0.0, 0.0)));
    pr_reglages_modele rg;
    pr_reglages_modele_defaut(&rg);
    static pr_corrections c;
    reseau r;
    reseau_creer(&r, N_ST, false);
    VERIFIER(pr_modele_ajuster(nullptr, N_ST, &rg, T, &c) == GC_ERR_NULL);
    VERIFIER(pr_modele_ajuster(r.st, 0, &rg, T, &c) == GC_NONE);
    VERIFIER(pr_modele_ajuster(r.st, PR_MAX_STATIONS + 1, &rg, T, &c) == GC_ERR_ARG);
    /* Une seule station : servie, avec la seule loi de distance pour incertitude. */
    VERIFIER(pr_modele_ajuster(r.st, 1, &rg, T, &c) == GC_OK && c.n_iono == N_SAT && !c.iono[0].has_fermeture);
    double lat, lon, v, s0, s1;
    geo(0.0, 0.0, &lat, &lon);
    VERIFIER(pr_modele_iono(&c, &rg, gc_sat_new(GC_GPS, 2), lat, lon, &v, &s0) == GC_OK);
    geo(0.0, 40.0, &lat, &lon);
    VERIFIER(pr_modele_iono(&c, &rg, gc_sat_new(GC_GPS, 2), lat, lon, &v, &s1) == GC_OK);
    VERIFIER(s0 < 0.004 && s1 > 0.03);
    /* Des mesures non finies ou sous le masque ne comptent pas. */
    r.obliques[0][0].iono_m = NAN;
    r.obliques[1][0].el_rad = 0.05;
    VERIFIER(pr_modele_ajuster(r.st, N_ST, &rg, T, &c) == GC_OK);
    for (size_t k = 0; k < c.n_iono; k++)
        if (c.iono[k].sat.prn == 1) VERIFIER(c.iono[k].n == N_ST - 2);
}

int main(void)
{
    ESSAI(un_champ_plan_est_rendu_exactement_et_son_incertitude_suit_la_distance);
    ESSAI(une_bosse_passe_dans_les_residus_et_la_fermeture_la_mesure);
    ESSAI(une_station_fautive_est_ecartee_pour_son_satellite);
    ESSAI(la_troposphere_est_un_plan_local_ramene_a_la_hauteur_de_l_utilisateur);
    ESSAI(l_enveloppe_et_les_cas_limites);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
