/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Positions qui ne doivent pas partir vers une IA, en plus des champs vidés par leur nom
 * (MH_AI_CHAMPS_RETIRES, ai_contexte.h) : textes libres, listes, moyennes, hauteurs, directions des
 * satellites, distances.
 */
#ifndef MH_AI_POSITIONS_H
#define MH_AI_POSITIONS_H

#include <stddef.h>

#include <jansson.h>

#include "compat.h"

/* Pas des azimuts et élévations rendus à une IA, en degrés. */
#define MH_AI_PAS_CIEL 5.0
/* Pas des distances entre bases, en kilomètres : le même ordre de grandeur que 0,1° (plusieurs distances exactes
 * suffiraient à situer une base). Une distance de moins de 5 km devient 5, qui reste à 5 km près : arrondie à 0,
 * elle se lirait « au même endroit », ou « aucune base » (`nearest_km` d'une base virtuelle). */
#define MH_AI_PAS_DISTANCE 10.0
#define MH_AI_DISTANCE_MIN 5.0

/* Position écrite en s[i] : longueur, ou 0. Nombres à point ou à virgule, avec ou sans espace des milliers ; des
 * écarts ou des durées suivis de leur unité ne sont pas une position. Sont reconnues, quel que soit le texte autour :
 *   - trois nombres dont la norme est un rayon terrestre (coordonnées ECEF en mètres, ou en « km » si l'unité est
 *     écrite) ;
 *   - une latitude et une longitude en degrés, à trois décimales ou plus, à deux si elles sont nommées ou
 *     suivies de « ° » ou de « degrés », à quatre si seul « et » les sépare ; ou en degrés et minutes, avec ou sans
 *     secondes, écrits avec leurs signes ou avec un point cardinal (« 48 51 23.8 N ») ; une hauteur peut les séparer ;
 *   - la latitude et la longitude d'une phrase NMEA (« 4851.28,N,00220.95 »).
 * `libre` : le caractère qui précède n'est pas à regarder. */
size_t mh_ai_position(const char *s, size_t n, size_t i, bool libre);

/* Champ `cle` de `o`, de valeur `x` : 1 si c'est une position arrondie ou une hauteur vidée ici
 * (*change dit si la valeur a changé), 0 si le champ n'en est pas une, -1 si la mémoire manque. */
NODISCARD int mh_ai_position_champ(json_t *o, const char *cle, json_t *x, bool *change);

/* Trois nombres de suite dont la norme est un rayon terrestre, dans la liste `a` : mis à null (*change). 0, ou -1. */
NODISCARD int mh_ai_position_liste(json_t *a, bool *change);

#endif
