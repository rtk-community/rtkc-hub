/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Module type « filtre de flux » (docs/extensions/modules-externes.md § 4) : une trame RTCM 3
 * entière dans le tampon (en-tête D3, longueur, contenu, CRC-24Q), longueur en argument ;
 * rend la nouvelle longueur (trame réécrite en place), 0 pour « rien à envoyer », ou -1 pour
 * « trame refusée » (l'hôte garde alors l'originale). Exemple de filtre :
 *   - CRC-24Q vérifié sur toute la trame (coût proportionnel à la longueur) ;
 *   - 1005 et 1006 : numéro de station remplacé par 4000, CRC recalculé ;
 *   - 1230 (biais GLONASS) : retiré du flux.
 */
#include "module.h"

[[nodiscard]] EXPORTE("filtre_tampon") uintptr_t filtre_tampon(void);
[[nodiscard]] EXPORTE("filtre") int32_t filtre(int32_t n);

static uint8_t tampon[TAMPON_MODULE];
static uint32_t table[256];
static int table_prete;

[[nodiscard]] uintptr_t filtre_tampon(void)
{
	return (uintptr_t)tampon;
}

static void preparer(void)
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i << 16;
		for (int b = 0; b < 8; b++)
			c = (c & 0x800000u) ? ((c << 1) ^ 0x1864CFBu) : (c << 1);
		table[i] = c & 0xFFFFFFu;
	}
	table_prete = 1;
}

[[nodiscard]] static uint32_t crc24q(const uint8_t *p, int32_t n)
{
	uint32_t c = 0;
	for (int32_t i = 0; i < n; i++)
		c = ((c << 8) & 0xFFFFFFu) ^ table[((c >> 16) ^ p[i]) & 0xFFu];
	return c;
}

[[nodiscard]] int32_t filtre(int32_t n)
{
	if (!table_prete)
		preparer();
	if (n < 6 || n > TAMPON_MODULE || tampon[0] != 0xD3)
		return -1;
	int32_t longueur = ((tampon[1] & 0x03) << 8) | tampon[2];
	if (longueur + 6 != n || longueur < 2)
		return -1;
	uint32_t lu = ((uint32_t)tampon[n - 3] << 16) | ((uint32_t)tampon[n - 2] << 8) | tampon[n - 1];
	if (crc24q(tampon, n - 3) != lu)
		return -1;
	uint32_t type = ((uint32_t)tampon[3] << 4) | (tampon[4] >> 4);
	if (type == 1230)
		return 0;
	if (type == 1005 || type == 1006) {
		uint32_t station = 4000;
		tampon[4] = (uint8_t)((tampon[4] & 0xF0) | (station >> 8));
		tampon[5] = (uint8_t)(station & 0xFF);
		uint32_t c = crc24q(tampon, n - 3);
		tampon[n - 3] = (uint8_t)(c >> 16);
		tampon[n - 2] = (uint8_t)(c >> 8);
		tampon[n - 1] = (uint8_t)c;
	}
	return n;
}
