/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases proxy absentes de la table des sources (src/bases_absentes.c, propre au hub C) : défauts
 * (entrées relayées non enregistrées, 7 jours), lecture du réglage (types, bornes, doublons, texte
 * illisible, octet nul, taille), bornes de la durée, décalage de l'horloge d'essai, et accord des
 * défauts écrits dans la requête SQL de mh-poller avec ceux du C.
 */
#include <stdio.h>
#include <string.h>

#include "bases_absentes.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lire(const char *s, mh_ba_reglage *g)
{
	return mh_ba_lire(s, strlen(s), g);
}

int main(void)
{
	mh_ba_reglage g = mh_ba_defaut();
	CHECK(!g.relayees && g.jours == 7 && g.fermer_alertes);
	/* objets lisibles */
	CHECK(lire("{}", &g) && !g.relayees && g.jours == 7);
	CHECK(lire("{\"relayees\": true}", &g) && g.relayees && g.jours == 7);
	CHECK(lire("{\"relayees\": false, \"absence_jours\": 1}", &g) && !g.relayees && g.jours == 1);
	CHECK(lire("{\"absence_jours\": 365}", &g) && g.jours == 365);
	CHECK(lire("{\"relayees\": true, \"absence_jours\": 30, \"autre\": [1]}", &g) && g.relayees && g.jours == 30);
	CHECK(lire("{\"fermer_alertes\": false}", &g) && !g.fermer_alertes && !g.relayees && g.jours == 7);
	CHECK(lire("{\"fermer_alertes\": true, \"relayees\": true}", &g) && g.fermer_alertes && g.relayees);
	/* champ d'un autre type ou hors bornes : défaut */
	CHECK(lire("{\"fermer_alertes\": 0}", &g) && g.fermer_alertes);
	CHECK(lire("{\"fermer_alertes\": \"false\"}", &g) && g.fermer_alertes);
	CHECK(lire("{\"fermer_alertes\": null}", &g) && g.fermer_alertes);
	CHECK(lire("{\"relayees\": \"true\"}", &g) && !g.relayees);
	CHECK(lire("{\"relayees\": 1}", &g) && !g.relayees);
	CHECK(lire("{\"relayees\": null}", &g) && !g.relayees);
	CHECK(lire("{\"absence_jours\": 0}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": 366}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": -3}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": 7.5}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": 3.0}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": \"3\"}", &g) && g.jours == 7);
	CHECK(lire("{\"absence_jours\": 9223372036854775807}", &g) && g.jours == 7);
	/* illisible : faux et défauts */
	g = (mh_ba_reglage){.relayees = true, .jours = 2, .fermer_alertes = false};
	CHECK(!lire("", &g) && !g.relayees && g.jours == 7 && g.fermer_alertes);
	CHECK(!lire("[]", &g) && g.jours == 7);
	CHECK(!lire("true", &g));
	CHECK(!lire("{\"relayees\": true", &g) && !g.relayees);
	CHECK(!lire("{\"relayees\": true, \"relayees\": false}", &g) && !g.relayees); /* doublon */
	CHECK(!mh_ba_lire(nullptr, 0, &g) && g.jours == 7);
	CHECK(!mh_ba_lire("{\"relayees\": true}\0x", 20, &g) && !g.relayees); /* octet nul */
	CHECK(mh_ba_lire("{\"relayees\": true}xyz", 18, &g) && g.relayees);    /* n octets seulement */
	{
		static char grand[MH_BA_MAX + 2];
		memset(grand, ' ', sizeof grand - 1);
		grand[0] = '{';
		grand[MH_BA_MAX] = '}';
		CHECK(mh_ba_lire(grand, MH_BA_MAX + 1, &g) == false); /* trop long */
		CHECK(mh_ba_lire(grand + MH_BA_MAX - 1, 2, &g) == false);
		grand[MH_BA_MAX - 1] = '}';
		CHECK(mh_ba_lire(grand, MH_BA_MAX, &g) == true);
	}
	/* bornes */
	CHECK(!mh_ba_jours_ok(0) && mh_ba_jours_ok(1) && mh_ba_jours_ok(365) && !mh_ba_jours_ok(366));
	CHECK(!mh_ba_jours_ok(-1) && !mh_ba_jours_ok(INT64_MIN) && !mh_ba_jours_ok(INT64_MAX));
	/* horloge d'essai */
	CHECK(mh_ba_decalage(nullptr) == 0 && mh_ba_decalage("") == 0);
	CHECK(mh_ba_decalage("691200") == 691200);
	CHECK(mh_ba_decalage("-60") == -60);
	CHECK(mh_ba_decalage("315576000") == 315576000 && mh_ba_decalage("315576001") == 0);
	CHECK(mh_ba_decalage("-315576001") == 0);
	CHECK(mh_ba_decalage("12a") == 0 && mh_ba_decalage("1e3") == 0 && mh_ba_decalage("abc") == 0);
	CHECK(mh_ba_decalage("99999999999999999999999") == 0); /* dépassement */
	/* Les défauts et les bornes écrits dans la requête de mh-poller sont ceux du C. */
	CHECK(strstr(MH_BA_SQL_REGLAGE, "WHERE j BETWEEN 1 AND 365), 7)") != nullptr);
	CHECK(MH_BA_JOURS_MIN == 1 && MH_BA_JOURS_MAX == 365 && MH_BA_JOURS_DEFAUT == 7);
	CHECK(strstr(MH_BA_SQL_REGLAGE, "'object'), false)") != nullptr);
	CHECK(strstr(MH_BA_SQL_ABSENTE("b"), "ba_.mountpoint = b.mountpoint") != nullptr);
	CHECK(strstr(MH_BA_SQL_FERMER_ALERTES, "AND jsonb_typeof(s.value) = 'object'), true)") != nullptr);
	printf("test_bases_absentes : %d contrôles, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
