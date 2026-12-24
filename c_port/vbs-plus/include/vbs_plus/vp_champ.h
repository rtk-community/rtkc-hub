/*
 * VBS+ : courbure du champ d'erreurs du réseau.
 *
 * La station virtuelle actuelle interpole les erreurs du réseau sur un plan, dans un triangle de
 * bases. Quand le champ n'est pas plan (onde ionosphérique, front), l'interpolation se trompe, de
 * façon lisse : c'est le cas qui produit des fausses fixations à moyenne distance.
 *
 * Ce module ajuste, satellite par satellite, une surface du second degré sur toutes les bases
 * dont les entiers sont fixés et fermés, et rend, au point demandé, l'écart entre cette surface
 * et l'interpolation plane du triangle. Cet écart sert de deux façons : comme indicateur
 * d'intégrité (l'interpolation plane n'est pas sûre ici), et comme correction (modèle spatial à
 * courbure).
 *
 * Les erreurs sont ramenées à la base maîtresse (premier sommet du triangle) et débarrassées, à
 * chaque base, de la médiane de leur constellation : ce terme commun est une horloge pour le
 * rover, et il porte la constante propre à chaque liaison.
 */
#ifndef VP_CHAMP_H
#define VP_CHAMP_H

#include <stddef.h>

#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"

#define VP_CHAMP_BASES_MIN 4 /* surface à quatre coefficients : il faut au moins quatre bases (six pour la surface complète) */
/* Gain de bruit au-delà duquel une surface n'est pas crue : le réseau régulier du banc donne 0,05 à
 * 0,4 ; un centre dense réel à sept bases mal réparties, 28 (résultats § 2.11 b). */
#define VP_CHAMP_GAIN_MAX 1.0

typedef struct {
    gc_sat sat;
    size_t n_bases;        /* bases entrées dans la surface */
    double iono_m;         /* surface moins plan, ionosphère (m sur la première fréquence) */
    double nondisp_m;      /* surface moins plan, part non dispersive (m) */
    double residu_iono_m;  /* écart-type des bases à la surface (0 s'il n'y a que six bases) */
    double gain;           /* gain de bruit de l'écart surface − plan : ne dépend que de la géométrie des bases et du point */
    int termes;            /* 6 : surface du second degré complète ; 4 : plan plus courbure égale (géométrie irrégulière) */
} vp_courbure_sat;

/* `coords` : 2 × n_coords (est, nord, en mètres) ; `triangle` : rang du triangle du point ;
 * (est, nord) : le point. Tableau alloué (free) des satellites pour lesquels la surface existe.
 * Un point hors du triangle est accepté : le plan du triangle y est prolongé, et la surface n'est rendue
 * que si son gain ne dépasse pas VP_CHAMP_GAIN_MAX. GC_OK, GC_NONE (triangle inconnu ou plat, trop de
 * bases, aucune correction de base), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_champ_courbure(const ge_net_core *core, const ge_net_epoch *ep, const double *coords, size_t n_coords,
                                    size_t triangle, double est, double nord, vp_courbure_sat **out, size_t *n);

/* Applique la courbure aux mesures d'une station virtuelle fabriquée par interpolation plane :
 * pour chaque satellite de `cs`, le code reçoit +iono·(f1/f)² + nondisp et la phase
 * −iono·(f1/f)² + nondisp (en mètres), f1 étant la première fréquence de la constellation.
 * Les satellites absents de `cs` ne sont pas touchés ; `sans` (facultatif) reçoit leur nombre. */
void vp_champ_corriger(ge_epoch_obs *epoch, const vp_courbure_sat *cs, size_t n, size_t *sans);

#endif
