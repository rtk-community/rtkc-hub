/*
 * Niveau de protection du rover : au lieu de dire seulement « FIX », le rover annonce un **rayon garanti**
 * (en plan et en hauteur) avec une probabilité d'erreur choisie, et une **alerte** quand il ne peut plus
 * garantir un rayon utile.
 *
 * Bibliothèque C23 sans dépendance (calcul seul) : elle ne lit aucune mesure, elle reçoit ce que le moteur
 * du rover sait de sa solution et ce que le réseau lui a annoncé. Indépendante d'espace-rover.
 *
 * Le rayon est le plus grand de ce qu'exigent trois hypothèses (méthodes publiques, références à vérifier) :
 *
 *   1. **Tout va bien** (entiers justes, corrections justes) : l'erreur suit la dispersion de la solution.
 *      Rayon = K × écart-type, où l'écart-type est celui du moteur, **gonflé** d'un facteur mesuré au banc
 *      (un filtre est optimiste), plus un plancher, plus l'incertitude que le réseau annonce pour ses
 *      corrections (VBS+ : écart-type de l'interpolation ; PPP-RTK : fermeture du modèle régional).
 *   2. **Les entiers sont peut-être faux** (Teunissen 1998 : taux de succès ; Khanafseh et Pervan 2010 :
 *      le risque d'une mauvaise fixation entre dans le risque de position). Si la probabilité d'échec
 *      (1 − taux de succès) dépasse la part de risque qui lui est allouée, la fixation n'est pas crue : le
 *      rayon est celui de la solution flottante, élargi de l'écart entre les deux solutions.
 *      De même si le **rapport** entre le deuxième meilleur jeu d'entiers et le meilleur est sous un seuil
 *      (Teunissen et Verhagen 2009, le test de rapport à taux d'échec fixé) : au banc, c'est le signe qui
 *      distingue le mieux une fausse fixation.
 *   3. **Les deux solutions se contredisent** (séparation de solutions, à la façon du RAIM : Blanch et al.) :
 *      si la solution fixée s'écarte de la solution flottante de plus que la dispersion de celle-ci ne le
 *      permet, quelque chose est faux (entiers, correction, multitrajet) : même repli sur le flottant, et
 *      alerte.
 *
 * Alerte : le rayon dépasse la limite d'alerte de l'utilisateur, ou aucune hypothèse ne peut être bornée.
 *
 * Ce que la bibliothèque ne fait pas : elle ne calcule pas le taux de succès (c'est le moteur qui le donne) ;
 * elle ne rejoue pas la solution sans chaque satellite (séparation de solutions complète) ; elle borne une
 * époque, pas une trajectoire.
 */
#ifndef RI_NIVEAU_H
#define RI_NIVEAU_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    double risque;          /* probabilité, par époque, que l'erreur dépasse le rayon sans alerte (plan et hauteur ensemble) */
    double part_entiers;    /* part de ce risque allouée à une mauvaise fixation des entiers (entre 0 et 1) */
    double gonflement_fixe; /* facteur sur l'écart-type du moteur, solution fixée (mesuré au banc) */
    double gonflement_flot; /* de même, solution flottante */
    double plancher_plan_m, plancher_haut_m; /* ce que l'écart-type du moteur ne compte pas (antenne, repère) */
    double hdop_reseau, vdop_reseau;         /* passage de l'incertitude des corrections à la position */
    double separation_k;    /* écart fixé − flottant admis, en écarts-types (gonflés) du flottant */
    double ratio_min;       /* rapport de la fixation sous lequel elle n'est pas crue (0 : non utilisé) */
    double limite_plan_m, limite_haut_m;     /* limites d'alerte de l'utilisateur */
    bool avec_reseau, avec_entiers, avec_separation; /* hypothèses prises en compte */
} ri_reglages;
/* Réglages par défaut : risque 10⁻³ par époque ; les facteurs sont ceux mesurés au banc (résultats). */
void ri_reglages_defaut(ri_reglages *r);

/* Ce que le rover sait à une époque. */
typedef struct {
    bool fixe;                 /* la solution rendue est la solution fixée */
    double sigma_enu[3];       /* écart-type de la solution rendue (est, nord, haut), d'après le moteur */
    bool has_flottant;         /* la solution flottante est connue */
    double ecart_flottant_enu[3]; /* solution fixée − solution flottante */
    double sigma_flottant_enu[3];
    bool has_succes;
    double succes;             /* taux de succès de la fixation d'après le modèle (borne inférieure), entre 0 et 1 */
    bool has_ratio;
    double ratio;              /* rapport du test de la fixation (deuxième meilleur / meilleur) */
    bool has_reseau;
    double sigma_reseau_m;     /* incertitude annoncée par le réseau pour ses corrections (m, sur la distance) */
    bool degrade;              /* le réseau annonce un mode dégradé (code seul, aucune correction) */
} ri_entree;

typedef enum { RI_BASE_FIXE = 0, RI_BASE_FLOTTANT, RI_BASE_AUCUNE } ri_base;
enum {
    RI_MOTIF_ENTIERS = 1u,    /* taux de succès insuffisant : la fixation n'est pas crue */
    RI_MOTIF_SEPARATION = 2u, /* solutions fixée et flottante en désaccord */
    RI_MOTIF_LIMITE = 4u,     /* rayon au-delà de la limite d'alerte */
    RI_MOTIF_DEGRADE = 8u,    /* mode dégradé annoncé par le réseau */
    RI_MOTIF_INCONNU = 16u,   /* il manque de quoi borner l'erreur */
    RI_MOTIF_RATIO = 32u,     /* rapport de la fixation trop faible : la fixation n'est pas crue */
};

typedef struct {
    double plan_m, haut_m; /* rayons garantis (infinis si rien ne peut être garanti) */
    ri_base base;          /* solution sur laquelle le rayon est bâti */
    bool alerte;
    unsigned motifs;
} ri_niveau;

/* GC_OK (0), ou −1 si un pointeur est nul ou un réglage impossible. */
[[nodiscard]] int ri_niveau_calculer(const ri_reglages *r, const ri_entree *e, ri_niveau *out);

/* Quantile de la loi normale : x tel que P(X ≤ x) = p (0 < p < 1). */
double ri_quantile_normal(double p);
/* Facteur K d'un rayon en plan : P(distance > K σ) = p pour deux axes de même écart-type σ (loi de Rayleigh). */
double ri_k_plan(double p);
/* Facteur K d'un rayon en hauteur : P(|X| > K σ) = p. */
double ri_k_haut(double p);

/*
 * La preuve : un compteur qui confronte le rayon annoncé à l'erreur vraie (connue au banc seulement).
 *
 *   - **dépassement** : l'erreur vraie dépasse le rayon annoncé (en plan ou en hauteur). Leur part ne doit
 *     pas dépasser le risque choisi ;
 *   - **information trompeuse** : l'erreur vraie dépasse la limite d'alerte et il n'y a pas d'alerte ;
 *   - **délai d'alerte** : durée de la plus longue suite d'époques trompeuses (elle finit quand l'alerte
 *     est donnée ou quand l'erreur revient sous la limite).
 */
#define RI_HISTO 64       /* rayons en plan des époques sans alerte, par pas de RI_HISTO_PAS_M */
#define RI_HISTO_PAS_M 0.005
typedef struct {
    double pas_s;                 /* cadence des époques */
    uint64_t epoques, fixees;
    uint64_t utiles;              /* époques sans alerte : le rayon est utilisable */
    uint64_t depassements;        /* erreur vraie > rayon */
    uint64_t depassements_utiles; /* dont : sans alerte */
    uint64_t trompeuses;          /* erreur vraie > limite d'alerte, sans alerte */
    uint64_t episodes;            /* suites d'époques trompeuses */
    double delai_max_s;           /* la plus longue */
    double pire_rapport;          /* plus grand erreur / rayon vu sans alerte */
    uint64_t motifs[6];           /* époques par motif (bit 0 à 5) */
    uint64_t histo_plan[RI_HISTO];
    bool en_cours;                /* interne : une suite trompeuse est ouverte */
    double debut_s, dernier_s;
} ri_bilan;
void ri_bilan_init(ri_bilan *b, double pas_s);
/* Une époque : le niveau annoncé, et l'erreur vraie en plan et en hauteur (valeurs absolues, m). */
void ri_bilan_ajouter(ri_bilan *b, const ri_reglages *r, const ri_niveau *n, bool fixe, double err_plan_m, double err_haut_m, double t_s);
/* Additionne `autre` dans `dans` (le délai est le plus grand des deux). */
void ri_bilan_fusionner(ri_bilan *dans, const ri_bilan *autre);
/* Rayon en plan sous lequel se trouvent `centile` % des époques sans alerte (borne haute de la classe) ; NaN s'il n'y en a pas. */
double ri_bilan_rayon_plan(const ri_bilan *b, double centile);

#endif
