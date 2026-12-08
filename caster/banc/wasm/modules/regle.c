/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Module type « règle d'accès » (docs/extensions/modules-externes.md § 4) : entrée = compte,
 * point de montage, adresse IP (chaînes posées bout à bout dans le tampon, longueurs en
 * arguments) ; sortie = 1 (rien à redire) ou 0 (refus ajouté). Règles d'exemple :
 *   - adresse dans 203.0.113.0/24 (plage de documentation, ici « bannie ») : refus ;
 *   - point de montage commençant par « PRIVE » : seulement les comptes alice et bob ;
 *   - compte de la liste noire (« revendeur ») : refus partout.
 */
#include "module.h"

[[nodiscard]] EXPORTE("regle_tampon") uintptr_t regle_tampon(void);
[[nodiscard]] EXPORTE("acces") int32_t acces(int32_t lc, int32_t lm, int32_t li);

static uint8_t tampon[TAMPON_MODULE];

[[nodiscard]] uintptr_t regle_tampon(void)
{
	return (uintptr_t)tampon;
}

[[nodiscard]] static int commence(const uint8_t *s, int32_t n, const char *prefixe)
{
	int32_t i = 0;
	for (; prefixe[i] != '\0'; i++)
		if (i >= n || s[i] != (uint8_t)prefixe[i])
			return 0;
	return 1;
}

[[nodiscard]] static int egal(const uint8_t *s, int32_t n, const char *mot)
{
	return commence(s, n, mot) && mot[n] == '\0';
}

[[nodiscard]] int32_t acces(int32_t lc, int32_t lm, int32_t li)
{
	if (lc < 0 || lm < 0 || li < 0 || lc > TAMPON_MODULE || lm > TAMPON_MODULE - lc ||
	    li > TAMPON_MODULE - lc - lm)
		return 0;
	const uint8_t *compte = tampon;
	const uint8_t *montage = tampon + lc;
	const uint8_t *ip = montage + lm;
	if (commence(ip, li, "203.0.113."))
		return 0;
	if (egal(compte, lc, "revendeur"))
		return 0;
	if (commence(montage, lm, "PRIVE") && !egal(compte, lc, "alice") && !egal(compte, lc, "bob"))
		return 0;
	return 1;
}
