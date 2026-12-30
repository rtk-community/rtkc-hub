/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Durée du journal de vbsd (src/vbs_journal.c, propre au hub C) : lecture du réglage (toute valeur
 * douteuse refusée), journal.conf lu exactement comme tiers/vbsd/journal.sh (mêmes cas que
 * tiers/vbsd/essais/essai-journal.sh), écriture atomique (rien de réécrit s'il est déjà à jour, droits
 * 0644, aucun fichier temporaire laissé), noms des fichiers du journal, premier jour gardé (mêmes
 * bornes que la purge du conteneur) et inventaire du dossier. Le côté routes (droits, journal,
 * purge réelle) est essayé de bout en bout par tools/essai_vbs_journal.py.
 */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "vbs_journal.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool lit(const char *s, mh_vbsj_reglage *r)
{
	return mh_vbsj_reglage_lire(s, strlen(s), r);
}

static void reglage(void)
{
	mh_vbsj_reglage r = {0};
	CHECK(lit("{\"enabled\": true, \"days\": 7}", &r) && r.enabled && r.days == 7 && mh_vbsj_jours(&r) == 7);
	CHECK(lit("{\"enabled\": false, \"days\": 30}", &r) && !r.enabled && r.days == 30 && mh_vbsj_jours(&r) == 0);
	CHECK(lit("{\"days\": 182, \"enabled\": true, \"autre\": 1}", &r) && r.days == 182);
	CHECK(lit("{\"enabled\": true, \"days\": 1}", &r) && r.days == 1);
	const char *mauvais[] = {"",
				 "{}",
				 "[]",
				 "null",
				 "{\"enabled\": true}",
				 "{\"days\": 7}",
				 "{\"enabled\": true, \"days\": 0}",
				 "{\"enabled\": true, \"days\": 183}",
				 "{\"enabled\": true, \"days\": -1}",
				 "{\"enabled\": true, \"days\": 7.0}",
				 "{\"enabled\": true, \"days\": \"7\"}",
				 "{\"enabled\": 1, \"days\": 7}",
				 "{\"enabled\": true, \"days\": 7, \"days\": 8}",
				 "{\"enabled\": true, \"days\": 99999999999999999999}",
				 "{\"enabled\": true, \"days\": 7"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		mh_vbsj_reglage t = {.enabled = true, .days = 42};
		CHECK(!lit(mauvais[i], &t) && t.enabled && t.days == 42);
	}
	mh_vbsj_reglage t = {.enabled = true, .days = 42};
	CHECK(!mh_vbsj_reglage_lire("{\"enabled\": true, \"days\": 7}\0", 30, &t)); /* octet nul */
	CHECK(!mh_vbsj_reglage_lire(nullptr, 0, &t));
	char grand[400];
	memset(grand, ' ', sizeof grand);
	memcpy(grand, "{\"enabled\": true, \"days\": 7}", 28);
	CHECK(!mh_vbsj_reglage_lire(grand, sizeof grand, &t) && t.days == 42); /* au-delà de 256 octets */
}

static int conf(const char *s)
{
	return mh_vbsj_conf_lire(s, strlen(s));
}

/* Mêmes cas que tiers/vbsd/essais/essai-journal.sh (journal_jours). */
static void conf_lire(void)
{
	static const struct {
		const char *t;
		int j;
	} C[] = {{"jours=3\n", 3},      {"jours=182\n", 182}, {"jours=0\n", 0},	   {"jours=183\n", 0},
		 {"jours=-1\n", 0},     {"jours=07\n", 0},    {"jours=3x\n", 0},   {"jours= 3\n", 0},
		 {"autre=5\n", 0},      {"jours=99999\n", 0}, {"\n", 0},	   {"", 0},
		 {"jours=1000\n", 0},   {"jours=5", 5},	      {"jours=5\r\n", 0},  {"# commentaire\njours=30\njours=2\n", 30},
		 {"jours=07\njours=3\n", 0}, {"jours=\njours=4\n", 4}, {"xjours=4\n", 0}, {"jours=00\n", 0}};
	for (size_t i = 0; i < sizeof C / sizeof *C; i++) {
		int v = conf(C[i].t);
		if (v != C[i].j)
			fprintf(stderr, "cas %zu « %s » : %d au lieu de %d\n", i, C[i].t, v, C[i].j);
		CHECK(v == C[i].j);
	}
	CHECK(mh_vbsj_conf_lire(nullptr, 0) == 0); /* désactivé par défaut */
	CHECK(mh_vbsj_conf_lire("jours=9\0", 8) == 0); /* octet nul : la ligne n'a pas la forme exacte */
	char t[16];
	mh_vbsj_conf_texte(0, t);
	CHECK(!strcmp(t, "jours=0\n") && conf(t) == 0);
	mh_vbsj_conf_texte(182, t);
	CHECK(!strcmp(t, "jours=182\n") && conf(t) == 182);
	mh_vbsj_conf_texte(183, t);
	CHECK(!strcmp(t, "jours=0\n")); /* hors bornes : désactivé */
	CHECK(MH_VBSJ_DEFAUT_JOURS == 0 && MH_VBSJ_JOURS_PROPOSES == 7);
	for (int j = 0; j <= MH_VBSJ_MAX_JOURS; j++) {
		mh_vbsj_conf_texte(j, t);
		CHECK(conf(t) == j);
	}
}

static void ecriture(void)
{
	char base[] = "/tmp/test-vbs-journal.XXXXXX";
	if (!mkdtemp(base)) {
		CHECK(false);
		return;
	}
	char dir[128], p[256], err[512] = "";
	snprintf(dir, sizeof dir, "%s/vbs", base);
	int j = -1;
	CHECK(mh_vbsj_conf_etat(dir, &j) == 0 && j == -1); /* dossier absent : fichier absent */
	mode_t m = umask(077);
	CHECK(mh_vbsj_conf_ecrire(dir, 30, err, sizeof err) == 1); /* crée le dossier */
	umask(m);
	CHECK(mh_vbsj_conf_etat(dir, &j) == 1 && j == 30);
	snprintf(p, sizeof p, "%s/journal.conf", dir);
	struct stat st;
	CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0644);
	ino_t ino = st.st_ino;
	CHECK(mh_vbsj_conf_ecrire(dir, 30, err, sizeof err) == 0); /* déjà à jour : pas réécrit */
	CHECK(stat(p, &st) == 0 && st.st_ino == ino);
	CHECK(mh_vbsj_conf_ecrire(dir, 0, err, sizeof err) == 1);
	CHECK(mh_vbsj_conf_etat(dir, &j) == 1 && j == 0);
	CHECK(stat(p, &st) == 0 && st.st_ino != ino); /* remplacé par renommage */
	/* aucun fichier temporaire laissé */
	DIR *d = opendir(dir);
	int n = 0;
	for (struct dirent *e; d && (e = readdir(d));)
		n += strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0;
	if (d)
		closedir(d);
	CHECK(n == 1);
	/* dossier en lecture seule : erreur dite, fichier inchangé */
	if (geteuid() != 0) {
		chmod(dir, 0555);
		CHECK(mh_vbsj_conf_ecrire(dir, 5, err, sizeof err) == -1 && strstr(err, "journal.conf"));
		chmod(dir, 0755);
		CHECK(mh_vbsj_conf_etat(dir, &j) == 1 && j == 0);
	}
	/* chemin dont le parent manque : erreur, rien de créé */
	char loin[200];
	snprintf(loin, sizeof loin, "%s/a/b", base);
	CHECK(mh_vbsj_conf_ecrire(loin, 5, err, sizeof err) == -1);
	/* journal.conf est un lien : refusé (O_NOFOLLOW) */
	unlink(p);
	CHECK(symlink("/etc/hostname", p) == 0);
	CHECK(mh_vbsj_conf_etat(dir, &j) == -1);
	unlink(p);

	/* inventaire */
	char jd[160];
	snprintf(jd, sizeof jd, "%s/journal", base);
	mh_vbsj_inventaire inv;
	CHECK(mh_vbsj_inventaire_lire(jd, 7, 0, &inv) == -1);
	mkdir(jd, 0755);
	const char *noms[] = {"vbsd-2026-06-14.log", "vbsd-2026-06-15.log", "vbsd-2026-12-07.log",
			      "vbsd-2026-12-13.log", "autre.log",	    "vbsd-2026-1-1.log",
			      "vbsd-2026-12-13.log.1"};
	for (size_t i = 0; i < sizeof noms / sizeof *noms; i++) {
		snprintf(p, sizeof p, "%s/%s", jd, noms[i]);
		FILE *f = fopen(p, "w");
		if (f) {
			fputs("0123456789", f);
			fclose(f);
		}
	}
	snprintf(p, sizeof p, "%s/vbsd-2026-12-01.log", jd);
	mkdir(p, 0755); /* un dossier au nom d'un fichier du journal : ignoré */
	/* 2026-12-13 12:00 UTC */
	struct tm tm = {.tm_year = 126, .tm_mon = 11, .tm_mday = 13, .tm_hour = 12};
	int64_t now = (int64_t)timegm(&tm);
	CHECK(mh_vbsj_inventaire_lire(jd, 7, now, &inv) == 0);
	CHECK(inv.files == 4 && inv.bytes == 40 && inv.oldest == 20260614 && inv.newest == 20261213 && inv.beyond == 2);
	CHECK(mh_vbsj_inventaire_lire(jd, 182, now, &inv) == 0 && inv.beyond == 1);
	CHECK(mh_vbsj_inventaire_lire(jd, 1, now, &inv) == 0 && inv.beyond == 3);
	CHECK(mh_vbsj_inventaire_lire(jd, 0, now, &inv) == 0 && inv.beyond == 4);
	rmdir(p);
	for (size_t i = 0; i < sizeof noms / sizeof *noms; i++) {
		snprintf(p, sizeof p, "%s/%s", jd, noms[i]);
		unlink(p);
	}
	rmdir(jd);
	rmdir(dir);
	rmdir(base);
}

static void dates(void)
{
	int d = 0;
	CHECK(mh_vbsj_nom_date("vbsd-2026-12-13.log", &d) && d == 20261213);
	CHECK(mh_vbsj_nom_date("vbsd-0000-00-00.log", &d) && d == 0);
	const char *mauvais[] = {"vbsd-2026-12-13.lo", "vbsd-2026-12-13.log.1", "vbsd-2026-1-13.log",
				 "vbsd-2026_12-13.log", "vbsd-20a6-12-13.log",	 "VBSD-2026-12-13.log",
				 "xvbsd-2026-12-13.log", "",			 "vbsd-2026-12-13-log"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!mh_vbsj_nom_date(mauvais[i], &d));
	struct tm tm = {.tm_year = 126, .tm_mon = 11, .tm_mday = 13, .tm_hour = 23, .tm_min = 59};
	int64_t now = (int64_t)timegm(&tm);
	/* mêmes bornes que essai-journal.sh (purge le 2026-12-13) */
	CHECK(mh_vbsj_limite(now, 182) == 20260615);
	CHECK(mh_vbsj_limite(now, 7) == 20261207);
	CHECK(mh_vbsj_limite(now, 1) == 20261213);
	CHECK(mh_vbsj_limite(now, 0) == 99999999);
	tm = (struct tm){.tm_year = 124, .tm_mon = 2, .tm_mday = 1}; /* 2024 bissextile */
	CHECK(mh_vbsj_limite((int64_t)timegm(&tm), 2) == 20240229);
}

int main(void)
{
	reglage();
	conf_lire();
	ecriture();
	dates();
	printf("test_vbs_journal : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
