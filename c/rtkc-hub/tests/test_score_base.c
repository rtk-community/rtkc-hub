/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Score de qualité d'une base muette (src/score_base.c, propre au hub C) : règle juste avant et
 * juste après le seuil de 5 minutes, base revenue, base jamais vue, score ancien, annotation des
 * réponses (tableau, objet « items », une base, carte des rovers), objets laissés tels quels.
 */
#include <stdio.h>
#include <string.h>

#include "score_base.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static mh_score_etat regle(bool a_score, bool vu, int64_t silence, bool qc, int64_t qc_age)
{
	mh_score_entree e = {.a_score = a_score, .vu = vu, .silence_s = silence, .qc = qc, .qc_age_s = qc_age};
	return mh_score_regle(&e);
}

static void seuil(void)
{
	CHECK(MH_SCORE_MUETTE_S == 300);
	/* Juste avant le seuil : la base diffuse encore, son score est actuel. */
	CHECK(regle(true, true, 299, true, 10) == MH_SCORE_ACTUEL);
	CHECK(regle(true, true, 0, true, 0) == MH_SCORE_ACTUEL);
	/* Au seuil et juste après : muette, plus de score actuel. */
	CHECK(regle(true, true, 300, true, 10) == MH_SCORE_MUETTE);
	CHECK(regle(true, true, 301, true, 301) == MH_SCORE_MUETTE);
	CHECK(regle(true, true, 11520, true, 11520) == MH_SCORE_MUETTE);
	/* Jamais aucune donnée reçue : muette, même avec un score. */
	CHECK(regle(true, false, 0, true, 0) == MH_SCORE_MUETTE);
	/* Base revenue : donnée fraîche et score recalculé, de nouveau actuel. */
	CHECK(regle(true, true, 4, true, 8) == MH_SCORE_ACTUEL);
	/* Base qui diffuse mais score plus recalculé (contrôle qualité arrêté) : ancien. */
	CHECK(regle(true, true, 4, true, 299) == MH_SCORE_ACTUEL);
	CHECK(regle(true, true, 4, true, 300) == MH_SCORE_ANCIEN);
	CHECK(regle(true, true, 4, false, 0) == MH_SCORE_ANCIEN);
	/* Sans score : rien à cacher, quel que soit le silence. */
	CHECK(regle(false, true, 99999, true, 99999) == MH_SCORE_SANS);
	CHECK(regle(false, false, 0, false, 0) == MH_SCORE_SANS);
	/* Âge négatif (horloges décalées) : compté 0 par l'annotation, jamais muette pour autant. */
	CHECK(regle(true, true, -5, true, -5) == MH_SCORE_ACTUEL);
	CHECK(strcmp(mh_score_etat_nom(MH_SCORE_ACTUEL), "actuel") == 0);
	CHECK(strcmp(mh_score_etat_nom(MH_SCORE_MUETTE), "muette") == 0);
	CHECK(strcmp(mh_score_etat_nom(MH_SCORE_ANCIEN), "ancien") == 0);
	CHECK(strcmp(mh_score_etat_nom(MH_SCORE_SANS), "sans_score") == 0);
}

static json_t *lire(const char *s)
{
	json_error_t e;
	json_t *v = json_loads(s, 0, &e);
	if (!v)
		fprintf(stderr, "JSON d'essai illisible : %s\n", e.text);
	return v;
}

static json_int_t entier(const json_t *o, const char *k)
{
	return json_integer_value(json_object_get(o, k));
}

static const char *texte(const json_t *o, const char *k)
{
	const char *s = json_string_value(json_object_get(o, k));
	return s ? s : "";
}

/* Relevé : MUET (3 h 12 min de silence), JUSTE (299 s), PILE (300 s), REVENUE (fraîche), JAMAIS
 * (jamais vue), ANCIEN (diffuse, score vieux de 2 h), NEGATIF (horloge en avance). */
static const char *RELEVE =
    "{\"MUET\":{\"vu\":\"2026-12-22T10:00:00+00:00\",\"qc\":\"2026-12-22T09:59:50+00:00\",\"silence_s\":11520,\"qc_age_s\":11530},"
    "\"JUSTE\":{\"vu\":\"2026-12-22T13:07:01+00:00\",\"qc\":\"2026-12-22T13:07:01+00:00\",\"silence_s\":299,\"qc_age_s\":299},"
    "\"PILE\":{\"vu\":\"2026-12-22T13:07:00+00:00\",\"qc\":\"2026-12-22T13:11:59+00:00\",\"silence_s\":300,\"qc_age_s\":1},"
    "\"REVENUE\":{\"vu\":\"2026-12-22T13:11:56+00:00\",\"qc\":\"2026-12-22T13:11:50+00:00\",\"silence_s\":4,\"qc_age_s\":10},"
    "\"JAMAIS\":{\"vu\":null,\"qc\":\"2026-12-22T13:11:50+00:00\",\"silence_s\":null,\"qc_age_s\":10},"
    "\"ANCIEN\":{\"vu\":\"2026-12-22T13:11:56+00:00\",\"qc\":\"2026-12-22T11:12:00+00:00\",\"silence_s\":4,\"qc_age_s\":7200},"
    "\"NEGATIF\":{\"vu\":\"2026-12-22T13:12:30+00:00\",\"qc\":\"2026-12-22T13:12:30+00:00\",\"silence_s\":-30,\"qc_age_s\":-30}}";

static void annotation(void)
{
	json_t *rel = lire(RELEVE);
	json_t *a = lire("[{\"mountpoint\":\"MUET\",\"health_score\":83,\"followed\":true},"
			 "{\"mountpoint\":\"JUSTE\",\"health_score\":100},"
			 "{\"mountpoint\":\"PILE\",\"health_score\":100},"
			 "{\"mountpoint\":\"REVENUE\",\"health_score\":91},"
			 "{\"mountpoint\":\"JAMAIS\",\"health_score\":9},"
			 "{\"mountpoint\":\"ANCIEN\",\"health_score\":70},"
			 "{\"mountpoint\":\"NEGATIF\",\"health_score\":50},"
			 "{\"mountpoint\":\"MUET\",\"health_score\":null},"
			 "{\"mountpoint\":\"INCONNUE\",\"health_score\":77},"
			 "{\"health_score\":12}, 5, null]");
	CHECK(rel && a);
	if (!rel || !a)
		goto fin;
	CHECK(mh_score_annoter_tableau(a, "health_score", rel) == 0);
	json_t *m = json_array_get(a, 0);
	/* Muette : score null, dernier score à part, silence et dernière donnée. */
	CHECK(json_is_null(json_object_get(m, "health_score")));
	CHECK(strcmp(texte(m, "score_etat"), "muette") == 0);
	CHECK(entier(m, "dernier_score") == 83);
	CHECK(strcmp(texte(m, "dernier_score_at"), "2026-12-22T09:59:50+00:00") == 0);
	CHECK(entier(m, "silence_s") == 11520);
	CHECK(strcmp(texte(m, "derniere_donnee"), "2026-12-22T10:00:00+00:00") == 0);
	CHECK(json_is_true(json_object_get(m, "followed")));
	/* Juste avant le seuil : nombre gardé, rien d'autre que l'état. */
	json_t *j = json_array_get(a, 1);
	CHECK(entier(j, "health_score") == 100 && strcmp(texte(j, "score_etat"), "actuel") == 0);
	CHECK(json_object_size(j) == 3);
	/* Au seuil : muette. */
	json_t *p = json_array_get(a, 2);
	CHECK(json_is_null(json_object_get(p, "health_score")) && strcmp(texte(p, "score_etat"), "muette") == 0);
	CHECK(entier(p, "silence_s") == 300 && entier(p, "dernier_score") == 100);
	/* Base revenue : de nouveau un nombre. */
	json_t *r = json_array_get(a, 3);
	CHECK(entier(r, "health_score") == 91 && strcmp(texte(r, "score_etat"), "actuel") == 0);
	CHECK(!json_object_get(r, "dernier_score") && !json_object_get(r, "silence_s"));
	/* Jamais vue : muette, silence inconnu (null), aucune date de dernière donnée. */
	json_t *n = json_array_get(a, 4);
	CHECK(json_is_null(json_object_get(n, "health_score")) && strcmp(texte(n, "score_etat"), "muette") == 0);
	CHECK(json_is_null(json_object_get(n, "silence_s")) && json_is_null(json_object_get(n, "derniere_donnee")));
	CHECK(entier(n, "dernier_score") == 9);
	/* Score ancien : null, dernier score à part, pas de silence (la base diffuse). */
	json_t *o = json_array_get(a, 5);
	CHECK(json_is_null(json_object_get(o, "health_score")) && strcmp(texte(o, "score_etat"), "ancien") == 0);
	CHECK(entier(o, "dernier_score") == 70 && strcmp(texte(o, "dernier_score_at"), "2026-12-22T11:12:00+00:00") == 0);
	CHECK(!json_object_get(o, "silence_s") && !json_object_get(o, "derniere_donnee"));
	/* Âge négatif : actuel. */
	CHECK(strcmp(texte(json_array_get(a, 6), "score_etat"), "actuel") == 0);
	/* Muette sans score : rien à cacher. */
	json_t *s = json_array_get(a, 7);
	CHECK(strcmp(texte(s, "score_etat"), "sans_score") == 0 && json_object_size(s) == 3);
	/* Base absente du relevé, objet sans point de montage, autres valeurs : laissés tels quels. */
	CHECK(json_object_size(json_array_get(a, 8)) == 2 && entier(json_array_get(a, 8), "health_score") == 77);
	CHECK(json_object_size(json_array_get(a, 9)) == 1);
	CHECK(json_integer_value(json_array_get(a, 10)) == 5 && json_is_null(json_array_get(a, 11)));
fin:
	json_decref(a);
	json_decref(rel);
}

static void carte_et_objet(void)
{
	json_t *rel = lire(RELEVE);
	json_t *fc = lire("{\"type\":\"FeatureCollection\",\"features\":["
			  "{\"type\":\"Feature\",\"properties\":{\"kind\":\"rover\",\"mountpoint\":\"MUET\",\"distance_km\":3}},"
			  "{\"type\":\"Feature\",\"properties\":{\"kind\":\"base\",\"mountpoint\":\"MUET\",\"score\":83}},"
			  "{\"type\":\"Feature\",\"properties\":{\"kind\":\"base\",\"mountpoint\":\"REVENUE\",\"score\":91}},"
			  "{\"type\":\"Feature\"}]}");
	json_t *un = lire("{\"mountpoint\":\"MUET\",\"health_score\":100,\"last_seen_at\":\"2026-12-22T10:00:00+00:00\"}");
	json_t *items = lire("{\"total\":2,\"items\":[{\"mountpoint\":\"MUET\",\"health_score\":83},"
			     "{\"mountpoint\":\"REVENUE\",\"health_score\":91}]}");
	CHECK(rel && fc && un && items);
	if (!rel || !fc || !un || !items)
		goto fin;
	CHECK(mh_score_annoter_carte(fc, rel) == 0);
	json_t *f = json_object_get(fc, "features");
	json_t *rover = json_object_get(json_array_get(f, 0), "properties");
	CHECK(json_object_size(rover) == 3 && !json_object_get(rover, "score_etat"));
	json_t *b = json_object_get(json_array_get(f, 1), "properties");
	CHECK(json_is_null(json_object_get(b, "score")) && entier(b, "dernier_score") == 83 &&
	      strcmp(texte(b, "score_etat"), "muette") == 0 && entier(b, "silence_s") == 11520);
	json_t *b2 = json_object_get(json_array_get(f, 2), "properties");
	CHECK(entier(b2, "score") == 91 && strcmp(texte(b2, "score_etat"), "actuel") == 0);
	CHECK(mh_score_annoter(un, "health_score", rel) == 0);
	CHECK(json_is_null(json_object_get(un, "health_score")) && entier(un, "dernier_score") == 100);
	CHECK(strcmp(texte(un, "last_seen_at"), texte(un, "derniere_donnee")) == 0);
	CHECK(mh_score_annoter_tableau(json_object_get(items, "items"), "health_score", rel) == 0);
	CHECK(json_is_null(json_object_get(json_array_get(json_object_get(items, "items"), 0), "health_score")));
	CHECK(entier(json_array_get(json_object_get(items, "items"), 1), "health_score") == 91);
	CHECK(entier(items, "total") == 2);
	/* Pas de tableau ou pas d'objet : rien à faire, pas d'erreur. */
	CHECK(mh_score_annoter_tableau(nullptr, "health_score", rel) == 0);
	CHECK(mh_score_annoter(nullptr, "health_score", rel) == 0);
	CHECK(mh_score_annoter_carte(items, rel) == 0);
fin:
	json_decref(fc);
	json_decref(un);
	json_decref(items);
	json_decref(rel);
}

int main(void)
{
	seuil();
	annotation();
	carte_et_objet();
	printf("score_base : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
