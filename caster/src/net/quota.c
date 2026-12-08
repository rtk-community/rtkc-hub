// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "net/quota.h"

#include <stdlib.h>
#include <string.h>

struct quota_entree {
	struct quota_entree *suivante;
	struct adresse adresse;
	uint32_t compte;
};

[[nodiscard]] bool quotas_init(struct quotas *q, size_t nb_cases)
{
	*q = (struct quotas){};
	q->cases = calloc(nb_cases, sizeof *q->cases);
	if (q->cases == nullptr) {
		return false;
	}
	q->nb_cases = nb_cases;
	return true;
}

void quotas_liberer(struct quotas *q)
{
	for (size_t k = 0; k < q->nb_cases; k++) {
		struct quota_entree *e = q->cases[k];
		while (e != nullptr) {
			struct quota_entree *s = e->suivante;
			free(e);
			e = s;
		}
	}
	free(q->cases);
	*q = (struct quotas){};
}

// FNV-1a sur la famille et les octets utiles.
[[nodiscard]] static size_t case_de(const struct quotas *q, const struct adresse *a)
{
	uint64_t h = 1469598103934665603ULL;
	size_t l = a->famille == AF_INET6 ? 16 : 4;
	h = (h ^ (uint64_t)(unsigned int)a->famille) * 1099511628211ULL;
	for (size_t k = 0; k < l; k++) {
		h = (h ^ a->octets[k]) * 1099511628211ULL;
	}
	return (size_t)(h % q->nb_cases);
}

[[nodiscard]] static struct quota_entree **chercher(const struct quotas *q, const struct adresse *a)
{
	struct quota_entree **p = &q->cases[case_de(q, a)];
	while (*p != nullptr && !adresse_egale(&(*p)->adresse, a)) {
		p = &(*p)->suivante;
	}
	return p;
}

[[nodiscard]] bool quotas_ajouter(struct quotas *q, const struct adresse *a, uint32_t *compte)
{
	if (q->nb_cases == 0) {
		return false;
	}
	struct quota_entree **p = chercher(q, a);
	if (*p == nullptr) {
		struct quota_entree *e = calloc(1, sizeof *e);
		if (e == nullptr) {
			return false;
		}
		e->adresse = *a;
		e->adresse.port = 0;
		*p = e;
		q->nb_entrees++;
	}
	(*p)->compte++;
	*compte = (*p)->compte;
	return true;
}

void quotas_retirer(struct quotas *q, const struct adresse *a)
{
	if (q->nb_cases == 0) {
		return;
	}
	struct quota_entree **p = chercher(q, a);
	if (*p == nullptr) {
		return;
	}
	if (--(*p)->compte == 0) {
		struct quota_entree *e = *p;
		*p = e->suivante;
		free(e);
		q->nb_entrees--;
	}
}

[[nodiscard]] uint32_t quotas_compte(const struct quotas *q, const struct adresse *a)
{
	if (q->nb_cases == 0) {
		return 0;
	}
	struct quota_entree *const *p = chercher(q, a);
	return *p != nullptr ? (*p)->compte : 0;
}
