// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture de source.auth / host.auth, vérification de mots de passe (empreintes
// SHA-crypt comprises, limitées aux tours par défaut pour garder un débit utile), lecture directe
// d'une empreinte.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acces/auth.h"
#include "acces/shacrypt.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	const char *texte = (const char *)donnees;
	struct shacrypt e;
	if (shacrypt_lire(texte, taille, &e, nullptr)) {
		bool sha = e.algo == SHACRYPT_SHA256 || e.algo == SHACRYPT_SHA512;
		if (strlen(e.texte) > SHACRYPT_EMPREINTE_MAX || e.texte[0] != '$') {
			abort();
		}
		if (sha && e.tours <= SHACRYPT_TOURS_DEFAUT) {
			char calcul[SHACRYPT_EMPREINTE_MAX + 1];
			if (!shacrypt_calculer(&e, texte, taille > 64 ? 64 : taille, calcul, sizeof calcul) ||
			    strlen(calcul) != strlen(e.texte) || strncmp(calcul, e.texte, 3) != 0) {
				abort();
			}
		} else if (e.algo == SHACRYPT_BCRYPT && e.tours == 4) {
			// libxcrypt (bcrypt au coût minimal, 1 ms) : le texte de l'empreinte n'est pas son
			// mot de passe.
			if (shacrypt_verifier(&e, e.texte, strlen(e.texte))) {
				abort();
			}
		}
	}

	struct table_auth t;
	struct erreur err;
	if (!auth_lire_texte(texte, taille, &t, &err)) {
		if (!erreur_presente(&err) || t.entrees != nullptr) {
			abort();
		}
		return 0;
	}
	for (size_t k = 0; k < t.nb; k++) {
		const struct auth_entree *a = &t.entrees[k];
		if (a->cle[0] == '\0' || strchr(a->cle, ':') != nullptr || strchr(a->utilisateur, ':') != nullptr) {
			abort();
		}
		if (a->forme == AUTH_EMPREINTE &&
		    ((a->empreinte.algo != SHACRYPT_SHA256 && a->empreinte.algo != SHACRYPT_SHA512) ||
		     a->empreinte.tours > SHACRYPT_TOURS_DEFAUT)) {
			continue; // calculs coûteux (libxcrypt, beaucoup de tours) : lecture seule
		}
		// Le mot de passe d'une entrée en clair est accepté ; celui d'une empreinte, non (sauf
		// collision, impossible ici).
		bool bon = auth_mot_de_passe_correct(a, a->mot_de_passe, a->longueur_mdp);
		if (bon != (a->forme == AUTH_CLAIR)) {
			abort();
		}
		if (auth_chercher(&t, a->cle) == nullptr) {
			abort();
		}
		(void)auth_source_autorisee(&t, a->cle, a->utilisateur, "x", 1);
	}
	auth_liberer(&t);
	return 0;
}
