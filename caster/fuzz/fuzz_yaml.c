// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : lecteur YAML. Tout octet doit donner un arbre ou une erreur, sans plantage,
// fuite ni lecture hors bornes ; on parcourt l'arbre rendu pour en vérifier la forme.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "config/yaml.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

static void parcourir(const struct yaml_noeud *n, size_t profondeur)
{
	if (profondeur > YAML_PROFONDEUR_MAX) { // règle uniforme : aucun nœud au-delà
		abort();
	}
	switch (n->genre) {
	case YAML_NUL:
		break;
	case YAML_SCALAIRE:
		// Le texte est terminé par un octet nul et n'en contient pas d'autre.
		if (n->texte == nullptr || strlen(n->texte) != n->longueur) {
			abort();
		}
		break;
	case YAML_CORRESPONDANCE:
		for (size_t k = 0; k < n->nb_paires; k++) {
			if (yaml_chercher(n, n->paires[k].cle) != &n->paires[k]) {
				abort(); // clé en double
			}
			parcourir(n->paires[k].valeur, profondeur + 1);
		}
		break;
	case YAML_SEQUENCE:
		for (size_t k = 0; k < n->nb_elements; k++) {
			parcourir(n->elements[k], profondeur + 1);
		}
		break;
	}
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	struct erreur err;
	struct yaml_noeud *n = yaml_lire((const char *)donnees, taille, &err);
	if (n == nullptr) {
		if (!erreur_presente(&err)) {
			abort();
		}
		return 0;
	}
	parcourir(n, 1);
	yaml_liberer(n);
	return 0;
}
