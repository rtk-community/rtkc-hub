/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Bases couvertes » : budget d'appels, cases servies et texte du rappel (src/meteo_bases.c), sans base ni réseau. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "meteo_bases.h"

static int checks, failures;
#define CHECK(x)                                                                                                       \
	do {                                                                                                           \
		checks++;                                                                                              \
		if (!(x)) {                                                                                            \
			failures++;                                                                                    \
			fprintf(stderr, "%s:%d : %s\n", __FILE__, __LINE__, #x);                                      \
		}                                                                                                      \
	} while (0)

static mh_meteo_cellule cel(int32_t lat, int32_t lon)
{
	return (mh_meteo_cellule){.lat_cd = lat, .lon_cd = lon, .pas_cd = 10};
}

static void budget(void)
{
	CHECK(mh_mbases_cases_max(0) == 0);
	CHECK(mh_mbases_cases_max(8) == 0); /* 0,9 × 8 ÷ 8 = 0,9 */
	CHECK(mh_mbases_cases_max(9) == 1);
	CHECK(mh_mbases_cases_max(24) == 2);
	CHECK(mh_mbases_cases_max(80) == 9); /* juste entier : pas 8 */
	CHECK(mh_mbases_cases_max(9600) == 1080);
	CHECK(mh_mbases_cases_max(MH_METEO_QUOTA_MAX) == 112500);
	CHECK(mh_mbases_appels_jour(0) == 0 && mh_mbases_appels_jour(9) == 72);
}

static void cases(void)
{
	mh_mbases_case *v = nullptr;
	size_t n = 9;
	CHECK(mh_mbases_cases(nullptr, 0, 5, &v, &n) == 0 && v == nullptr && n == 0);
	const mh_meteo_cellule x = cel(4880, 230);
	CHECK(mh_mbases_trouver(nullptr, 0, &x) == nullptr);

	/* A : 1 base, B : 3 bases, C : 2 bases, D : 1 base (même latitude que A) */
	mh_meteo_cellule t[] = {cel(4880, 230), cel(-100, 500), cel(4350, -10), cel(-100, 500),
				cel(4880, 240), cel(4350, -10), cel(-100, 500)};
	enum { N = sizeof t / sizeof *t };
	CHECK(mh_mbases_cases(t, N, 3, &v, &n) == 0);
	CHECK(n == 4);
	if (n == 4) {
		CHECK(v[0].c.lat_cd == -100 && v[0].bases == 3 && v[0].servie);
		CHECK(v[1].c.lat_cd == 4350 && v[1].bases == 2 && v[1].servie);
		CHECK(v[2].c.lon_cd == 230 && v[2].bases == 1 && v[2].servie); /* à égalité : l'ordre de la case */
		CHECK(v[3].c.lon_cd == 240 && v[3].bases == 1 && !v[3].servie);
		const mh_meteo_cellule d = cel(4880, 240), absente = cel(0, 0);
		CHECK(mh_mbases_trouver(v, n, &d) == &v[3]);
		CHECK(mh_mbases_trouver(v, n, &absente) == nullptr);
	}
	free(v);
	/* Une seule case portée : la plus peuplée, pas la première. */
	mh_meteo_cellule u[] = {cel(10, 10), cel(20, 20), cel(20, 20)};
	CHECK(mh_mbases_cases(u, 3, 1, &v, &n) == 0 && n == 2 && !v[0].servie && v[1].servie);
	free(v);
	CHECK(mh_mbases_cases(u, 3, 0, &v, &n) == 0 && n == 2 && !v[0].servie && !v[1].servie);
	free(v);
}

static void courriel(uint64_t bases, const char *url, const char *compte, const char *lien)
{
	mh_buf o, c;
	mh_buf_init(&o, 0);
	mh_buf_init(&c, 0);
	CHECK(mh_mbases_courriel(bases, url, &o, &c) == 0);
	CHECK(strlen(o.data) == o.len - 1 && !strpbrk(o.data, "\r\n"));
	CHECK(strlen(c.data) == c.len - 1);
	CHECK(strstr(c.data, compte) != nullptr);
	CHECK(strstr(c.data, lien) != nullptr);
	CHECK(strstr(c.data, "Ce courriel n'est pas un accord") != nullptr);
	CHECK(strstr(c.data, "/api/") == nullptr); /* aucun lien qui agirait à la place du propriétaire */
	mh_buf_free(&o);
	mh_buf_free(&c);
}

int main(void)
{
	budget();
	cases();
	courriel(3, "https://hub.exemple.invalid/", "Vous avez 3 bases sans accord.", "\nhttps://hub.exemple.invalid/vigie/bases.html\n");
	courriel(1, "https://hub.exemple.invalid", "Vous avez 1 base sans accord.", "\nhttps://hub.exemple.invalid/vigie/bases.html\n");
	courriel(2, nullptr, "Vous avez 2 bases", "(adresse du hub), rubrique Bases");
	courriel(2, "", "Vous avez 2 bases", "(adresse du hub), rubrique Bases");
	printf("meteo_bases : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
