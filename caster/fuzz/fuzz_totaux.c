// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : totaux de rovers (src/evt/totaux.c, contrat des événements § 4.7). Premier
// octet : choix.
//   0. phrase GGA venue d'un rover : case acceptée seulement dans les bornes (±90°, ±180°),
//      texte du coin relu identique ;
//   1. période de totaux : (case, rover) tirés des octets, puis calcul ; chaque identité ne compte
//      que dans la case de sa dernière GGA (recomptée à la main), chaque case publiée a au moins 5
//      rovers et son nombre exact, une mère n'est jamais publiée avec une de ses petites cases, une
//      petite case n'est publiée que si toutes les petites cases vues de sa mère ont 5 rovers au
//      moins ; table bornée respectée ; période suivante posée.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "evt/totaux.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void essai_gga(const char *t, size_t n)
{
	int32_t a;
	int32_t b;
	if (!totaux_gga(t, n, &a, &b)) {
		return;
	}
	if (n > TOTAUX_GGA_MAX || a < -9000 || a > 9000 || b < -18000 || b > 18000) {
		abort();
	}
	char texte[16];
	totaux_texte(a, 2, texte, sizeof texte);
	char *fin;
	double ecart = strtod(texte, &fin) * 100 - a;
	if (*fin != '\0' || ecart > 1e-6 || ecart < -1e-6) {
		abort();
	}
}

[[nodiscard]] static int32_t mere(int32_t i)
{
	return i >= 0 ? i / 10 : -((-i + 9) / 10);
}

enum { MAX = 512 };

// Case finale de chaque identité (sa dernière entrée) : rend le nombre d'identités distinctes.
[[nodiscard]] static size_t finales(const struct totaux_entree *e, size_t n, struct totaux_entree *f)
{
	size_t nf = 0;
	for (size_t k = 0; k < n; k++) {
		size_t j = 0;
		while (j < nf && f[j].rover != e[k].rover) {
			j++;
		}
		f[j] = e[k];
		nf += j == nf;
	}
	return nf;
}

[[nodiscard]] static uint32_t compter(const struct totaux_entree *f, size_t nf, int32_t clat, int32_t clon,
				      uint8_t precision)
{
	uint32_t r = 0;
	for (size_t k = 0; k < nf; k++) {
		r += precision == 2 ? (f[k].clat == clat && f[k].clon == clon)
				    : (mere(f[k].clat) == clat && mere(f[k].clon) == clon);
	}
	return r;
}

static void essai_periode(const uint8_t *d, size_t n)
{
	// Entrées de 3 octets : ligne et colonne petites (deux mères voisines par axe, sud et ouest
	// compris), rover sur 64 valeurs dont 0 : beaucoup de cases à la limite de 5, table pleine.
	static struct totaux_entree copie[MAX];
	static struct totaux_entree fin[MAX];
	size_t nb = 0;
	struct totaux t;
	totaux_init(&t, 48, 7);
	for (size_t k = 0; k + 3 <= n && nb < MAX; k += 3) {
		int32_t clat = (int32_t)(d[k] % 24) - 12;
		int32_t clon = (int32_t)(d[k + 1] % 24) - 12;
		uint64_t rover = d[k + 2] % 64;
		size_t avant = t.nb;
		uint64_t debordes = t.debordes;
		totaux_ajouter(&t, clat, clon, rover);
		if (t.debordes == debordes) {
			copie[nb++] = (struct totaux_entree){.clat = clat, .clon = clon, .rover = rover == 0 ? 1 : rover};
		} else if (avant < t.max) {
			abort(); // jamais refusé tant qu'il reste de la place
		}
	}
	size_t nf = finales(copie, nb, fin);
	if (t.nb != nf || t.nb > t.max || t.cap >= 4 * t.max) {
		abort();
	}
	struct totaux_case *c;
	size_t nc;
	if (!totaux_calculer(&t, 8, &c, &nc)) {
		return;
	}
	if (t.nb != 0 || t.debordes != 0 || t.entrees != nullptr || t.periode != 8 || (nc == 0) != (c == nullptr)) {
		abort();
	}
	for (size_t k = 0; k < nc; k++) {
		if (c[k].nombre < TOTAUX_MIN || (c[k].precision != 1 && c[k].precision != 2) ||
		    c[k].nombre != compter(fin, nf, c[k].clat, c[k].clon, c[k].precision)) {
			abort();
		}
		if (c[k].precision == 2) {
			// Toutes les petites cases vues de la mère ont 5 rovers ; la mère n'est pas publiée.
			for (size_t j = 0; j < nf; j++) {
				if (mere(fin[j].clat) == mere(c[k].clat) && mere(fin[j].clon) == mere(c[k].clon) &&
				    compter(fin, nf, fin[j].clat, fin[j].clon, 2) < TOTAUX_MIN) {
					abort();
				}
			}
			for (size_t j = 0; j < nc; j++) {
				if (c[j].precision == 1 && c[j].clat == mere(c[k].clat) && c[j].clon == mere(c[k].clon)) {
					abort();
				}
			}
		}
	}
	// Toute mère d'au moins 5 identités est publiée (seule, ou par toutes ses petites cases).
	for (size_t j = 0; j < nf; j++) {
		int32_t ml = mere(fin[j].clat);
		int32_t mo = mere(fin[j].clon);
		uint32_t publie = 0;
		for (size_t k = 0; k < nc; k++) {
			if (c[k].precision == 1 ? (c[k].clat == ml && c[k].clon == mo)
						: (mere(c[k].clat) == ml && mere(c[k].clon) == mo)) {
				publie += c[k].nombre;
			}
		}
		uint32_t total = compter(fin, nf, ml, mo, 1);
		if (publie != (total >= TOTAUX_MIN ? total : 0)) {
			abort();
		}
	}
	free(c);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	if (donnees[0] % 2 == 0) {
		essai_gga((const char *)donnees + 1, taille - 1);
	} else {
		essai_periode(donnees + 1, taille - 1);
	}
	return 0;
}
