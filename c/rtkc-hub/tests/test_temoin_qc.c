/* SPDX-License-Identifier: AGPL-3.0-or-later
 * gcc-14 -std=c23 -O2 -Wall -Wextra -Werror -Isrc tests/test_temoin_qc.c -o /tmp/test-temoin
 * Banc du surcoût du témoin seul, après le décodage RTCM préexistant. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <dirent.h>
#include <string.h>
#include <time.h>
#include <sys/resource.h>
#include "temoin_qc.h"

static void cas(void)
{
	mh_temoin a = {0};
	char doc[MH_T_JSON];
	for (int i = 0; i < 100; ++i) {
		if (i >= 30 && i <= 32)
			continue;
		mh_t_epoch(&a, 23, 1077, 1, 100000 + i * 100, 25, true);
		mh_t_epoch(&a, 23, 1087, 1, 100000 + i * 100, 25, false);
	}
	assert(a.c.recues == 97 && a.c.lacunes == 3 && a.pas == 100);
	mh_t_fermer(&a, 110000, 9000, 0, doc);
	assert(strstr(doc, "\"pertes\"") && strstr(doc, "\"lacunes\":3"));
	for (int i = 0; i < 100; ++i)
		mh_t_epoch(&a, 23, 1077, 1, 110000 + i * 100, 125 + i * 100, false);
	mh_t_fermer(&a, 120000, 9000, 0, doc);
	assert(strstr(doc, "\"fige\"") && strstr(doc, "\"recues\":0"));
	a.reprise = true;
	mh_t_epoch(&a, 23, 1077, 1, 120000, 25, false);
	assert(a.c.lacunes == 100);
	mh_t_epoch(&a, 24, 1077, 1, 120100, 25, false);
	assert(a.c.autres == 1 && a.station == 23);
	a.reprise = true;
	mh_t_epoch(&a, 24, 1077, 1, 120200, 25, false);
	assert(a.c.lacunes == 0 && a.station == 24);
	mh_t_fermer(&a, 130000, 0, 0, doc);
	assert(!strstr(doc, "\"ok\""));
	mh_t_epoch(&a, 24, 1077, 1, 140000, 4000, false);
	mh_t_fermer(&a, 140000, 100, 0, doc);
	assert(strstr(doc, "\"retard\""));
	mh_t_fermer(&a, 150000, 100, 3, doc);
	assert(strstr(doc, "\"invalide\""));
	mh_t_epoch(&a, 24, 1077, 1, 160000, 0, true);
	mh_t_epoch(&a, 24, 1077, 1, 160100, 0, false);
	assert(!a.fragment && a.c.recues == 2);
	for (int hz = 1; hz <= 20; hz = hz == 2 ? 5 : hz * 2) {
		a = (mh_temoin){0};
		for (int i = 0; i < hz * 10; ++i)
			mh_t_epoch(&a, 0, 1077, 1, 604799000 + i * (1000 / hz), 70, false);
		mh_t_fermer(&a, 604809000, 1024, 0, doc);
		assert(strstr(doc, "\"ok\"") && a.pas == (unsigned)(1000 / hz));
	}
}

/* Une rafale de fin de fenêtre, ou des octets sans progrès, ne valent
 * jamais dix secondes saines. Un ancien doublon ne prouve pas un gel. */
static void limites(void)
{
	mh_temoin a = {0};
	char doc[MH_T_JSON];
	for (int i = 0; i < 5; ++i)
		mh_t_epoch(&a, 23, 1077, 1, 109500 + i * 100, 25, false);
	mh_t_fermer(&a, 110000, 900, 0, doc);
	assert(strstr(doc, "\"degrade\"") && strstr(doc, "\"lacunes\":null"));
	for (int i = 0; i < 100; ++i)
		mh_t_epoch(&a, 23, 1077, 1, 110000 + i * 100, 25, false);
	mh_t_fermer(&a, 120000, 9000, 0, doc);
	assert(strstr(doc, "\"ok\"") && strstr(doc, "\"lacunes\":0"));
	mh_t_epoch(&a, 23, 1077, 1, 120000, 125, false);
	mh_t_epoch(&a, 23, 1077, 1, 120010, 35, false);
	mh_t_fermer(&a, 130000, 100, 0, doc);
	assert(strstr(doc, "\"irregulier\"") && strstr(doc, "\"repetitions\":1"));

	a = (mh_temoin){0};
	for (int i = 0; i < 5; ++i)
		mh_t_epoch(&a, 23, 1077, 1, 10000 + i * 5000, 25, false);
	mh_t_fermer(&a, 30001, 500, 0, doc);
	assert(a.pas == 5000);
	mh_t_epoch(&a, 23, 1077, 1, 35000, 5025, false);
	mh_t_epoch(&a, 23, 1077, 1, 40000, 10025, false);
	mh_t_fermer(&a, 40001, 300, 0, doc);
	assert(strstr(doc, "\"fige\"") && strstr(doc, "\"recues\":0"));
	mh_t_fermer(&a, 50001, 300, 0, doc);
	assert(strstr(doc, "\"inconnu\""));
}

static void variations(void)
{
	mh_temoin a = {0};
	char doc[MH_T_JSON];
	for (int i = 0; i < 100; i++)
		mh_t_epoch(&a, 23, 1077, 1, i * 100, 20, false);
	mh_t_fermer(&a, 10000, 8000, 0, doc);
	a.reprise = true;
	for (int i = 0; i < 10; i++)
		mh_t_epoch(&a, 23, 1077, 1, 16000 + i * 1000, 20, false);
	mh_t_fermer(&a, 26000, 900, 0, doc);
	assert(a.pas == 1000 && !strstr(doc, "\"pertes\""));
	for (int i = 0; i < 10; i++) {
		mh_t_epoch(&a, 24, 1077, 1, 26000 + i * 1000, 20, false);
		mh_t_epoch(&a, 23, 1077, 1, 26000 + i * 1000, 20, false);
	}
	assert(a.station == 23);
	for (int i = 0; i < 10; i++)
		mh_t_epoch(&a, 24, 1077, 1, 36000 + i * 1000, 20, false);
	assert(a.station == 24 && a.pas == 1000);
	for (unsigned pas = 5000; pas <= 30000; pas += 5000) {
		a = (mh_temoin){0};
		for (unsigned k = 0; k < 30; k++) {
			unsigned nb = 0;
			for (unsigned t = k * 10000; t < (k + 1) * 10000; t += 5000)
				if (t % pas == 0) {
					mh_t_epoch(&a, 23, 1077, 1, t, 20, false);
					nb++;
				}
			mh_t_fermer(&a, (k + 1) * 10000, nb * 120, 0, doc);
			assert(!strstr(doc, "\"pertes\"") && !strstr(doc, "\"silence\""));
			if (k > 16)
				assert(strstr(doc, nb ? "\"ok\"" : "\"attente\""));
		}
		assert(a.pas == pas);
	}
	for (int retard = -2000; retard <= 4000; retard += 3000) {
		a = (mh_temoin){0};
		for (int i = 0; i < 10; i++)
			mh_t_epoch(&a, 23, 1077, 1, 100000 + i * 1000, retard, false);
		mh_t_fermer(&a, 110000, 900, 0, doc);
		assert(strstr(doc, "\"recues\":10"));
		assert(strstr(doc, retard < 0 ? "\"horloge\"" : retard > 3000 ? "\"retard\"" : "\"ok\""));
	}
	a = (mh_temoin){0};
	mh_t_fermer(&a, 10000, 100, 0, doc);
	assert(strstr(doc, "\"inconnu\""));
	for (int i = 0; i < 100; i++) {
		int delai = i >= 30 && i < 43 ? (43 - i) * 100 : 0;
		mh_t_epoch(&a, 23, 1077, 1, 10000 + i * 100 + delai, delai, false);
	}
	mh_t_fermer(&a, 20000, 9000, 0, doc);
	assert(strstr(doc, "\"irregulier\"") && strstr(doc, "\"lacunes\":0"));
}

/* Une époque répartie sur plusieurs messages : ses fragments ne sont pas des répétitions. */
static void epoque(mh_temoin *a, int64_t t, int64_t now, int messages)
{
	for (int m = 0; m < messages; m++)
		mh_t_epoch(a, 23, 1077 + (unsigned)m * 10, 1, now + m * 5, now + m * 5 - t, m + 1 < messages);
}

static void plusieurs_messages(void)
{
	char doc[MH_T_JSON];
	for (int messages = 1; messages <= 5; messages++)
		for (int pas = 100; pas <= 1000; pas *= 10) {
			mh_temoin a = {0};
			for (int t = 0; t < 10000; t += pas)
				epoque(&a, t, t + 20, messages);
			mh_t_fermer(&a, 10000, 9000, 0, doc);
			assert(strstr(doc, "\"ok\""));
			/* Un à-coup de 2,8 s en fin de fenêtre, tout arrive ensuite. */
			for (int t = 10000; t < 17200; t += pas)
				epoque(&a, t, t + 20, messages);
			mh_t_fermer(&a, 20000, 6000, 0, doc);
			assert(strstr(doc, "\"irregulier\""));
			/* Une vraie répétition reste un flux figé. */
			for (int t = 20000; t < 30000; t += pas)
				epoque(&a, (int64_t)17199 / pas * pas, t + 20, messages);
			mh_t_fermer(&a, 30000, 9000, 0, doc);
			assert(strstr(doc, "\"fige\""));
		}
	/* Salve lente à cheval sur deux fenêtres. */
	mh_temoin a = {0};
	for (int k = 0; k < 10; k++) {
		for (int m = 0; m < 4; m++) {
			if (m == 2) {
				mh_t_fermer(&a, 10000 + k * 30000, 400, 0, doc);
				assert(!strstr(doc, "\"fige\""));
			}
			mh_t_epoch(&a, 23, 1077 + (unsigned)m * 10, 1, 9950 + k * 30000 + m * 40, 20 + m * 40, m < 3);
		}
		for (int f = 1; f < 3; f++) {
			mh_t_fermer(&a, 10000 + k * 30000 + f * 10000, 50, 0, doc);
			assert(!strstr(doc, "\"fige\""));
		}
	}
}

/* Base saine à 30 s et trois constellations. L'époque commence 0,4 s avant la fin
 * d'une fenêtre ; un à-coup du réseau repousse la suite de 1,5 s, dans la suivante. */
static void suite_en_retard(void)
{
	mh_temoin a = {0};
	char doc[MH_T_JSON];
	for (int k = 0; k < 12; k++) {
		int64_t t = 9600 + k * 30000, suite = t + (k >= 8 ? 1500 : 20);
		mh_t_epoch(&a, 23, 1077, 7, t, 100, true);
		if (k >= 8)
			mh_t_fermer(&a, t + 400, 60, 0, doc);
		mh_t_epoch(&a, 23, 1087, 7, suite, suite - t + 100, true);
		mh_t_epoch(&a, 23, 1097, 7, suite + 5, suite - t + 105, false);
		for (int f = k >= 8; f < 3; f++) {
			mh_t_fermer(&a, t + 400 + f * 10000, f <= 1 ? 120 : 0, 0, doc);
			assert(!strstr(doc, "\"fige\"") && strstr(doc, "\"repetitions\":0"));
			assert(k < 8 || strstr(doc, "\"attente\""));
		}
	}
	assert(a.pas == 30000);
	/* 1 Hz et quatre constellations, un même type coupé en deux, MSM4 et MSM7 ensemble. */
	static const struct {
		unsigned type;
		uint64_t sats;
	} flux[][4] = {{{1077, 7}, {1087, 7}, {1097, 7}, {1127, 7}},
		       {{1077, 7}, {1077, 56}, {1087, 7}, {1087, 56}},
		       {{1074, 7}, {1077, 7}, {1004, UINT64_MAX}, {1012, UINT64_MAX}}};
	for (size_t j = 0; j < sizeof flux / sizeof flux[0]; j++) {
		a = (mh_temoin){0};
		for (int i = 0; i < 10; i++)
			for (int m = 0; m < 4; m++)
				mh_t_epoch(&a, 23, flux[j][m].type, flux[j][m].sats, i * 1000 + m * 5, 50 + m * 5, m < 3);
		mh_t_fermer(&a, 10000, 5000, 0, doc);
		assert(strstr(doc, "\"ok\"") && strstr(doc, "\"repetitions\":0"));
		/* Flux figé dont la trame de fin a été filtrée : la série, puis un seul message. */
		for (int m0 = 0; m0 < 2; m0++) {
			for (int i = 0; i < 10; i++)
				for (int m = m0; m < (m0 ? 2 : 3); m++) {
					int64_t now = 10000 + (m0 * 10 + i) * 1000 + m * 5;
					mh_t_epoch(&a, 23, flux[j][m].type, flux[j][m].sats, now, now - 8950, true);
				}
			mh_t_fermer(&a, 20000 + m0 * 10000, 5000, 0, doc);
			assert(strstr(doc, "\"fige\"") && strstr(doc, "\"recues\":0"));
		}
	}
}

static void cadences(void)
{
	static const int pas[] = {50, 100, 125, 200, 250, 500, 1000, 2000, 2500, 5000};
	char doc[MH_T_JSON];
	for (size_t i = 0; i < sizeof pas / sizeof pas[0]; i++) {
		mh_temoin a = {0};
		for (int k = 0; k < 6; k++) {
			for (int t = k * 10000; t < (k + 1) * 10000; t += pas[i])
				mh_t_epoch(&a, 23, 1077, 1, t, 20, false);
			mh_t_fermer(&a, (k + 1) * 10000, 9000, 0, doc);
		}
		assert(a.pas == (unsigned)pas[i] && strstr(doc, "\"ok\""));
	}
}

/* Base à 30 s dont les messages de position arrivent toutes les 10 s. */
static void base_lente(void)
{
	mh_temoin a = {0};
	char doc[MH_T_JSON];
	for (int k = 0; k < 18; k++) {
		if (k % 3 == 0)
			mh_t_epoch(&a, 23, 1077, 1, k * 10000 + 100, 20, false);
		mh_t_fermer(&a, (k + 1) * 10000, 60, 0, doc);
		assert(!strstr(doc, "\"inconnu\""));
	}
	assert(a.pas == 30000 && strstr(doc, "\"attente\""));
	/* Un octet abîmé pendant l'attente normale n'est pas une panne... */
	mh_t_epoch(&a, 23, 1077, 1, 180100, 20, false);
	mh_t_fermer(&a, 190000, 60, 0, doc);
	mh_t_fermer(&a, 200000, 60, 1, doc);
	assert(strstr(doc, "\"attente\"") && strstr(doc, "\"crc\":1"));
	/* ... mais il compte dès que l'attente est dépassée. */
	mh_t_fermer(&a, 260000, 60, 1, doc);
	assert(strstr(doc, "\"invalide\""));
}

static int descripteurs(void)
{
	DIR *dir = opendir("/proc/self/fd");
	assert(dir);
	int n = 0;
	while (readdir(dir))
		n++;
	closedir(dir);
	return n;
}

int main(int argc, char **argv)
{
	variations();
	cas();
	limites();
	plusieurs_messages();
	suite_en_retard();
	cadences();
	base_lente();
	if (argc == 1) {
		puts("cas témoin OK");
		return 0;
	}
	int n = atoi(argv[1]);
	assert(n > 0 && n <= 500);
	mh_temoin *a = calloc((size_t)n, sizeof *a);
	assert(a);
	char doc[MH_T_JSON];
	clock_t debut = clock();
	int fd = descripteurs();
	/* 600 s synthétiques à 20 Hz. Les autres traitements QC ne sont pas inclus. */
	for (int i = 0; i < 12000; i++) {
		for (int j = 0; j < n; j++) {
			mh_t_epoch(&a[j], (unsigned)j, 1077, 1, 500000 + i * 50, 30, false);
			if (i % 200 == 199) {
				mh_t_fermer(&a[j], 500050 + i * 50, 10000, 0, doc);
				assert(strstr(doc, "\"ok\""));
			}
		}
	}
	double ms = 1000. * (double)(clock() - debut) / CLOCKS_PER_SEC;
	struct rusage u;
	assert(getrusage(RUSAGE_SELF, &u) == 0 && fd == descripteurs());
	printf("%d points, CPU %.3f ms / 600 s, etat %zu octets, RSS processus %ld KiB, variation fd 0\n",
	       n, ms, (size_t)n * sizeof *a, u.ru_maxrss);
	free(a);
	return 0;
}
