// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture d'une phrase NMEA GGA envoyée par un rover : un seul lecteur pour tout le caster
// (totaux de rovers par case, docs/contrats/evenements.md § 4.7 ; choix de la base la plus
// proche, docs/contrats/ntrip.md § 2.3). Fonction pure, sans allocation.
//
// Lecture stricte : « $..GGA, » en tête, somme de contrôle juste (OU exclusif de tout ce qui est
// entre « $ » et « * », deux chiffres hexadécimaux, rien après), latitude « ddmm.m… » et
// longitude « dddmm.m… » (minutes < 60, 8 décimales au plus, point suivi d'au moins un
// chiffre), N/S et E/W, qualité de solution d'un chiffre ; latitude ≤ 90° et longitude ≤ 180°.
// Calcul exact en entiers (cent-millionièmes de minute). Le choix de la qualité admise revient à
// chaque usage (totaux : 1 à 5 ; NEAR : 1 à 8).

#ifndef CASTER_COMMUN_GGA_H
#define CASTER_COMMUN_GGA_H

#include <stddef.h>
#include <stdint.h>

enum {
	GGA_MAX = 512,                        // octets d'une phrase (ligne montante d'un rover)
};

// Cent-millionièmes de minute par degré.
#define GGA_PAR_DEGRE INT64_C(6000000000)

struct gga {
	int64_t lat;         // cent-millionièmes de minute, négatif au sud
	int64_t lon;         // cent-millionièmes de minute, négatif à l'ouest
	int qualite;         // 0 à 9 (champ 6)
	bool altitude_lue;   // champs 9 (altitude) et 11 (ondulation du géoïde) lus, en mètres
	double altitude;     // au-dessus du géoïde
	double ondulation;   // géoïde au-dessus de l'ellipsoïde
};

// Lit `ligne` (`n` octets, sans fin de ligne). Faux si la phrase n'est pas une GGA valide au
// sens ci-dessus ; `*g` n'est alors pas défini. Altitude et ondulation : lues si les deux sont
// des nombres décimaux simples (signe, chiffres, point ; 15 octets au plus chacun) et que leurs
// unités sont « M » ; sinon `altitude_lue` est faux, la phrase reste valide.
[[nodiscard]] bool gga_lire(const char *ligne, size_t n, struct gga *g);

#endif
