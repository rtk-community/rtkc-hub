// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture de blocklist, puis quotas d'adresses tirées de l'entrée.

#define _POSIX_C_SOURCE 200809L

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#include "acces/blocklist.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct blocklist b;
	struct erreur err;
	if (!blocklist_lire_texte((const char *)donnees, taille, &b, &err)) {
		if (!erreur_presente(&err) || b.regles != nullptr) {
			abort();
		}
		return 0;
	}
	unsigned char a[16] = {};
	memcpy(a, donnees, taille < 16 ? taille : 16);
	int32_t q4 = blocklist_quota(&b, AF_INET, a);
	int32_t q6 = blocklist_quota(&b, AF_INET6, a);
	if (q4 < BLOCKLIST_SANS_LIMITE || q6 < BLOCKLIST_SANS_LIMITE) {
		abort();
	}
	for (size_t k = 0; k < b.nb; k++) {
		const struct regle_blocage *r = &b.regles[k];
		// L'adresse d'une règle relève d'une règle au moins aussi précise.
		if (r->longueur > (r->famille == AF_INET ? 32U : 128U) || r->quota < BLOCKLIST_SANS_LIMITE) {
			abort();
		}
		(void)blocklist_quota(&b, r->famille, r->adresse);
	}
	blocklist_liberer(&b);
	return 0;
}
