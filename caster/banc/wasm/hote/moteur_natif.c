/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Banc WebAssembly : référence sans moteur. Les modules regle.c et filtre.c sont compilés en
 * natif et liés au banc ; aucun bac à sable, aucune borne. Sert seulement à situer le coût des
 * moteurs (temps par appel).
 */
#include "moteur.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

[[nodiscard]] uintptr_t regle_tampon(void);
[[nodiscard]] int32_t acces(int32_t lc, int32_t lm, int32_t li);
[[nodiscard]] uintptr_t filtre_tampon(void);
[[nodiscard]] int32_t filtre(int32_t n);

enum { REGLE_TAMPON = 1, ACCES, FILTRE_TAMPON, FILTRE };

struct module {
	int vide;
};

struct instance {
	uint8_t *tampon;
};

/* Les « fonctions » sont des numéros déguisés en pointeurs, jamais déréférencés. */
static const char numeros[5];

[[nodiscard]] const char *moteur_nom(void)
{
	return "natif (référence, sans bac à sable)";
}

[[nodiscard]] const char *moteur_plafond(void)
{
	return "aucun";
}

[[nodiscard]] int moteur_borne_le_temps(void)
{
	return 0;
}

[[nodiscard]] int moteur_demarrer(void)
{
	return 0;
}

void moteur_arreter(void)
{
}

[[nodiscard]] struct module *module_charger(const uint8_t *octets, size_t n, char *err, size_t nerr)
{
	(void)octets;
	(void)n;
	struct module *m = calloc(1, sizeof *m);
	if (m == NULL)
		snprintf(err, nerr, "mémoire");
	return m;
}

void module_liberer(struct module *m)
{
	free(m);
}

[[nodiscard]] struct instance *instance_creer(struct module *m, const struct bornes *b, char *err, size_t nerr)
{
	(void)m;
	(void)b;
	struct instance *i = calloc(1, sizeof *i);
	if (i == NULL)
		snprintf(err, nerr, "mémoire");
	return i;
}

void instance_liberer(struct instance *i)
{
	free(i);
}

void instance_regler_plafond(struct instance *i, int32_t plafond)
{
	(void)i;
	(void)plafond;
}

[[nodiscard]] struct fonction *instance_fonction(struct instance *i, const char *nom)
{
	(void)i;
	int k = strcmp(nom, "regle_tampon") == 0  ? REGLE_TAMPON :
		strcmp(nom, "acces") == 0         ? ACCES :
		strcmp(nom, "filtre_tampon") == 0 ? FILTRE_TAMPON :
		strcmp(nom, "filtre") == 0        ? FILTRE :
						    0;
	return k == 0 ? NULL : (struct fonction *)(uintptr_t)&numeros[k];
}

[[nodiscard]] int instance_appeler(struct instance *i, struct fonction *f, int nargs, const int32_t *args, int32_t *resultat,
		     char *err, size_t nerr)
{
	(void)nargs;
	ptrdiff_t k = (const char *)(uintptr_t)f - numeros;
	switch (k) {
	case REGLE_TAMPON:
		i->tampon = (uint8_t *)regle_tampon();
		*resultat = 0;
		return 0;
	case FILTRE_TAMPON:
		i->tampon = (uint8_t *)filtre_tampon();
		*resultat = 0;
		return 0;
	case ACCES:
		*resultat = acces(args[0], args[1], args[2]);
		return 0;
	case FILTRE:
		*resultat = filtre(args[0]);
		return 0;
	default:
		snprintf(err, nerr, "fonction inconnue");
		return -1;
	}
}

[[nodiscard]] uint8_t *instance_adresse(struct instance *i, uint32_t decalage, uint32_t n)
{
	if (i->tampon == NULL || decalage != 0 || n > 2048)
		return NULL;
	return i->tampon;
}
