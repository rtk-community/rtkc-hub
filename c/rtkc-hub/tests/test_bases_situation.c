/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Situation de l'antenne (src/bases_situation.c, propre au hub C) : liste fermée, codes exacts, et
 * mêmes codes que la contrainte de la migration 0121.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_situation.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static int code(const char *s)
{
	return mh_situation_code(s, strlen(s));
}

int main(int argc, char **argv)
{
	CHECK(code("roof") == 0);
	CHECK(code("ground_mast") == 1);
	CHECK(code("pylon") == 2);
	CHECK(code("coast") == 3);
	CHECK(code("mountain") == 4);
	CHECK(code("offshore") == 5);
	CHECK(code("mobile") == 6);
	CHECK(code("") == -1);
	CHECK(code("Roof") == -1);
	CHECK(code("roof ") == -1);
	CHECK(code("toit") == -1);
	CHECK(code("mobilee") == -1);
	CHECK(mh_situation_code("roofx", 4) == 0); /* longueur donnée, pas de terminaison exigée */
	CHECK(mh_situation_code("ro\0f", 4) == -1);
	CHECK(mh_situation_code(nullptr, 0) == -1);
	for (int i = 0; i < MH_SITUATIONS_N; i++)
		CHECK(code(mh_situations[i]) == i);
	/* Chaque code figure dans la contrainte de la migration (chemin passé en argument). */
	if (argc > 1) {
		FILE *f = fopen(argv[1], "r");
		CHECK(f != nullptr);
		if (f) {
			char sql[4096];
			size_t n = fread(sql, 1, sizeof sql - 1, f);
			sql[n] = 0;
			fclose(f);
			for (int i = 0; i < MH_SITUATIONS_N; i++) {
				char q[32];
				snprintf(q, sizeof q, "'%s'", mh_situations[i]);
				CHECK(strstr(sql, q) != nullptr);
			}
		}
	}
	printf("bases_situation : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
