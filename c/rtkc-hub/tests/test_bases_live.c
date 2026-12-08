/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases qui diffusent maintenant (src/bases_live.c, propre au hub C) : lecture de /livesources du
 * caster, sources « RUNNING » seulement, noms triés sans doublon, entrées illisibles ignorées.
 */
#include <stdio.h>
#include <string.h>

#include "bases_live.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static int lire(const char *s, mh_live_set *set)
{
	return mh_live_parse(s, strlen(s), set);
}

static bool a(const mh_live_set *set, const char *mp)
{
	return mh_live_has(set, mp, strlen(mp));
}

static void forme_du_caster(void)
{
	mh_live_set set;
	/* Forme réelle (page Caster › État du back-office) : nœud local et nœud distant. */
	CHECK(lire("{\"LOCAL\":{\"hostname\":\"h\",\"start_date\":\"2026-12-13\",\"livesources\":{"
		   "\"QVNT\":{\"mountpoint\":\"QVNT\",\"state\":\"RUNNING\",\"type\":\"source\",\"nsubscribers\":2},"
		   "\"x1\":{\"mountpoint\":\"BRSL\",\"state\":\"RUNNING\"},"
		   "\"x2\":{\"mountpoint\":\"GRNG\",\"state\":\"INIT\"},"
		   "\"x3\":{\"mountpoint\":\"FETC\",\"state\":\"FETCHING\"}}},"
		   "\"N2\":{\"hostname\":\"n2\",\"livesources\":{\"CT01\":{\"state\":\"RUNNING\"},"
		   "\"x4\":{\"mountpoint\":\"QVNT\",\"state\":\"RUNNING\"}}}}",
		   &set) == 0);
	CHECK(set.n == 3); /* BRSL, CT01, QVNT (QVNT une seule fois) */
	CHECK(set.n == 3 && !strcmp(set.v[0], "BRSL") && !strcmp(set.v[1], "CT01") && !strcmp(set.v[2], "QVNT"));
	CHECK(a(&set, "QVNT") && a(&set, "BRSL") && a(&set, "CT01"));
	CHECK(!a(&set, "GRNG") && !a(&set, "FETC") && !a(&set, "x1") && !a(&set, "QVN") && !a(&set, "QVNTX"));
	CHECK(!mh_live_has(&set, "QVNT\0", 5)); /* octet nul : jamais égal */
	CHECK(!a(&set, ""));
	mh_live_free(&set);
	CHECK(set.n == 0 && set.v == nullptr);
}

static void sans_etat_et_cles(void)
{
	mh_live_set set;
	/* Sans état : la présence suffit. Sans `mountpoint` : la clé. */
	CHECK(lire("{\"LOCAL\":{\"livesources\":{\"AAA\":{},\"BBB\":{\"mountpoint\":\"CCC\"}}}}", &set) == 0);
	CHECK(set.n == 2 && !strcmp(set.v[0], "AAA") && !strcmp(set.v[1], "CCC"));
	mh_live_free(&set);
	/* Entrées ignorées : source non objet, état non texte, nom vide, nom avec octet nul,
	 * `mountpoint` non texte (clé prise), « RUNNING » suivi d'un octet nul. */
	CHECK(lire("{\"LOCAL\":{\"livesources\":{\"A\":1,\"B\":{\"state\":3},\"C\":{\"mountpoint\":\"\"},"
		   "\"D\":{\"mountpoint\":\"X\\u0000Y\"},\"G\":{\"mountpoint\":7},"
		   "\"H\":{\"state\":\"RUNNING\\u0000\"},\"\":{}}}}",
		   &set) == 0);
	CHECK(set.n == 1 && !strcmp(set.v[0], "G"));
	mh_live_free(&set);
	/* Clé avec un octet nul : jansson refuse tout le texte (illisible, rien n'est rendu). */
	CHECK(lire("{\"LOCAL\":{\"livesources\":{\"E\\u0000F\":{},\"G\":{}}}}", &set) == -1 && set.n == 0);
}

static void illisible(void)
{
	mh_live_set set;
	CHECK(lire("", &set) == -1 && set.n == 0);
	CHECK(lire("[]", &set) == -1 && set.n == 0);
	CHECK(lire("null", &set) == -1 && set.n == 0);
	CHECK(lire("{\"LOCAL\":", &set) == -1 && set.n == 0);
	/* clé en double refusée (comme un texte illisible) */
	CHECK(lire("{\"LOCAL\":{},\"LOCAL\":{}}", &set) == -1 && set.n == 0);
	/* objet sans sources : lisible, ensemble vide */
	CHECK(lire("{}", &set) == 0 && set.n == 0);
	mh_live_free(&set);
	CHECK(lire("{\"LOCAL\":{\"livesources\":[\"A\"]},\"B\":3,\"C\":{\"livesources\":null}}", &set) == 0 &&
	      set.n == 0);
	mh_live_free(&set);
	/* forme d'essai du banc (sans nœud) : rien ne compte comme base vivante */
	CHECK(lire("{\"BASE1\":{\"bytes\":10}}", &set) == 0 && set.n == 0);
	mh_live_free(&set);
	CHECK(mh_live_parse(nullptr, 0, &set) == -1 && set.n == 0);
}

static void beaucoup(void)
{
	/* 300 sources dans le désordre, dont des doublons : triées, uniques, toutes trouvées. */
	char doc[300 * 48 + 64];
	size_t l = (size_t)snprintf(doc, sizeof doc, "{\"LOCAL\":{\"livesources\":{");
	for (int i = 0; i < 300; i++)
		l += (size_t)snprintf(doc + l, sizeof doc - l, "%s\"k%d\":{\"mountpoint\":\"M%03d\"}", i ? "," : "", i,
				      (i * 37) % 150);
	snprintf(doc + l, sizeof doc - l, "}}}");
	mh_live_set set;
	CHECK(lire(doc, &set) == 0 && set.n == 150);
	bool trie = true, tous = true;
	for (size_t i = 1; i < set.n; i++)
		trie = trie && strcmp(set.v[i - 1], set.v[i]) < 0;
	for (int i = 0; i < 150; i++) {
		char mp[16];
		snprintf(mp, sizeof mp, "M%03d", i);
		tous = tous && a(&set, mp);
	}
	CHECK(trie && tous && !a(&set, "M150"));
	mh_live_free(&set);
}

int main(void)
{
	forme_du_caster();
	sans_etat_et_cles();
	illisible();
	beaucoup();
	printf("bases_live : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
