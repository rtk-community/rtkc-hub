/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Filtre RTCM d'essai. Le caster écrit une trame RTCM 3 entière (n octets, CRC juste) dans le
 * tampon. Selon le type du message :
 *   1005   numéro de station 4 095 : retirée (0) ; autre : réécrite, numéro de station mis
 *          à 4 001, CRC-24Q refait (trame changée)
 *   1230   retirée (0)
 *   1006   rendue avec un CRC faux (sortie refusée par le caster)
 *   1007   boucle sans fin (plafond d'instructions)
 *   1008   piège (instruction « unreachable »)
 *   1033   rend une longueur hors des bornes (sortie refusée)
 *   autre  rendue telle quelle
 */
#include "module.h"

static uint8_t tampon[TAMPON];
static volatile int32_t compteur;

EXPORTE("filtre_tampon") int32_t filtre_tampon(void);
EXPORTE("filtre") int32_t filtre(int32_t n);

int32_t filtre_tampon(void)
{
	return (int32_t)(uint32_t)tampon;
}

/* CRC-24Q (polynôme 0x1864CFB), bit à bit. */
static uint32_t crc24q(const uint8_t *o, int32_t n)
{
	uint32_t crc = 0;
	for (int32_t k = 0; k < n; k++) {
		crc ^= (uint32_t)o[k] << 16;
		for (int b = 0; b < 8; b++) {
			crc <<= 1;
			if (crc & 0x1000000u) {
				crc ^= 0x1864CFBu;
			}
		}
	}
	return crc & 0xFFFFFFu;
}

int32_t filtre(int32_t n)
{
	if (n < 8) {
		return n;
	}
	int32_t type = (int32_t)(((uint32_t)tampon[3] << 4) | ((uint32_t)tampon[4] >> 4));
	switch (type) {
	case 1005: {
		if ((((uint32_t)tampon[4] & 0x0Fu) << 8 | tampon[5]) == 4095u) {
			return 0;
		}
		uint32_t station = 4001;
		tampon[4] = (uint8_t)((tampon[4] & 0xF0u) | ((station >> 8) & 0x0Fu));
		tampon[5] = (uint8_t)(station & 0xFFu);
		uint32_t crc = crc24q(tampon, n - 3);
		tampon[n - 3] = (uint8_t)(crc >> 16);
		tampon[n - 2] = (uint8_t)(crc >> 8);
		tampon[n - 1] = (uint8_t)crc;
		return n;
	}
	case 1230:
		return 0;
	case 1006:
		tampon[n - 1] ^= 0x55u;
		return n;
	case 1007:
		for (;;) {
			compteur = compteur + 1;
		}
	case 1008:
		__builtin_trap();
	case 1033:
		return 5000;
	default:
		return n;
	}
}
