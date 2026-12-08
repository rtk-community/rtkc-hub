// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "commun/nombre.h"

#include <errno.h>
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

// Entier décimal signé, sans espace ni séparateur, sur 64 bits.
[[nodiscard]] enum lecture_nombre nombre_lire_entier(const char *t, int64_t *sortie)
{
	const char *p = t;
	bool negatif = false;
	int64_t v = 0;

	if (*p == '-' || *p == '+') {
		negatif = *p == '-';
		p++;
	}
	if (*p == '\0') {
		return NOMBRE_INVALIDE;
	}
	for (const char *q = p; *q != '\0'; q++) {
		if (*q < '0' || *q > '9') {
			return NOMBRE_INVALIDE;
		}
	}
	for (; *p != '\0'; p++) {
		int chiffre = *p - '0';
		if (ckd_mul(&v, v, 10) || ckd_add(&v, v, negatif ? -chiffre : chiffre)) {
			return NOMBRE_HORS_LIMITES;
		}
	}
	*sortie = v;
	return NOMBRE_OK;
}

// Nombre décimal (« 500 », « 500.0 », « 1e3 »), fini. Pas d'hexadécimal, ni inf ni nan.
// Débordement et soupassement (1e400, 1e-310) : NOMBRE_HORS_LIMITES.
[[nodiscard]] enum lecture_nombre nombre_lire_reel(const char *t, double *sortie)
{
	bool chiffre = false;
	for (const char *p = t; *p != '\0'; p++) {
		if (*p >= '0' && *p <= '9') {
			chiffre = true;
		} else if (strchr("+-.eE", *p) == nullptr) {
			return NOMBRE_INVALIDE;
		}
	}
	if (!chiffre) {
		return NOMBRE_INVALIDE;
	}
	char *fin;
	errno = 0;
	double v = strtod(t, &fin);
	if (*fin != '\0') {
		return NOMBRE_INVALIDE;
	}
	if (errno == ERANGE || !isfinite(v)) {
		return NOMBRE_HORS_LIMITES;
	}
	if (errno != 0) {
		return NOMBRE_INVALIDE;
	}
	*sortie = v;
	return NOMBRE_OK;
}

