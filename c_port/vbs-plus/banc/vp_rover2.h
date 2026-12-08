/*
 * Banc VBS+ : second rover d'évaluation, indépendant de celui du dépôt (`ge_baseline`).
 *
 * But : séparer ce qui vient du service (la correction) de ce qui vient du rover qui la juge. Ce rover-ci ne
 * partage avec le premier ni filtre, ni résolution des entiers, ni portes de validation. Du dépôt, il ne reprend
 * que les éphémérides (position et horloge des satellites) et les structures de mesures.
 *
 * Modèle. Différences entre la station servie (station virtuelle ou base réelle) et le rover, satellite par
 * satellite, code et phase, sur deux fréquences (GPS L1 et L2, Galileo E1 et E5b, BeiDou B1I et B3I, GLONASS L1 et
 * L2). Inconnues :
 *   - la position du rover, libre d'une époque à l'autre (cinématique : rien n'est supposé de son mouvement) ;
 *   - une horloge par constellation, par fréquence et par type de mesure (code, phase), libre à chaque époque :
 *     elle porte l'horloge du récepteur et ses biais, ce qui revient à différencier entre satellites ;
 *   - un retard ionosphérique par satellite, tenu près de zéro d'autant plus fort que la station servie est
 *     proche (modèle « ionosphère pondérée ») ;
 *   - une ambiguïté par satellite et par fréquence, constante tant qu'aucun saut n'est annoncé ou vu.
 * Filtre de Kalman à mises à jour scalaires. Troposphère : modèle (atmosphère standard, altitude de chaque
 * extrémité), sans inconnue (une inconnue de troposphère résiduelle existe en option : remède à l'étude).
 *
 * Entiers. Les ambiguïtés sont différenciées par rapport au satellite le plus haut de chaque constellation et de
 * chaque fréquence, décorrélées (transformations entières et permutations sur la factorisation LᵀDL), puis
 * cherchées par énumération (les deux meilleurs candidats). Méthode publiée : Teunissen 1995 ; de Jonge et
 * Tiberius 1996 ; Chang, Yang et Zhou 2005 (références à vérifier). Portes : test du ratio (second candidat sur
 * le premier), taux de succès de l'amorçage, nombre de satellites, durée minimale des arcs, résidus des phases à la
 * solution fixée.
 *
 * Tenue. Une fixation validée est tenue aux époques suivantes tant que le même jeu d'entiers reste le meilleur
 * candidat et que les phases s'accordent avec la solution fixée (porte des résidus). La solution flottante,
 * elle, n'est jamais contrainte : une fixation fausse ne s'entretient pas d'elle-même.
 */
#ifndef VP_ROVER2_H
#define VP_ROVER2_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"

typedef struct {
    double masque_deg;         /* élévation minimale d'un satellite utilisé */
    double masque_fix_deg;     /* …et d'un satellite dont l'ambiguïté est fixée */
    double sigma_code_m;       /* écart-type du code au zénith (divisé par le sinus de l'élévation) */
    double sigma_phase_m;      /* …de la phase */
    double iono_sigma0_m;      /* ionosphère par satellite : tenue à zéro à cet écart-type… */
    double iono_sigma_km_m;    /* …plus cela par kilomètre de distance à la station servie */
    double iono_tau_s;         /* …avec ce temps de corrélation (processus de Gauss-Markov) */
    double ratio_min;          /* test du ratio : second candidat / premier */
    double succes_min;         /* taux de succès de l'amorçage */
    size_t sats_min;           /* satellites dont au moins une ambiguïté est candidate (6 : avec 5, le jeu de mise au point
                                * donnait sept fois plus de fausses fixations) */
    size_t arc_min;            /* époques de phase continue avant qu'une ambiguïté soit candidate */
    bool tenir;                /* tenue de la fixation validée */
    double residu_fixe_m;      /* porte des résidus : écart quadratique moyen des phases à la solution fixée, au plus cela */
    double amb_q_cycles2_s;    /* marche aléatoire des ambiguïtés : le multitrajet réel est lent, pas blanc ; sans elle le
                                * filtre se croit plus sûr qu'il ne l'est */
    double residu_sigmas;      /* phase : résidu après ajustement au-delà de cela (et de 3 cm) = saut de cycle non annoncé */
    double saut_gf_m;          /* saut de la combinaison sans géométrie d'une époque à la suivante au-delà de cela = saut de cycle */
    bool tropo_residuelle;     /* inconnue de troposphère résiduelle (zénith, entre les deux extrémités) */
    double tropo_sigma_m;      /* …son écart-type a priori */
    /* BeiDou (B1I et B3I) et GLONASS (L1 et L2), ajoutés pour la mission « trois constellations ». Sans effet sur des
     * mesures GPS et Galileo seules. */
    double glonass_code_facteur; /* l'écart-type du code GLONASS est multiplié par cela (biais entre canaux de fréquence) */
    bool beidou_entiers;       /* les entiers de BeiDou sont cherchés (ceux de GLONASS ne le sont jamais : flottants) */
    bool beidou_geo_entiers;   /* …y compris ceux de ses satellites géostationnaires (C01 à C05, C59 à C63) */
    bool beidou_repli;         /* si l'essai avec BeiDou ne passe pas les portes, second essai avec les seules ambiguïtés du GPS
                                * et de Galileo */
} vp_rover2_reglages;
void vp_rover2_reglages_defaut(vp_rover2_reglages *r);

typedef struct {
    bool has_pos;        /* une position a été calculée */
    bool fixe;           /* entiers fixés (validés à cette époque, ou tenus) */
    bool tenue;          /* fixe par tenue (les portes ne passent pas à cette époque) */
    double pos[3];       /* ECEF : solution fixée si `fixe`, flottante sinon */
    double flot[3];      /* solution flottante */
    double sigma_enu[3]; /* écarts-types annoncés de `pos` */
    double ratio, succes; /* du dernier essai de fixation (0 sans essai) */
    size_t n_sat, n_amb; /* satellites utilisés, ambiguïtés candidates */
} vp_rover2_solution;

typedef struct vp_rover2 vp_rover2;

/* GC_OK ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_rover2_new(const vp_rover2_reglages *r, vp_rover2 **out);
void vp_rover2_free(vp_rover2 *r);
/* Départ à froid : tout est oublié. */
void vp_rover2_oublier(vp_rover2 *r);
/* Une époque : la correction servie (`corr`, à la position annoncée `pos_corr`) et les mesures du rover.
 * GC_OK (*out rempli ; has_pos faux s'il n'y a pas assez de satellites) ; GC_ERR_NULL. */
[[nodiscard]] int vp_rover2_epoque(vp_rover2 *r, const ge_epoch_obs *corr, const double pos_corr[3], const ge_epoch_obs *rover,
                                   const ge_nav_store *nav, ge_epoch t, vp_rover2_solution *out);

/* ---- Entiers (publics pour les essais) ------------------------------------------------------- */

#define VP_R2_AMB_MAX 64
/* Les deux meilleurs vecteurs entiers pour l'estimation flottante `a` (n valeurs) de covariance `q` (n × n,
 * symétrique définie positive, rangée par lignes). `z1`, `z2` : les deux candidats ; `omega` : leurs distances
 * (formes quadratiques) ; `succes` : taux de succès de l'amorçage après décorrélation. GC_OK ; GC_NONE (matrice
 * non définie positive, ou recherche abandonnée) ; GC_ERR_ARG (n nul ou trop grand). */
[[nodiscard]] int vp_rover2_entiers(size_t n, const double *a, const double *q, double *z1, double *z2, double omega[2], double *succes);

#endif
