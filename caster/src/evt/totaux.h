// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Totaux de rovers par case et par période (événement rovers.totaux,
// docs/contrats/evenements.md § 4.7 ; note des modules § 1 règle 7). Fonctions pures.
//
// Règle : chaque rover (une identité : son compte, ou à défaut son adresse) compte dans UNE
// seule case de 0,01° par période, celle de sa dernière GGA valide de la période. Une identité
// ne peut donc pas « remplir » plusieurs cases (parade aux fausses GGA, § 4.7). Pour chaque case
// de 0,1° (« mère ») : si toutes ses petites cases non vides ont au moins TOTAUX_MIN rovers, elles
// sont publiées ; sinon la mère est publiée seule (somme de ses petites cases) si elle en a au
// moins TOTAUX_MIN ; sinon rien. Une mère n'est jamais publiée la même période que ses propres
// petites cases (pas de soustraction possible), et aucune case publiée n'a moins de TOTAUX_MIN
// rovers.

#ifndef CASTER_EVT_TOTAUX_H
#define CASTER_EVT_TOTAUX_H

#include <stddef.h>
#include <stdint.h>

#include "net/adresse.h"

enum {
	TOTAUX_MIN = 5,                // rovers au moins dans une case publiée
	TOTAUX_ROVERS_MAX = 1 << 20,   // identités gardées au plus par période (table : 32 Mio au plus)
	TOTAUX_GGA_MAX = 512,          // longueur d'une GGA (GGA_LIGNE_MAX du service)
};

// Lit une phrase NMEA GGA (« $..GGA,… *hh », sans fin de ligne ; lecteur commun commun/gga.h)
// et rend sa case de 0,01°
// (indices entiers : coin sud-ouest = indice / 100, arrondi vers le bas, sud et ouest compris).
// Somme de contrôle juste, qualité de solution 1 à 5, latitude « ddmm.m… » et longitude
// « dddmm.m… » (minutes < 60, 8 décimales au plus) dans leurs bornes ; calcul exact en entiers.
// Faux sinon.
[[nodiscard]] bool totaux_gga(const char *ligne, size_t n, int32_t *clat, int32_t *clon);

// Identité d'un rover, en mémoire seulement (jamais publiée) : son compte authentifié s'il en a un
// (`compte` non nul), sinon son adresse (IPv4 entière ; IPv6 par /48 ; IPv4 vue en IPv6 ramenée
// à l'IPv4). Deux rovers de même identité comptent pour un : le total peut être plus bas que la
// réalité, jamais plus haut. Jamais 0.
[[nodiscard]] uint64_t totaux_identite(const char *compte, const struct adresse *a);

struct totaux_entree {
	uint64_t rover; // identité ; 0 : place libre
	int32_t clat;
	int32_t clon;
};

struct totaux {
	struct totaux_entree *entrees; // table de hachage (adressage ouvert), `cap` places
	size_t nb;                     // identités présentes
	size_t cap;                    // 0 ou une puissance de 2, < 4 × max (2 × max si max en est une)
	size_t max;                    // TOTAUX_ROVERS_MAX, ou moins pour les essais
	uint64_t debordes;             // GGA d'identités nouvelles non gardées : table pleine
	int64_t periode;               // période en cours (secondes UTC depuis 1970 / durée)
};

void totaux_init(struct totaux *t, size_t max, int64_t periode);
void totaux_liberer(struct totaux *t);
// Note la dernière case d'un rover pour la période (remplace sa case précédente).
void totaux_ajouter(struct totaux *t, int32_t clat, int32_t clon, uint64_t rover);

// Une période vue `vue` (heure de maintenant / durée) termine-t-elle la période en cours ? Vrai
// seulement si elle est plus tard : une horloge qui recule (NTP) ne termine rien et ne fait jamais
// republier une période déjà publiée ; ses GGA comptent dans la période en cours.
[[nodiscard]] bool totaux_periode_finie(const struct totaux *t, int64_t vue);

struct totaux_case {
	int32_t clat;      // indice de la case : coin sud-ouest = clat / 10^precision
	int32_t clon;
	uint8_t precision; // 2 : case de 0,01° ; 1 : case de 0,1°
	uint32_t nombre;   // rovers distincts, ≥ TOTAUX_MIN
};

// Calcule les cases à publier pour la période (tableau à libérer par free, `*nb` cases, triées
// par case), vide `t` (mémoire rendue) et passe à la période `suivante`. Faux si la mémoire manque
// (rien n'est rendu, `t` est vidé quand même : la période est perdue, jamais publiée à moitié).
[[nodiscard]] bool totaux_calculer(struct totaux *t, int64_t suivante, struct totaux_case **sortie, size_t *nb);

// Coin sud-ouest d'une case en texte décimal (« 48.85 », « -0.3 »), pour l'événement.
void totaux_texte(int32_t indice, uint8_t precision, char *sortie, size_t n);

#endif
