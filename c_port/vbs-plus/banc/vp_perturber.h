/*
 * Banc VBS+ : scénarios de brouillage et de leurre posés sur les mesures d'UN récepteur
 * (docs/brouillage/protocole.md, § 3).
 *
 * Ce sont des modèles simples, appliqués à des mesures déjà calculées (code, phase, rapport signal/bruit). Ils
 * ne simulent ni un vrai brouilleur (corrélation déformée, étage d'entrée saturé, contrôle de gain) ni un leurre
 * sophistiqué (code, phase, Doppler et puissance cohérents). Aucune émission radio : tout est du calcul.
 *
 *   J1  chute du rapport signal/bruit de X dB sur tous les signaux, bruit ajouté au code et à la phase selon la
 *       loi du bruit thermique (0,3 m et 1 mm à 45 dB-Hz, × 10^((45 − rapport)/20)) ; sous 25 dB-Hz le signal est
 *       perdu, et sa phase reprend avec un saut de cycle annoncé ;
 *   J2  rafale de bruit blanc sur le code (X m) et la phase (X cm), rapport signal/bruit inchangé ;
 *   J3  une part X des satellites (0,5 ou 1) n'a plus de mesure ; saut de cycle annoncé à la reprise ;
 *   J4  rafale de sauts de cycle : à chaque époque, 1 à 4 satellites reçoivent un saut de −20 à +20 cycles sur une
 *       fréquence, annoncé une fois sur deux ;
 *   L1  la même rampe (X m par minute) est ajoutée au code de tous les satellites, la phase n'est pas touchée ;
 *   L2  le même saut (X m) est ajouté au code et à la phase de tous les satellites, à partir d'une époque ;
 *   L3  un retard constant (X m) sur le code et la phase d'un satellite au-dessus de 20° ;
 *   L4  la même chose sur 2 à 4 satellites, retards différents (de 0,4 X à X) ;
 *   L5  les mesures sont celles d'une antenne qui s'éloigne à X m par minute dans une direction horizontale.
 */
#ifndef VP_PERTURBER_H
#define VP_PERTURBER_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_sim.h"

typedef enum { VP_PERT_J1 = 0, VP_PERT_J2, VP_PERT_J3, VP_PERT_J4, VP_PERT_L1, VP_PERT_L2, VP_PERT_L3, VP_PERT_L4, VP_PERT_L5, VP_PERT_N } vp_pert_genre;
extern const char *const VP_PERT_NOMS[VP_PERT_N];

/* Seuils des modèles. */
#define VP_PERT_CNR_PERDU 25.0   /* dB-Hz : sous ce rapport, le signal est perdu (J1) */
#define VP_PERT_EL_MIN_DEG 20.0  /* élévation minimale d'un satellite retardé (L3, L4) */

typedef struct {
    vp_pert_genre genre;
    size_t debut, duree; /* rang de la première époque touchée, nombre d'époques touchées (L2 : la durée ne compte pas,
                          * le saut reste jusqu'à la fin) */
    double intensite;    /* X ci-dessus */
    double azimut_rad;   /* L5 : direction du déplacement (0 : nord, π/2 : est) */
    uint64_t graine;
} vp_perturbation;

typedef struct {
    size_t epoques;         /* époques où une mesure au moins a été changée ou retirée */
    size_t mesures;         /* (satellite, signal, époque) dont le code, la phase ou le rapport a changé */
    size_t perdus;          /* (satellite, signal, époque) retirés */
    size_t sauts;           /* sauts de cycle posés (J1 et J3 à la reprise, J4) */
    size_t sauts_annonces;  /* …dont annoncés par le drapeau du récepteur */
    size_t n_sats;          /* L3, L4 : satellites retardés ; J3 : satellites retirés à la première époque */
    gc_sat sats[4];         /* L3, L4 : lesquels */
    double retards_m[4];    /* L3, L4 : leur retard */
    double erreur_fin_m;    /* L1 : écart du code à la dernière époque touchée ; L5 : déplacement atteint */
} vp_pert_bilan;

/* Applique la perturbation aux `n` époques de `obs` (grille régulière de `pas_s` secondes ; une époque vide reste
 * vide). `verite[k].sats` donne l'azimut et l'élévation des satellites de l'époque k : nécessaire à L3, L4 et L5,
 * facultatif sinon. GC_OK ; GC_NONE (rien n'a pu être posé : aucun satellite assez haut, intervalle hors des
 * mesures) ; GC_ERR_NULL ; GC_ERR_ARG (genre, intensité ou intervalle refusés) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_perturber(const vp_perturbation *p, ge_epoch_obs *obs, const ge_epoch_truth *verite, size_t n, double pas_s, vp_pert_bilan *bilan);

#endif
