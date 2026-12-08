/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des envois des notifications d'alerte (src/alertes_envois.c, propre au hub C) : durée
 * gardée de 1 à 182 jours, 90 par défaut, jamais plus que le plafond de conservation ; noms des
 * canaux en base ; réglage lu strictement.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "alertes_envois.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, int32_t *j)
{
	return mh_envois_reglage_lire(s, strlen(s), j);
}

int main(void)
{
	CHECK(MH_ENVOIS_DEFAUT_JOURS == 90 && MH_ENVOIS_MIN_JOURS == 1 && MH_ENVOIS_MAX_JOURS == 182);
	CHECK(!mh_envois_jours_valides(0));
	CHECK(mh_envois_jours_valides(1));
	CHECK(mh_envois_jours_valides(182));
	CHECK(!mh_envois_jours_valides(183));
	CHECK(!mh_envois_jours_valides(-1));
	CHECK(!mh_envois_jours_valides(INT64_MAX));
	/* sans réglage : 90 ; réglage valable : lui ; hors bornes : 90 */
	CHECK(mh_envois_jours(0, 182) == 90);
	CHECK(mh_envois_jours(30, 182) == 30);
	CHECK(mh_envois_jours(1, 182) == 1);
	CHECK(mh_envois_jours(182, 182) == 182);
	CHECK(mh_envois_jours(183, 182) == 90);
	CHECK(mh_envois_jours(-4, 182) == 90);
	CHECK(mh_envois_jours(INT64_MIN, 182) == 90);
	/* plafond de conservation plus bas : il l'emporte */
	CHECK(mh_envois_jours(0, 60) == 60);
	CHECK(mh_envois_jours(120, 60) == 60);
	CHECK(mh_envois_jours(30, 60) == 30);
	CHECK(mh_envois_jours(182, 1) == 1);
	CHECK(mh_envois_jours(0, 0) == 90); /* plafond invalide : ignoré */
	CHECK(!strcmp(mh_envoi_canal_nom(MH_ENVOI_COURRIEL), "email"));
	CHECK(!strcmp(mh_envoi_canal_nom(MH_ENVOI_TELEGRAM), "telegram"));
	CHECK(!strcmp(mh_envoi_canal_nom(MH_ENVOI_WEBHOOK), "webhook"));
	int32_t j = -7;
	CHECK(lit("{\"jours\": 90}", &j) && j == 90);
	CHECK(lit("{\"jours\": 1}", &j) && j == 1);
	CHECK(lit("{\"jours\": 182}", &j) && j == 182);
	j = -7;
	const char *mauvais[] = {"{\"jours\": 183}", "{\"jours\": 0}", "{\"jours\": \"90\"}", "{\"jours\": 90.5}", "{}", "",
				 "null", "{\"days\": 90}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!lit(mauvais[i], &j) && j == -7);
	printf("test_alertes_envois : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
