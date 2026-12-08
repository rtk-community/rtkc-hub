/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Règle d'accès qui demande une fonction de l'hôte (« env.ouvrir ») : le caster n'en donne aucune
 * et doit refuser le module au chargement, sans jamais l'exécuter (même essai que le module
 * « evasion » du banc, banc/wasm/modules/evasion.c).
 */
#include "module.h"

static uint8_t tampon[TAMPON];

extern int32_t ouvrir(const char *chemin);
EXPORTE("regle_tampon") int32_t regle_tampon(void);
EXPORTE("acces") int32_t acces(int32_t lc, int32_t lm, int32_t li);

int32_t regle_tampon(void)
{
	return (int32_t)(uint32_t)tampon;
}

int32_t acces(int32_t lc, int32_t lm, int32_t li)
{
	(void)lc;
	(void)lm;
	(void)li;
	return ouvrir("/etc/shadow") >= 0;
}
