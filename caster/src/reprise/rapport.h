// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Rapport de la reprise (docs/reprise.md) : un élément par réglage, compte, point de montage,
// règle de blocklist ou fichier, avec son statut. Aucun élément ne porte jamais un mot de passe,
// une empreinte ni la valeur d'un réglage secret ; tout texte venu d'un fichier y est échappé
// (ASCII imprimable seulement).

#ifndef CASTER_REPRISE_RAPPORT_H
#define CASTER_REPRISE_RAPPORT_H

#include <stddef.h>
#include <stdio.h>

// Les trois premiers statuts ne sont pas des écarts : le nouveau caster se comporte comme
// l'ancien. Tous les autres sont des écarts à décider avant la mise en service.
enum reprise_statut {
	REPRISE_IDENTIQUE,       // retrouvé à l'identique
	REPRISE_CONVERTI,        // réécrit sous une forme que le nouveau caster lit avec le même sens
	REPRISE_REMARQUE,        // à savoir, sans perte (doublon déjà ignoré par l'ancien, défaut…)
	REPRISE_SANS_EQUIVALENT, // réglage de l'ancien que le nouveau ne sait pas encore faire
	REPRISE_INCONNU,         // clé inconnue de l'ancien caster
	REPRISE_REFUSE,          // le nouveau caster refuse la valeur ou le fichier
	REPRISE_DIFFERENT,       // retrouvé, mais pas à l'identique
	REPRISE_ABSENT,          // pas retrouvé dans le nouveau dossier
	REPRISE_EN_PLUS,         // dans le nouveau dossier, pas dans l'ancien
	REPRISE_NB_STATUTS,
};

struct reprise_element {
	enum reprise_statut statut;
	char *rubrique; // « réglage », « compte source.auth »…
	char *objet;    // échappé
	char *detail;   // échappé ou écrit par l'outil ; jamais un secret
};

struct reprise_rapport {
	struct reprise_element *elements;
	size_t nb;
	size_t capacite;
	size_t compte[REPRISE_NB_STATUTS];
	bool memoire_epuisee; // un élément n'a pas pu être ajouté : le rapport n'est pas complet
};

// Nom court du statut (« IDENTIQUE », « CONVERTI »…).
[[nodiscard]] const char *reprise_statut_nom(enum reprise_statut s);

// Vrai si le statut est un écart (à décider avant la mise en service).
[[nodiscard]] bool reprise_statut_ecart(enum reprise_statut s);

// Ajoute un élément. `objet` est échappé ; `detail` est formé par `format` (les textes venus d'un
// fichier y passent déjà échappés). Échec de mémoire : `memoire_epuisee` est levé.
[[gnu::format(printf, 5, 6)]]
void rapport_ajouter(struct reprise_rapport *r, enum reprise_statut s, const char *rubrique, const char *objet,
		     const char *format, ...);

// Nombre d'écarts (somme des statuts qui en sont), plus un si le rapport est incomplet.
[[nodiscard]] size_t rapport_ecarts(const struct reprise_rapport *r);

// Écrit les éléments : tous (`tous`) ou seulement ceux qui ne sont pas IDENTIQUE.
void rapport_ecrire(const struct reprise_rapport *r, FILE *f, bool tous);

// Écrit les totaux par statut.
void rapport_totaux(const struct reprise_rapport *r, FILE *f);

void rapport_liberer(struct reprise_rapport *r);

// Copie échappée de `n` octets : ASCII imprimable gardé, tout autre octet écrit « \xHH », « \ »
// écrit « \\ » ; coupée à 200 octets d'entrée (« … » ajouté). nullptr si la mémoire manque.
[[nodiscard]] char *reprise_echapper(const char *d, size_t n);

#endif
