// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture d'une phrase NMEA GGA : voir gga.h.

#define _POSIX_C_SOURCE 200809L

#include "commun/gga.h"

#include <stdlib.h>
#include <string.h>

enum {
	CHAMPS = 13,      // $..GGA, heure, lat, N/S, lon, E/W, qualité, satellites, HDOP, alt, M, ondulation, M
	CHAMPS_REQUIS = 8, // jusqu'aux satellites (une virgule après la qualité)
	NOMBRE_MAX = 15,  // octets d'une altitude ou d'une ondulation
};

[[nodiscard]] static int hex(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	return -1;
}

// « ddmm.mmmm » (latitude, 2 chiffres de degrés) ou « dddmm.mmmm » (longitude, 3) en
// cent-millionièmes de minute (entier exact) ; minutes < 60, 8 décimales au plus.
[[nodiscard]] static bool degres(const char *t, size_t n, size_t chiffres_degres, int64_t *v)
{
	size_t entiers = chiffres_degres + 2;
	if (n < entiers || n > entiers + 9 || (n > entiers && (t[entiers] != '.' || n == entiers + 1))) {
		return false;
	}
	int64_t d = 0;
	int64_t m = 0;
	int64_t fraction = 0;
	for (size_t k = 0; k < n; k++) {
		if (k == entiers) {
			continue; // le point
		}
		if (t[k] < '0' || t[k] > '9') {
			return false;
		}
		int64_t c = t[k] - '0';
		if (k < chiffres_degres) {
			d = d * 10 + c;
		} else if (k < entiers) {
			m = m * 10 + c;
		} else {
			fraction = fraction * 10 + c;
		}
	}
	for (size_t k = n > entiers ? n - entiers - 1 : 0; k < 8; k++) {
		fraction *= 10;
	}
	if (m >= 60) {
		return false;
	}
	*v = (d * 60 + m) * 100000000 + fraction;
	return true;
}

// Nombre décimal simple : signe facultatif, chiffres, au plus un point, au moins un chiffre.
[[nodiscard]] static bool decimal(const char *t, size_t n, double *v)
{
	if (n == 0 || n > NOMBRE_MAX) {
		return false;
	}
	char tampon[NOMBRE_MAX + 1];
	size_t chiffres = 0;
	size_t points = 0;
	for (size_t k = 0; k < n; k++) {
		if (t[k] >= '0' && t[k] <= '9') {
			chiffres++;
		} else if (t[k] == '.') {
			points++;
		} else if (k != 0 || (t[k] != '-' && t[k] != '+')) {
			return false;
		}
	}
	if (chiffres == 0 || points > 1) {
		return false;
	}
	memcpy(tampon, t, n);
	tampon[n] = '\0';
	*v = strtod(tampon, nullptr); // locale « C » (le caster n'appelle jamais setlocale)
	return true;
}

[[nodiscard]] bool gga_lire(const char *ligne, size_t n, struct gga *g)
{
	if (n < 10 || n > GGA_MAX || ligne[0] != '$' || memcmp(ligne + 3, "GGA,", 4) != 0) {
		return false;
	}
	const char *etoile = memchr(ligne, '*', n);
	if (etoile == nullptr || (size_t)(etoile - ligne) + 3 != n) {
		return false;
	}
	int h1 = hex(etoile[1]);
	int h2 = hex(etoile[2]);
	unsigned int somme = 0;
	for (const char *p = ligne + 1; p < etoile; p++) {
		somme ^= (unsigned char)*p;
	}
	if (h1 < 0 || h2 < 0 || somme != (unsigned int)(h1 * 16 + h2)) {
		return false;
	}
	const char *champ[CHAMPS];
	size_t taille[CHAMPS];
	size_t lus = 0;
	const char *p = ligne;
	while (lus < CHAMPS) {
		const char *virgule = memchr(p, ',', (size_t)(etoile - p));
		const char *fin = virgule != nullptr ? virgule : etoile;
		champ[lus] = p;
		taille[lus] = (size_t)(fin - p);
		lus++;
		if (virgule == nullptr) {
			break;
		}
		p = virgule + 1;
	}
	if (lus < CHAMPS_REQUIS) {
		return false;
	}
	int64_t la;
	int64_t lo;
	if (!degres(champ[2], taille[2], 2, &la) || !degres(champ[4], taille[4], 3, &lo) || taille[3] != 1 ||
	    taille[5] != 1 || taille[6] != 1 || champ[6][0] < '0' || champ[6][0] > '9') {
		return false;
	}
	if (la > 90 * GGA_PAR_DEGRE || lo > 180 * GGA_PAR_DEGRE) {
		return false;
	}
	if (champ[3][0] == 'S') {
		la = -la;
	} else if (champ[3][0] != 'N') {
		return false;
	}
	if (champ[5][0] == 'W') {
		lo = -lo;
	} else if (champ[5][0] != 'E') {
		return false;
	}
	*g = (struct gga){.lat = la, .lon = lo, .qualite = champ[6][0] - '0'};
	if (lus >= 12 && taille[10] == 1 && champ[10][0] == 'M' && (lus == 12 || (taille[12] == 1 && champ[12][0] == 'M')) &&
	    decimal(champ[9], taille[9], &g->altitude) && decimal(champ[11], taille[11], &g->ondulation)) {
		g->altitude_lue = true;
	}
	return true;
}
