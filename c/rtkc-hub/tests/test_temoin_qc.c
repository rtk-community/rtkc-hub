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
		mh_t_epoch(&a, 23, 100000 + i * 100, 25, true);
		mh_t_epoch(&a, 23, 100000 + i * 100, 25, false);
	}
	assert(a.c.recues == 97 && a.c.lacunes == 3 && a.pas == 100);
	mh_t_fermer(&a, 110000, 9000, 0, doc);
	assert(strstr(doc, "\"pertes\"") && strstr(doc, "\"lacunes\":3"));
	for (int i = 0; i < 100; ++i)
		mh_t_epoch(&a, 23, 110000 + i * 100, 125 + i * 100, false);
	mh_t_fermer(&a, 120000, 9000, 0, doc);
	assert(strstr(doc, "\"fige\"") && strstr(doc, "\"recues\":0"));
	a.reprise = true;
	mh_t_epoch(&a, 23, 120000, 25, false);
	assert(a.c.lacunes == 100);
	mh_t_epoch(&a, 24, 120100, 25, false);
	assert(a.c.autres == 1 && a.station == 23);
	a.reprise = true;
	mh_t_epoch(&a, 24, 120200, 25, false);
	assert(a.c.lacunes == 0 && a.station == 24);
	mh_t_fermer(&a, 130000, 0, 0, doc);
	assert(strstr(doc, "\"silence\""));
	mh_t_epoch(&a, 24, 140000, 4000, false);
	mh_t_fermer(&a, 140000, 100, 0, doc);
	assert(strstr(doc, "\"retard\""));
	mh_t_fermer(&a, 150000, 100, 3, doc);
	assert(strstr(doc, "\"invalide\""));
	mh_t_epoch(&a, 24, 160000, 0, true);
	mh_t_epoch(&a, 24, 160100, 0, false);
	assert(a.c.incompletes == 1);
	for (int hz = 1; hz <= 20; hz = hz == 2 ? 5 : hz * 2) {
		a = (mh_temoin){0};
		for (int i = 0; i < hz * 10; ++i)
			mh_t_epoch(&a, 0, 604799000 + i * (1000 / hz), 70, false);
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
		mh_t_epoch(&a, 23, 109500 + i * 100, 25, false);
	mh_t_fermer(&a, 110000, 900, 0, doc);
	assert(strstr(doc, "\"degrade\"") && strstr(doc, "\"lacunes\":null"));
	for (int i = 0; i < 100; ++i)
		mh_t_epoch(&a, 23, 110000 + i * 100, 25, false);
	mh_t_fermer(&a, 120000, 9000, 0, doc);
	assert(strstr(doc, "\"ok\"") && strstr(doc, "\"lacunes\":0"));
	mh_t_epoch(&a, 23, 120000, 125, false);
	mh_t_epoch(&a, 23, 120010, 35, false);
	mh_t_fermer(&a, 130000, 100, 0, doc);
	assert(strstr(doc, "\"pertes\"") && strstr(doc, "\"repetitions\":1"));

	a = (mh_temoin){0};
	for (int i = 0; i < 5; ++i)
		mh_t_epoch(&a, 23, 10000 + i * 5000, 25, false);
	mh_t_fermer(&a, 30001, 500, 0, doc);
	assert(a.pas == 5000);
	mh_t_epoch(&a, 23, 35000, 5025, false);
	mh_t_epoch(&a, 23, 40000, 10025, false);
	mh_t_fermer(&a, 40001, 300, 0, doc);
	assert(strstr(doc, "\"fige\"") && strstr(doc, "\"recues\":0"));
	mh_t_fermer(&a, 50001, 300, 0, doc);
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
	cas();
	limites();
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
			mh_t_epoch(&a[j], (unsigned)j, 500000 + i * 50, 30, false);
			if (i % 200 == 199) {
				mh_t_fermer(&a[j], 500050 + i * 50, 10000, 0, doc);
				assert(strstr(doc, "\"ok\""));
			}
		}
	}
	double ms = 1000. * (clock() - debut) / CLOCKS_PER_SEC;
	struct rusage u;
	assert(getrusage(RUSAGE_SELF, &u) == 0 && fd == descripteurs());
	printf("%d points, CPU %.3f ms / 600 s, etat %zu octets, RSS processus %ld KiB, variation fd 0\n",
	       n, ms, (size_t)n * sizeof *a, u.ru_maxrss);
	free(a);
	return 0;
}
