/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Validation des bases (src/bases_validation.c, propre au hub C) : table complète des passages
 * entre les cinq états, avec et sans l'action de validation, pour chaque état d'avant la pause
 * (inconnu compris), et état rendu par la remise en service.
 */
#include <stdio.h>
#include <string.h>

#include "bases_validation.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const char *const ETATS[5] = {"validation", "active", "degraded", "quarantine", "archived"};
/* États d'avant la pause : inconnu (nul), puis chacun des états de service. */
static const char *const AVANT[4] = {nullptr, "validation", "active", "degraded"};

static bool eq(const char *a, const char *b)
{
	return a == b || (a && b && !strcmp(a, b));
}

static bool service(const char *s)
{
	return eq(s, "active") || eq(s, "degraded");
}

static bool pause(const char *s)
{
	return eq(s, "quarantine") || eq(s, "archived");
}

int main(void)
{
	/* Table complète, écrite indépendamment des règles du module. */
	for (int i = 0; i < 5; i++)
		for (int a = 0; a < 4; a++)
			for (int j = 0; j < 5; j++)
				for (int pv = 0; pv < 2; pv++) {
					const char *cur = ETATS[i], *av = AVANT[a], *cib = ETATS[j];
					bool validee = service(cur) || (pause(cur) && service(av));
					bool permis = !service(cib) || validee ||
						      (eq(cur, "validation") && eq(cib, "active") && pv);
					const char *r = mh_bases_transition_refus(cur, av, cib, pv);
					CHECK((r == nullptr) == permis);
					if (r == nullptr && !permis)
						fprintf(stderr, "  %s (avant %s) → %s, valider=%d\n", cur, av ? av : "?",
							cib, pv);
					CHECK(mh_bases_validee(cur, av) == validee);
				}

	/* Le défaut de l'audit : à valider, en pause, remise en service directe « active ». */
	CHECK(mh_bases_transition_refus("quarantine", "validation", "active", true) != nullptr);
	CHECK(mh_bases_transition_refus("quarantine", nullptr, "active", true) != nullptr);
	CHECK(mh_bases_transition_refus("archived", "validation", "degraded", true) != nullptr);
	CHECK(mh_bases_transition_refus("quarantine", "validation", "validation", false) == nullptr);
	/* Validation : seulement depuis « à valider », vers « active », par l'équipe. */
	CHECK(mh_bases_transition_refus("validation", nullptr, "active", true) == nullptr);
	CHECK(mh_bases_transition_refus("validation", nullptr, "active", false) != nullptr);
	CHECK(mh_bases_transition_refus("validation", nullptr, "degraded", true) != nullptr);
	/* Base validée : la remise en service rend l'état d'avant. */
	CHECK(mh_bases_transition_refus("quarantine", "active", "active", false) == nullptr);
	CHECK(mh_bases_transition_refus("archived", "degraded", "active", false) == nullptr);
	/* États inconnus ou nuls : jamais validés. */
	CHECK(mh_bases_transition_refus("autre", nullptr, "active", true) != nullptr);
	CHECK(mh_bases_transition_refus(nullptr, nullptr, "active", true) != nullptr);
	CHECK(mh_bases_transition_refus("quarantine", "autre", "active", true) != nullptr);
	CHECK(!mh_bases_validee(nullptr, nullptr));

	/* Remise en service. */
	CHECK(mh_bases_reprise("active", "active") == nullptr);
	CHECK(mh_bases_reprise("validation", nullptr) == nullptr);
	CHECK(mh_bases_reprise("degraded", nullptr) == nullptr);
	CHECK(eq(mh_bases_reprise("quarantine", "active"), "active"));
	CHECK(eq(mh_bases_reprise("quarantine", "degraded"), "degraded"));
	CHECK(eq(mh_bases_reprise("archived", "active"), "active"));
	CHECK(eq(mh_bases_reprise("quarantine", "validation"), "validation"));
	CHECK(eq(mh_bases_reprise("archived", nullptr), "validation"));
	CHECK(eq(mh_bases_reprise("quarantine", "autre"), "validation"));
	/* Ce que rend la reprise est toujours permis, sans l'action de validation. */
	for (int i = 3; i < 5; i++)
		for (int a = 0; a < 4; a++)
			CHECK(mh_bases_transition_refus(ETATS[i], AVANT[a], mh_bases_reprise(ETATS[i], AVANT[a]), false) ==
			      nullptr);
	CHECK(mh_bases_en_pause("quarantine") && mh_bases_en_pause("archived") && !mh_bases_en_pause("active") &&
	      !mh_bases_en_pause(nullptr));

	printf("test_bases_validation : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
