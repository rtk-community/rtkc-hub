// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/gardes.h"

#include "acces/bannissement.h"

void gardes_budget(uint64_t limite, size_t propres, size_t *gardes, size_t *clients)
{
	if (limite == 0) {
		*gardes = GARDES_MAX;
		*clients = 0; // pas de plafond automatique
		return;
	}
	uint64_t reste = limite > propres ? limite - propres : 0;
	*gardes = reste / 8 < GARDES_MAX ? (size_t)(reste / 8) : GARDES_MAX;
	*clients = reste > *gardes ? (size_t)(reste - *gardes) : 1;
}

void gardes_init(struct gardes *g, size_t max)
{
	*g = (struct gardes){};
	gardes_regler(g, max);
}

void gardes_regler(struct gardes *g, size_t max)
{
	g->max = max < GARDES_MAX ? max : GARDES_MAX;
}

// Retire la case k : la dernière vient à sa place (aucune case morte).
[[nodiscard]] static int retirer(struct gardes *g, size_t k)
{
	int fd = g->g[k].fd;
	g->g[k] = g->g[--g->nb];
	g->g[g->nb] = (struct garde){.fd = -1};
	return fd;
}

void gardes_ajouter(struct gardes *g, int fd, const struct adresse *a, int64_t maintenant, int *a_fermer, int *refuse)
{
	*a_fermer = -1;
	*refuse = -1;
	struct adresse cle;
	ban_cle(a, &cle);
	for (size_t k = 0; k < g->nb; k++) {
		if (adresse_egale(&g->g[k].cle, &cle)) {
			*a_fermer = retirer(g, k);
			break; // au plus une par clé
		}
	}
	if (g->nb >= g->max) {
		*refuse = fd;
		return;
	}
	g->g[g->nb++] = (struct garde){.fd = fd, .fin = maintenant + GARDES_DUREE_MS, .cle = cle};
}

[[nodiscard]] size_t gardes_expirer(struct gardes *g, int64_t maintenant, int *sortie)
{
	size_t n = 0;
	for (size_t k = 0; k < g->nb;) {
		if (g->g[k].fin <= maintenant) {
			sortie[n++] = retirer(g, k); // la dernière vient en k : k n'avance pas
		} else {
			k++;
		}
	}
	return n;
}

[[nodiscard]] size_t gardes_vider(struct gardes *g, int *sortie)
{
	size_t n = 0;
	while (g->nb > 0) {
		sortie[n++] = retirer(g, 0);
	}
	return n;
}
