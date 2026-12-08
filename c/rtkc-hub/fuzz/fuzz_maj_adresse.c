/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de l'analyse des adresses de mise à jour (src/maj_adresse.c). Le premier octet choisit
 * les options, le reste est l'adresse, octets quelconques, copiée dans un tampon de taille exacte
 * (ASan voit toute lecture au-delà). Ce qui doit toujours tenir, sinon le programme s'arrête :
 *   - refus : la sortie est entièrement à zéro ;
 *   - accord : la forme unique commence par « https:// », ne contient ni « @ », ni « ? », ni
 *     « # », ni « \ », ni « % », ni octet hors de l'ASCII imprimable, finit par « / », dépasse
 *     l'entrée de deux octets au plus ; l'hôte et le chemin s'y retrouvent ; le port n'est jamais nul ;
 *   - la forme unique, analysée à nouveau avec les mêmes options, rend exactement la même sortie ;
 *   - une adresse acceptée sans option l'est aussi avec toutes les options, à l'identique ;
 *   - une adresse refusée avec toutes les options l'est aussi sans option.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "maj_adresse.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Arrêt à la première règle rompue, avec sa ligne (jamais l'adresse elle-même). */
#define exiger(vrai)                                                                               \
	do {                                                                                       \
		if (!(vrai)) {                                                                     \
			fprintf(stderr, "règle rompue, ligne %d : %s\n", __LINE__, #vrai);         \
			abort();                                                                   \
		}                                                                                  \
	} while (0)

static bool tout_zero(const struct mh_maj_adresse *a)
{
	const unsigned char *p = (const unsigned char *)a;
	for (size_t i = 0; i < sizeof *a; i++)
		if (p[i])
			return false;
	return true;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size == 0)
		return 0;
	unsigned options = data[0] & 3u;
	size_t n = size - 1;
	char *s = malloc(n ? n : 1);
	if (!s)
		return 0;
	if (n)
		memcpy(s, data + 1, n);

	static struct mh_maj_adresse a, b, c;
	memset(&a, 0x5a, sizeof a);
	enum mh_maj_adr_code r = mh_maj_adresse_analyser(s, n, options, &a);
	exiger(r >= MH_MAJ_ADR_OK && r < MH_MAJ_ADR_NB_CODES);
	exiger(mh_maj_adresse_raison(r) != nullptr);

	const unsigned TOUT = MH_MAJ_ADR_BOUCLE_LOCALE | MH_MAJ_ADR_RESEAU_PRIVE;
	enum mh_maj_adr_code r_tout = mh_maj_adresse_analyser(s, n, TOUT, &b);
	enum mh_maj_adr_code r_rien = mh_maj_adresse_analyser(s, n, 0, &c);
	if (r_rien == MH_MAJ_ADR_OK) {
		exiger(r_tout == MH_MAJ_ADR_OK && r == MH_MAJ_ADR_OK);
		exiger(memcmp(&b, &c, sizeof b) == 0 && memcmp(&a, &c, sizeof a) == 0);
	}
	if (r_tout != MH_MAJ_ADR_OK)
		exiger(r != MH_MAJ_ADR_OK && r_rien != MH_MAJ_ADR_OK);

	if (r != MH_MAJ_ADR_OK) {
		exiger(tout_zero(&a));
		free(s);
		return 0;
	}

	size_t ln = strnlen(a.norme, sizeof a.norme);
	/* Au plus deux octets de plus que l'entrée : le « / » final, et un « :: » qui ne remplaçait
	 * qu'un seul groupe, récrit « :0: » (RFC 5952). */
	exiger(ln < sizeof a.norme && ln >= 12 && ln <= n + 2 && ln <= MH_MAJ_ADR_MAX);
	exiger(memcmp(a.norme, "https://", 8) == 0);
	exiger(a.norme[ln - 1] == '/');
	for (size_t i = 0; i < ln; i++) {
		unsigned char ch = (unsigned char)a.norme[i];
		exiger(ch > 0x20 && ch < 0x7f);
		exiger(ch != '@' && ch != '?' && ch != '#' && ch != '\\' && ch != '%');
		exiger(!(ch >= 'A' && ch <= 'Z') || i >= 8 + strlen(a.hote));
	}
	exiger(a.port != 0);
	exiger(a.genre == MH_MAJ_ADR_NOM || a.genre == MH_MAJ_ADR_IPV4 || a.genre == MH_MAJ_ADR_IPV6);
	size_t lh = strnlen(a.hote, sizeof a.hote), lc = strnlen(a.chemin, sizeof a.chemin);
	exiger(lh > 0 && lh < sizeof a.hote && lc > 0 && lc < sizeof a.chemin);
	exiger(a.chemin[0] == '/' && a.chemin[lc - 1] == '/');
	exiger(strstr(a.chemin, "//") == nullptr && strstr(a.chemin, "/../") == nullptr &&
	       strstr(a.chemin, "/./") == nullptr);
	exiger(ln > lc && strcmp(a.norme + ln - lc, a.chemin) == 0);
	exiger(strstr(a.norme, a.hote) == a.norme + 8 + (a.genre == MH_MAJ_ADR_IPV6 ? 1 : 0));
	if (a.genre == MH_MAJ_ADR_IPV6)
		exiger(a.norme[8] == '[' && a.norme[9 + lh] == ']');
	else
		exiger(strchr(a.hote, ':') == nullptr && strchr(a.hote, '[') == nullptr);

	enum mh_maj_adr_code r2 = mh_maj_adresse_analyser(a.norme, ln, options, &b);
	exiger(r2 == MH_MAJ_ADR_OK);
	exiger(memcmp(&a, &b, sizeof a) == 0);

	free(s);
	return 0;
}
