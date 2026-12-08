// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture de sourcetable-filter.json (jansson), puis recherche des règles.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "table/filtre.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);
int LLVMFuzzerInitialize(int *argc, char ***argv);

// Une seule fois, avant toute analyse : allocateur global de jansson (table/filtre.h).
int LLVMFuzzerInitialize(int *argc, char ***argv) // nodiscard: non, appelée par libFuzzer
{
	(void)argc;
	(void)argv;
	filtre_initialiser();
	return 0;
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct filtre f;
	struct erreur err;
	if (!filtre_lire_texte((const char *)donnees, taille, &f, &err)) {
		if (!erreur_presente(&err) || f.regles != nullptr) {
			abort();
		}
		return 0;
	}
	for (size_t k = 0; k < f.nb; k++) {
		const struct filtre_regle *r = filtre_regle(&f, f.regles[k].mountpoint);
		if (r == nullptr || strcmp(r->mountpoint, f.regles[k].mountpoint) != 0) {
			abort();
		}
		if (r->mot_de_passe != nullptr && strlen(r->mot_de_passe) > r->longueur_mdp) {
			abort();
		}
	}
	(void)filtre_regle(&f, "");
	filtre_liberer(&f);
	return 0;
}
