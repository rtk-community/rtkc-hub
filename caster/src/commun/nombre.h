// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture stricte de nombres écrits en texte (configuration et fichiers associés).

#ifndef CASTER_COMMUN_NOMBRE_H
#define CASTER_COMMUN_NOMBRE_H

#include <stdint.h>

enum lecture_nombre {
	NOMBRE_OK,
	NOMBRE_INVALIDE,      // pas un nombre de la forme attendue
	NOMBRE_HORS_LIMITES,  // nombre bien écrit, mais non représentable
};

// Entier décimal signé, sans espace ni séparateur, sur 64 bits.
[[nodiscard]] enum lecture_nombre nombre_lire_entier(const char *t, int64_t *sortie);

// Nombre décimal (« 500 », « 500.0 », « 1e3 »), fini. Pas d'hexadécimal, ni inf ni nan.
// Débordement et soupassement (1e400, 1e-310) : NOMBRE_HORS_LIMITES.
[[nodiscard]] enum lecture_nombre nombre_lire_reel(const char *t, double *sortie);

#endif
