// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "harnais.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int nb_essais;
static int nb_essais_rates;
static int nb_verifications;
static int nb_echecs;
static int echecs_avant_essai;

void harnais_verifier(bool condition, const char *texte, const char *fichier, int ligne)
{
	nb_verifications++;
	if (!condition) {
		nb_echecs++;
		fprintf(stderr, "%s:%d: ÉCHEC : %s\n", fichier, ligne, texte);
	}
}

void harnais_verifier_chaines(const char *obtenu, const char *attendu, const char *texte,
			      const char *fichier, int ligne)
{
	bool egal = obtenu != nullptr && attendu != nullptr ? strcmp(obtenu, attendu) == 0 : obtenu == attendu;
	harnais_verifier(egal, texte, fichier, ligne);
	if (!egal) {
		fprintf(stderr, "    obtenu  : %s\n    attendu : %s\n", obtenu ? obtenu : "(nul)",
			attendu ? attendu : "(nul)");
	}
}

void harnais_verifier_entiers(long long obtenu, long long attendu, const char *texte,
			      const char *fichier, int ligne)
{
	harnais_verifier(obtenu == attendu, texte, fichier, ligne);
	if (obtenu != attendu) {
		fprintf(stderr, "    obtenu  : %lld\n    attendu : %lld\n", obtenu, attendu);
	}
}

void harnais_lancer(const char *nom, void (*essai)(void))
{
	nb_essais++;
	echecs_avant_essai = nb_echecs;
	essai();
	if (nb_echecs != echecs_avant_essai) {
		nb_essais_rates++;
		fprintf(stderr, "  essai raté : %s\n", nom);
	}
}

[[nodiscard]] int harnais_bilan(void)
{
	printf("%d essai(s) dont %d raté(s), %d vérification(s), %d échec(s)\n", nb_essais, nb_essais_rates,
	       nb_verifications, nb_echecs);
	return nb_echecs == 0 ? 0 : 1;
}

[[nodiscard]] char *harnais_lire_fichier(const char *chemin, size_t *taille)
{
	enum { MAX = 4 * 1024 * 1024 };
	FILE *f = fopen(chemin, "rb");
	char *tampon = nullptr;
	*taille = 0;
	if (f == nullptr) {
		harnais_verifier(false, chemin, __FILE__, __LINE__);
		return nullptr;
	}
	tampon = malloc(MAX);
	if (tampon != nullptr) {
		*taille = fread(tampon, 1, MAX, f);
	}
	fclose(f);
	harnais_verifier(tampon != nullptr && *taille < MAX, "lecture de fichier d'essai", __FILE__, __LINE__);
	return tampon;
}
