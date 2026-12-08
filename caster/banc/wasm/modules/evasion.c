/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Module qui demande une fonction de l'hôte que le caster ne donne pas (« env.ouvrir ») : le
 * moteur doit refuser de le charger, ou au plus tard de l'instancier, et jamais l'exécuter.
 */
#include "module.h"

[[nodiscard]] extern int32_t ouvrir(const char *chemin);
[[nodiscard]] EXPORTE("evasion") int32_t evasion(void);

[[nodiscard]] int32_t evasion(void)
{
	return ouvrir("/etc/shadow");
}
