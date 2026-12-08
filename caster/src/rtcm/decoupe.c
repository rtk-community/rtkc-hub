// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "rtcm/decoupe.h"

#include <string.h>

void rtcm_decoupe_init(struct rtcm_decoupe *d)
{
	d->nb = 0;
}

[[nodiscard]] uint32_t rtcm_crc24q(const unsigned char *octets, size_t n)
{
	uint32_t crc = 0;
	for (size_t k = 0; k < n; k++) {
		crc ^= (uint32_t)octets[k] << 16;
		for (int b = 0; b < 8; b++) {
			crc <<= 1;
			if (crc & 0x1000000U) {
				crc ^= 0x1864CFBU;
			}
		}
	}
	return crc & 0xFFFFFFU;
}

// Copie dans le tampon jusqu'à `voulu` octets ; rend le nombre pris.
[[nodiscard]] static size_t completer(struct rtcm_decoupe *d, size_t voulu, const unsigned char *entree, size_t n)
{
	size_t manque = voulu - d->nb;
	size_t pris = manque < n ? manque : n;
	memcpy(d->tampon + d->nb, entree, pris);
	d->nb += pris;
	return pris;
}

[[nodiscard]] bool rtcm_decoupe_avancer(struct rtcm_decoupe *d, const unsigned char *entree, size_t n,
					size_t *consomme, struct rtcm_paquet *p)
{
	*consomme = 0;
	if (n == 0) {
		return false;
	}
	if (d->nb == 0 && entree[0] != RTCM_PREAMBULE) {
		const unsigned char *suivant = memchr(entree, RTCM_PREAMBULE, n);
		size_t l = suivant != nullptr ? (size_t)(suivant - entree) : n;
		*p = (struct rtcm_paquet){.octets = entree, .longueur = l, .genre = RTCM_HORS_TRAME};
		*consomme = l;
		return true;
	}
	size_t k = 0;
	if (d->nb < 3) {
		k += completer(d, 3, entree, n);
		if (d->nb < 3) {
			*consomme = k;
			return false;
		}
	}
	size_t total = ((((size_t)d->tampon[1] & 0x03U) << 8) | d->tampon[2]) + 6;
	k += completer(d, total, entree + k, n - k);
	*consomme = k;
	if (d->nb < total) {
		return false;
	}
	uint32_t crc = rtcm_crc24q(d->tampon, total - 3);
	uint32_t lu = ((uint32_t)d->tampon[total - 3] << 16) | ((uint32_t)d->tampon[total - 2] << 8) |
		      d->tampon[total - 1];
	unsigned int type = total >= 8 ? ((unsigned int)d->tampon[3] << 4) | ((unsigned int)d->tampon[4] >> 4) : 0;
	*p = (struct rtcm_paquet){.octets = d->tampon,
				  .longueur = total,
				  .genre = crc == lu ? RTCM_TRAME : RTCM_TRAME_CRC_FAUX,
				  .type = type};
	d->nb = 0;
	return true;
}
