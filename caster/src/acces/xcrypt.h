// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Empreintes yescrypt (« $y$ ») et bcrypt (« $2b$ ») vérifiées par libxcrypt (crypt_rn),
// bibliothèque admise par le propriétaire le 28/11/2026 (AGENTS.md § 1).
// Lues ici avec des bornes de coût : une vérification ne coûte jamais plus que le pire cas de
// SHA-crypt admis (100 000 tours, docs/contrats/auth.md § 2).

#ifndef CASTER_ACCES_XCRYPT_H
#define CASTER_ACCES_XCRYPT_H

#include <stddef.h>

#include "acces/shacrypt.h"

enum {
	XCRYPT_BCRYPT_COUT_MIN = 4,   // bcrypt : 2^4 tours au moins (libxcrypt aussi)
	XCRYPT_BCRYPT_COUT_MAX = 11,  // 2^11 : 118 ms mesurées ; 12 : 230 ms (refusé)
	XCRYPT_YESCRYPT_N_MAX = 13,   // rang du caractère N (« B ») : N = 2^14, 64 Mio, 72 ms mesurées
	XCRYPT_YESCRYPT_R_MAX = 31,   // rang du caractère r (« T ») : r = 32
};

// Lit une empreinte « $2b$NN$… » ou « $y$jNr$sel$condensé ». Faux si elle est mal formée ou si
// son coût sort des bornes ci-dessus (une empreinte bien formée que libxcrypt ne sait pas
// calculer ne correspond à aucun mot de passe : refus à la vérification) ;
// `motif` reçoit alors la raison (texte fixe, jamais le contenu).
[[nodiscard]] bool xcrypt_lire(const char *texte, size_t longueur, struct shacrypt *e, const char **motif);

// Vrai si `mdp` (`longueur` octets, sans octet nul) correspond à l'empreinte : crypt_rn puis
// comparaison en temps constant ; mot de passe, sortie et zone de travail effacés.
[[nodiscard]] bool xcrypt_verifier(const struct shacrypt *e, const char *mdp, size_t longueur);

#endif
