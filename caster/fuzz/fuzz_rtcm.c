// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : découpage RTCM. Les paquets rendus, mis bout à bout, redonnent exactement
// l'entrée (sauf une trame incomplète en fin), quel que soit le découpage des lectures.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rtcm/decoupe.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille < 1) {
		return 0;
	}
	size_t pas = (size_t)donnees[0] % 31 + 1;
	const uint8_t *e = donnees + 1;
	size_t n = taille - 1;
	uint8_t *sortie = malloc(n + 1);
	if (sortie == nullptr) {
		return 0;
	}
	struct rtcm_decoupe d;
	rtcm_decoupe_init(&d);
	size_t total = 0;
	for (size_t debut = 0; debut < n; debut += pas) {
		const uint8_t *p = e + debut;
		size_t reste = n - debut < pas ? n - debut : pas;
		while (reste > 0) {
			size_t pris;
			struct rtcm_paquet q;
			bool complet = rtcm_decoupe_avancer(&d, p, reste, &pris, &q);
			if (pris > reste || (!complet && pris != reste)) {
				abort();
			}
			p += pris;
			reste -= pris;
			if (complet) {
				if (q.longueur == 0 || q.longueur > RTCM_TRAME_MAX || total + q.longueur > n) {
					abort();
				}
				if (q.genre != RTCM_HORS_TRAME && q.octets[0] != RTCM_PREAMBULE) {
					abort();
				}
				if (q.genre == RTCM_HORS_TRAME && memchr(q.octets, RTCM_PREAMBULE, q.longueur) != nullptr) {
					abort();
				}
				memcpy(sortie + total, q.octets, q.longueur);
				total += q.longueur;
			}
		}
	}
	// Ce qui reste en attente est le début d'une trame incomplète.
	if (total + d.nb != n || memcmp(sortie, e, total) != 0 || d.nb >= RTCM_TRAME_MAX) {
		abort();
	}
	free(sortie);
	return 0;
}
