/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Adresse d'une IA saisie par un administrateur : une adresse admise se relit à l'identique, et une
 * adresse IP admise passe le contrôle fait à la connexion. */
#include <stdlib.h>
#include <string.h>

#include "ai_adresse.h"

int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n);
int LLVMFuzzerTestOneInput(const uint8_t *d, size_t n)
{
	if (n < 1)
		return 0;
	bool reseau = d[0] & 1;
	mh_ai_adresse a, b;
	if (mh_ai_adresse_analyser((const char *)d + 1, n - 1, reseau, false, &a))
		return 0;
	if (mh_ai_adresse_analyser(a.base, strlen(a.base), reseau, false, &b) || strcmp(a.base, b.base) != 0 ||
	    strcmp(a.origine, b.origine) != 0 || (a.http && !reseau) || !a.hote[0] || !a.port)
		abort();
	unsigned char ip[16];
	size_t il;
	mh_ai_filtre f = {.reseau = reseau};
	if (mh_ip_parse(a.hote, strlen(a.hote), ip, &il) && !mh_ai_ip_permise(ip, il, &f))
		abort();
	return 0;
}
