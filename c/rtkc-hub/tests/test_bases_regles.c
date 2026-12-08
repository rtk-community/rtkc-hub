/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Règles automatiques des bases (src/bases_regles.c, propre au hub C) : codes dans l'ordre de la
 * page, recherche d'un code (longueur exacte, casse, octet nul), masque des règles coupées, seuil
 * d'altitude (bornes, valeurs non finies), situations qui lèvent la règle « mer ».
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "bases_regles.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

int main(void)
{
	static const char *const attendus[MH_BR_N] = {"muette", "deplacee", "hors_plaque", "altitude", "mobile", "mer"};
	for (int i = 0; i < MH_BR_N; i++) {
		CHECK(!strcmp(MH_BR_CODES[i], attendus[i]));
		CHECK(mh_br_indice(attendus[i], strlen(attendus[i])) == i);
	}
	CHECK(mh_br_indice(nullptr, 0) == -1);
	CHECK(mh_br_indice("", 0) == -1);
	CHECK(mh_br_indice("Muette", 6) == -1);
	CHECK(mh_br_indice("muett", 5) == -1);
	CHECK(mh_br_indice("muettes", 7) == -1);
	CHECK(mh_br_indice("muette", 5) == -1);         /* longueur exacte */
	CHECK(mh_br_indice("mer\0x", 5) == -1);         /* octet nul */
	CHECK(mh_br_indice("merx", 3) == 5);            /* n octets seulement */
	CHECK(mh_br_indice(" mer", 4) == -1);
	/* Masque : bit i = règle i coupée ; code inconnu jamais coupé. */
	CHECK(!mh_br_coupe(0, "muette"));
	CHECK(mh_br_coupe(1u, "muette"));
	CHECK(!mh_br_coupe(1u, "deplacee"));
	CHECK(mh_br_coupe(1u << 5, "mer"));
	CHECK(mh_br_coupe(0x3fu, "hors_plaque"));
	CHECK(!mh_br_coupe(0xffffffffu, "inconnue"));
	CHECK(!mh_br_coupe(0xffffffffu, nullptr));
	/* Altitude : strictement plus de 50 m, dans les deux sens. */
	CHECK(!mh_br_altitude_hors(0.0));
	CHECK(!mh_br_altitude_hors(50.0));
	CHECK(!mh_br_altitude_hors(-50.0));
	CHECK(mh_br_altitude_hors(50.001));
	CHECK(mh_br_altitude_hors(-1404.0));
	CHECK(!mh_br_altitude_hors(NAN));
	CHECK(!mh_br_altitude_hors(INFINITY));
	CHECK(!mh_br_altitude_hors(-INFINITY));
	CHECK(MH_BR_MUETTE_S == 1800.0);
	/* Mer : seules « en mer » (plateforme) et « mobile » (navire) déclarent la base. */
	CHECK(mh_br_mer_declaree("offshore"));
	CHECK(mh_br_mer_declaree("mobile"));
	CHECK(!mh_br_mer_declaree("coast"));
	CHECK(!mh_br_mer_declaree("roof"));
	CHECK(!mh_br_mer_declaree(""));
	CHECK(!mh_br_mer_declaree(nullptr));
	CHECK(!mh_br_mer_declaree("Offshore"));
	printf("test_bases_regles : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
