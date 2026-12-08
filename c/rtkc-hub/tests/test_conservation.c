/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durées de conservation (src/conservation.c, propre au hub C) : plafond dur de 182 jours, jamais
 * 183, appliqué après le facteur 4 ; réglage du back-office à la baisse seulement.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "conservation.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define DUREES(r, reg, pl, se, lo, ram)                                                            \
	do {                                                                                       \
		mh_conservation c_;                                                                \
		mh_conservation_calculer((r), (reg), &c_);                                         \
		CHECK(c_.plafond == (pl) && c_.series == (se) && c_.longues == (lo) &&             \
		      c_.r_ramenee == (ram));                                                      \
	} while (0)

static void durees(void)
{
	CHECK(MH_CONSERVATION_MAX_JOURS == 182);
	/* sans réglage : plafond 182 */
	DUREES(30, 0, 182, 30, 120, false);
	DUREES(1, 0, 182, 1, 4, false);
	DUREES(45, 0, 182, 45, 180, false);
	DUREES(46, 0, 182, 46, 182, false); /* 4 × 46 = 184 : ramené à 182, jamais 183 */
	DUREES(100, 0, 182, 100, 182, false);
	DUREES(182, 0, 182, 182, 182, false);
	DUREES(183, 0, 182, 182, 182, true);
	DUREES(500, 0, 182, 182, 182, true);
	DUREES(INT64_MAX, 0, 182, 182, 182, true);
	/* R invalide : séries refusées, plafond intact */
	DUREES(0, 0, 182, 0, 0, false);
	DUREES(-5, 0, 182, 0, 0, false);
	DUREES(INT64_MIN, 0, 182, 0, 0, false);
	/* réglage du back-office : à la baisse seulement */
	DUREES(100, 60, 60, 60, 60, false);
	DUREES(30, 60, 60, 30, 60, false);
	DUREES(10, 60, 60, 10, 40, false);
	DUREES(30, 1, 1, 1, 1, false);
	DUREES(30, 182, 182, 30, 120, false);
	DUREES(0, 60, 60, 0, 0, false);
	DUREES(500, 60, 60, 60, 60, true);
	/* réglage hors bornes : ignoré (plafond dur) */
	DUREES(30, 183, 182, 30, 120, false);
	DUREES(30, -1, 182, 30, 120, false);
	DUREES(30, INT64_MAX, 182, 30, 120, false);
	CHECK(!mh_conservation_jours_valides(0));
	CHECK(mh_conservation_jours_valides(1));
	CHECK(mh_conservation_jours_valides(182));
	CHECK(!mh_conservation_jours_valides(183));
	CHECK(!mh_conservation_jours_valides(-1));
}

static bool lit(const char *s, int32_t *j)
{
	return mh_conservation_reglage_lire(s, strlen(s), j);
}

static void reglage(void)
{
	int32_t j = -7;
	CHECK(lit("{\"jours\": 60}", &j) && j == 60);
	CHECK(lit("{\"jours\":1}", &j) && j == 1);
	CHECK(lit("{\"jours\": 182}", &j) && j == 182);
	j = -7;
	const char *mauvais[] = {"{\"jours\": 183}", "{\"jours\": 0}", "{\"jours\": -1}", "{\"jours\": \"60\"}",
				 "{\"jours\": 60.0}", "{\"jours\": 60.5}", "{\"jours\": null}", "{\"jours\": true}",
				 "{}", "[]", "60", "", "{\"jours\": 60", "{\"jours\": 99999999999999999999}",
				 "{\"days\": 60}", "null"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!lit(mauvais[i], &j) && j == -7);
	/* au-delà de la borne de lecture : refusé sans être lu */
	char gros[MH_CONSERVATION_REGLAGE_MAX + 40];
	memset(gros, ' ', sizeof gros);
	memcpy(gros, "{\"jours\": 60", 12);
	gros[sizeof gros - 2] = '}';
	gros[sizeof gros - 1] = '\0';
	CHECK(!lit(gros, &j) && j == -7);
	/* octet nul au milieu : refusé */
	CHECK(!mh_conservation_reglage_lire("{\"jours\": 6\0}", 14, &j) && j == -7);
}

/* Alertes non résolues : plancher de 30 jours (décision du propriétaire du 10/12/2026), les six
 * tables à identifiant gardent de 1 à 182 jours. */
#define ALERTES(r, reg, al, pl)                                                                    \
	do {                                                                                       \
		mh_conservation c_ = {0};                                                          \
		mh_conservation_calculer((r), (reg), &c_);                                         \
		CHECK(c_.alertes_ouvertes == (al) && c_.plafond == (pl));                          \
	} while (0)

static void plancher_alertes(void)
{
	CHECK(MH_CONSERVATION_PLANCHER_ALERTES == 30);
	ALERTES(30, 0, 182, 182);
	ALERTES(30, 182, 182, 182);
	ALERTES(30, 100, 100, 100);
	ALERTES(30, 31, 31, 31);
	ALERTES(30, 30, 30, 30);
	ALERTES(30, 29, 30, 29);
	ALERTES(30, 10, 30, 10);
	ALERTES(30, 1, 30, 1);
	ALERTES(0, 1, 30, 1);   /* RETENTION_DAYS invalide : le plancher tient */
	ALERTES(500, 1, 30, 1);
	ALERTES(30, 183, 182, 182); /* réglage hors bornes ignoré */
}

int main(void)
{
	durees();
	plancher_alertes();
	reglage();
	printf("test_conservation : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
