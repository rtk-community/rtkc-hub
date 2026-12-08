// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Sessions de rover ouvertes par compte (extension : plafond de sessions par compte,
// docs/extensions/acces.md). Table de hachage par nom ; une entrée disparaît à zéro session.
// Elle est indépendante du fichier des comptes : un rechargement garde les comptes.

#ifndef CASTER_ACCES_SESSIONS_H
#define CASTER_ACCES_SESSIONS_H

#include <stddef.h>
#include <stdint.h>

struct session_entree;

struct sessions {
	struct session_entree **cases;
	size_t nb_cases;
	size_t nb; // comptes ayant au moins une session
};

[[nodiscard]] bool sessions_init(struct sessions *s, size_t nb_cases);

void sessions_liberer(struct sessions *s);

// Sessions ouvertes du compte `nom`.
[[nodiscard]] uint32_t sessions_nombre(const struct sessions *s, const char *nom);

// Une session de plus ; faux si la mémoire manque (rien n'est alors compté).
[[nodiscard]] bool sessions_ajouter(struct sessions *s, const char *nom);

// Une session de moins (sans effet si le compte n'en a pas).
void sessions_retirer(struct sessions *s, const char *nom);

#endif
