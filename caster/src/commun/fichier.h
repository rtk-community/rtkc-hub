// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture bornée d'un fichier entier, découpage en lignes et avertissements des fichiers lus
// (sourcetable.dat, *.auth, blocklist…). Les messages ne recopient jamais le contenu lu.

#ifndef CASTER_COMMUN_FICHIER_H
#define CASTER_COMMUN_FICHIER_H

#include <stddef.h>

#include "commun/erreur.h"

// Lit tout le fichier `chemin` : au plus `taille_max` octets, sinon erreur « fichier trop gros ».
// Seul un fichier ordinaire est lu (FIFO, dossier, périphérique : erreur, sans attente).
// Le tampon rendu est terminé par un octet nul (non compté dans `taille`) ; à libérer par
// fichier_liberer.
[[nodiscard]] bool fichier_lire(const char *chemin, size_t taille_max, char **tampon, size_t *taille,
				struct erreur *err);

// Efface (le contenu peut être secret) puis libère un tampon de fichier_lire. Accepte nullptr.
void fichier_liberer(char *tampon, size_t taille);

// Chemin d'un fichier nommé dans la configuration : tel quel s'il est absolu, sinon relatif au
// dossier du fichier de configuration `config` (comportement observé de l'actuel,
// docs/contrats/defauts.md). Rend nullptr si la mémoire manque ; à libérer par free().
[[nodiscard]] char *fichier_chemin(const char *config, const char *chemin);

// Parcours ligne par ligne d'un texte en mémoire. Fin de ligne : « \n », un « \r » juste avant
// est retiré ; la dernière ligne peut ne pas avoir de fin.
struct lignes {
	const char *p;
	const char *fin;
	unsigned long numero; // numéro (depuis 1) de la dernière ligne rendue
};

void lignes_debut(struct lignes *l, const char *texte, size_t taille);

// Ligne suivante (sans sa fin) ; faux à la fin du texte.
[[nodiscard]] bool lignes_suivante(struct lignes *l, const char **debut, size_t *longueur);

enum { AVERTISSEMENTS_MAX = 64 };

// Avertissements d'un fichier lu (ligne ignorée…) : « ligne N : texte » (« texte » seul pour la
// ligne 0, sans objet), au plus
// AVERTISSEMENTS_MAX (le dernier dit « autres avertissements omis »).
struct avertissements {
	char **textes;
	size_t nb;
};

// Ajoute un avertissement. Faux si la mémoire manque.
[[gnu::format(printf, 3, 4)]] [[nodiscard]] bool avertissements_ajouter(struct avertissements *a,
									unsigned long ligne,
									const char *format, ...);

void avertissements_liberer(struct avertissements *a);

#endif
