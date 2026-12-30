/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réserve du disque (src/disque_reserve.h) : règles, mesure et garde d'une écriture longue. De bout en bout,
 * sur de vrais petits disques : tools/essai_disque_reserve.py. */
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include "disque_reserve.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

#define GO ((uint64_t)1000000000u)

static void regles(void)
{
	/* 10 % du disque, 5 Go au moins, 20 Go au plus. */
	static const struct {
		uint64_t total, reserve;
	} cas[] = {{0, 5 * GO},	      {30 * GO, 5 * GO},   {50 * GO, 5 * GO},	{64 * GO, 6400000000u}, {120 * GO, 12 * GO},
		   {200 * GO, 20 * GO}, {250 * GO, 20 * GO}, {8000 * GO, 20 * GO}, {UINT64_MAX, 20 * GO}};
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++)
		CHECK(mh_reserve_regle(cas[i].total) == cas[i].reserve);
#ifdef MH_RESERVE_ESSAI
	CHECK(setenv("MH_RESERVE_ESSAI_OCTETS", "1000", 1) == 0);
	const uint64_t r = 1000;
#else
	/* Programme du paquet : la variable des essais n'y fait rien. */
	CHECK(setenv("MH_RESERVE_ESSAI_OCTETS", "1000", 1) == 0);
	const uint64_t r = 20 * GO;
#endif
	const uint64_t t = 250 * GO;
	CHECK(mh_reserve_octets(t) == r);
	/* Arrêt sous la réserve, reprise à un quart de plus, état gardé entre les deux. */
	CHECK(!mh_reserve_suspendre(t, r, false));
	CHECK(mh_reserve_suspendre(t, r - 1, false));
	CHECK(mh_reserve_suspendre(t, r + r / 4 - 1, true));
	CHECK(!mh_reserve_suspendre(t, r + r / 4, true));
	CHECK(mh_reserve_suspendre(t, 0, false) && mh_reserve_suspendre(t, 0, true));
	int changements = 0;
	bool s = false;
	for (int i = 0; i < 1000; i++) {
		bool n = mh_reserve_suspendre(t, i % 2 ? r + r / 10 : r - 1, s);
		changements += n != s;
		s = n;
	}
	CHECK(changements == 1);
	/* Fichier de taille connue : la réserve reste entière après lui, sans débordement. */
	CHECK(mh_reserve_tient(t, r + 10, 10));
	CHECK(!mh_reserve_tient(t, r + 10, 11));
	CHECK(mh_reserve_tient(t, r, 0));
	CHECK(!mh_reserve_tient(t, r - 1, 0));
	CHECK(!mh_reserve_tient(t, 5, UINT64_MAX));
}

static void mesure(const char *dossier)
{
	char c[4200], q[96];
	mh_place a, b;
	CHECK(mh_place_chemin(dossier, &a) == 0 && a.total > 0 && a.libre <= a.total);
	/* Pas encore créé : le premier dossier existant en remontant. */
	snprintf(c, sizeof c, "%s/pas/encore/la.rtcm", dossier);
	CHECK(mh_place_chemin(c, &b) == 0 && b.dev == a.dev && b.total == a.total);
	CHECK(mh_place_chemin("pas-encore-la", &b) == 0);
	CHECK(mh_place_chemin("/pas-encore-la", &b) == 0);
	CHECK(mh_place_chemin("", &b) == -1);
	/* Un lien mène au disque qu'il désigne. */
	snprintf(c, sizeof c, "%s/lien", dossier);
	CHECK(symlink("/proc/self", c) == 0);
	CHECK(mh_place_chemin(c, &b) == -1); /* /proc ne dit pas sa taille : inconnue, jamais « plein » */
	CHECK(mh_reserve_permet(c, UINT64_MAX));
	CHECK(unlink(c) == 0);
	CHECK(!mh_reserve_permet(dossier, UINT64_MAX));
	char *l = malloc(5001);
	if (l) {
		memset(l, 'a', 5000);
		l[5000] = '\0';
		CHECK(mh_place_chemin(l, &b) == -1);
		free(l);
	}
	int fd = open(dossier, O_RDONLY | O_CLOEXEC);
	CHECK(fd >= 0 && mh_place_fichier(fd, &b) == 0 && b.dev == a.dev);
	close(fd);
	CHECK(mh_place_fichier(-1, &b) == -1);
	mh_place_texte(&(mh_place){1, 250000000000, 4900000000}, q, sizeof q);
	CHECK(strstr(q, "4.9 Go libres"));
	mh_place_texte(&(mh_place){1, 100000000, 9000000}, q, sizeof q);
#ifdef MH_RESERVE_ESSAI
	CHECK(setenv("MH_RESERVE_ESSAI_OCTETS", "10000000", 1) == 0);
	mh_place_texte(&(mh_place){1, 100000000, 9000000}, q, sizeof q);
	CHECK(!strcmp(q, "9 Mo libres, réserve de 10 Mo"));
#endif
}

static void garde(const char *dossier)
{
	/* Relue seulement à son pas, et tout de suite la première fois. */
	mh_garde_disque g = {0};
	(void)mh_garde_disque_ouverte(&g, -1, dossier, 5000);
	CHECK(g.place.total > 0 && g.prochain_ms == 5000 + MH_RESERVE_PAS_MS);
	mh_place fausse = {42, 100, 1};
	g.place = fausse;
	g.suspendu = false;
	CHECK(mh_garde_disque_ouverte(&g, -1, dossier, 5000 + MH_RESERVE_PAS_MS - 1) && g.place.dev == 42);
	(void)mh_garde_disque_ouverte(&g, -1, dossier, 5000 + MH_RESERVE_PAS_MS);
	CHECK(g.place.dev != 42);
	/* Mesure impossible : l'état ne change pas, dans un sens comme dans l'autre. */
	mh_garde_disque i = {.suspendu = true};
	CHECK(!mh_garde_disque_ouverte(&i, -1, "/proc/self/stat", 1));
	mh_garde_disque j = {0};
	CHECK(mh_garde_disque_ouverte(&j, -1, "/proc/self/stat", 1));
}

int main(void)
{
	char d[] = "/tmp/test-disque-reserve-XXXXXX";
	if (!mkdtemp(d)) {
		perror("mkdtemp");
		return 1;
	}
	regles();
	mesure(d);
	garde(d);
	CHECK(rmdir(d) == 0);
	printf("réserve du disque : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
