// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/sessions.h"

#include <stdlib.h>
#include <string.h>

struct session_entree {
	struct session_entree *suivante;
	uint32_t nombre;
	char nom[]; // terminé par un octet nul
};

[[nodiscard]] bool sessions_init(struct sessions *s, size_t nb_cases)
{
	*s = (struct sessions){};
	s->cases = calloc(nb_cases, sizeof *s->cases);
	if (s->cases == nullptr) {
		return false;
	}
	s->nb_cases = nb_cases;
	return true;
}

void sessions_liberer(struct sessions *s)
{
	for (size_t k = 0; k < s->nb_cases; k++) {
		struct session_entree *e = s->cases[k];
		while (e != nullptr) {
			struct session_entree *n = e->suivante;
			free(e);
			e = n;
		}
	}
	free(s->cases);
	*s = (struct sessions){};
}

[[nodiscard]] static struct session_entree **chercher(const struct sessions *s, const char *nom)
{
	uint64_t h = 1469598103934665603ULL;
	for (const char *p = nom; *p != '\0'; p++) {
		h = (h ^ (unsigned char)*p) * 1099511628211ULL;
	}
	struct session_entree **e = &s->cases[h % s->nb_cases];
	while (*e != nullptr && strcmp((*e)->nom, nom) != 0) {
		e = &(*e)->suivante;
	}
	return e;
}

[[nodiscard]] uint32_t sessions_nombre(const struct sessions *s, const char *nom)
{
	if (s->nb_cases == 0) {
		return 0;
	}
	const struct session_entree *e = *chercher(s, nom);
	return e != nullptr ? e->nombre : 0;
}

[[nodiscard]] bool sessions_ajouter(struct sessions *s, const char *nom)
{
	if (s->nb_cases == 0) {
		return false;
	}
	struct session_entree **p = chercher(s, nom);
	if (*p == nullptr) {
		size_t l = strlen(nom);
		struct session_entree *e = malloc(sizeof *e + l + 1); // l < COMPTES_NOM_MAX : pas de débordement
		if (e == nullptr) {
			return false;
		}
		e->suivante = nullptr;
		e->nombre = 0;
		memcpy(e->nom, nom, l + 1);
		*p = e;
		s->nb++;
	}
	(*p)->nombre++;
	return true;
}

void sessions_retirer(struct sessions *s, const char *nom)
{
	if (s->nb_cases == 0) {
		return;
	}
	struct session_entree **p = chercher(s, nom);
	if (*p == nullptr) {
		return;
	}
	if (--(*p)->nombre == 0) {
		struct session_entree *e = *p;
		*p = e->suivante;
		free(e);
		s->nb--;
	}
}
