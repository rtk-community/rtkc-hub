// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture de `sourcetable-filter.json` (docs/contrats/sourcetable.md, § filtre) : pour chaque
// point de montage d'un caster amont (ou « * » pour tous les autres), garder ou retirer sa ligne
// STR, et les identifiants à présenter à l'amont pour ce point de montage.

#ifndef CASTER_TABLE_FILTRE_H
#define CASTER_TABLE_FILTRE_H

#include <stddef.h>

#include "commun/erreur.h"
#include "commun/fichier.h"

enum {
	FILTRE_TAILLE_MAX = 1024 * 1024,
	FILTRE_REGLES_MAX = 10000,
	FILTRE_TEXTE_MAX = 1024, // octets d'un nom, d'un utilisateur ou d'un mot de passe
};

enum filtre_action {
	FILTRE_GARDER,
	FILTRE_RETIRER,
};

struct filtre_regle {
	char *mountpoint;      // ou « * »
	enum filtre_action action;
	char *utilisateur;     // nullptr si absent
	char *mot_de_passe;    // secret ; nullptr si absent
	size_t longueur_mdp;
};

struct filtre {
	struct filtre_regle *regles; // dans l'ordre du fichier
	size_t nb;
	struct avertissements avertissements;
};

// Pose, pour tout le programme, l'allocateur de jansson qui efface chaque bloc rendu. À appeler
// une seule fois au démarrage, avant tout usage de jansson et avant tout fil (réglage global de
// la bibliothèque : le changer pendant qu'un bloc alloué par l'autre allocateur existe
// corromprait le tas). Sans cet appel, la lecture marche mais la mémoire n'est pas effacée.
void filtre_initialiser(void);

// Lit un filtre JSON en mémoire. Échec : `f` est vide, `err` donne la ligne et la colonne d'une
// faute de syntaxe ou la nature de la faute (jamais le contenu).
[[nodiscard]] bool filtre_lire_texte(const char *texte, size_t taille, struct filtre *f, struct erreur *err);

[[nodiscard]] bool filtre_lire_fichier(const char *chemin, struct filtre *f, struct erreur *err);

// Libère tout et efface les mots de passe.
void filtre_liberer(struct filtre *f);

// Règle d'un point de montage : la sienne, sinon « * », sinon nullptr (garder, identifiants de
// host.auth). Comportement observé de l'actuel.
[[nodiscard]] const struct filtre_regle *filtre_regle(const struct filtre *f, const char *mountpoint);

#endif
