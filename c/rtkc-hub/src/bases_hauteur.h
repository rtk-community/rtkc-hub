/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Hauteur d'une base, PROPRE AU HUB C (données des maquettes Vigie, chantier 7) : hauteur
 * au-dessus de l'ellipsoïde (GRS80/WGS84, en mètres) de sa position de référence (ref_x, ref_y,
 * ref_z, ECEF). Calculée à la lecture par la conversion du port de gnss-codec (gc_ecef_to_llh,
 * c_port/src/gc_geo.c) : rien n'est collecté ni gardé. Ce n'est PAS l'altitude au-dessus du niveau
 * de la mer : l'écart (ondulation du géoïde) est d'environ 40 à 55 m en France métropolitaine.
 *
 * Lecture pure (fuzzée, fuzz/fuzz_bases_hauteur.c).
 */
#ifndef MH_BASES_HAUTEUR_H
#define MH_BASES_HAUTEUR_H

#include "compat.h"

/* Distance au centre de la Terre admise pour une position de référence (m) : en deçà ou au-delà,
 * la position n'est pas celle d'une base sur Terre (zéros, unités fausses) et n'a pas de hauteur. */
#define MH_HAUTEUR_RAYON_MIN 6.3e6
#define MH_HAUTEUR_RAYON_MAX 6.4e6

/* Hauteur ellipsoïdale (m, arrondie au millimètre) de la position ECEF (x, y, z) en mètres. Faux
 * (et *h inchangé) si une coordonnée n'est pas finie ou si le point est hors des bornes de rayon. */
NODISCARD bool mh_base_hauteur(double x, double y, double z, double *h);

#endif
