/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Décision d'adoption d'un levé (src/leve_adoption.c), sa lecture et ses textes. Valeurs fabriquées. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leve_adoption_texte.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const mh_leve_qualite BON = {.controle = true, .ecart_plan_m = 0.002, .ecart_haut_m = 0.004,
				    .epoques = true, .fixees = 2800, .total = 2880,
				    .sigma = true, .sigma_plan_m = 0.001, .sigma_haut_m = 0.003};

/* Verdict attendu, et la seule raison attendue (MH_LEVE_N_RAISONS : aucune). */
static bool rend(mh_leve_qualite q, mh_leve_verdict v, mh_leve_raison r)
{
	mh_leve_decision d = mh_leve_juger(&q);
	bool ok = d.verdict == v && (r == MH_LEVE_N_RAISONS ? d.n == 0 : d.n == 1 && d.raisons[0] == r);
	if (!ok)
		fprintf(stderr, "verdict %s, %zu raison(s), première %s\n", mh_leve_verdict_code(d.verdict), d.n,
			d.n ? mh_leve_raison_code(d.raisons[0]) : "-");
	return ok;
}

/* Levé bon, modifié par les affectations données. */
#define CAS(v, r, ...)                                                                             \
	do {                                                                                       \
		mh_leve_qualite q = BON;                                                           \
		__VA_ARGS__;                                                                       \
		CHECK(rend(q, v, r));                                                              \
	} while (0)
#define ACCEPTE(...)	  CAS(MH_LEVE_ACCEPTE, MH_LEVE_N_RAISONS, __VA_ARGS__)
#define CONFIRMER(r, ...) CAS(MH_LEVE_A_CONFIRMER, r, __VA_ARGS__)
#define REFUSER(r, ...)	  CAS(MH_LEVE_REFUSE, r, __VA_ARGS__)

static double apres(double v)
{
	return nextafter(v, INFINITY);
}

/* Même suite pour un couple plan, hauteur : écart entre calculs, puis précision estimée. */
#define SEUILS(plan, haut, confirme, refuse)                                                       \
	do {                                                                                       \
		ACCEPTE(q.plan = MH_LEVE_PLAN_ATTENDU_M); \
		CONFIRMER(confirme, q.plan = apres(MH_LEVE_PLAN_ATTENDU_M)); \
		ACCEPTE(q.haut = MH_LEVE_HAUT_ATTENDU_M); \
		CONFIRMER(confirme, q.haut = apres(MH_LEVE_HAUT_ATTENDU_M)); \
		CONFIRMER(confirme, q.plan = MH_LEVE_REFUS_M); \
		REFUSER(refuse, q.plan = apres(MH_LEVE_REFUS_M)); \
		CONFIRMER(confirme, q.haut = MH_LEVE_REFUS_M); \
		REFUSER(refuse, q.haut = apres(MH_LEVE_REFUS_M)); \
		REFUSER(refuse, q.plan = INFINITY); \
		REFUSER(refuse, q.haut = INFINITY); \
	} while (0)
#define ABSENTS(present, plan, haut, raison)                                                       \
	do {                                                                                       \
		CONFIRMER(raison, q.present = false); \
		CONFIRMER(raison, q.plan = (double)NAN); \
		CONFIRMER(raison, q.haut = (double)NAN); \
		CONFIRMER(raison, q.plan = -0.001); \
		CONFIRMER(raison, q.haut = -40.0); \
		CONFIRMER(raison, q.haut = -INFINITY); \
	} while (0)

static void decision(void)
{
	CHECK(rend(BON, MH_LEVE_ACCEPTE, MH_LEVE_N_RAISONS));
	SEUILS(ecart_plan_m, ecart_haut_m, MH_LEVE_ECART, MH_LEVE_ECART_REFUS);
	SEUILS(sigma_plan_m, sigma_haut_m, MH_LEVE_SIGMA, MH_LEVE_SIGMA_REFUS);
	ABSENTS(controle, ecart_plan_m, ecart_haut_m, MH_LEVE_SANS_CONTROLE);
	ABSENTS(sigma, sigma_plan_m, sigma_haut_m, MH_LEVE_SANS_SIGMA);

	/* Écart nul sur les deux axes : le même calcul fait deux fois. Un seul axe nul reste un contrôle. */
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.ecart_plan_m = 0; q.ecart_haut_m = 0);
	ACCEPTE(q.ecart_plan_m = 0);
	ACCEPTE(q.ecart_haut_m = 0);

	ACCEPTE(q.fixees = 80; q.total = 100);
	CONFIRMER(MH_LEVE_PEU_FIXEES, q.fixees = nextafter(80, 0); q.total = 100);
	CONFIRMER(MH_LEVE_PEU_FIXEES, q.fixees = 0);
	ACCEPTE(q.fixees = q.total);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.epoques = false);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.total = 0; q.fixees = 0);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.total = -5);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.fixees = -1);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.fixees = q.total + 1);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.fixees = (double)NAN);
	CONFIRMER(MH_LEVE_FIXEES_INCONNUES, q.total = (double)NAN);
	CONFIRMER(MH_LEVE_PEU_FIXEES, q.fixees = INFINITY; q.total = INFINITY);

	/* Plusieurs raisons : la plus grave décide, toutes sont dites. */
	mh_leve_qualite rien = {0};
	mh_leve_decision d = mh_leve_juger(&rien);
	CHECK(d.verdict == MH_LEVE_A_CONFIRMER && d.n == 3 && d.raisons[0] == MH_LEVE_SANS_CONTROLE &&
	      d.raisons[1] == MH_LEVE_FIXEES_INCONNUES && d.raisons[2] == MH_LEVE_SANS_SIGMA);
	mh_leve_qualite tout = BON;
	tout.ecart_haut_m = 40;
	tout.fixees = 1589;
	tout.sigma = false;
	d = mh_leve_juger(&tout);
	CHECK(d.verdict == MH_LEVE_REFUSE && d.n == 3 && d.raisons[0] == MH_LEVE_ECART_REFUS &&
	      d.raisons[1] == MH_LEVE_PEU_FIXEES && d.raisons[2] == MH_LEVE_SANS_SIGMA);
}

/* Les codes sont le contrat de l'API : ils ne changent pas. */
static void codes(void)
{
	static const char *const ATTENDUS[MH_LEVE_N_RAISONS] = {"solutions_disagree", "sigma_too_high", "solutions_differ",
								"check_missing", "few_fixed", "fixed_unknown", "sigma_high",
								"sigma_missing"};
	for (int r = 0; r < MH_LEVE_N_RAISONS; r++)
		CHECK(!strcmp(mh_leve_raison_code((mh_leve_raison)r), ATTENDUS[r]));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_ACCEPTE), "ok"));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_A_CONFIRMER), "confirm"));
	CHECK(!strcmp(mh_leve_verdict_code(MH_LEVE_REFUSE), "refused"));
}

/* {verdict, raisons, fr, en} du résultat `texte` : ils se comparent d'un bloc. */
static bool avis(const char *texte, const char *attendu)
{
	json_t *r = json_loads(texte, JSON_DECODE_ANY, nullptr);
	mh_leve_qualite q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_juger(&q);
	json_t *a = mh_leve_avis(&q, &d);
	char *s = json_dumps(a, JSON_COMPACT);
	bool ok = r && s && !strcmp(s, attendu);
	if (!ok)
		fprintf(stderr, "obtenu : %s\n", s ? s : "rien");
	free(s);
	json_decref(a);
	json_decref(r);
	return ok;
}

static void lecture(void)
{
	/* Forme écrite par survey.c. Signes négatifs : seule la grandeur compte. */
	CHECK(avis("{\"check_ge_minus_g_enu\": [-0.0006, 0.0002, -0.0012], \"fixed\": 1502.0, \"solutions\": 1561.0,"
		   " \"sigma_enu\": [0.0003, 0.0002, 0.0011]}",
		   "{\"verdict\":\"ok\",\"reasons\":[],\"fr\":\"\",\"en\":\"\"}"));
	CHECK(avis("{\"check_ge_minus_g_enu\": [-3.9, -0.3, -40.273], \"fixed\": 1589.0, \"solutions\": 2881.0,"
		   " \"sigma_enu\": [null, null, null]}",
		   "{\"verdict\":\"refused\",\"reasons\":[\"solutions_disagree\",\"few_fixed\",\"sigma_missing\"],"
		   "\"fr\":\"les deux calculs (GPS + Galileo, et GPS seul) s'écartent de 3,91 m en plan et de 40,27 m en hauteur"
		   " (limite : 5 cm) ; seulement 1589 époques fixées sur 2881 (attendu : 80 %) ; la précision estimée n'est pas"
		   " connue\",\"en\":\"the two computations (GPS + Galileo, and GPS only) differ by 3.91 m horizontally and 40.27 m"
		   " in height (limit: 5 cm); only 1589 of 2881 epochs are fixed (expected: 80%); the estimated precision is"
		   " unknown\"}"));
	CHECK(avis("{\"check_ge_minus_g_enu\": [0.03, 0, 0.004], \"fixed\": 90, \"solutions\": 100, \"sigma_enu\": [0, 0, 0.03]}",
		   "{\"verdict\":\"confirm\",\"reasons\":[\"solutions_differ\",\"sigma_high\"],"
		   "\"fr\":\"les deux calculs (GPS + Galileo, et GPS seul) s'écartent de 3,00 cm en plan et de 0,40 cm en hauteur"
		   " (attendu : 1 cm et 2 cm) ; la précision estimée est de 0,00 cm en plan et de 3,00 cm en hauteur"
		   " (attendu : 1 cm et 2 cm)\",\"en\":\"the two computations (GPS + Galileo, and GPS only) differ by 3.00 cm"
		   " horizontally and 0.40 cm in height (expected: 1 cm and 2 cm); the estimated precision is 0.00 cm horizontally"
		   " and 3.00 cm in height (expected: 1 cm and 2 cm)\"}"));
	/* Levé d'une ancienne version, ou champs d'une autre forme : à confirmer, jamais accepté. */
	static const char *const VIDES[] = {
	    "{}", "null", "[1, 2]", "{\"check_ge_minus_g_enu\": null, \"fixed\": null, \"solutions\": null, \"sigma_enu\": null}",
	    "{\"check_ge_minus_g_enu\": [0.001, 0.001], \"fixed\": \"9\", \"solutions\": 9, \"sigma_enu\": [0.001, -0.001, 0.001]}",
	    "{\"check_ge_minus_g_enu\": [0.001, \"x\", 0.001], \"fixed\": 9, \"sigma_enu\": 0.001}"};
	for (size_t i = 0; i < sizeof VIDES / sizeof *VIDES; i++)
		CHECK(avis(VIDES[i],
			   "{\"verdict\":\"confirm\",\"reasons\":[\"check_missing\",\"fixed_unknown\",\"sigma_missing\"],"
			   "\"fr\":\"aucun second calcul n'a pu contrôler la position ; la part d'époques fixées n'est pas connue ; la"
			   " précision estimée n'est pas connue\",\"en\":\"no second computation could check the position; the share of"
			   " fixed epochs is unknown; the estimated precision is unknown\"}"));
}

int main(void)
{
	decision();
	codes();
	lecture();
	printf("adoption d'un levé : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
