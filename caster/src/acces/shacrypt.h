// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Empreintes crypt(3) SHA-256 (« $5$ ») et SHA-512 (« $6$ »), écrites d'après la description
// publique de l'algorithme « Unix crypt using SHA-256 and SHA-512 » (U. Drepper, 2007-2008),
// avec les condensés de libcrypto (OpenSSL). yescrypt « $y$ » et bcrypt « $2b$ » passent par
// libxcrypt (acces/xcrypt.h) avec la même interface ; MD5 « $1$ » et DES restent refusés : voir
// docs/contrats/auth.md.

#ifndef CASTER_ACCES_SHACRYPT_H
#define CASTER_ACCES_SHACRYPT_H

#include <stddef.h>
#include <stdint.h>

enum {
	SHACRYPT_SEL_MAX = 16,              // caractères de sel gardés (au-delà : ignorés, comme crypt)
	SHACRYPT_TOURS_DEFAUT = 5000,
	SHACRYPT_TOURS_MIN = 1000,
	SHACRYPT_TOURS_MAX = 100000,        // borne de ce caster (la norme va jusqu'à 999 999 999)
	// Octets : 511, comme libxcrypt (CRYPT_MAX_PASSPHRASE_SIZE = 512 avec le nul final) ; au-delà,
	// refusé sans calcul.
	SHACRYPT_MOT_DE_PASSE_MAX = 511,
	SHACRYPT_EMPREINTE_MAX = 128,       // longueur maximale d'une empreinte complète
};

enum shacrypt_algo {
	SHACRYPT_SHA256 = 5,
	SHACRYPT_SHA512 = 6,
	SHACRYPT_BCRYPT = 'b',   // « $2b$ », par libxcrypt ; `tours` : coût (log2)
	SHACRYPT_YESCRYPT = 'y', // « $y$ », par libxcrypt ; `tours` : classe de coût (N, r)
};

// Empreinte décodée : algorithme, tours, sel et texte complet (pour la comparaison).
struct shacrypt {
	enum shacrypt_algo algo;
	uint32_t tours;
	bool tours_explicites;
	char sel[SHACRYPT_SEL_MAX + 1];
	char texte[SHACRYPT_EMPREINTE_MAX + 1];
};

// Lit une empreinte « $5$[rounds=N$]sel$condensé » ou « $6$… » (et, par xcrypt_lire, « $2b$… »
// et « $y$… »). Faux si elle est mal formée,
// d'un autre type, si ses tours sont écrits avec un zéro en tête (libxcrypt les refuse), ou si
// ses tours sortent de [SHACRYPT_TOURS_MIN, SHACRYPT_TOURS_MAX] (une
// telle empreinte ne peut correspondre à aucun mot de passe : libcrypt la refuse aussi sous le
// minimum ; au-dessus du maximum, ce caster la refuse pour borner le temps de calcul).
// `motif` (facultatif) reçoit alors la raison du refus, texte fixe sans le contenu lu.
[[nodiscard]] bool shacrypt_lire(const char *texte, size_t longueur, struct shacrypt *e, const char **motif);

// Calcule l'empreinte de `mdp` avec l'algorithme, les tours et le sel de `modele`, dans
// `sortie` (au moins SHACRYPT_EMPREINTE_MAX + 1 octets). Faux en cas d'échec de libcrypto ou de
// mot de passe trop long.
[[nodiscard]] bool shacrypt_calculer(const struct shacrypt *modele, const char *mdp, size_t longueur,
				     char *sortie, size_t taille_sortie);

// Vrai si `mdp` correspond à l'empreinte (comparaison en temps constant ; $2b$ et $y$ par
// libxcrypt).
[[nodiscard]] bool shacrypt_verifier(const struct shacrypt *e, const char *mdp, size_t longueur);

// Nombre de calculs d'empreinte commencés depuis le démarrage (essais : prouve qu'un calcul a
// bien lieu, par exemple le calcul factice d'un nom de compte inconnu).
[[nodiscard]] unsigned long shacrypt_nb_calculs(void);

// Préfixe d'une forme prise en charge (« $5$ », « $6$ », « $2b$ », « $y$ ») par lequel commence
// `texte`, ou nullptr : pour les messages (« empreinte $2b$ refusée : … »).
[[nodiscard]] const char *shacrypt_prefixe(const char *texte, size_t longueur);

// Compte un calcul (xcrypt.c).
void shacrypt_compter_calcul(void);

#endif
