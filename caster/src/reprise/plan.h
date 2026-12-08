// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// caster.yaml de l'ancien caster : clés connues (docs/contrats/caster-yaml.md, defauts.md),
// valeurs à réécrire pour que le nouveau caster les lise au même sens (booléens, port 0, chemins
// des fichiers copiés), application de ces changements au texte (le reste est recopié octet pour
// octet, commentaires compris) et comparaison de l'ancien arbre avec le nouveau.

#ifndef CASTER_REPRISE_PLAN_H
#define CASTER_REPRISE_PLAN_H

#include <stddef.h>

#include "commun/erreur.h"
#include "config/yaml.h"
#include "reprise/rapport.h"

enum fichier_genre {
	FG_SOURCETABLE,
	FG_SOURCE_AUTH,
	FG_HOST_AUTH,
	FG_BLOCKLIST,
	FG_FILTRE,
	FG_TLS_CERTIFICAT,
	FG_TLS_CLE, // secret
};

// Fichier nommé par caster.yaml, à copier dans le nouveau dossier.
struct plan_fichier {
	enum fichier_genre genre;
	char *chemin_cle;  // « listen[0].tls_private_key »
	char *valeur;      // chemin tel qu'écrit dans l'ancien caster.yaml
	char *cle;         // nom de la clé (« tls_private_key »)
	unsigned long ligne;
	unsigned long ligne_valeur;
};

// Valeur à réécrire à une ligne de caster.yaml.
struct plan_correctif {
	unsigned long ligne;        // ligne de la clé
	unsigned long ligne_valeur; // ligne de la valeur (la suivante, ou plus loin, si elle y est seule)
	char *cle;
	char *valeur; // nouvelle valeur, telle qu'elle doit être lue (sans guillemets)
	char *raison; // sans secret
};

struct plan {
	struct yaml_noeud *arbre; // ancien caster.yaml
	struct plan_fichier *fichiers;
	size_t nb_fichiers;
	struct plan_correctif *correctifs;
	size_t nb_correctifs;
};

// Lit l'ancien caster.yaml (sous-ensemble YAML du nouveau, yaml.md) et prépare les correctifs.
// Échec : `p` est vide, `err` dit pourquoi (ligne, jamais le contenu).
[[nodiscard]] bool plan_lire(const char *texte, size_t n, struct plan *p, struct erreur *err);

// Le fichier `k` sera copié sous `nouveau_nom` (nom simple, ASCII imprimable) : correctif ajouté
// si le chemin écrit diffère. Faux si la mémoire manque.
[[nodiscard]] bool plan_nommer(struct plan *p, size_t k, const char *nouveau_nom);

// Texte du nouveau caster.yaml : l'ancien, avec chaque correctif appliqué à sa ligne. nullptr si
// une ligne n'a pas pu être corrigée (`err` dit laquelle) ou si la mémoire manque.
[[nodiscard]] char *plan_appliquer(const struct plan *p, const char *texte, size_t n, size_t *taille,
				   struct erreur *err);

// Compare l'ancien arbre (avec ses correctifs) au nouveau caster.yaml lu : un élément de rapport
// par valeur (réglage), par clé inconnue et par réglage sans équivalent.
void plan_comparer(const struct plan *p, const struct yaml_noeud *nouveau, struct reprise_rapport *r);

void plan_liberer(struct plan *p);

#endif
