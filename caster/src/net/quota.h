// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Nombre de connexions ouvertes par adresse cliente, pour les quotas de la blocklist
// (docs/contrats/auth.md § 4). Table de hachage ; une entrée disparaît à zéro connexion.

#ifndef CASTER_NET_QUOTA_H
#define CASTER_NET_QUOTA_H

#include <stddef.h>
#include <stdint.h>

#include "net/adresse.h"

struct quota_entree;

struct quotas {
	struct quota_entree **cases;
	size_t nb_cases;
	size_t nb_entrees;
};

[[nodiscard]] bool quotas_init(struct quotas *q, size_t nb_cases);

void quotas_liberer(struct quotas *q);

// Compte une connexion de plus pour `a` ; `*compte` reçoit le nouveau nombre. Faux si la
// mémoire manque (rien n'est alors compté).
[[nodiscard]] bool quotas_ajouter(struct quotas *q, const struct adresse *a, uint32_t *compte);

// Une connexion de moins pour `a` (sans effet si l'adresse n'est pas comptée).
void quotas_retirer(struct quotas *q, const struct adresse *a);

// Nombre de connexions comptées pour `a`.
[[nodiscard]] uint32_t quotas_compte(const struct quotas *q, const struct adresse *a);

#endif
