// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecture du fichier des comptes des rovers (extension, rover_auth_file) et
// vérifications : droits, recherche, verdict, points de montage publics (calculs d'empreinte limités aux tours par défaut
// pour garder un débit utile).

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "acces/comptes.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct table_comptes t;
	struct erreur err;
	if (!comptes_lire_texte((const char *)donnees, taille, &t, &err)) {
		if (!erreur_presente(&err) || t.comptes != nullptr || t.groupes != nullptr || t.nb != 0) {
			abort();
		}
		return 0;
	}
	if (t.factice_present != (t.nb > 0)) {
		abort();
	}
	for (size_t k = 0; k < t.nb; k++) {
		const struct compte *c = &t.comptes[k];
		if (k > 0 && strcmp(t.comptes[k - 1].nom, c->nom) >= 0) {
			abort(); // triés et sans doublon
		}
		if (comptes_chercher(&t, c->nom) != c || c->sessions_max < -1 || c->nom[0] == '\0') {
			abort();
		}
		for (size_t j = 0; j < c->nb_montages; j++) {
			if (!comptes_droit(&t, c, c->montages[j])) {
				abort();
			}
		}
		for (size_t j = 0; j < c->nb_groupes; j++) {
			const struct groupe_comptes *g = &t.groupes[c->groupes[j]];
			if (c->groupes[j] >= t.nb_groupes || (g->nb > 0 && !comptes_droit(&t, c, g->montages[0]))) {
				abort();
			}
		}
		bool rapide = (c->empreinte.algo == SHACRYPT_SHA256 || c->empreinte.algo == SHACRYPT_SHA512)
				      ? c->empreinte.tours <= SHACRYPT_TOURS_DEFAUT
				      : c->empreinte.algo == SHACRYPT_BCRYPT && c->empreinte.tours == 4;
		if (rapide && k < 4 && t.factice.algo != SHACRYPT_YESCRYPT) {
			const struct compte *trouve;
			// Le texte de l'empreinte n'est pas son mot de passe : refus attendu.
			if (comptes_verifier(&t, c->nom, c->empreinte.texte, strlen(c->empreinte.texte), "M", &trouve) !=
			    COMPTES_REFUSE || trouve != nullptr) {
				abort();
			}
		}
	}
	// Ligne « public » : une exception l'emporte toujours ; sans ligne, rien n'est public.
	if (!t.public_present && (comptes_public(&t, "M") || t.public_oui.tous || t.public_oui.nb_montages > 0)) {
		abort();
	}
	if (t.public_present) {
		const struct compte *oui = &t.public_oui;
		const struct compte *non = &t.public_non;
		for (size_t j = 0; j < oui->nb_montages; j++) {
			if (comptes_public(&t, oui->montages[j]) == comptes_droit(&t, non, oui->montages[j])) {
				abort();
			}
		}
		for (size_t j = 0; j < non->nb_montages; j++) {
			if (comptes_public(&t, non->montages[j])) {
				abort();
			}
		}
		if (non->tous && comptes_public(&t, "M")) {
			abort();
		}
	}
	(void)comptes_chercher(&t, "");
	comptes_liberer(&t);
	return 0;
}
