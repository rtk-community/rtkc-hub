/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Copyright (C) 2026 RTK Community */
#define _POSIX_C_SOURCE 200809L
/*
 * Banc WebAssembly : plus petit programme qui charge regle.wasm et l'appelle une fois. Construit
 * avec chaque moteur, durci et dépouillé (strip) comme le binaire du caster : la différence de
 * taille avec la variante « natif » est ce que le moteur ajoute au binaire.
 */
#include "moteur.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) /* nodiscard: non, point d'entrée du programme */
{
	static uint8_t octets[65536];
	if (argc != 2)
		return 2;
	FILE *f = fopen(argv[1], "rb");
	if (f == NULL)
		return 1;
	size_t n = fread(octets, 1, sizeof octets, f);
	fclose(f);
	char err[128];
	const struct bornes b = { .pages_max = 2, .pile = 16384, .instructions = 1000000 };
	if (moteur_demarrer() != 0)
		return 1;
	struct module *m = module_charger(octets, n, err, sizeof err);
	struct instance *i = m != NULL ? instance_creer(m, &b, err, sizeof err) : NULL;
	struct fonction *t = i != NULL ? instance_fonction(i, "regle_tampon") : NULL;
	struct fonction *g = i != NULL ? instance_fonction(i, "acces") : NULL;
	int32_t d = 0, r = -1;
	int ok = t != NULL && g != NULL && instance_appeler(i, t, 0, NULL, &d, err, sizeof err) == 0;
	uint8_t *p = ok ? instance_adresse(i, (uint32_t)d, 24) : NULL;
	if (p != NULL) {
		memcpy(p, "rover1CT01192.0.2.10", 20);
		const int32_t a[3] = { 6, 4, 10 };
		ok = instance_appeler(i, g, 3, a, &r, err, sizeof err) == 0;
	}
	printf("%s : %s\n", moteur_nom(), ok && r == 1 ? "règle appelée" : err);
	instance_liberer(i);
	module_liberer(m);
	moteur_arreter();
	return ok && r == 1 ? 0 : 1;
}
