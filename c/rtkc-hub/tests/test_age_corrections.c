/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Âge des corrections vu par les rovers (src/age_corrections.c, propre au hub C) : lecture du
 * réglage, éteint par défaut, toute valeur douteuse refusée (le réglage reste alors éteint). Le
 * côté base (médianes, relevé horaire, purge à 182 jours, effacement à l'extinction) est essayé par
 * tools/essai_age_corrections.py et la ligne corr_age_hourly de tools/essai_conservation.py.
 */
#include <stdio.h>
#include <string.h>

#include "age_corrections.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, bool *a)
{
	return mh_agec_reglage_lire(s, strlen(s), a);
}

int main(void)
{
	bool a = false;
	CHECK(lit("{\"enabled\": true}", &a) && a);
	CHECK(lit("{\"enabled\":false}", &a) && !a);
	CHECK(lit(" { \"enabled\" : true , \"autre\" : [1] } ", &a) && a);
	const char *mauvais[] = {"",
				 "{}",
				 "[]",
				 "true",
				 "null",
				 "{\"enabled\": 1}",
				 "{\"enabled\": \"true\"}",
				 "{\"enabled\": null}",
				 "{\"Enabled\": true}",
				 "{\"enabled\": true, \"enabled\": false}",
				 "{\"enabled\": true",
				 "{\"enabled\": true}x"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		a = true;
		CHECK(!lit(mauvais[i], &a) && a); /* refusé, valeur inchangée */
	}
	CHECK(!mh_agec_reglage_lire("{\"enabled\": true}\0", 18, &a));
	CHECK(!mh_agec_reglage_lire(nullptr, 0, &a));
	/* Taille : MH_AGEC_REGLAGE_MAX octets au plus. */
	char g[MH_AGEC_REGLAGE_MAX + 2];
	memset(g, ' ', sizeof g);
	memcpy(g, "{\"enabled\": true}", 17);
	CHECK(mh_agec_reglage_lire(g, MH_AGEC_REGLAGE_MAX, &a) && a);
	CHECK(!mh_agec_reglage_lire(g, MH_AGEC_REGLAGE_MAX + 1, &a));
	CHECK(!strcmp(MH_AGEC_CLE, "bases:age_corrections"));
	printf("test_age_corrections : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
