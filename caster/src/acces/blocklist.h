// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture de `blocklist` (docs/contrats/auth.md, § blocklist) : une règle par ligne,
// « ADRESSE[/longueur] quota », quota = nombre maximal de connexions simultanées par adresse
// cliente (-1 : sans limite, 0 : bloquée). La règle au préfixe le plus long s'applique.

#ifndef CASTER_ACCES_BLOCKLIST_H
#define CASTER_ACCES_BLOCKLIST_H

#include <stddef.h>
#include <stdint.h>

#include "commun/erreur.h"
#include "commun/fichier.h"

enum {
	BLOCKLIST_TAILLE_MAX = 4 * 1024 * 1024,
	BLOCKLIST_LIGNE_MAX = 1024,
	BLOCKLIST_REGLES_MAX = 100000,
	BLOCKLIST_SANS_LIMITE = -1,
};

struct regle_blocage {
	int famille;               // AF_INET ou AF_INET6
	unsigned char adresse[16]; // 4 octets utiles en IPv4
	unsigned int longueur;     // longueur du préfixe (0 à 32 ou 128)
	int32_t quota;             // BLOCKLIST_SANS_LIMITE, 0 (bloquée) ou maximum de connexions
	unsigned long numero;
};

struct blocklist {
	struct regle_blocage *regles; // dans l'ordre du fichier
	size_t nb;
	struct avertissements avertissements;
};

// Lit une blocklist en mémoire. Toute ligne fautive refuse le fichier avec son numéro : nombre de
// champs autre que 2 (comme l'actuel), mais aussi adresse illisible, préfixe trop long ou non
// aligné, quota illisible ou hors de -1..2^31-1, que l'actuel ignore ou lit « sans limite » :
// une règle ignorée laisserait l'adresse ouverte (écart voulu, docs/contrats/auth.md § 4).
[[nodiscard]] bool blocklist_lire_texte(const char *texte, size_t taille, struct blocklist *b, struct erreur *err);

[[nodiscard]] bool blocklist_lire_fichier(const char *chemin, struct blocklist *b, struct erreur *err);

void blocklist_liberer(struct blocklist *b);

// Quota applicable à une adresse (binaire, 4 ou 16 octets selon `famille`) : règle au préfixe le
// plus long ; à préfixe égal, la dernière ligne. Sans règle : BLOCKLIST_SANS_LIMITE.
[[nodiscard]] int32_t blocklist_quota(const struct blocklist *b, int famille, const unsigned char *adresse);

// Idem pour une adresse écrite (« 192.0.2.7 », « 2001:db8::1 ») ; une adresse illisible n'a pas de
// règle (BLOCKLIST_SANS_LIMITE).
[[nodiscard]] int32_t blocklist_quota_texte(const struct blocklist *b, const char *adresse);

#endif
