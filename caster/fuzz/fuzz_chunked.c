// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : décodage « chunked », d'un bloc puis découpé selon le premier octet ; les deux
// lectures doivent rendre les mêmes données.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "http/chunked.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

// Décode ; rend la longueur des données produites (copiées dans `sortie`, au plus `max`).
[[nodiscard]] static size_t decoder(const uint8_t *e, size_t n, size_t pas, uint8_t *sortie, size_t max, int *fin)
{
	struct chunked c;
	chunked_init(&c);
	size_t total = 0;
	*fin = 0;
	for (size_t debut = 0; debut < n && *fin == 0; debut += pas) {
		const uint8_t *p = e + debut;
		size_t reste = n - debut < pas ? n - debut : pas;
		for (;;) {
			size_t pris;
			struct chunked_sortie s;
			enum chunked_evenement ev = chunked_avancer(&c, p, reste, &pris, &s);
			if (pris > reste) {
				abort();
			}
			p += pris;
			reste -= pris;
			if (ev == CHUNKED_DONNEES) {
				if (s.nb_donnees > pris) {
					abort();
				}
				size_t l = s.nb_donnees < max - total ? s.nb_donnees : max - total;
				memcpy(sortie + total, s.donnees, l);
				total += l;
			} else if (ev == CHUNKED_TERMINE) {
				*fin = 1;
				break;
			} else if (ev == CHUNKED_TAILLE_INVALIDE) {
				if (s.ligne == nullptr || strlen(s.ligne) > CHUNKED_LIGNE_MAX) {
					abort();
				}
				*fin = 2;
				break;
			} else if (ev == CHUNKED_BESOIN) {
				if (reste != 0) {
					abort();
				}
				break;
			}
		}
	}
	return total;
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille < 1) {
		return 0;
	}
	size_t pas = (size_t)donnees[0] % 17 + 1;
	const uint8_t *e = donnees + 1;
	size_t n = taille - 1;
	uint8_t *a = malloc(n + 1);
	uint8_t *b = malloc(n + 1);
	if (a != nullptr && b != nullptr) {
		int fa;
		int fb;
		size_t la = decoder(e, n, n == 0 ? 1 : n, a, n + 1, &fa);
		size_t lb = decoder(e, n, pas, b, n + 1, &fb);
		if (la != lb || fa != fb || memcmp(a, b, la) != 0 || la > n) {
			abort();
		}
	}
	free(a);
	free(b);
	return 0;
}
