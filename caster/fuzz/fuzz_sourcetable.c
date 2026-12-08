// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture de sourcetable.dat, puis invariants (tri, recherche).

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "table/sourcetable.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct sourcetable st;
	struct erreur err;
	if (!sourcetable_lire_texte((const char *)donnees, taille, &st, &err)) {
		if (!erreur_presente(&err) || st.str != nullptr || st.entete != nullptr) {
			abort();
		}
		return 0;
	}
	for (size_t k = 0; k < st.nb_str; k++) {
		const struct str_entree *e = &st.str[k];
		if (k > 0 && strcmp(st.str[k - 1].mountpoint, e->mountpoint) >= 0) {
			abort();
		}
		if (sourcetable_chercher(&st, e->mountpoint) != e || strlen(e->ligne) != e->longueur ||
		    e->mountpoint[0] == '\0' || e->virtuel != (e->nmea != 0)) {
			abort();
		}
	}
	if (st.avertissements.nb > AVERTISSEMENTS_MAX) {
		abort();
	}
	sourcetable_liberer(&st);
	return 0;
}
