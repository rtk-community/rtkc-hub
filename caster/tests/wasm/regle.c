/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Règle d'accès d'essai. Le caster écrit dans le tampon le compte (lc octets), le point de
 * montage (lm), l'adresse IP du client (li). Selon le point de montage demandé :
 *   REFUS      refus (0)          BOUCLE    boucle sans fin (plafond d'instructions)
 *   PIEGE      lecture hors de la mémoire (piège)
 *   GRANDIR    demande 1 000 pages, puis écrit au bout de la mémoire annoncée (piège si le
 *              plafond de mémoire a tenu : la page n'existe pas)
 *   SORTIE     rend 7 (valeur refusée)
 * Et selon le compte : « refuse » est refusé. Sinon : rien à redire (1), si l'adresse est bien
 * celle de la boucle locale (127.0.0.1) ; une autre adresse est refusée.
 */
#include "module.h"

static uint8_t tampon[TAMPON];
static volatile int32_t compteur;

EXPORTE("regle_tampon") int32_t regle_tampon(void);
EXPORTE("acces") int32_t acces(int32_t lc, int32_t lm, int32_t li);

int32_t regle_tampon(void)
{
	return (int32_t)(uint32_t)tampon;
}

int32_t acces(int32_t lc, int32_t lm, int32_t li)
{
	const uint8_t *compte = tampon;
	const uint8_t *montage = tampon + lc;
	const uint8_t *ip = tampon + lc + lm;
	if (meme(montage, lm, "REFUS")) {
		return 0;
	}
	if (meme(montage, lm, "BOUCLE")) {
		for (;;) {
			compteur = compteur + 1;
		}
	}
	if (meme(montage, lm, "PIEGE")) {
		return *(volatile int32_t *)0x7FFFFFF0;
	}
	if (meme(montage, lm, "GRANDIR")) {
		for (int32_t k = 0; k < 1000; k++) {
			if (__builtin_wasm_memory_grow(0, 1) == (unsigned long)-1) {
				break;
			}
		}
		*(volatile uint8_t *)(__builtin_wasm_memory_size(0) * 65536u) = 1; /* un octet au-delà */
		return 1;
	}
	if (meme(montage, lm, "SORTIE")) {
		return 7;
	}
	if (meme(compte, lc, "refuse")) {
		return 0;
	}
	return meme(ip, li, "127.0.0.1") ? 1 : 0;
}
