/*
 * Banc VBS+ : compteurs de mesure par (scénario, voie, tranche de distance).
 *
 * Tous les compteurs s'additionnent : un passage écrit ses compteurs dans un fichier texte,
 * `bilan` additionne les fichiers de plusieurs passages puis calcule les taux, les RMS et les
 * centiles (histogrammes au millimètre et à la seconde).
 */
#ifndef VP_MESURES_H
#define VP_MESURES_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "c_port/compat.h"

/* Tranches de distance à la base la plus proche (km) : 0–5, 5–10, 10–15, 15–20, 20–30, 30–40,
 * 40–50, > 50. */
#define VP_N_TRANCHES 10
/* Rang de la tranche d'une distance (km) ; une distance négative ou non finie va en tranche 0. */
size_t vp_tranche(double km);
/* Nom de la tranche (« 0–5 km »…), nullptr hors de la table. */
const char *vp_tranche_nom(size_t k);

/* Seuils d'une fausse fixation : une époque fixée à plus de 5 cm en plan ou de 10 cm en hauteur
 * de la vérité (mêmes seuils que la station témoin et que les bancs précédents). */
#define VP_FAUSSE_PLAN_M 0.05
#define VP_FAUSSE_HAUT_M 0.10
/* Époque fixée « hors 3 sigma » : une composante (est, nord, haut) de l'erreur dépasse trois fois
 * l'écart-type annoncé par le rover. Comptée à part : elle juge l'honnêteté du sigma. */
#define VP_SIGMAS 3.0

#define VP_HIST_MM 1000  /* erreurs : cases de 1 mm, la dernière recueille tout ce qui dépasse */
#define VP_HIST_S 600    /* première fixation : cases de 1 s */

typedef struct {
    uint64_t epoques;        /* époques notées */
    uint64_t sans_correction; /* époques sans aucune correction reçue */
    uint64_t trous;          /* nombre de coupures (suites d'époques sans correction) */
    uint64_t solutions;      /* époques où le rover a rendu une position */
    uint64_t fixees;         /* époques fixées */
    uint64_t fausses;        /* fixées à plus de 5 cm en plan ou 10 cm en hauteur */
    uint64_t hors_sigma;     /* fixées, une composante à plus de 3 sigma annoncés */
    uint64_t bascules;       /* changements de référence subis par le rover */
    uint64_t departs;        /* départs à froid */
    uint64_t departs_sans_fix; /* départs à froid sans aucune fixation */
    double somme_h2, somme_v2; /* sommes des carrés des erreurs (m²), époques fixées */
    uint64_t hist_h[VP_HIST_MM + 1], hist_v[VP_HIST_MM + 1]; /* erreurs des époques fixées */
    uint64_t hist_ttff[VP_HIST_S + 1]; /* temps jusqu'à la première fixation */
} vp_mesure;

/* Une époque notée sans correction. `debut_de_trou` : la précédente en avait une. */
void vp_noter_sans_correction(vp_mesure *m, bool debut_de_trou);
/* Une époque avec correction mais sans position du rover. */
void vp_noter_sans_solution(vp_mesure *m);
/* Une époque avec position : erreur (est, nord, haut) en mètres, écarts-types annoncés. */
void vp_noter_solution(vp_mesure *m, bool fixee, const double err_enu[3], const double sigma_enu[3]);
/* Fin d'un départ à froid : `has_ttff` faux s'il n'a jamais fixé. */
void vp_noter_depart(vp_mesure *m, bool has_ttff, double ttff_s);
void vp_ajouter(vp_mesure *dst, const vp_mesure *src);

/* Résultats tirés des compteurs. Un champ `has_…` faux : pas assez de données. */
typedef struct {
    double taux_fix;        /* fixées / époques notées */
    double fausses_10000;   /* fausses pour 10 000 époques fixées */
    bool has_erreurs;
    double rms_h_m, rms_v_m, p95_h_m, p95_v_m;
    bool has_ttff;
    double ttff_median_s;
} vp_resume;
void vp_resumer(const vp_mesure *m, vp_resume *out);
/* Centile `p` (0 à 1) d'un histogramme de `n` cases de largeur `pas` : borne haute de la case
 * qui contient le rang demandé. GC_NONE si l'histogramme est vide. */
[[nodiscard]] int vp_centile(const uint64_t *hist, size_t n, double pas, double p, double *out);

/* Table complète d'un passage ou d'un bilan. */
#define VP_MAX_SCENARIOS 16
#define VP_MAX_VOIES 8
typedef struct {
    vp_mesure m[VP_MAX_SCENARIOS][VP_MAX_VOIES][VP_N_TRANCHES];
} vp_table;

/* Écriture et relecture (addition dans `t`) du fichier de compteurs. Les noms de scénario et de
 * voie viennent des tables fournies ; un nom inconnu à la relecture rend GC_ERR_DOMAIN. */
[[nodiscard]] int vp_table_ecrire(const vp_table *t, const char *const *scenarios, size_t ns, const char *const *voies,
                                  size_t nv, FILE *f);
[[nodiscard]] int vp_table_lire(vp_table *t, const char *const *scenarios, size_t ns, const char *const *voies, size_t nv,
                                FILE *f);
/* Tableau Markdown d'un scénario (rang `s`, ou tous additionnés si `s` vaut SIZE_MAX). */
[[nodiscard]] int vp_table_markdown(const vp_table *t, size_t s, const char *const *voies, size_t nv, FILE *f);
/* Tableau Markdown par scénario, toutes tranches additionnées. */
[[nodiscard]] int vp_table_markdown_scenarios(const vp_table *t, const char *const *scenarios, size_t ns,
                                              const char *const *voies, size_t nv, FILE *f);

#endif
