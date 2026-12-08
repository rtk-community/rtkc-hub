/* Essais du niveau de protection du rover (ri_niveau). */
#include <math.h>
#include <stdio.h>

#include "rover_integrite/ri_niveau.h"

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

static void les_quantiles_sont_ceux_des_tables(void)
{
    VERIFIER(fabs(ri_quantile_normal(0.975) - 1.959964) < 1e-5);
    VERIFIER(fabs(ri_quantile_normal(0.5)) < 1e-12);
    VERIFIER(fabs(ri_quantile_normal(1e-7) + 5.199338) < 1e-5);
    VERIFIER(fabs(ri_quantile_normal(0.999) - 3.090232) < 1e-5);
    VERIFIER(fabs(ri_k_haut(0.05) - 1.959964) < 1e-5);
    /* Rayleigh : P(distance > K σ) = exp(−K²/2). */
    VERIFIER(fabs(ri_k_plan(exp(-0.5 * 9.0)) - 3.0) < 1e-12);
    VERIFIER(isinf(ri_k_plan(0.0)) && isinf(ri_k_haut(0.0)) && isinf(ri_quantile_normal(1.0)));
}

static ri_entree fixe_sain(void)
{
    return (ri_entree){.fixe = true, .sigma_enu = {0.002, 0.002, 0.004}, .has_flottant = true, .ecart_flottant_enu = {0.01, -0.005, 0.02},
                       .sigma_flottant_enu = {0.03, 0.03, 0.06}, .has_succes = true, .succes = 1.0 - 1e-9};
}

static void une_fixation_sure_donne_un_rayon_de_quelques_centimetres(void)
{
    ri_reglages r;
    ri_reglages_defaut(&r);
    ri_entree e = fixe_sain();
    ri_niveau n;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0);
    VERIFIER(n.base == RI_BASE_FIXE && !n.alerte && n.motifs == 0);
    /* Risque 10⁻³, dont un dixième pour les entiers : 4,5·10⁻⁴ par axe ; K = 3,93 en plan, 3,51 en hauteur. */
    double kp = ri_k_plan(4.5e-4), kh = ri_k_haut(4.5e-4);
    VERIFIER(fabs(kp - 3.9260) < 1e-3 && fabs(kh - 3.5082) < 1e-3);
    VERIFIER(fabs(n.plan_m - (0.005 + kp * 1.5 * 0.002)) < 1e-12);
    VERIFIER(fabs(n.haut_m - (0.010 + kh * 1.5 * 0.004)) < 1e-12);
    VERIFIER(n.plan_m < 0.05 && n.haut_m < 0.10);
    /* L'incertitude annoncée par le réseau élargit le rayon. */
    e.has_reseau = true;
    e.sigma_reseau_m = 0.01;
    ri_niveau m;
    VERIFIER(ri_niveau_calculer(&r, &e, &m) == 0);
    VERIFIER(m.plan_m > n.plan_m + 0.02 && m.haut_m > n.haut_m + 0.02);
    r.avec_reseau = false;
    VERIFIER(ri_niveau_calculer(&r, &e, &m) == 0 && m.plan_m == n.plan_m);
}

static void une_fixation_peu_sure_ou_contredite_retombe_sur_le_flottant_et_alerte(void)
{
    ri_reglages r;
    ri_reglages_defaut(&r);
    ri_niveau n;
    /* Taux de succès de 99 % : l'échec (1 %) dépasse la part de risque des entiers (10⁻⁴). */
    ri_entree e = fixe_sain();
    e.succes = 0.99;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0);
    VERIFIER(n.base == RI_BASE_FLOTTANT && (n.motifs & RI_MOTIF_ENTIERS) && (n.motifs & RI_MOTIF_LIMITE) && n.alerte);
    VERIFIER(n.plan_m > 0.15 && n.haut_m > 0.30);
    /* Sans taux de succès : on ne peut pas croire la fixation. */
    e = fixe_sain();
    e.has_succes = false;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FLOTTANT && (n.motifs & RI_MOTIF_INCONNU) && n.alerte);
    /* …sauf si l'hypothèse des entiers n'est pas prise en compte. */
    r.avec_entiers = false;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FIXE && !n.alerte);
    ri_reglages_defaut(&r);
    /* Solution fixée à 40 cm de la flottante, qui se dit bonne à 3 cm : contradiction. */
    e = fixe_sain();
    e.ecart_flottant_enu[0] = 0.40;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0);
    VERIFIER(n.base == RI_BASE_FLOTTANT && (n.motifs & RI_MOTIF_SEPARATION) && n.alerte && n.plan_m > 0.40);
    r.avec_separation = false;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FIXE && !n.alerte);
    /* Rapport de la fixation sous le seuil : la fixation n'est pas crue. */
    ri_reglages_defaut(&r);
    r.ratio_min = 5.0;
    e = fixe_sain();
    e.has_ratio = true;
    e.ratio = 3.2;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FLOTTANT && (n.motifs & RI_MOTIF_RATIO) && n.alerte);
    e.ratio = 12.0;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FIXE && !n.alerte);
    e.has_ratio = false;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.base == RI_BASE_FLOTTANT && (n.motifs & RI_MOTIF_RATIO));
}

static void le_bilan_compte_les_depassements_et_le_delai_d_alerte(void)
{
    ri_reglages r;
    ri_reglages_defaut(&r);
    ri_bilan b;
    ri_bilan_init(&b, 1.0);
    ri_niveau bon = {.plan_m = 0.04, .haut_m = 0.08, .base = RI_BASE_FIXE};
    ri_niveau alerte = {.plan_m = 0.60, .haut_m = 1.0, .base = RI_BASE_FLOTTANT, .alerte = true, .motifs = RI_MOTIF_LIMITE};
    /* 100 époques saines. */
    for (int t = 0; t < 100; t++) ri_bilan_ajouter(&b, &r, &bon, true, 0.01, 0.02, t);
    /* Une faute : 3 époques au-dessus du rayon mais sous la limite d'alerte (10 cm), puis 4 au-dessus de la
     * limite sans alerte, puis l'alerte. */
    for (int t = 100; t < 103; t++) ri_bilan_ajouter(&b, &r, &bon, true, 0.06, 0.02, t);
    for (int t = 103; t < 107; t++) ri_bilan_ajouter(&b, &r, &bon, true, 0.15, 0.02, t);
    for (int t = 107; t < 120; t++) ri_bilan_ajouter(&b, &r, &alerte, false, 0.30, 0.10, t);
    /* Une seconde faute, en hauteur, de 2 époques, après un trou. */
    for (int t = 200; t < 202; t++) ri_bilan_ajouter(&b, &r, &bon, true, 0.01, 0.25, t);
    VERIFIER(b.epoques == 122 && b.fixees == 109 && b.utiles == 109);
    VERIFIER(b.depassements == 9 && b.depassements_utiles == 9);
    VERIFIER(b.trompeuses == 6 && b.episodes == 2 && b.delai_max_s == 4.0);
    VERIFIER(b.motifs[2] == 13);
    VERIFIER(fabs(b.pire_rapport - 0.15 / 0.04) < 1e-12);
    VERIFIER(fabs(ri_bilan_rayon_plan(&b, 50.0) - 0.045) < 1e-12);
    ri_bilan c;
    ri_bilan_init(&c, 1.0);
    VERIFIER(isnan(ri_bilan_rayon_plan(&c, 50.0)));
    /* Deux époques trompeuses séparées par un trou : deux suites d'une époque. */
    ri_bilan_ajouter(&c, &r, &bon, true, 0.20, 0.0, 10.0);
    ri_bilan_ajouter(&c, &r, &bon, true, 0.20, 0.0, 20.0);
    VERIFIER(c.episodes == 2 && c.delai_max_s == 1.0);
    ri_bilan_fusionner(&c, &b);
    VERIFIER(c.epoques == 124 && c.episodes == 4 && c.delai_max_s == 4.0 && c.trompeuses == 8);
}

static void une_solution_flottante_ou_un_mode_degrade_n_ont_pas_de_rayon_utile(void)
{
    ri_reglages r;
    ri_reglages_defaut(&r);
    ri_niveau n;
    ri_entree e = {.fixe = false, .sigma_enu = {0.15, 0.12, 0.30}};
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0);
    VERIFIER(n.base == RI_BASE_FLOTTANT && n.alerte && (n.motifs & RI_MOTIF_LIMITE) && n.plan_m > 0.8 && n.haut_m > 1.5);
    /* Une solution flottante très bonne peut tenir sous une limite large. */
    r.limite_plan_m = 5.0;
    r.limite_haut_m = 10.0;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && !n.alerte);
    e.degrade = true;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.alerte && n.base == RI_BASE_AUCUNE && isinf(n.plan_m) && (n.motifs & RI_MOTIF_DEGRADE));
    e = (ri_entree){.fixe = true, .sigma_enu = {NAN, 0.0, 0.0}};
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == 0 && n.alerte && (n.motifs & RI_MOTIF_INCONNU));
    /* Arguments impossibles. */
    VERIFIER(ri_niveau_calculer(nullptr, &e, &n) == -1 && ri_niveau_calculer(&r, nullptr, &n) == -1 && ri_niveau_calculer(&r, &e, nullptr) == -1);
    r.risque = 0.0;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == -1);
    ri_reglages_defaut(&r);
    r.part_entiers = 1.0;
    VERIFIER(ri_niveau_calculer(&r, &e, &n) == -1);
}

int main(void)
{
    ESSAI(les_quantiles_sont_ceux_des_tables);
    ESSAI(une_fixation_sure_donne_un_rayon_de_quelques_centimetres);
    ESSAI(une_fixation_peu_sure_ou_contredite_retombe_sur_le_flottant_et_alerte);
    ESSAI(une_solution_flottante_ou_un_mode_degrade_n_ont_pas_de_rayon_utile);
    ESSAI(le_bilan_compte_les_depassements_et_le_delai_d_alerte);
    printf("%d essais, %d échecs\n", essais, echecs);
    return echecs ? 1 : 0;
}
