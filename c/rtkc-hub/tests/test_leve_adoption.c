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
				    .retenue = true, .dernier_plan_m = 0.001, .dernier_haut_m = 0.002, .antenne = true,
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
	SEUILS(dernier_plan_m, dernier_haut_m, MH_LEVE_MOYENNE, MH_LEVE_MOYENNE_REFUS);
	ABSENTS(retenue, dernier_plan_m, dernier_haut_m, MH_LEVE_RETENUE_INCONNUE);
	ACCEPTE(q.dernier_plan_m = 0; q.dernier_haut_m = 0); /* calcul flottant : la dernière solution est retenue */
	CONFIRMER(MH_LEVE_SANS_ANTENNE, q.antenne = false);
	ABSENTS(sigma, sigma_plan_m, sigma_haut_m, MH_LEVE_SANS_SIGMA);

	/* Écart nul sur les deux axes : le même calcul fait deux fois. Un seul axe nul reste un contrôle. */
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.ecart_plan_m = 0; q.ecart_haut_m = 0);
	ACCEPTE(q.ecart_plan_m = 0);
	ACCEPTE(q.ecart_haut_m = 0);

	/* Part de Galileo inconnue : sous 0,1 mm, ce n'est pas un second calcul. */
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.ecart_plan_m = 1e-9; q.ecart_haut_m = 0);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.ecart_plan_m = q.ecart_haut_m = nextafter(MH_LEVE_ECART_MIN_M, 0));
	ACCEPTE(q.ecart_plan_m = 0; q.ecart_haut_m = MH_LEVE_ECART_MIN_M);
	/* Part connue : elle décide, même pour un très petit écart. */
	ACCEPTE(q.galileo = true; q.part_galileo = MH_LEVE_PART_GALILEO; q.ecart_plan_m = 1e-6; q.ecart_haut_m = 0);
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.galileo = true; q.part_galileo = nextafter(MH_LEVE_PART_GALILEO, 0));
	CONFIRMER(MH_LEVE_SANS_CONTROLE, q.galileo = true; q.part_galileo = 1; q.ecart_plan_m = q.ecart_haut_m = 0);
	ACCEPTE(q.galileo = true; q.part_galileo = (double)NAN);
	/* Un écart trop grand se dit, que Galileo serve ou non. */
	REFUSER(MH_LEVE_ECART_REFUS, q.galileo = true; q.part_galileo = 0; q.ecart_plan_m = 1);
	CONFIRMER(MH_LEVE_ECART, q.galileo = true; q.part_galileo = 0; q.ecart_plan_m = 0.03);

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
	CHECK(d.verdict == MH_LEVE_A_CONFIRMER && d.n == 5 && d.raisons[0] == MH_LEVE_SANS_CONTROLE &&
	      d.raisons[1] == MH_LEVE_RETENUE_INCONNUE && d.raisons[2] == MH_LEVE_SANS_ANTENNE &&
	      d.raisons[3] == MH_LEVE_FIXEES_INCONNUES && d.raisons[4] == MH_LEVE_SANS_SIGMA);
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
	static const char *const ATTENDUS[MH_LEVE_N_RAISONS] = {"solutions_disagree", "mean_disagrees", "sigma_too_high",
								"solutions_differ", "check_missing", "mean_differs",
								"retained_unknown", "antenna_no_model", "few_fixed",
								"fixed_unknown", "sigma_high", "sigma_missing"};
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
	CHECK(avis("{\"check_retained_enu\": [-0.0006, 0.0002, -0.0012], \"check_retained_minus_last_enu\": [0.001, 0, 0.002],"
		   " \"antenna\": {\"name\": \"ESSAI\"}, \"check_ge_minus_g_enu\": [-0.0006, 0.0002, -0.0012], \"fixed\": 1502.0, \"solutions\": 1561.0,"
		   " \"sigma_enu\": [0.0003, 0.0002, 0.0011]}",
		   "{\"verdict\":\"ok\",\"reasons\":[],\"fr\":\"\",\"en\":\"\"}"));
	CHECK(avis("{\"check_retained_enu\": [-3.9, -0.3, -40.273], \"check_retained_minus_last_enu\": [0.001, 0, 0.002],"
		   " \"antenna\": {\"name\": \"ESSAI\"}, \"check_ge_minus_g_enu\": [-3.9, -0.3, -40.273], \"fixed\": 1589.0, \"solutions\": 2881.0,"
		   " \"sigma_enu\": [null, null, null]}",
		   "{\"verdict\":\"refused\",\"reasons\":[\"solutions_disagree\",\"few_fixed\",\"sigma_missing\"],"
		   "\"fr\":\"les deux calculs (GPS + Galileo, et GPS seul) s'écartent de 3,91 m en plan et de 40,27 m en hauteur"
		   " (limite : 5 cm) ; seulement 1589 époques fixées sur 2881 (attendu : 80 %) ; la précision estimée n'est pas"
		   " connue\",\"en\":\"the two computations (GPS + Galileo, and GPS only) differ by 3.91 m horizontally and 40.27 m"
		   " in height (limit: 5 cm); only 1589 of 2881 epochs are fixed (expected: 80%); the estimated precision is"
		   " unknown\"}"));
	CHECK(avis("{\"check_retained_enu\": [0.03, 0, 0.004], \"check_retained_minus_last_enu\": [0.001, 0, 0.002],"
		   " \"antenna\": {\"name\": \"ESSAI\"}, \"check_ge_minus_g_enu\": [0.03, 0, 0.004], \"fixed\": 90, \"solutions\": 100, \"sigma_enu\": [0, 0, 0.03]}",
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
			   "{\"verdict\":\"confirm\",\"reasons\":[\"check_missing\",\"retained_unknown\",\"antenna_no_model\","
			   "\"fixed_unknown\",\"sigma_missing\"],"
			   "\"fr\":\"aucun second calcul n'a pu contrôler la position ; ce levé vient d'une version plus ancienne, qui"
			   " ne comparait pas la position retenue aux autres solutions ; aucun modèle d'antenne n'a été appliqué : la"
			   " hauteur est incertaine de plusieurs centimètres ; la part d'époques fixées n'est pas connue ; la"
			   " précision estimée n'est pas connue\",\"en\":\"no second computation could check the position; this survey comes"
			   " from an older version, which did not compare the position it keeps with its other solutions; no antenna"
			   " model was applied: the height is uncertain by several centimetres; the share of"
			   " fixed epochs is unknown; the estimated precision is unknown\"}"));
}

/* Code de la seule raison, ou « ok », ou le nombre de raisons. */
static const char *raison(const char *champs)
{
	static char s[600];
	snprintf(s, sizeof s, "{\"fixed\": 90, \"solutions\": 100, \"sigma_enu\": [0, 0, 0.003], %s}", champs);
	json_t *r = json_loads(s, 0, nullptr);
	CHECK(r != nullptr);
	mh_leve_qualite q = mh_leve_lire(r);
	mh_leve_decision d = mh_leve_juger(&q);
	json_decref(r);
	if (d.n > 1)
		snprintf(s, sizeof s, "%zu raisons", d.n);
	return d.n == 0 ? "ok" : d.n == 1 ? mh_leve_raison_code(d.raisons[0]) : s;
}

static void position_retenue(void)
{
#define ANT "\"antenna\": {\"name\": \"ESSAI\"}"
#define VIEUX "\"check_ge_minus_g_enu\": [0.001, 0.001, 0.001]"
	/* Les dernières solutions s'accordent à 2 mm, la position retenue en est à 99 cm. */
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0.7, 0, 0.7]"), "mean_disagrees"));
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0, 0, -0.03]"), "mean_differs"));
	/* Les positions retenues des deux calculs s'écartent de 30 cm. */
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.3, 0, 0],"
				 " \"check_retained_minus_last_enu\": [0, 0, 0]"), "solutions_disagree"));
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0, 0, 0]"), "ok"));
	/* Un des deux champs manque ou n'a pas la bonne forme : à confirmer. Second calcul sans solution : dit une fois. */
	CHECK(!strcmp(raison(ANT ", " VIEUX), "retained_unknown"));
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_minus_last_enu\": [0, 0, 0]"), "retained_unknown"));
	CHECK(!strcmp(raison(ANT ", " VIEUX ", \"check_retained_enu\": [0.001, 0, 0.001],"
				 " \"check_retained_minus_last_enu\": [0, null, 0]"), "retained_unknown"));
	CHECK(!strcmp(raison(ANT ", \"check_retained_minus_last_enu\": [0, 0, 0]"), "check_missing"));
	/* Antenne sans modèle, et Galileo trop peu suivi pour contrôler. */
#define NEUF "\"check_retained_enu\": [0.001, 0, 0.001], \"check_retained_minus_last_enu\": [0, 0, 0]"
	CHECK(!strcmp(raison("\"antenna\": null, " NEUF), "antenna_no_model"));
	CHECK(!strcmp(raison(NEUF), "antenna_no_model"));
	CHECK(!strcmp(raison(ANT ", \"galileo_share\": 0.79, " NEUF), "check_missing"));
	CHECK(!strcmp(raison(ANT ", \"galileo_share\": 0.95, " NEUF), "ok"));
	CHECK(!strcmp(raison(ANT ", \"check_retained_enu\": [1e-9, 0, 0], \"check_retained_minus_last_enu\": [0, 0, 0]"),
		      "check_missing"));
}

/* Texte de la première raison, français puis anglais. */
static bool dit(mh_leve_qualite q, const char *fr, const char *en)
{
	mh_leve_decision d = mh_leve_juger(&q);
	bool ok = d.n == 1;
	for (int l = 0; l < 2; l++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_leve_texte(&q, &d, l, &b);
		bool bon = !mh_buf_failed(&b) && b.data && strstr(b.data, l ? en : fr);
		if (!bon)
			fprintf(stderr, "obtenu : %s\n", b.data ? b.data : "rien");
		ok = ok && bon;
		mh_buf_free(&b);
	}
	return ok;
}

static void textes(void)
{
	/* Juste au-dessus d'une limite, l'arrondi ne montre pas la limite elle-même. */
	mh_leve_qualite q = BON;
	q.ecart_plan_m = 0.05004;
	CHECK(dit(q, "s'écartent de plus de 5 cm en plan et de 0,40 cm en hauteur (limite : 5 cm)",
		  "differ by more than 5 cm horizontally and 0.40 cm in height (limit: 5 cm)"));
	q.ecart_plan_m = 0.01004;
	q.ecart_haut_m = 0.02004;
	CHECK(dit(q, "de plus de 1 cm en plan et de plus de 2 cm en hauteur", "by more than 1 cm horizontally and more than 2 cm in height"));
	q.ecart_plan_m = 0.0101;
	q.ecart_haut_m = 0.02;
	CHECK(dit(q, "de 1,01 cm en plan et de 2,00 cm en hauteur", "by 1.01 cm horizontally and 2.00 cm in height"));
	q = BON;
	q.sigma_haut_m = 0.05001;
	CHECK(dit(q, "de 0,10 cm en plan et de plus de 5 cm en hauteur", "is 0.10 cm horizontally and more than 5 cm in height"));
	q = BON;
	q.dernier_plan_m = 0.99;
	CHECK(dit(q, "s'écarte de la dernière solution de 99,00 cm en plan et de 0,20 cm en hauteur (limite : 5 cm)",
		  "differs from the last solution by 99.00 cm horizontally and 0.20 cm in height (limit: 5 cm)"));
	/* Accord. */
	q = BON;
	q.fixees = 1;
	CHECK(dit(q, "seulement 1 époque fixée sur 2880", "only 1 of 2880 epochs is fixed"));
	q.fixees = 0;
	CHECK(dit(q, "seulement 0 époque fixée sur 2880", "only 0 of 2880 epochs are fixed"));
	q.fixees = 2;
	CHECK(dit(q, "seulement 2 époques fixées sur 2880", "only 2 of 2880 epochs are fixed"));
}

int main(void)
{
	position_retenue();
	textes();
	decision();
	codes();
	lecture();
	printf("adoption d'un levé : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
