// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais des connexions gardées d'adresses bannies (extension, docs/extensions/acces.md § 3) :
// une par clé (/64 en IPv6), la plus récente ; budget ; retrait sans trou ; fin des gardes ;
// partage d'une limite de descripteurs. Descripteurs factices (entiers), heure donnée.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acces/gardes.h"
#include "harnais.h"

[[nodiscard]] static struct adresse ip(const char *t)
{
	struct adresse a;
	if (!adresse_lire(t, &a)) {
		ECHEC("adresse d'essai illisible");
	}
	return a;
}

[[nodiscard]] static int comparer(const void *a, const void *b)
{
	return *(const int *)a - *(const int *)b;
}

// Les descripteurs gardés, triés, dans `sortie` ; rend leur nombre (la garde est vidée).
[[nodiscard]] static size_t contenu(struct gardes *g, int *sortie)
{
	size_t n = gardes_vider(g, sortie);
	qsort(sortie, n, sizeof *sortie, comparer);
	return n;
}

static void essai_une_par_cle(void)
{
	struct gardes g;
	gardes_init(&g, GARDES_MAX);
	int f;
	int r;
	struct adresse a = ip("192.0.2.1");
	gardes_ajouter(&g, 10, &a, 0, &f, &r);
	VERIFIE(f == -1 && r == -1);
	gardes_ajouter(&g, 11, &a, 5, &f, &r); // même adresse : la précédente est rendue
	VERIFIE_ENTIERS(f, 10);
	VERIFIE_ENTIERS(r, -1);
	VERIFIE_ENTIERS(g.nb, 1);
	// IPv6 : une par /64 (une machine en a des milliards) ; un autre /64 est une autre clé.
	struct adresse v1 = ip("2001:db8:1:2::1");
	struct adresse v2 = ip("2001:db8:1:2:ffff::9");
	struct adresse v3 = ip("2001:db8:1:3::1");
	gardes_ajouter(&g, 20, &v1, 0, &f, &r);
	gardes_ajouter(&g, 21, &v2, 0, &f, &r);
	VERIFIE_ENTIERS(f, 20);
	gardes_ajouter(&g, 22, &v3, 0, &f, &r);
	VERIFIE_ENTIERS(f, -1);
	// IPv4 vue en IPv6 : la même clé que l'IPv4.
	struct adresse m = ip("::ffff:192.0.2.1");
	gardes_ajouter(&g, 12, &m, 0, &f, &r);
	VERIFIE_ENTIERS(f, 11);
	int s[GARDES_MAX];
	VERIFIE_ENTIERS(contenu(&g, s), 3);
	VERIFIE(s[0] == 12 && s[1] == 21 && s[2] == 22);
}

static void essai_budget(void)
{
	struct gardes g;
	gardes_init(&g, 3);
	int f;
	int r;
	char t[32];
	for (int k = 0; k < 5; k++) {
		snprintf(t, sizeof t, "192.0.2.%d", k + 1);
		struct adresse a = ip(t);
		gardes_ajouter(&g, 100 + k, &a, 0, &f, &r);
		VERIFIE_ENTIERS(f, -1);
		VERIFIE_ENTIERS(r, k < 3 ? -1 : 100 + k); // budget plein : refusée (fermée aussitôt)
	}
	VERIFIE_ENTIERS(g.nb, 3);
	// Même clé qu'une garde, budget plein : la précédente part, la nouvelle prend sa place.
	struct adresse a = ip("192.0.2.2");
	gardes_ajouter(&g, 200, &a, 0, &f, &r);
	VERIFIE(f == 101 && r == -1);
	gardes_regler(&g, 1000); // jamais plus que GARDES_MAX
	VERIFIE_ENTIERS(g.max, GARDES_MAX);
	int s[GARDES_MAX];
	VERIFIE_ENTIERS(contenu(&g, s), 3);
	VERIFIE(s[0] == 100 && s[1] == 102 && s[2] == 200);
}

// Retrait au milieu : la dernière garde prend la place ; rien n'est perdu ni compté deux fois.
static void essai_retrait_sans_trou(void)
{
	struct gardes g;
	gardes_init(&g, GARDES_MAX);
	int f;
	int r;
	struct adresse a = ip("192.0.2.1");
	struct adresse b = ip("192.0.2.2");
	struct adresse c = ip("192.0.2.3");
	gardes_ajouter(&g, 1, &a, 0, &f, &r);
	gardes_ajouter(&g, 2, &b, 0, &f, &r);
	gardes_ajouter(&g, 3, &c, 0, &f, &r);
	gardes_ajouter(&g, 4, &a, 0, &f, &r); // retire la 1ʳᵉ case
	VERIFIE_ENTIERS(f, 1);
	VERIFIE_ENTIERS(g.nb, 3);
	gardes_ajouter(&g, 5, &c, 0, &f, &r); // c a été déplacée : toujours trouvée
	VERIFIE_ENTIERS(f, 3);
	int s[GARDES_MAX];
	VERIFIE_ENTIERS(contenu(&g, s), 3);
	VERIFIE(s[0] == 2 && s[1] == 4 && s[2] == 5);
}

// Fin des gardes : toutes celles qui sont finies, en un seul passage (la garde déplacée dans
// une case libérée n'est pas sautée), et aucune autre.
static void essai_fin(void)
{
	struct gardes g;
	gardes_init(&g, GARDES_MAX);
	int f;
	int r;
	const char *ad[4] = {"192.0.2.1", "192.0.2.2", "192.0.2.3", "192.0.2.4"};
	const int64_t debut[4] = {0, 0, 0, 5000};
	for (int k = 0; k < 4; k++) {
		struct adresse a = ip(ad[k]);
		gardes_ajouter(&g, 10 + k, &a, debut[k], &f, &r);
	}
	int s[GARDES_MAX];
	VERIFIE_ENTIERS(gardes_expirer(&g, GARDES_DUREE_MS - 1, s), 0); // pas avant 10 s
	size_t n = gardes_expirer(&g, GARDES_DUREE_MS, s);
	VERIFIE_ENTIERS(n, 3);
	qsort(s, n, sizeof *s, comparer);
	VERIFIE(s[0] == 10 && s[1] == 11 && s[2] == 12);
	VERIFIE_ENTIERS(g.nb, 1);
	VERIFIE_ENTIERS(gardes_expirer(&g, 5000 + GARDES_DUREE_MS, s), 1);
	VERIFIE_ENTIERS(s[0], 13);
	VERIFIE_ENTIERS(g.nb, 0);
	VERIFIE_ENTIERS(gardes_vider(&g, s), 0);
}

// Partage d'une limite de descripteurs : caster + gardes + clients ne la dépassent jamais, sans
// saut entre deux limites voisines.
static void essai_budget_descripteurs(void)
{
	static const uint64_t LIMITES[] = {1, 8, 16, 24, 32, 48, 64, 100, 128, 129, 256, 1024, 20000, 1048576};
	static const size_t PROPRES[] = {6, 12, 18, 40, 70};
	for (size_t k = 0; k < sizeof LIMITES / sizeof LIMITES[0]; k++) {
		for (size_t j = 0; j < sizeof PROPRES / sizeof PROPRES[0]; j++) {
			uint64_t l = LIMITES[k];
			size_t p = PROPRES[j];
			size_t gardes;
			size_t clients;
			gardes_budget(l, p, &gardes, &clients);
			VERIFIE(clients >= 1);
			VERIFIE(gardes <= GARDES_MAX);
			if (l > p) {
				VERIFIE(p + gardes + clients <= l);
			} else {
				VERIFIE(gardes == 0 && clients == 1);
			}
		}
	}
	size_t gardes;
	size_t clients;
	gardes_budget(48, 18, &gardes, &clients); // 5 écoutes, limite 48 (relecture de la PR 6)
	VERIFIE_ENTIERS(gardes, 3);
	VERIFIE_ENTIERS(clients, 27);
	gardes_budget(20000, 20, &gardes, &clients);
	VERIFIE_ENTIERS(gardes, 32);
	VERIFIE_ENTIERS(clients, 19948);
	// Pas de saut : une limite de plus donne au plus un client de plus.
	size_t g2;
	size_t c2;
	for (uint64_t l = 20; l < 400; l++) {
		gardes_budget(l, 18, &gardes, &clients);
		gardes_budget(l + 1, 18, &g2, &c2);
		VERIFIE(c2 >= clients && c2 <= clients + 1 && g2 >= gardes && g2 <= gardes + 1);
	}
	gardes_budget(0, 18, &gardes, &clients); // limite inconnue : pas de plafond automatique
	VERIFIE_ENTIERS(gardes, GARDES_MAX);
	VERIFIE_ENTIERS(clients, 0);
}

int main(void) // nodiscard: non, point d'entrée du programme d'essai
{
	ESSAI(essai_une_par_cle);
	ESSAI(essai_budget);
	ESSAI(essai_retrait_sans_trou);
	ESSAI(essai_fin);
	ESSAI(essai_budget_descripteurs);
	return harnais_bilan();
}
