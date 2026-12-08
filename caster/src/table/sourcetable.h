// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture de `sourcetable.dat` (docs/contrats/sourcetable.md) : lignes d'en-tête servies telles
// quelles (CAS, NET…) et lignes STR découpées en 19 champs, triées par point de montage.

#ifndef CASTER_TABLE_SOURCETABLE_H
#define CASTER_TABLE_SOURCETABLE_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"
#include "commun/fichier.h"

enum {
	SOURCETABLE_TAILLE_MAX = 8 * 1024 * 1024, // octets du fichier
	SOURCETABLE_LIGNE_MAX = 16384,            // octets d'une ligne, fin de ligne non comprise
	SOURCETABLE_STR_MAX = 100000,             // lignes STR
	SOURCETABLE_ENTETE_MAX = 1000,            // lignes d'en-tête (hors STR)
	SOURCETABLE_CHAMPS_STR = 19,              // champs d'une ligne STR (NTRIP 2.0)
};

// Une ligne STR. Champs numérotés depuis 1 (1 = « STR »), comme dans la norme NTRIP.
struct str_entree {
	char *ligne;            // la ligne entière, telle qu'écrite (servie telle quelle)
	size_t longueur;
	char *mountpoint;       // champ 2
	char *format;           // champ 4 (« RTCM 3.3 », « RTCM3 SSR »…)
	double lat;             // champ 10
	double lon;             // champ 11
	int64_t nmea;           // champ 12 : 0 base réelle ; autre valeur : point de montage virtuel
	bool virtuel;           // nmea != 0 : listé même sans source, servi par la base la plus proche
	bool no_near;           // champ 19 contient « no-near » : jamais choisi comme base la plus proche
	unsigned long numero;   // ligne dans le fichier
};

struct sourcetable {
	char **entete;          // lignes hors STR, dans l'ordre du fichier
	size_t nb_entete;
	struct str_entree *str; // triées par point de montage (ordre des octets)
	size_t nb_str;
	struct avertissements avertissements;
};

// Lit une sourcetable en mémoire. Échec : `st` est vide (rien à libérer), `err` dit pourquoi.
[[nodiscard]] bool sourcetable_lire_texte(const char *texte, size_t taille, struct sourcetable *st,
					  struct erreur *err);

// Idem depuis un fichier (au plus SOURCETABLE_TAILLE_MAX octets).
[[nodiscard]] bool sourcetable_lire_fichier(const char *chemin, struct sourcetable *st, struct erreur *err);

void sourcetable_liberer(struct sourcetable *st);

// Ligne STR d'un point de montage (casse comprise), ou nullptr.
[[nodiscard]] const struct str_entree *sourcetable_chercher(const struct sourcetable *st, const char *mountpoint);

#endif
