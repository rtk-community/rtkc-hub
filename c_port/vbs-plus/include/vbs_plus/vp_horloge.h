/*
 * VBS+ : bases à horloge libre (docs/horloge-libre/protocole.md).
 *
 * Un récepteur dont l'horloge n'est pas asservie annonce ses mesures à l'instant nominal de l'époque, mais les
 * prend d secondes plus tôt (d : écart de son horloge). Sa pseudo-distance et sa phase portent alors c × d de trop,
 * et la distance au satellite est celle d'il y a d secondes : chaque satellite a bougé de sa vitesse radiale × d,
 * différemment pour chacun. Le VBS+ mélange les mesures de plusieurs bases ; il faut donc les ramener toutes au même
 * instant. Seule la part propre à chaque satellite (vitesse radiale × d) est retirée ; le terme c × d, commun à tous
 * les satellites, est une horloge de récepteur ordinaire et reste.
 */
#ifndef VP_HORLOGE_H
#define VP_HORLOGE_H

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"

/* En dessous de cet écart, rien n'est touché : l'effet (vitesse radiale × écart) reste sous le millimètre, et une
 * station géodésique asservie (quelques centièmes de microseconde) garde ses mesures au bit près. */
#define VP_HORLOGE_SEUIL_S 1.0e-6
/* Au-delà, ce n'est plus une horloge libre mais une mesure fausse : rien n'est touché non plus. */
#define VP_HORLOGE_MAX_S 1.0e-2

/* Écart d'horloge de l'époque `in` d'une station au repère `pos` (ECEF) : médiane, sur les satellites GPS et
 * Galileo sains, du code moins la distance calculée (horloge du satellite comprise). Puis, si l'écart dépasse
 * `seuil_s` : `out` reçoit une copie de `in` ramenée à l'instant nominal (part propre à chaque satellite), à libérer
 * par l'appelant. RÈGLE : une mesure qui ne peut pas être entièrement ramenée n'est jamais rendue. Un satellite dont la
 * géométrie ne peut pas être calculée (pas d'éphéméride saine) est retiré de `out`, code et phase ; une phase dont la
 * longueur d'onde est inconnue (bande inconnue, GLONASS sans canal) est invalidée (has_phase faux).
 *   GC_OK   : `out` rempli, *ecart_s = d ;
 *   GC_NONE : rien de fait, `out` non touché ; *ecart_s = d (sous le seuil), ou 0 (moins de quatre satellites
 *             utilisables, ou écart déraisonnable) ;
 *   GC_ERR_NULL, GC_ERR_ARG (seuil négatif ou non fini), GC_ERR_NOMEM. */
[[nodiscard]] int vp_horloge_ramener(const ge_epoch_obs *in, const double pos[3], const ge_nav_store *nav, double seuil_s,
                                     ge_epoch_obs *out, double *ecart_s);

/* Retire le terme commun c × `ecart_s` du code et de la phase de tous les signaux de `e` (sur place). Une époque
 * passée par vp_horloge_ramener puis par ceci est cohérente pour qui la reçoit : son horloge et sa géométrie disent
 * le même instant. À faire sur les mesures rendues, pas sur celles qu'on compare à leur propre passé (le terme
 * retiré tremble de l'erreur d'estimation de l'écart, quelques dizaines de mètres d'une époque à l'autre, ce que
 * toute différence entre stations retire, mais pas une différence dans le temps). */
void vp_horloge_retirer_commun(ge_epoch_obs *e, double ecart_s);
/* (Même règle : une phase dont la longueur d'onde est inconnue y est invalidée plutôt que laissée à moitié corrigée.) */

#endif
