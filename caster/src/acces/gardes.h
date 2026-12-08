// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Connexions d'adresses bannies gardées sans réponse puis fermées (extension,
// docs/extensions/acces.md § 3). Une seule par clé de bannissement (adresse IPv4, /64 IPv6) : la
// plus récente ; au plus `max` en tout. Fonctions pures : les descripteurs à fermer sont rendus à
// l'appelant (qui les ferme), l'heure (millisecondes) est donnée.

#ifndef CASTER_ACCES_GARDES_H
#define CASTER_ACCES_GARDES_H

#include <stddef.h>
#include <stdint.h>

#include "net/adresse.h"

enum {
	GARDES_MAX = 32, // budget le plus grand ; plus petit pour une limite de descripteurs basse
	GARDES_DUREE_MS = 10000,
};

struct garde {
	int fd;
	int64_t fin;
	struct adresse cle;
};

struct gardes {
	struct garde g[GARDES_MAX]; // les nb premières cases sont occupées, sans trou
	size_t nb;
	size_t max; // budget en vigueur, au plus GARDES_MAX
};

// Partage d'une limite de descripteurs `limite` (0 : inconnue) entre le caster lui-même
// (`propres` : descripteurs qu'il tient hors clients et gardes, marge comprise, mesurés par
// l'appelant), les gardes (`*gardes`) et les clients (`*clients`, plafond global automatique) :
// le reste r = limite - propres va pour un huitième aux gardes (32 au plus), le reste aux clients.
// Garantie : propres + gardes + clients ≤ limite dès que limite > propres ; sinon 0 garde et
// 1 client (la limite est trop basse pour servir : à signaler).
void gardes_budget(uint64_t limite, size_t propres, size_t *gardes, size_t *clients);

void gardes_init(struct gardes *g, size_t max);

// Nouveau budget (au plus GARDES_MAX) ; les gardes en trop ne sont pas fermées ici (elles finiront).
void gardes_regler(struct gardes *g, size_t max);

// Garde `fd` (connexion de l'adresse `a`) jusqu'à maintenant + GARDES_DUREE_MS. La garde
// précédente de la même clé est retirée : son descripteur va dans `*a_fermer` (sinon -1). Budget
// plein : `fd` n'est pas gardé et va dans `*refuse` (sinon -1).
void gardes_ajouter(struct gardes *g, int fd, const struct adresse *a, int64_t maintenant, int *a_fermer, int *refuse);

// Retire les gardes finies ; leurs descripteurs vont dans `sortie` (GARDES_MAX places) ; rend leur
// nombre.
[[nodiscard]] size_t gardes_expirer(struct gardes *g, int64_t maintenant, int *sortie);

// Retire tout (arrêt) ; même sortie que gardes_expirer.
[[nodiscard]] size_t gardes_vider(struct gardes *g, int *sortie);

#endif
