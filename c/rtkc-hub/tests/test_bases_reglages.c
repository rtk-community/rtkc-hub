/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages des données des bases (src/bases_reglages.c, propre au hub C) : tout désactivé par
 * défaut, document illisible = tout désactivé, seul `true` active.
 */
#include <stdio.h>
#include <string.h>

#include "bases_reglages.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lire(const char *s, mh_bases_reglages *r)
{
	return mh_bases_reglages_lire(s, strlen(s), r);
}

int main(void)
{
	mh_bases_reglages r = {.journal = true};
	CHECK(lire("{}", &r) && !r.journal); /* absent : désactivé */
	CHECK(lire("{\"journal\":true}", &r) && r.journal);
	CHECK(lire("{\"journal\":false}", &r) && !r.journal);
	CHECK(lire("{\"journal\":1}", &r) && !r.journal);      /* seul true active */
	CHECK(lire("{\"journal\":\"true\"}", &r) && !r.journal);
	CHECK(lire("{\"journal\":null}", &r) && !r.journal);
	CHECK(lire("{\"autre\":true,\"journal\":true}", &r) && r.journal); /* clé inconnue ignorée */
	/* « Prévenir le propriétaire » : indépendant du journal, désactivé par défaut. */
	CHECK(lire("{\"journal\":true}", &r) && !r.notify_owner);
	CHECK(lire("{\"notify_owner\":true}", &r) && r.notify_owner && !r.journal);
	CHECK(lire("{\"notify_owner\":\"true\",\"journal\":true}", &r) && !r.notify_owner && r.journal);
	r.notify_owner = true;
	CHECK(!lire("{\"notify_owner\":true,\"notify_owner\":true}", &r) && !r.notify_owner);
	r.journal = true;
	CHECK(!lire("", &r) && !r.journal); /* illisible : tout désactivé */
	r.journal = true;
	CHECK(!lire("[true]", &r) && !r.journal);
	CHECK(!lire("true", &r) && !r.journal);
	CHECK(!lire("{\"journal\":true", &r) && !r.journal);
	CHECK(!lire("{\"journal\":true,\"journal\":false}", &r) && !r.journal); /* clé en double */
	r.journal = true;
	CHECK(!mh_bases_reglages_lire(nullptr, 0, &r) && !r.journal);
	/* Trop long : jamais lu. */
	char grand[MH_BASES_REGLAGES_MAX + 64];
	memset(grand, ' ', sizeof grand);
	memcpy(grand, "{\"journal\":true}", 16);
	CHECK(mh_bases_reglages_lire(grand, MH_BASES_REGLAGES_MAX, &r) && r.journal);
	CHECK(!mh_bases_reglages_lire(grand, MH_BASES_REGLAGES_MAX + 1, &r) && !r.journal);
	printf("bases_reglages : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
