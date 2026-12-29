/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Aperçus de l'assistant IA gardés en mémoire (src/ai_apercus.c) : octets rendus à l'identique, une seule
 * fois ; refus (inconnu, autre compte, périmé, réglage, question ou base changés) ; bornes par compte, en
 * nombre et en octets ; effacement ; aperçu préparé pendant un effacement ; fils concurrents.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ai_apercus.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static mh_ai_apercu_lien lien(int64_t compte, const char *question, const char *base, const char *reglage)
{
	mh_ai_apercu_lien l = {.compte = compte};
	CHECK(mh_ai_apercu_demande(question, strlen(question), base, l.demande) == 0);
	CHECK(mh_ai_apercu_demande(reglage, strlen(reglage), nullptr, l.reglage) == 0);
	return l;
}

static int garder(const mh_ai_apercu_lien *l, const char *corps, size_t n, double quand, char num[33])
{
	char *copie = malloc(n + 1);
	if (!copie)
		return -1;
	memcpy(copie, corps, n);
	mh_ai_apercu a = {.corps = copie, .n = n, .contexte = 7, .empreinte = "abc"};
	int rc = mh_ai_apercu_garder(l, &a, mh_ai_apercus_tour(), quand, num);
	memset(copie, 'x', n); /* le corps gardé est une copie */
	free(copie);
	return rc;
}

static mh_ai_apercu_issue prendre(const char *num, const mh_ai_apercu_lien *l, double quand)
{
	mh_ai_apercu a;
	mh_ai_apercu_issue r = mh_ai_apercu_prendre(num, strlen(num), l, quand, &a);
	CHECK((r == MH_APERCU_PRIS) == (a.corps != nullptr));
	mh_ai_apercu_liberer(&a);
	return r;
}

static size_t combien(void)
{
	size_t n, o;
	mh_ai_apercus_compte(&n, &o);
	CHECK(n > 0 || o == 0);
	return n;
}

static void liens(void)
{
	char num[33], autre[33];
	mh_ai_apercu a;
	mh_ai_apercu_lien l = lien(1, "Que faire ?", "BASE", "r1");
	CHECK(garder(&l, "{\"a\":\"é\"}", 10, 100, num) == 0 && strlen(num) == MH_APERCU_NUMERO);
	CHECK(mh_ai_apercu_prendre(num, 32, &l, 399.9, &a) == MH_APERCU_PRIS);
	CHECK(a.n == 10 && !memcmp(a.corps, "{\"a\":\"é\"}", 10) && a.contexte == 7 && !strcmp(a.empreinte, "abc"));
	mh_ai_apercu_liberer(&a);
	CHECK(!a.corps && combien() == 0);
	CHECK(prendre(num, &l, 100) == MH_APERCU_INCONNU); /* déjà servi */

	/* un autre compte : même issue qu'un numéro jamais donné, et l'aperçu reste à son compte */
	mh_ai_apercu_lien l2 = lien(2, "Que faire ?", "BASE", "r1");
	CHECK(garder(&l, "abc", 3, 100, num) == 0);
	CHECK(prendre(num, &l2, 100) == MH_APERCU_INCONNU && combien() == 1);
	CHECK(prendre("", &l, 100) == MH_APERCU_INCONNU && prendre("0123456789012345678901234567890!", &l, 100) == MH_APERCU_INCONNU);
	CHECK(prendre(num, &l, 100) == MH_APERCU_PRIS);

	/* chaque refus retire l'aperçu : il ne servira plus */
	const struct {
		mh_ai_apercu_lien l;
		double quand;
		mh_ai_apercu_issue r;
	} refus[] = {
		{l, 400, MH_APERCU_PERIME},
		{lien(1, "Que faire ?", "BASE", "r2"), 100, MH_APERCU_REGLAGE},
		{lien(1, "Que faire !", "BASE", "r1"), 100, MH_APERCU_DEMANDE},
		{lien(1, "Que faire ?", "BASF", "r1"), 100, MH_APERCU_DEMANDE},
		{lien(1, "Que faire ?", nullptr, "r1"), 100, MH_APERCU_DEMANDE},
	};
	for (size_t i = 0; i < sizeof refus / sizeof refus[0]; i++) {
		CHECK(garder(&l, "abc", 3, 100, num) == 0);
		CHECK(prendre(num, &refus[i].l, refus[i].quand) == refus[i].r);
		CHECK(prendre(num, &l, 100) == MH_APERCU_INCONNU && combien() == 0);
	}
	/* la frontière entre la base et la question ne se déplace pas */
	mh_ai_apercu_lien p = lien(1, "Cquestion", "AB", "r"), q = lien(1, "question", "ABC", "r");
	CHECK(strcmp(p.demande, q.demande) != 0);

	/* effacement : tout part, et un aperçu préparé avant n'entre plus */
	uint64_t tour = mh_ai_apercus_tour();
	CHECK(garder(&l, "abc", 3, 100, num) == 0 && garder(&l2, "abc", 3, 100, autre) == 0 && strcmp(num, autre) != 0);
	mh_ai_apercus_effacer();
	CHECK(combien() == 0 && prendre(num, &l, 100) == MH_APERCU_INCONNU);
	a = (mh_ai_apercu){.corps = num, .n = 3};
	CHECK(mh_ai_apercu_garder(&l, &a, tour, 100, autre) == 1 && !autre[0] && combien() == 0);

	/* balayage */
	CHECK(garder(&l, "abc", 3, 100, num) == 0 && garder(&l, "abc", 3, 200, autre) == 0);
	mh_ai_apercus_balayer(399);
	CHECK(combien() == 2);
	mh_ai_apercus_balayer(400);
	CHECK(combien() == 1 && prendre(num, &l, 100) == MH_APERCU_INCONNU && prendre(autre, &l, 400) == MH_APERCU_PRIS);
}

static void bornes(void)
{
	char num[MH_APERCUS_TOTAL + 8][33], x[33];
	mh_ai_apercu_lien l = lien(1, "q", nullptr, "r");
	for (int i = 0; i <= MH_APERCUS_PAR_COMPTE; i++)
		CHECK(garder(&l, "abc", 3, 100, num[i]) == 0);
	CHECK(combien() == MH_APERCUS_PAR_COMPTE && prendre(num[0], &l, 100) == MH_APERCU_INCONNU);
	CHECK(prendre(num[1], &l, 100) == MH_APERCU_PRIS);
	mh_ai_apercus_effacer();
	for (int i = 0; i < MH_APERCUS_TOTAL + 8; i++) {
		l.compte = 100 + i;
		CHECK(garder(&l, "abc", 3, 100, num[i]) == 0);
	}
	CHECK(combien() == MH_APERCUS_TOTAL);
	l.compte = 107;
	CHECK(prendre(num[7], &l, 100) == MH_APERCU_INCONNU);
	l.compte = 108;
	CHECK(prendre(num[8], &l, 100) == MH_APERCU_PRIS);
	mh_ai_apercus_effacer();

	char *gros = calloc(1, MH_APERCU_OCTETS + 1);
	CHECK(gros != nullptr);
	if (!gros)
		return;
	CHECK(garder(&l, gros, MH_APERCU_OCTETS + 1, 100, x) == -1 && !x[0] && garder(&l, gros, 0, 100, x) == -1);
	for (int i = 0; i < 12; i++) {
		size_t n, o;
		l.compte = i;
		CHECK(garder(&l, gros, MH_APERCU_OCTETS, 100, x) == 0);
		mh_ai_apercus_compte(&n, &o);
		CHECK(o == n * MH_APERCU_OCTETS && o <= MH_APERCUS_OCTETS);
	}
	free(gros);
	mh_ai_apercus_effacer();
	CHECK(combien() == 0);
}

/* Huit fils prennent les mêmes numéros : chacun ne sort qu'une fois. */
enum { FILS = 8, TOURS = 400 };
static char commun[33];
static mh_ai_apercu_lien lien_commun;
static _Atomic int pris;
static pthread_barrier_t depart;

static void *fil(void *arg)
{
	(void)arg;
	for (int i = 0; i < TOURS; i++) {
		pthread_barrier_wait(&depart);
		mh_ai_apercu a;
		if (mh_ai_apercu_prendre(commun, 32, &lien_commun, 100, &a) == MH_APERCU_PRIS)
			atomic_fetch_add(&pris, 1);
		mh_ai_apercu_liberer(&a);
		mh_ai_apercus_balayer(100);
		pthread_barrier_wait(&depart);
	}
	return nullptr;
}

static void concurrence(void)
{
	pthread_t t[FILS];
	lien_commun = lien(1, "q", nullptr, "r");
	CHECK(pthread_barrier_init(&depart, nullptr, FILS + 1) == 0);
	for (int i = 0; i < FILS; i++)
		if (pthread_create(&t[i], nullptr, fil, nullptr) != 0)
			abort();
	for (int i = 0; i < TOURS; i++) {
		CHECK(garder(&lien_commun, "abc", 3, 100, commun) == 0);
		pthread_barrier_wait(&depart);
		pthread_barrier_wait(&depart);
	}
	for (int i = 0; i < FILS; i++)
		pthread_join(t[i], nullptr);
	pthread_barrier_destroy(&depart);
	CHECK(atomic_load(&pris) == TOURS && combien() == 0);
}

int main(void)
{
	liens();
	bornes();
	concurrence();
	printf("test_ai_apercus : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
