/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rapport de qualité journalier d'une base, partie pure (src/rapport_qualite.c, propre au hub C) :
 * règles de chaque critère à leurs bornes, verdict du jour, écriture JSON, lecture stricte du réglage.
 * Chaque journée part d'une journée bonne et complète ; l'essai n'y change qu'une chose.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "rapport_qualite.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const mh_rq_seuils SEUILS = {.latence_ms = 2000, .annoncee_m = 0.05, .deplacement_m = 0.05};
static mh_rq_jour j;
static mh_rq_rapport r;

static void bonne(void)
{
	mh_rq_jour_vide(&j);
	j.reference = j.ppp_actif = true;
	for (int i = 0; i < MH_RQ_MINUTES; i++)
		j.m[i] = (mh_rq_minute){.couvert_s = 60, .latence_ms = 400, .crc = 0, .score = 95, .ecart_m = 0.002};
	for (int h = 0; h < MH_RQ_HEURES; h++) {
		j.s[h] = (mh_rq_signal){.minutes = 60, .multitrajet_m = 0.2, .sauts = 1, .phases = 10000, .observees = 990,
					.attendues = 1000};
		j.p[h] = (mh_rq_ppp){.n = 12, .horizontal_m = 0.01, .vertical_m = -0.02, .part = 0};
	}
}

static void juger(void)
{
	mh_rq_juger(&j, &SEUILS, &r);
}

static bool raison(mh_rq_critere c, const char *code)
{
	return r.c[c].raison && !strcmp(r.c[c].raison, code);
}

static void muettes(int de, int n)
{
	for (int i = de; i < de + n; i++)
		j.m[i] = (mh_rq_minute){.couvert_s = 60, .muet_s = 60, .latence_ms = NAN, .crc = NAN, .score = NAN, .ecart_m = NAN};
}

static void absentes(int de, int n)
{
	for (int i = de; i < de + n; i++)
		j.m[i] = (mh_rq_minute){.latence_ms = NAN, .crc = NAN, .score = NAN, .ecart_m = NAN};
}

static void test_verdict(void)
{
	bonne();
	juger();
	CHECK(r.verdict == MH_RQ_REUSSI);
	for (int k = 0; k < MH_RQ_N; k++)
		CHECK(r.c[k].etat == MH_RQ_REUSSI && !r.c[k].raison);
	/* Aucune mesure : jamais « réussi », jamais « échoué ». */
	mh_rq_jour_vide(&j);
	juger();
	CHECK(r.verdict == MH_RQ_INCONNU);
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && raison(MH_RQ_FLUX, "not_measured"));
	CHECK(r.c[MH_RQ_ANNONCEE].etat == MH_RQ_SANS_OBJET && raison(MH_RQ_ANNONCEE, "no_reference"));
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_SANS_OBJET);
	/* Un critère échoué l'emporte sur un critère sans données. */
	bonne();
	muettes(100, 5);
	for (int h = 0; h < 24; h++)
		j.p[h].n = 0;
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_INCONNU && r.verdict == MH_RQ_ECHOUE);
	/* Un critère sans données suffit pour ne pas dire « réussi ». */
	bonne();
	for (int h = 0; h < 24; h++)
		j.p[h].n = 0;
	juger();
	CHECK(r.verdict == MH_RQ_INCONNU);
	/* PPP éteint pour la base : non contrôlé, le verdict porte sur le reste. */
	j.ppp_actif = false;
	juger();
	CHECK(r.verdict == MH_RQ_REUSSI && raison(MH_RQ_CALCULEE, "ppp_off"));
	/* Jour déjà résumé par heure : on ne juge pas des moyennes, même bonnes, même mauvaises. */
	bonne();
	muettes(0, 700);
	j.resume = true;
	juger();
	CHECK(r.verdict == MH_RQ_INCONNU && raison(MH_RQ_FLUX, "summarised") && raison(MH_RQ_SIGNAL, "summarised"));
	CHECK(r.c[MH_RQ_FLUX].mauvaises == 0 && r.c[MH_RQ_FLUX].mesurees == 0);
	/* La position calculée ne dépend pas de ce résumé : une base déplacée reste « échoué ». */
	j.p[3] = (mh_rq_ppp){.n = 10, .horizontal_m = 0.2, .vertical_m = 0, .part = 1};
	juger();
	CHECK(r.verdict == MH_RQ_ECHOUE);
}

static void test_flux(void)
{
	bonne();
	muettes(600, MH_RQ_SUITE_MIN - 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_REUSSI && r.c[MH_RQ_FLUX].mauvaises == 4 && r.c[MH_RQ_FLUX].suite == 4 &&
	      r.c[MH_RQ_FLUX].suite_a == 600);
	muettes(604, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_ECHOUE && r.verdict == MH_RQ_ECHOUE && r.c[MH_RQ_FLUX].suite == 5);
	/* Coupures courtes : 14 minutes passent, 15 non. */
	bonne();
	for (int k = 0; k < MH_RQ_TOTAL_MIN - 1; k++)
		muettes(10 + 20 * k, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_REUSSI && r.c[MH_RQ_FLUX].mauvaises == 14);
	muettes(1000, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_ECHOUE);
	/* Une seule fenêtre muette rend la minute mauvaise. */
	bonne();
	j.m[7].muet_s = 10;
	juger();
	CHECK(r.c[MH_RQ_FLUX].mauvaises == 1);
	/* Un trou de mesure entre deux moitiés de coupure ne les sépare pas. */
	bonne();
	muettes(100, 3);
	absentes(103, 10);
	muettes(113, 2);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_ECHOUE && r.c[MH_RQ_FLUX].suite == 5 && r.c[MH_RQ_FLUX].suite_a == 100);
	/* Coupures courtes sans alerte : 35 trous de 2 minutes ne donnent jamais « réussi ». */
	bonne();
	for (int k = 0; k < 35; k++)
		absentes(10 + 40 * k, 2);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && raison(MH_RQ_FLUX, "measurement_gaps") && r.verdict == MH_RQ_INCONNU);
	CHECK(r.c[MH_RQ_FLUX].mauvaises == 0 && r.c[MH_RQ_FLUX].mesurees == 1370);
	/* Bornes : 14 minutes non mesurées isolées passent, 15 non ; 4 de suite passent, 5 non. */
	bonne();
	for (int k = 0; k < MH_RQ_TOTAL_MIN - 1; k++)
		absentes(10 + 20 * k, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_REUSSI && r.c[MH_RQ_FLUX].mesurees == 1426);
	absentes(1000, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU);
	bonne();
	absentes(600, MH_RQ_SUITE_MIN - 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_REUSSI);
	/* Mauvaises et non mesurées s'ajoutent : 4 muettes puis 1 absente. */
	muettes(600, MH_RQ_SUITE_MIN - 1);
	absentes(604, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && r.c[MH_RQ_FLUX].mauvaises == 4 && raison(MH_RQ_FLUX, "measurement_gaps"));
	/* Moins de 95 % de mesures : l'autre raison. */
	bonne();
	absentes(0, 72);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && raison(MH_RQ_FLUX, "measurement_gaps"));
	absentes(72, 1);
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && raison(MH_RQ_FLUX, "partly_measured") && r.verdict == MH_RQ_INCONNU);
	/* Silence prouvé par une alerte, sans aucune fenêtre. */
	bonne();
	absentes(0, 600);
	for (int i = 0; i < 600; i++)
		j.m[i].hors_ligne = true;
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_ECHOUE && r.c[MH_RQ_FLUX].mauvaises == 600 && r.c[MH_RQ_FLUX].mesurees == 1440);
	/* Silence qui ne vient pas forcément de la base (panne du hub, quarantaine) : ni les fenêtres vides
	 * ni l'alerte ne comptent contre elle, et la minute n'est jamais bonne. */
	bonne();
	muettes(100, 10);
	absentes(110, 10);
	for (int i = 100; i < 120; i++) {
		j.m[i].hors_ligne = i >= 110;
		j.m[i].hors_cause = true;
	}
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_INCONNU && r.c[MH_RQ_FLUX].mauvaises == 0 && r.c[MH_RQ_FLUX].mesurees == 1420);
	/* Flux reçu pendant ce temps : la minute est bonne. */
	bonne();
	for (int i = 100; i < 120; i++)
		j.m[i].hors_cause = true;
	juger();
	CHECK(r.c[MH_RQ_FLUX].etat == MH_RQ_REUSSI && r.c[MH_RQ_FLUX].mesurees == 1440);
	/* Minute couverte à 40 s, pas à 39. */
	bonne();
	j.m[5].couvert_s = 40;
	j.m[6].couvert_s = 39;
	juger();
	CHECK(r.c[MH_RQ_FLUX].mesurees == 1439);
}

static void test_minutes(void)
{
	/* La moyenne du jour serait très bonne (426 ms) : cinq minutes à 9 s suffisent pour l'échec. */
	bonne();
	for (int i = 50; i < 55; i++)
		j.m[i].latence_ms = 9000;
	juger();
	CHECK(r.c[MH_RQ_LATENCE].etat == MH_RQ_ECHOUE && r.c[MH_RQ_LATENCE].pire == 9000 && r.c[MH_RQ_LATENCE].pire_a == 50);
	CHECK(r.verdict == MH_RQ_ECHOUE);
	/* Au seuil exact, ce n'est pas un dépassement (comme les alertes). */
	bonne();
	for (int i = 0; i < MH_RQ_MINUTES; i++) {
		j.m[i].latence_ms = 2000;
		j.m[i].crc = 0.01;
		j.m[i].score = 50;
		j.m[i].ecart_m = 0.05;
	}
	juger();
	CHECK(r.verdict == MH_RQ_REUSSI);
	bonne();
	for (int i = 0; i < 5; i++) {
		j.m[i].crc = 0.011;
		j.m[100 + i].score = 49;
		j.m[200 + i].ecart_m = 0.051;
	}
	juger();
	CHECK(r.c[MH_RQ_CRC].etat == MH_RQ_ECHOUE && r.c[MH_RQ_SCORE].etat == MH_RQ_ECHOUE &&
	      r.c[MH_RQ_ANNONCEE].etat == MH_RQ_ECHOUE);
	CHECK(r.c[MH_RQ_SCORE].pire == 49 && r.c[MH_RQ_SCORE].pire_a == 100);
	/* Cinq minutes de rejets seuls, puis une sans candidat. Le flux reste muet six minutes. */
	bonne();
	muettes(10, 6);
	for (int i = 10; i < 15; i++)
		j.m[i].crc = 1;
	juger();
	CHECK(r.c[MH_RQ_CRC].etat == MH_RQ_ECHOUE && r.c[MH_RQ_CRC].mauvaises == 5 &&
	      r.c[MH_RQ_CRC].mesurees == MH_RQ_MINUTES - 1 && r.c[MH_RQ_CRC].pire == 1);
	CHECK(r.c[MH_RQ_FLUX].mauvaises == 6 && r.c[MH_RQ_LATENCE].mesurees == MH_RQ_MINUTES - 6);
	/* 1005 jamais reçue alors qu'il y a une référence : on ne peut pas dire que la position est bonne. */
	bonne();
	for (int i = 0; i < MH_RQ_MINUTES; i++)
		j.m[i].ecart_m = NAN;
	juger();
	CHECK(r.c[MH_RQ_ANNONCEE].etat == MH_RQ_INCONNU && r.verdict == MH_RQ_INCONNU);
	/* Valeur absente alors que le flux arrive : même règle que pour le flux. */
	bonne();
	for (int i = 300; i < 304; i++)
		j.m[i].latence_ms = NAN;
	juger();
	CHECK(r.c[MH_RQ_LATENCE].etat == MH_RQ_REUSSI);
	j.m[304].latence_ms = NAN;
	juger();
	CHECK(r.c[MH_RQ_LATENCE].etat == MH_RQ_INCONNU && raison(MH_RQ_LATENCE, "measurement_gaps"));
	/* Les minutes sans flux ne comptent pas contre la latence. */
	bonne();
	muettes(0, 700);
	juger();
	CHECK(r.c[MH_RQ_LATENCE].etat == MH_RQ_REUSSI && r.c[MH_RQ_LATENCE].attendues == 740);
}

static void test_signal(void)
{
	bonne();
	j.s[4].multitrajet_m = 0.30; /* « moins de 0,30 m » : 0,30 dépasse */
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_ECHOUE && r.c[MH_RQ_SIGNAL].mauvaises == 1 && r.multitrajet_a == 4);
	bonne();
	j.s[5].sauts = 10; /* 1 pour 1 000 */
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_ECHOUE && r.sauts_a == 5 && fabs(r.sauts_1000 - 1) < 1e-9);
	bonne();
	j.s[6].observees = 950;
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_ECHOUE && r.completude_a == 6);
	/* Heure trop peu mesurée et mauvaise : ni échec, ni réussite. */
	bonne();
	j.s[7].minutes = 29;
	j.s[7].multitrajet_m = 0.9;
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_INCONNU && raison(MH_RQ_SIGNAL, "undecided") && r.multitrajet_m == 0.9);
	/* Seules 29 minutes reçues et mesurées : aucune heure ne peut être jugée. */
	bonne();
	absentes(29, MH_RQ_MINUTES - 29);
	for (int h = 1; h < MH_RQ_HEURES; h++)
		j.s[h] = (mh_rq_signal){.multitrajet_m = NAN};
	j.s[0].minutes = 29;
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_INCONNU && r.c[MH_RQ_SIGNAL].attendues == 29 &&
	      r.c[MH_RQ_SIGNAL].mesurees == 0);
	/* À 30 minutes, la même heure peut être jugée. */
	j.m[29] = j.m[28];
	j.s[0].minutes = 30;
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_REUSSI && r.c[MH_RQ_SIGNAL].mesurees == 30);
	/* Deux heures à 29 minutes ne complètent pas 22 heures jugées jusqu'à 95 %. */
	bonne();
	j.s[0].minutes = j.s[1].minutes = 29;
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_INCONNU && raison(MH_RQ_SIGNAL, "partly_measured") &&
	      r.c[MH_RQ_SIGNAL].mesurees == 22 * 60 && r.verdict == MH_RQ_INCONNU);
	/* Deux heures sans mesure alors que le flux arrivait : 92 %, pas assez. */
	bonne();
	j.s[1] = j.s[2] = (mh_rq_signal){.multitrajet_m = NAN};
	juger();
	CHECK(r.c[MH_RQ_SIGNAL].etat == MH_RQ_INCONNU && raison(MH_RQ_SIGNAL, "partly_measured"));
}

static void test_calculee(void)
{
	/* Déplacée une seule heure : échec. Le signe de l'écart vertical ne compte pas. */
	bonne();
	j.p[9] = (mh_rq_ppp){.n = 3, .horizontal_m = 0.01, .vertical_m = -0.08, .part = 0.8};
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_ECHOUE && r.c[MH_RQ_CALCULEE].pire_a == 9 &&
	      fabs(r.c[MH_RQ_CALCULEE].pire - 0.08) < 1e-12);
	/* Médiane au-delà mais solutions partagées : on ne conclut pas. */
	j.p[9].part = 0.6;
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_INCONNU && raison(MH_RQ_CALCULEE, "undecided"));
	/* 80 % au-delà sur des axes différents, médianes en deçà : pas de conclusion non plus. */
	j.p[9] = (mh_rq_ppp){.n = 10, .horizontal_m = 0.04, .vertical_m = 0.04, .part = 0.8};
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_INCONNU);
	/* 23 heures jugées sur 24 suffisent, pas 22 ; 2 solutions ne jugent pas une heure. */
	bonne();
	j.p[0].n = 2;
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_REUSSI && r.c[MH_RQ_CALCULEE].mesurees == 23);
	j.p[1].n = 2;
	juger();
	CHECK(r.c[MH_RQ_CALCULEE].etat == MH_RQ_INCONNU && raison(MH_RQ_CALCULEE, "partly_measured"));
}

static void test_json(void)
{
	bonne();
	muettes(600, 6);
	juger();
	json_t *o = mh_rq_json(&r);
	CHECK(o != nullptr);
	CHECK(json_integer_value(json_object_get(o, "version")) == 2);
	CHECK(!strcmp(json_string_value(json_object_get(o, "verdict")), "failed"));
	const json_t *a = json_object_get(o, "criteria");
	CHECK(json_array_size(a) == MH_RQ_N);
	const json_t *f = json_array_get(a, 0), *l = json_array_get(a, 1), *s = json_array_get(a, 5);
	CHECK(!strcmp(json_string_value(json_object_get(f, "id")), "stream"));
	CHECK(json_integer_value(json_object_get(f, "longest_at")) == 600 && json_is_null(json_object_get(f, "worst")));
	CHECK(json_is_null(json_object_get(l, "reason")) && json_number_value(json_object_get(l, "threshold")) == 2000);
	CHECK(json_number_value(json_object_get(json_object_get(json_object_get(s, "details"), "multipath_m"), "threshold")) == 0.3);
	json_decref(o);
	mh_rq_jour_vide(&j);
	juger();
	o = mh_rq_json(&r);
	CHECK(json_is_null(json_object_get(json_array_get(json_object_get(o, "criteria"), 1), "worst_at")));
	CHECK(!json_object_get(json_array_get(json_object_get(o, "criteria"), 5), "details"));
	json_decref(o);
}

static bool lire(const char *t, mh_rq_reglage *g)
{
	return mh_rq_reglage_lire(t, strlen(t), g);
}

static void test_reglage(void)
{
	mh_rq_reglage g;
	CHECK(lire("{\"enabled\": true, \"since\": \"2026-12-24\"}", &g) && g.enabled && !strcmp(g.depuis, "2026-12-24"));
	CHECK(lire("{\"enabled\": false, \"since\": \"2026-12-24\"}", &g) && !g.enabled);
	static const char *const MAUVAIS[] = {"", "x", "null", "true", "{}", "{\"enabled\": true}",
					      "{\"enabled\": 1, \"since\": \"2026-12-24\"}",
					      "{\"enabled\": true, \"since\": \"2026-02-29\"}",
					      "{\"enabled\": true, \"since\": \"24/12/2026\"}",
					      "{\"enabled\": true, \"since\": \"2026-12-24\", \"autre\": 1}"};
	for (size_t i = 0; i < sizeof MAUVAIS / sizeof *MAUVAIS; i++) {
		g.enabled = true;
		CHECK(!lire(MAUVAIS[i], &g) && !g.enabled);
	}
	CHECK(!mh_rq_reglage_lire(nullptr, 0, &g) && !g.enabled);
	CHECK(mh_rq_date_valide("2024-02-29", 10) && mh_rq_date_valide("2000-02-29", 10));
	CHECK(!mh_rq_date_valide("2100-02-29", 10) && !mh_rq_date_valide("2026-13-01", 10) && !mh_rq_date_valide("2026-00-10", 10) &&
	      !mh_rq_date_valide("2026-04-31", 10) && !mh_rq_date_valide("1999-12-31", 10) && !mh_rq_date_valide("2026-12-2", 9));
}

int main(void)
{
	test_verdict();
	test_flux();
	test_minutes();
	test_signal();
	test_calculee();
	test_json();
	test_reglage();
	printf("rapport de qualité : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
