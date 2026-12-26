// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : ce qu'un rover envoie sur un point de montage virtuel (lignes montantes,
// docs/contrats/ntrip.md § 2.3) et le choix de base qui en découle (src/commun/gga.c,
// src/near/near.c). Premier octet : choix.
//   0. flux montant : coupé en lignes comme le service (fin « \n », « \r » final retiré, 512
//      octets au plus) ; chaque GGA lue doit être dans ses bornes, sa position finie, sa distance
//      aux bases de la table finie et dans [0, 20 040 km] ; la recherche par l'index rend
//      exactement ce que rend le parcours de toute la table ; la règle de changement rend une
//      base de la table, la courante ou rien ;
//   1. bases tirées des octets (positions quelconques, pôles et méridien 180° compris, doublons) :
//      index et parcours de toute la table rendent la même chose pour des positions tirées aussi.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "commun/gga.h"
#include "near/near.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

enum { LIGNE_MAX = 512, BASES_MAX = 64 };

static void comparer(const struct near_table *t, const struct near_candidat *c, size_t n, struct near_position p)
{
	struct near_resultat a;
	struct near_resultat b;
	near_chercher(t, p, &a);
	near_chercher_lineaire(c, n, p, &b);
	if (a.nb != b.nb || a.nb != (n < 2 ? n : 2)) {
		abort();
	}
	for (size_t k = 0; k < a.nb; k++) {
		if (a.c[k] != b.c[k] || a.d[k] != b.d[k] || !(a.d[k] >= 0.0f) || a.d[k] > 20040000.0f) {
			abort();
		}
	}
	// Deux index partiels qui se recouvrent et couvrent tout (droits des comptes) : mêmes bases.
	size_t indices[BASES_MAX];
	for (size_t k = 0; k < n; k++) {
		indices[k] = k;
	}
	struct near_table debut;
	struct near_table fin;
	if (near_table_construire_choix(&debut, c, indices, n / 2 + n % 2) &&
	    near_table_construire_choix(&fin, c, indices + n / 3, n - n / 3)) {
		struct near_resultat r = {0};
		near_chercher_aussi(&debut, p, &r);
		near_chercher_aussi(&fin, p, &r);
		if (r.nb != a.nb || (r.nb > 0 && (r.c[0] != a.c[0] || r.d[0] != a.d[0])) ||
		    (r.nb > 1 && (r.c[1] != a.c[1] || r.d[1] != a.d[1]))) {
			abort();
		}
		near_table_liberer(&fin);
	}
	near_table_liberer(&debut);
}

static int bases_fixes[8];
static const struct near_candidat FIXES[] = {
	{{48.85f, 2.35f}, "BASE1", &bases_fixes[0]}, {{45.76f, 4.84f}, "BASE2", &bases_fixes[1]},
	{{43.30f, 5.37f}, "BASE3", &bases_fixes[2]}, {{90.0f, 0.0f}, "NORD", &bases_fixes[3]},
	{{-90.0f, 0.0f}, "SUD", &bases_fixes[4]},    {{-17.5f, 180.0f}, "FIDJI", &bases_fixes[5]},
	{{-17.5f, -179.99f}, "FIDJI2", &bases_fixes[6]}, {{0.0f, 0.0f}, "ZERO", &bases_fixes[7]},
};

static void ligne(const struct near_table *t, const char *l, size_t n, struct near_position *precedente,
		  void **courante)
{
	if (n < 6 || l[0] != '$' || memcmp(l + 3, "GGA", 3) != 0) {
		return; // le service ne lit que les lignes « $..GGA »
	}
	struct gga g;
	if (!gga_lire(l, n, &g)) {
		return;
	}
	if (g.lat > 90 * GGA_PAR_DEGRE || g.lat < -90 * GGA_PAR_DEGRE || g.lon > 180 * GGA_PAR_DEGRE ||
	    g.lon < -180 * GGA_PAR_DEGRE || g.qualite < 0 || g.qualite > 9 ||
	    (g.altitude_lue && (!isfinite(g.altitude) || !isfinite(g.ondulation)))) {
		abort();
	}
	struct near_position p;
	if (!near_position_gga(&g, &p)) {
		return;
	}
	if (!isfinite(p.lat) || !isfinite(p.lon) || fabsf(p.lat) > 90.0f || fabsf(p.lon) > 180.0f) {
		abort();
	}
	size_t n_fixes = sizeof FIXES / sizeof FIXES[0];
	comparer(t, FIXES, n_fixes, p);
	struct near_resultat r;
	near_chercher(t, p, &r);
	bool candidate = *courante != nullptr;
	float d = 0.0f;
	for (size_t k = 0; k < n_fixes; k++) {
		if (FIXES[k].base == *courante) {
			d = near_distance(p, FIXES[k].pos);
		}
	}
	(void)near_recalcul_du(*courante != nullptr, candidate, (n & 1) != 0, 20000, 0, *precedente, p);
	void *choisie = near_decider(&r, *courante, candidate, d, NEAR_HYSTERESIS_M);
	if (choisie != *courante && choisie != r.c[0]->base) {
		abort();
	}
	*courante = choisie;
	*precedente = p;
}

static void flux(const uint8_t *d, size_t n)
{
	struct near_table t;
	if (!near_table_construire(&t, FIXES, sizeof FIXES / sizeof FIXES[0])) {
		return;
	}
	char tampon[LIGNE_MAX];
	size_t nb = 0;
	struct near_position precedente = {0.0f, 0.0f};
	void *courante = nullptr;
	for (size_t k = 0; k < n; k++) {
		char o = (char)d[k];
		if (o == '\n') {
			size_t l = nb;
			if (l > 0 && tampon[l - 1] == '\r') {
				l--;
			}
			ligne(&t, tampon, l, &precedente, &courante);
			nb = 0;
		} else if (nb >= LIGNE_MAX) {
			break; // le service ferme la connexion
		} else {
			tampon[nb++] = o;
		}
	}
	near_table_liberer(&t);
}

[[nodiscard]] static float coordonnee(const uint8_t *d, float borne)
{
	int16_t v = (int16_t)((uint16_t)d[0] << 8 | d[1]);
	// Valeurs exactes aux bornes et au méridien 180° plus souvent que le hasard ne le ferait.
	if (v == INT16_MAX || v == INT16_MIN) {
		return v > 0 ? borne : -borne;
	}
	return (float)v * borne / 32767.0f;
}

static void bases(const uint8_t *d, size_t n)
{
	struct near_candidat c[BASES_MAX];
	size_t nb = 0;
	while (nb < BASES_MAX && n >= 5) {
		if (d[0] == 0xFF && nb > 0) {
			break; // fin des bases, puis les positions cherchées
		}
		c[nb] = (struct near_candidat){{coordonnee(d + 1, 90.0f), coordonnee(d + 3, 180.0f)}, "B", &c[nb]};
		nb++;
		d += 5;
		n -= 5;
	}
	struct near_table t;
	if (!near_table_construire(&t, c, nb)) {
		return;
	}
	while (n >= 4) {
		comparer(&t, c, nb, (struct near_position){coordonnee(d, 90.0f), coordonnee(d + 2, 180.0f)});
		d += 4;
		n -= 4;
	}
	near_table_liberer(&t);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	if (donnees[0] % 2 == 0) {
		flux(donnees + 1, taille - 1);
	} else {
		bases(donnees + 1, taille - 1);
	}
	return 0;
}
