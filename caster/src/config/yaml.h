// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecteur du sous-ensemble YAML de docs/contrats/yaml.md. Rend un arbre de nœuds ; tout ce qui
// sort du sous-ensemble est refusé avec la ligne en cause.

#ifndef CASTER_CONFIG_YAML_H
#define CASTER_CONFIG_YAML_H

#include <stddef.h>

#include "commun/erreur.h"

enum {
	YAML_TAILLE_MAX = 1024 * 1024, // octets d'entrée
	YAML_LIGNE_MAX = 4096,         // octets par ligne, fin de ligne non comprise
	YAML_PROFONDEUR_MAX = 16,      // niveaux d'imbrication
	YAML_ELEMENTS_MAX = 4096,      // entrées d'une correspondance ou d'une séquence
	YAML_NOEUDS_MAX = 65536,       // nœuds en tout
};

enum yaml_genre {
	YAML_NUL,           // valeur absente (`clé:` sans rien)
	YAML_SCALAIRE,      // texte
	YAML_CORRESPONDANCE, // clé: valeur
	YAML_SEQUENCE,      // - élément
};

struct yaml_noeud;

struct yaml_paire {
	char *cle;
	struct yaml_noeud *valeur;
	unsigned long ligne;
};

struct yaml_noeud {
	enum yaml_genre genre;
	unsigned long ligne;
	// YAML_SCALAIRE : texte terminé par un octet nul, sans octet nul ni caractère de contrôle
	// (sauf tabulation) à l'intérieur.
	char *texte;
	size_t longueur;
	bool entre_guillemets;
	// YAML_CORRESPONDANCE
	struct yaml_paire *paires;
	size_t nb_paires;
	// YAML_SEQUENCE
	struct yaml_noeud **elements;
	size_t nb_elements;
};

// Lit `taille` octets. Rend la racine (YAML_NUL pour un document sans contenu) ou nullptr avec
// `err` rempli. Le texte d'entrée n'est ni modifié ni conservé.
[[nodiscard]] struct yaml_noeud *yaml_lire(const char *texte, size_t taille, struct erreur *err);

// Libère l'arbre et efface les textes qu'il contient. Accepte nullptr.
void yaml_liberer(struct yaml_noeud *n);

// Valeur de `cle` dans une correspondance, ou nullptr.
[[nodiscard]] const struct yaml_paire *yaml_chercher(const struct yaml_noeud *correspondance,
						     const char *cle);

#endif
