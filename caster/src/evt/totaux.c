// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Totaux de rovers par case et par période : voir totaux.h.

#define _POSIX_C_SOURCE 200809L

#include "evt/totaux.h"

#include "commun/gga.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

// Division entière arrondie vers le bas (indices négatifs : sud et ouest).
[[nodiscard]] static int64_t bas(int64_t a, int64_t b)
{
	int64_t q = a / b;
	return (a % b != 0 && a < 0) ? q - 1 : q;
}

[[nodiscard]] bool totaux_gga(const char *ligne, size_t n, int32_t *clat, int32_t *clon)
{
	// Qualité 1 à 5 (GPS, DGPS, PPS, RTK fixe, RTK flottant) ; 0 (sans position), 6 (estimée),
	// 7 (saisie à la main) et 8 (simulateur) ne disent pas où est le rover.
	struct gga g;
	if (n > TOTAUX_GGA_MAX || !gga_lire(ligne, n, &g) || g.qualite < 1 || g.qualite > 5) {
		return false;
	}
	// 0,01° = 0,6 minute = 60 000 000 cent-millionièmes de minute.
	*clat = (int32_t)bas(g.lat, 60000000);
	*clon = (int32_t)bas(g.lon, 60000000);
	return true;
}

[[nodiscard]] uint64_t totaux_identite(const char *compte, const struct adresse *a)
{
	uint64_t r;
	if (compte != nullptr) {
		// FNV-1a du nom ; espace à part (bits de tête 11) : une collision ne fait que réunir.
		r = UINT64_C(14695981039346656037);
		for (const char *p = compte; *p != '\0'; p++) {
			r = (r ^ (unsigned char)*p) * UINT64_C(1099511628211);
		}
		return r | UINT64_C(3) << 62;
	}
	static const unsigned char vue_v4[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff};
	const unsigned char *o = a->octets;
	if (a->famille == AF_INET6 && memcmp(o, vue_v4, sizeof vue_v4) != 0) {
		// IPv6 par /48 (bits de tête 01) : un abonné reçoit souvent un /56 ou un /48 entier.
		r = 0;
		for (size_t k = 0; k < 6; k++) {
			r = r << 8 | o[k];
		}
		return r | UINT64_C(1) << 62;
	}
	if (a->famille == AF_INET6) {
		o += 12;
	}
	// IPv4 (bits de tête 10).
	return UINT64_C(1) << 63 | (uint64_t)o[0] << 24 | (uint64_t)o[1] << 16 | (uint64_t)o[2] << 8 | o[3];
}

void totaux_init(struct totaux *t, size_t max, int64_t periode)
{
	*t = (struct totaux){.max = max, .periode = periode};
}

void totaux_liberer(struct totaux *t)
{
	free(t->entrees);
	*t = (struct totaux){.max = t->max, .periode = t->periode};
}

[[nodiscard]] static size_t place(uint64_t rover, size_t cap)
{
	uint64_t x = rover; // mélange de splitmix64
	x = (x ^ (x >> 30)) * UINT64_C(0xbf58476d1ce4e5b9);
	x = (x ^ (x >> 27)) * UINT64_C(0x94d049bb133111eb);
	x ^= x >> 31;
	return (size_t)(x & (cap - 1));
}

// Place de `rover`, ou la place libre où il irait.
[[nodiscard]] static struct totaux_entree *chercher(struct totaux_entree *e, size_t cap, uint64_t rover)
{
	size_t k = place(rover, cap);
	while (e[k].rover != 0 && e[k].rover != rover) {
		k = (k + 1) & (cap - 1);
	}
	return &e[k];
}

// Double la table tant qu'elle a moins de 2 × max places (moitié pleine au plus : la plus
// petite puissance de 2 au moins égale à 2 × max). Faux si impossible.
[[nodiscard]] static bool agrandir(struct totaux *t)
{
	if (t->cap >= 2 * t->max) {
		return false;
	}
	size_t cap = t->cap == 0 ? 16 : t->cap * 2;
	struct totaux_entree *e = calloc(cap, sizeof *e);
	if (e == nullptr) {
		return false;
	}
	for (size_t k = 0; k < t->cap; k++) {
		if (t->entrees[k].rover != 0) {
			*chercher(e, cap, t->entrees[k].rover) = t->entrees[k];
		}
	}
	free(t->entrees);
	t->entrees = e;
	t->cap = cap;
	return true;
}

void totaux_ajouter(struct totaux *t, int32_t clat, int32_t clon, uint64_t rover)
{
	if (rover == 0) {
		rover = 1; // 0 marque une place libre ; réunir deux identités ne fait que baisser le total
	}
	struct totaux_entree *e = t->cap > 0 ? chercher(t->entrees, t->cap, rover) : nullptr;
	if (e == nullptr || e->rover == 0) {
		// Identité nouvelle : place pour elle ?
		if (t->nb >= t->max || ((t->nb + 1) * 2 > t->cap && !agrandir(t))) {
			t->debordes++;
			return;
		}
		e = chercher(t->entrees, t->cap, rover);
		t->nb++;
	}
	*e = (struct totaux_entree){.rover = rover, .clat = clat, .clon = clon};
}

[[nodiscard]] bool totaux_periode_finie(const struct totaux *t, int64_t vue)
{
	return vue > t->periode;
}

// Indice de la case mère (0,1°) : division arrondie vers le bas.
[[nodiscard]] static int32_t mere(int32_t i)
{
	return (int32_t)bas(i, 10);
}

[[nodiscard]] static int comparer(const void *a, const void *b)
{
	const struct totaux_entree *x = a;
	const struct totaux_entree *y = b;
	int32_t mx = mere(x->clat);
	int32_t my = mere(y->clat);
	if (mx != my) {
		return mx < my ? -1 : 1;
	}
	mx = mere(x->clon);
	my = mere(y->clon);
	if (mx != my) {
		return mx < my ? -1 : 1;
	}
	if (x->clat != y->clat) {
		return x->clat < y->clat ? -1 : 1;
	}
	if (x->clon != y->clon) {
		return x->clon < y->clon ? -1 : 1;
	}
	return 0;
}

[[nodiscard]] bool totaux_calculer(struct totaux *t, int64_t suivante, struct totaux_case **sortie, size_t *nb)
{
	*sortie = nullptr;
	*nb = 0;
	// Identités présentes, ramenées au début de la table, puis triées par mère et petite case.
	size_t n = 0;
	for (size_t k = 0; k < t->cap; k++) {
		if (t->entrees[k].rover != 0) {
			t->entrees[n++] = t->entrees[k];
		}
	}
	if (n > 0) { // qsort sur un pointeur nul : comportement non défini, même pour 0 élément
		qsort(t->entrees, n, sizeof *t->entrees, comparer);
	}
	// Au pire une case publiée par identité.
	struct totaux_case *cases = n > 0 ? calloc(n, sizeof *cases) : nullptr;
	bool ok = n == 0 || cases != nullptr;
	size_t publiees = 0;
	for (size_t i = 0; ok && i < n;) {
		// Une mère : entrées [i, j).
		size_t j = i;
		while (j < n && mere(t->entrees[j].clat) == mere(t->entrees[i].clat) &&
		       mere(t->entrees[j].clon) == mere(t->entrees[i].clon)) {
			j++;
		}
		// Petites cases de cette mère : toutes à TOTAUX_MIN au moins ? (Une identité est dans
		// une seule case : le nombre d'une case est son nombre d'entrées.)
		bool toutes = true;
		size_t debut_mere = publiees;
		for (size_t a = i; a < j;) {
			size_t b = a;
			while (b < j && t->entrees[b].clat == t->entrees[a].clat && t->entrees[b].clon == t->entrees[a].clon) {
				b++;
			}
			if (b - a < TOTAUX_MIN) {
				toutes = false;
			}
			cases[publiees++] = (struct totaux_case){
				.clat = t->entrees[a].clat, .clon = t->entrees[a].clon, .precision = 2, .nombre = (uint32_t)(b - a)};
			a = b;
		}
		if (!toutes) {
			publiees = debut_mere; // aucune petite case de cette mère
			if (j - i >= TOTAUX_MIN) {
				cases[publiees++] = (struct totaux_case){.clat = mere(t->entrees[i].clat),
									 .clon = mere(t->entrees[i].clon),
									 .precision = 1,
									 .nombre = (uint32_t)(j - i)};
			}
		}
		i = j;
	}
	totaux_liberer(t);
	t->periode = suivante;
	if (!ok || publiees == 0) {
		free(cases);
		return ok;
	}
	// Rendre la mémoire en trop (au plus une case pour TOTAUX_MIN identités).
	struct totaux_case *c = realloc(cases, publiees * sizeof *c);
	*sortie = c != nullptr ? c : cases;
	*nb = publiees;
	return true;
}

void totaux_texte(int32_t indice, uint8_t precision, char *sortie, size_t n)
{
	int64_t v = indice;
	int64_t div = precision == 1 ? 10 : 100;
	bool negatif = v < 0;
	int64_t a = negatif ? -v : v;
	int r = precision == 1
			? snprintf(sortie, n, "%s%lld.%01lld", negatif ? "-" : "", (long long)(a / div), (long long)(a % div))
			: snprintf(sortie, n, "%s%lld.%02lld", negatif ? "-" : "", (long long)(a / div), (long long)(a % div));
	if (n > 0 && (r < 0 || (size_t)r >= n)) {
		sortie[0] = '\0'; // jamais un coin coupé (« -33. ») ; n'arrive pas : 10 octets au plus
	}
}
