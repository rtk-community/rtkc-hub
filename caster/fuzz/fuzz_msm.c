// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : conversion MSM7 vers MSM4 et filtre RTCM. L'entrée est le message d'une
// trame (CRC recalculé ; le premier octet choisit le type quand il est pair : un MSM7 au hasard,
// pour que les masques soient explorés). Une conversion réussie rend une trame plus courte que
// l'entrée, au CRC juste, du type MSM4 correspondant, et la même à chaque appel.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rtcm/decoupe.h"
#include "rtcm/filtre.h"
#include "rtcm/msm.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille < 1) {
		return 0;
	}
	static const unsigned int types[] = {1077, 1087, 1097, 1107, 1117, 1127};
	unsigned char t[RTCM_TRAME_MAX], s[RTCM_TRAME_MAX], s2[RTCM_TRAME_MAX];
	size_t n = taille - 1 > RTCM_TRAME_MAX - 6 ? RTCM_TRAME_MAX - 6 : taille - 1;
	t[0] = RTCM_PREAMBULE;
	t[1] = (unsigned char)(n >> 8);
	t[2] = (unsigned char)(n & 0xFFU);
	memcpy(t + 3, donnees + 1, n);
	if ((donnees[0] & 1U) == 0 && n >= 2) {
		unsigned int ty = types[(donnees[0] >> 1) % 6];
		t[3] = (unsigned char)(ty >> 4);
		t[4] = (unsigned char)((t[4] & 0x0FU) | ((ty & 0xFU) << 4));
	}
	uint32_t crc = rtcm_crc24q(t, n + 3);
	t[n + 3] = (unsigned char)(crc >> 16);
	t[n + 4] = (unsigned char)((crc >> 8) & 0xFFU);
	t[n + 5] = (unsigned char)(crc & 0xFFU);
	size_t l = 0, l2 = 0;
	bool ok = rtcm_msm7_vers_msm4(t, n + 6, s, sizeof s, &l);
	if (ok != rtcm_msm7_vers_msm4(t, n + 6, s2, sizeof s2, &l2)) {
		abort();
	}
	if (ok) {
		unsigned int te = (unsigned int)t[3] << 4 | t[4] >> 4;
		unsigned int ts = (unsigned int)s[3] << 4 | s[4] >> 4;
		uint32_t c = rtcm_crc24q(s, l - 3);
		if (l < 6 || l > n + 6 || l != l2 || memcmp(s, s2, l) != 0 || s[0] != RTCM_PREAMBULE ||
		    ((size_t)(s[1] & 3U) << 8 | s[2]) + 6 != l || ts + 3 != te || !rtcm_msm7_convertible(te) ||
		    c != ((uint32_t)s[l - 3] << 16 | (uint32_t)s[l - 2] << 8 | s[l - 1])) {
			abort();
		}
	}
	// Filtre : la décision ne lit que le type et le genre du paquet.
	struct rtcm_filtre *f = rtcm_filtre_creer("NEAR4");
	if (f != nullptr) {
		rtcm_filtre_regle(f, donnees[0] * 16U, RTCM_PASSER);
		rtcm_filtre_regle(f, 1077, RTCM_EN_MSM4);
		struct rtcm_paquet p = {.octets = t, .longueur = n + 6, .genre = (enum rtcm_genre)(donnees[0] % 3),
					.type = n >= 2 ? ((unsigned int)t[3] << 4 | t[4] >> 4) : 0};
		enum rtcm_action a = rtcm_filtre_action(f, &p);
		if (a > RTCM_EN_MSM3 || (p.genre == RTCM_HORS_TRAME && a != RTCM_JETER)) {
			abort();
		}
		rtcm_filtre_lacher(f);
	}
	return 0;
}
