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

/* Positions journalières des bases (décision du propriétaire du 16/12/2026) : de 120 à 3 650 jours,
 * 1 095 par défaut ; seule durée au-delà du plafond de 182 jours. */
static bool lit_pos(const char *s, int32_t *j)
{
	return mh_positions_bases_reglage_lire(s, strlen(s), j);
}

static void positions_bases(void)
{
	CHECK(MH_POSITIONS_BASES_MIN_JOURS == 120);
	CHECK(MH_POSITIONS_BASES_MAX_JOURS == 3650);
	CHECK(MH_POSITIONS_BASES_DEFAUT_JOURS == 1095);
	CHECK(mh_positions_bases_jours_valides(MH_POSITIONS_BASES_DEFAUT_JOURS));
	CHECK(strcmp(MH_POSITIONS_BASES_CLE, MH_CONSERVATION_CLE) != 0);
	const int64_t bons[] = {120, 121, 182, 183, 365, 1095, 3649, 3650};
	for (size_t i = 0; i < sizeof bons / sizeof *bons; i++)
		CHECK(mh_positions_bases_jours_valides(bons[i]));
	const int64_t hors[] = {119, 0, 1, 30, 60, -120, 3651, 36500, INT64_MAX, INT64_MIN};
	for (size_t i = 0; i < sizeof hors / sizeof *hors; i++)
		CHECK(!mh_positions_bases_jours_valides(hors[i]));
	int32_t j = -7;
	CHECK(lit_pos("{\"jours\": 120}", &j) && j == 120);
	CHECK(lit_pos("{\"jours\": 1095}", &j) && j == 1095);
	CHECK(lit_pos("{\"jours\":3650}", &j) && j == 3650);
	j = -7;
	const char *mauvais[] = {"{\"jours\": 119}", "{\"jours\": 3651}", "{\"jours\": 60}", "{\"jours\": 0}",
				 "{\"jours\": \"1095\"}", "{\"jours\": 1095.0}", "{\"jours\": null}", "{}", "[]", "1095", "",
				 "{\"jours\": 1095", "{\"days\": 1095}", "null", "{\"jours\": 99999999999999999999}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!lit_pos(mauvais[i], &j) && j == -7);
	CHECK(!mh_positions_bases_reglage_lire("{\"jours\": 12\0}", 14, &j) && j == -7);
	/* le réglage de 1 à 182 jours ne s'applique pas aux positions, ni l'inverse */
	CHECK(!lit("{\"jours\": 1095}", &j) && j == -7);
	CHECK(!lit_pos("{\"jours\": 30}", &j) && j == -7);
}

static bool lit_series(const char *s, int32_t *j)
{
	return mh_conservation_series_lire(s, strlen(s), j);
}

/* Durée gardée des statistiques (décision du propriétaire du 16/12/2026) : de 7 à 182 jours, la
 * valeur en base remplace RETENTION_DAYS, qui reste le défaut. */
static void series(void)
{
	CHECK(MH_CONSERVATION_SERIES_MIN_JOURS == 7);
	CHECK(!mh_conservation_series_valides(6));
	CHECK(mh_conservation_series_valides(7));
	CHECK(mh_conservation_series_valides(182));
	CHECK(!mh_conservation_series_valides(183));
	CHECK(!mh_conservation_series_valides(0));
	CHECK(!mh_conservation_series_valides(-7));
	CHECK(!mh_conservation_series_valides(INT64_MAX));
	CHECK(mh_conservation_r(30, 0) == 30);   /* pas de réglage : RETENTION_DAYS */
	CHECK(mh_conservation_r(30, 90) == 90);  /* réglage : il remplace RETENTION_DAYS */
	CHECK(mh_conservation_r(500, 7) == 7);
	CHECK(mh_conservation_r(0, 182) == 182); /* RETENTION_DAYS invalide, réglage valable */
	CHECK(mh_conservation_r(30, 6) == 30);   /* hors bornes : ignoré */
	CHECK(mh_conservation_r(30, 183) == 30);
	CHECK(mh_conservation_r(-1, INT64_MIN) == -1);
	/* R du réglage, puis plafond : min(R, plafond), 4 × R plafonné */
	DUREES(mh_conservation_r(30, 182), 0, 182, 182, 182, false);
	DUREES(mh_conservation_r(30, 90), 60, 60, 60, 60, false);
	DUREES(mh_conservation_r(30, 7), 0, 182, 7, 28, false);
	mh_conservation c = {0};
	mh_conservation_calculer(45, 0, &c);
	CHECK(c.r == 45 && !c.r_reglage);
	int32_t j = -7;
	CHECK(lit_series("{\"jours\": 7}", &j) && j == 7);
	CHECK(lit_series("{\"jours\": 182}", &j) && j == 182);
	j = -7;
	const char *mauvais[] = {"{\"jours\": 6}", "{\"jours\": 1}", "{\"jours\": 183}", "{\"jours\": \"90\"}", "{}", ""};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!mh_conservation_series_lire(mauvais[i], strlen(mauvais[i]), &j) && j == -7);
}

/* Traces des rovers (conservation.h) : 0 accepté (aucune trace gardée), et c'est le défaut ; le
 * réglage l'emporte sur ROVER_TRACK_HOURS ; tout ce qui est illisible vaut 0, le plus strict. */
static bool lit_traces(const char *s, int32_t *h)
{
	return mh_traces_reglage_lire(s, strlen(s), h);
}

#define ENV(s, attendu, lue_, ill_)                                                                \
	do {                                                                                       \
		bool l_ = !(lue_), i_ = !(ill_);                                                   \
		int32_t h_ = mh_traces_env((s), &l_, &i_);                                         \
		CHECK(h_ == (attendu) && l_ == (lue_) && i_ == (ill_));                            \
	} while (0)

#define RESOUDRE(pr, li, reg, el, ev, attendu, orig)                                                \
	do {                                                                                       \
		mh_traces_origine o_ = (mh_traces_origine)99;                                      \
		CHECK(mh_traces_resoudre((pr), (li), (reg), (el), (ev), &o_) == (attendu) && o_ == (orig)); \
	} while (0)

static void traces(void)
{
	CHECK(MH_TRACES_MAX_HEURES == 8784);
	CHECK(MH_TRACES_PROPOSEES_HEURES == 24);
	CHECK(strcmp(MH_TRACES_CLE, "rovers:traces") == 0);
	CHECK(mh_traces_heures_valides(0) && mh_traces_heures_valides(1) && mh_traces_heures_valides(8784));
	CHECK(!mh_traces_heures_valides(-1) && !mh_traces_heures_valides(8785) && !mh_traces_heures_valides(INT64_MIN));
	/* réglage du back-office : {"heures": N}, 0 compris */
	int32_t h = -7;
	CHECK(lit_traces("{\"heures\": 0}", &h) && h == 0);
	CHECK(lit_traces("{\"heures\":1}", &h) && h == 1);
	CHECK(lit_traces("{\"heures\": 24}", &h) && h == 24);
	CHECK(lit_traces("{\"heures\": 8784}", &h) && h == 8784);
	h = -7;
	const char *mauvais[] = {"{\"heures\": 8785}", "{\"heures\": -1}", "{\"heures\": \"24\"}", "{\"heures\": 24.0}",
				 "{\"heures\": null}", "{\"heures\": true}", "{}", "[]", "24", "", "{\"heures\": 24",
				 "{\"hours\": 24}", "{\"jours\": 1}", "{\"heures\": 1, \"heures\": 2}", "null",
				 "{\"heures\": 99999999999999999999}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!lit_traces(mauvais[i], &h) && h == -7);
	CHECK(!mh_traces_reglage_lire("{\"heures\": 2\0}", 15, &h) && h == -7);
	/* ROVER_TRACK_HOURS : absente ou vide → 0 (défaut) ; 0 accepté ; illisible → 0 */
	ENV(nullptr, 0, false, false);
	ENV("", 0, false, false);
	ENV("0", 0, true, false);
	ENV("00", 0, true, false);
	ENV("24", 24, true, false);
	ENV("+12", 12, true, false);
	ENV("8784", 8784, true, false);
	ENV("8785", 8784, true, false);
	ENV("99999999999999999999999", 8784, true, false);
	ENV("-5", 0, true, true);
	ENV("-0", 0, true, true);
	ENV("+", 0, true, true);
	ENV(" 12", 0, true, true);
	ENV("12 ", 0, true, true);
	ENV("x", 0, true, true);
	ENV("1e3", 0, true, true);
	ENV("2.5", 0, true, true);
	/* précédence : réglage, puis variable, puis 0 */
	RESOUDRE(false, false, 0, false, 0, 0, MH_TRACES_DEFAUT);
	RESOUDRE(false, false, 0, true, 48, 48, MH_TRACES_ENVIRONNEMENT);
	RESOUDRE(false, false, 0, true, 0, 0, MH_TRACES_ENVIRONNEMENT);
	RESOUDRE(true, true, 0, true, 48, 0, MH_TRACES_REGLAGE);
	RESOUDRE(true, true, 12, true, 48, 12, MH_TRACES_REGLAGE);
	RESOUDRE(true, true, 12, false, 0, 12, MH_TRACES_REGLAGE);
	RESOUDRE(true, false, 12, true, 48, 0, MH_TRACES_REGLAGE); /* réglage illisible : 0, pas la variable */
	RESOUDRE(true, true, 9000, false, 0, 0, MH_TRACES_REGLAGE); /* hors bornes : 0 */
	RESOUDRE(false, false, 0, true, -3, 0, MH_TRACES_ENVIRONNEMENT);
}

/* Demandes à l'assistant IA : texte gardé de 1 à 182 jours (30 sans réglage, jamais plus que le
 * plafond) ; la ligne entière part quand ses chiffres ne servent plus au compte du mois (31 jours). */
static bool lit_ia(const char *s, int32_t *j)
{
	return mh_ia_demandes_reglage_lire(s, strlen(s), j);
}

static void demandes_ia(void)
{
	CHECK(MH_IA_DEMANDES_DEFAUT_JOURS == 30);
	CHECK(MH_IA_DEMANDES_MIN_JOURS == 1);
	CHECK(MH_IA_DEMANDES_MAX_JOURS == 182 && MH_CONSERVATION_MAX_JOURS == 182); /* jamais plus que le plafond dur */
	CHECK(MH_IA_DEMANDES_CHIFFRES_JOURS == 31); /* le plus long mois : une demande du mois en cours reste comptée */
	CHECK(mh_ia_demandes_jours_valides(MH_IA_DEMANDES_DEFAUT_JOURS));
	CHECK(strcmp(MH_IA_DEMANDES_CLE, MH_CONSERVATION_CLE) != 0 && strcmp(MH_IA_DEMANDES_CLE, MH_TRACES_CLE) != 0);
	CHECK(strstr(MH_IA_SQL_ABANDONNEE, "status = 'pending'") && strstr(MH_IA_SQL_ABANDONNEE, "interval '10 minutes'"));
	/* partie sans réponse lisible : comptée dans le mois, donc gardée avec les autres chiffres */
	CHECK(strstr(MH_IA_SQL_COMPTEE, "input_tokens IS NOT NULL OR issue_inconnue"));
	const int64_t bons[] = {1, 2, 7, 29, 30, 31, 90, 181, 182};
	for (size_t i = 0; i < sizeof bons / sizeof *bons; i++)
		CHECK(mh_ia_demandes_jours_valides(bons[i]));
	const int64_t hors[] = {0, -1, -30, 183, 365, 3650, INT64_MAX, INT64_MIN};
	for (size_t i = 0; i < sizeof hors / sizeof *hors; i++)
		CHECK(!mh_ia_demandes_jours_valides(hors[i]));
	/* durée du texte : le réglage s'il est valable, sinon 30 ; jamais plus que le plafond */
	CHECK(mh_ia_demandes_jours(0, 182) == 30);
	CHECK(mh_ia_demandes_jours(7, 182) == 7);
	CHECK(mh_ia_demandes_jours(1, 182) == 1);
	CHECK(mh_ia_demandes_jours(182, 182) == 182);
	CHECK(mh_ia_demandes_jours(90, 60) == 60);
	CHECK(mh_ia_demandes_jours(0, 10) == 10);
	CHECK(mh_ia_demandes_jours(0, 30) == 30);
	CHECK(mh_ia_demandes_jours(0, 31) == 30);
	CHECK(mh_ia_demandes_jours(5, 1) == 1);
	CHECK(mh_ia_demandes_jours(183, 182) == 30); /* réglage hors bornes : ignoré */
	CHECK(mh_ia_demandes_jours(-4, 182) == 30);
	CHECK(mh_ia_demandes_jours(INT64_MAX, 182) == 30);
	CHECK(mh_ia_demandes_jours(INT64_MIN, 182) == 30);
	CHECK(mh_ia_demandes_jours(45, 0) == 45); /* plafond invalide : n'allonge ni ne raccourcit rien */
	CHECK(mh_ia_demandes_jours(45, -3) == 45);
	for (int64_t r = -2; r <= 200; r++)
		for (int32_t p = 1; p <= 182; p++) {
			int32_t j = mh_ia_demandes_jours(r, p);
			CHECK(mh_ia_demandes_jours_valides(j) && j <= p && j <= (mh_ia_demandes_jours_valides(r) ? r : 30));
		}
	/* la ligne entière : jamais avant 31 jours, jamais avant le texte */
	CHECK(mh_ia_demandes_ligne_jours(1) == 31);
	CHECK(mh_ia_demandes_ligne_jours(30) == 31);
	CHECK(mh_ia_demandes_ligne_jours(31) == 31);
	CHECK(mh_ia_demandes_ligne_jours(32) == 32);
	CHECK(mh_ia_demandes_ligne_jours(182) == 182);
	int32_t j = -7;
	CHECK(lit_ia("{\"jours\": 1}", &j) && j == 1);
	CHECK(lit_ia("{\"jours\": 30}", &j) && j == 30);
	CHECK(lit_ia("{\"jours\":182}", &j) && j == 182);
	j = -7;
	const char *mauvais[] = {"{\"jours\": 0}", "{\"jours\": 183}", "{\"jours\": -1}", "{\"jours\": \"30\"}",
				 "{\"jours\": 30.0}", "{\"jours\": null}", "{}", "[]", "30", "", "{\"jours\": 30",
				 "{\"days\": 30}", "null", "{\"jours\": 99999999999999999999}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!lit_ia(mauvais[i], &j) && j == -7);
	CHECK(!mh_ia_demandes_reglage_lire("{\"jours\": 12\0}", 14, &j) && j == -7);
}

int main(void)
{
	traces();
	demandes_ia();
	positions_bases();
	series();
	durees();
	plancher_alertes();
	reglage();
	printf("test_conservation : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
