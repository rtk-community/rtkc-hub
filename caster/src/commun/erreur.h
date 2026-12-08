// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Type d'erreur commun : un message en français et, s'il y a lieu, la ligne et la colonne du
// fichier en cause. Règle : un message ne recopie jamais le contenu d'un fichier lu (il pourrait
// contenir un secret) ; seuls les noms de clés, limités à [A-Za-z0-9_.-], peuvent y figurer.

#ifndef CASTER_COMMUN_ERREUR_H
#define CASTER_COMMUN_ERREUR_H

#include <stddef.h>

enum { ERREUR_TEXTE_MAX = 256 };

struct erreur {
	unsigned long ligne;   // 0 : sans objet
	unsigned long colonne; // en octets depuis 1 ; 0 : sans objet
	char texte[ERREUR_TEXTE_MAX];
};

// Remet l'erreur à zéro (pas d'erreur) et efface l'ancien texte.
void erreur_effacer(struct erreur *e);

// Fixe l'erreur (colonne 0) ; le texte est tronqué à ERREUR_TEXTE_MAX - 1 octets, sans couper
// un caractère UTF-8.
[[gnu::format(printf, 3, 4)]]
void erreur_fixer(struct erreur *e, unsigned long ligne, const char *format, ...);

// Idem avec la colonne.
[[gnu::format(printf, 4, 5)]]
void erreur_fixer_position(struct erreur *e, unsigned long ligne, unsigned long colonne,
			   const char *format, ...);

// Vrai si une erreur a été fixée.
[[nodiscard]] bool erreur_presente(const struct erreur *e);

// Retire d'une chaîne terminée par un octet nul un caractère UTF-8 coupé à la fin (après une
// troncature par snprintf).
void utf8_retirer_coupure(char *texte);

#endif
