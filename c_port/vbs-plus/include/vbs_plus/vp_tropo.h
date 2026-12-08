/*
 * VBS+ : terme d'altitude de la troposphère du réseau.
 *
 * Le réseau mesure, entre deux bases, ce qui reste du retard troposphérique une fois le modèle
 * retiré (Saastamoinen et Niell). La station virtuelle interpole ce reste dans le plan horizontal.
 * Or ce reste dépend de l'altitude : l'humidité réelle ne décroît pas avec la hauteur comme celle
 * du modèle. Entre des bases à des altitudes différentes, l'interpolation horizontale prend donc
 * un écart d'altitude pour une pente, et se trompe au point du rover s'il n'est pas à l'altitude
 * « interpolée » des bases (mesuré sur la vérité du simulateur : 43 mm au 95e centile avec 800 m
 * de relief, 3 mm une fois l'altitude modélisée ; résultats § 7).
 *
 * Ce module estime **une** grandeur pour tout le réseau : la pente du reste zénithal avec
 * l'altitude (mètres de retard zénithal par mètre d'altitude). Pour chaque base, le reste
 * zénithal par rapport à l'ancre vient de tous ses satellites (régression sur la fonction de
 * projection humide) ; la pente vient de toutes les bases (moindres carrés sur est, nord,
 * altitude). Sans relief (moins de VP_ALTITUDE_ETENDUE_MIN_M entre la base la plus haute et la
 * plus basse), la pente n'est pas estimée : elle ne servirait à rien et amplifierait le bruit.
 *
 * Aucune donnée extérieure (pas de VMF, pas de grille météo).
 */
#ifndef VP_TROPO_H
#define VP_TROPO_H

#include <stddef.h>

#include "gnss_engine/ge_netrtk.h"

#define VP_ALTITUDE_ETENDUE_MIN_M 100.0
#define VP_ALTITUDE_BASES_MIN 5 /* ancre comprise : trois inconnues (est, nord, altitude), une base de contrôle */
#define VP_ALTITUDE_SATS_MIN 6

typedef struct {
    double pente;      /* reste zénithal par mètre d'altitude (m/m) */
    double sigma;      /* son écart-type, d'après les écarts des bases à l'ajustement */
    double etendue_m;  /* écart d'altitude entre la base la plus haute et la plus basse */
    size_t n_bases;    /* bases entrées dans l'ajustement, ancre comprise */
    double ecart_m;    /* plus grand écart d'une base à l'ajustement (reste zénithal, m) */
} vp_altitude;

/* Pente d'altitude vue de la base `ancrage`. `utiles` : une case par station (nullptr : toutes).
 * `coords` : 2 × n_coords (est, nord, m). `fermes_seulement` : entiers fermés sur un triangle
 * seulement. GC_OK ; GC_NONE (trop peu de bases ou de satellites, pas assez de relief, géométrie
 * qui ne sépare pas l'altitude du plan) ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_tropo_altitude(const ge_net_core *core, const ge_net_epoch *epoch, ge_epoch t, size_t ancrage, const bool *utiles,
                                    const double *coords, size_t n_coords, bool fermes_seulement, vp_altitude *out);

/* Part d'altitude du reste troposphérique, pour une station à `h_m` vue sous l'élévation `el`
 * (radians) quand l'ancre est à `h_ancre_m` : pente · (h − h_ancre) · projection humide. */
double vp_tropo_part_altitude(double pente, const ge_geodetic *station, double h_ancre_m, double el, double doy);

#endif
