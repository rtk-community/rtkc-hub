/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais de mh_ecrire_atomique (src/prive.c) : l'écriture d'un seul coup des fichiers d'état du hub
 * (fichiers du VBS, pairs du tunnel, configuration du caster). Compilé avec AddressSanitizer et
 * UndefinedBehaviorSanitizer. Tout se passe dans un dossier temporaire, effacé à la fin.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "prive.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Contenu d'un fichier (4 Kio au plus), ou -1. */
static long lire(const char *p, char *out, size_t n)
{
	int fd = open(p, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t r = read(fd, out, n - 1);
	close(fd);
	if (r < 0)
		return -1;
	out[r] = 0;
	return (long)r;
}

/* Nombre d'entrées du dossier (sans « . » et « .. ») ; `tmp` : celles dont le nom finit par « .tmp ». */
static int compter(const char *dir, int *tmp)
{
	DIR *d = opendir(dir);
	int n = 0;
	*tmp = 0;
	if (!d)
		return -1;
	for (struct dirent *e; (e = readdir(d)) != nullptr;) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		n++;
		size_t l = strlen(e->d_name);
		if (l >= 4 && !strcmp(e->d_name + l - 4, ".tmp"))
			(*tmp)++;
	}
	closedir(d);
	return n;
}

int main(void)
{
	char dir[] = "/tmp/test-ecriture-atomique.XXXXXX";
	if (!mkdtemp(dir)) {
		fprintf(stderr, "mkdtemp\n");
		return 1;
	}
	char f[300], v[300], l[300], b[4096];
	int tmp = 0;
	struct stat st;
	mode_t masque = umask(022);
	snprintf(f, sizeof f, "%s/etat.json", dir);
	snprintf(v, sizeof v, "%s/victime", dir);

	/* 1. création : contenu exact, droits demandés rognés par le masque, aucun reste */
	CHECK(mh_ecrire_atomique(f, "un\n", 3, 0666) == 0);
	CHECK(lire(f, b, sizeof b) == 3 && !strcmp(b, "un\n"));
	CHECK(stat(f, &st) == 0 && (st.st_mode & 07777) == 0644 && S_ISREG(st.st_mode));
	CHECK(compter(dir, &tmp) == 1 && tmp == 0);

	/* 2. remplacement : le nouveau contenu en entier (même plus court), toujours aucun reste */
	CHECK(mh_ecrire_atomique(f, "x", 1, 0640) == 0);
	CHECK(lire(f, b, sizeof b) == 1 && !strcmp(b, "x"));
	CHECK(stat(f, &st) == 0 && (st.st_mode & 07777) == 0640);
	CHECK(compter(dir, &tmp) == 1 && tmp == 0);

	/* 3. contenu vide et contenu avec des octets nuls */
	CHECK(mh_ecrire_atomique(f, "", 0, 0600) == 0 && lire(f, b, sizeof b) == 0);
	CHECK(mh_ecrire_atomique(f, "a\0b", 3, 0600) == 0 && lire(f, b, sizeof b) == 3 && !memcmp(b, "a\0b", 3));
	CHECK(stat(f, &st) == 0 && (st.st_mode & 07777) == 0600);

	/* 4. gros contenu (plusieurs appels à write) */
	static char gros[300000];
	memset(gros, 'g', sizeof gros);
	CHECK(mh_ecrire_atomique(f, gros, sizeof gros, 0600) == 0 && stat(f, &st) == 0 && st.st_size == (off_t)sizeof gros);

	/* 5. un lien posé d'avance sous l'ancien nom temporaire fixe (« etat.tmp ») ne fait plus écrire
	 * ailleurs : la victime garde son contenu, le lien n'est ni suivi ni déplacé. */
	CHECK(mh_ecrire_atomique(v, "intact", 6, 0600) == 0);
	snprintf(l, sizeof l, "%s/etat.tmp", dir);
	CHECK(symlink(v, l) == 0);
	CHECK(mh_ecrire_atomique(f, "deux", 4, 0666) == 0);
	CHECK(lire(v, b, sizeof b) == 6 && !strcmp(b, "intact"));
	CHECK(lire(f, b, sizeof b) == 4 && !strcmp(b, "deux"));
	CHECK(lstat(f, &st) == 0 && S_ISREG(st.st_mode));
	CHECK(lstat(l, &st) == 0 && S_ISLNK(st.st_mode));
	CHECK(unlink(l) == 0);

	/* 6. le fichier lui-même est un lien : il est remplacé par un vrai fichier, la cible n'est pas écrite */
	CHECK(unlink(f) == 0 && symlink(v, f) == 0);
	CHECK(mh_ecrire_atomique(f, "trois", 5, 0666) == 0);
	CHECK(lire(v, b, sizeof b) == 6 && !strcmp(b, "intact"));
	CHECK(lstat(f, &st) == 0 && S_ISREG(st.st_mode) && lire(f, b, sizeof b) == 5 && !strcmp(b, "trois"));

	/* 7. échec : dossier absent → -1 et ENOENT, rien de créé ; cible qui est un dossier → -1, le
	 * fichier temporaire est retiré et l'ancien contenu des voisins est intact */
	char abs[320];
	snprintf(abs, sizeof abs, "%s/absent/etat.json", dir);
	errno = 0;
	CHECK(mh_ecrire_atomique(abs, "x", 1, 0600) == -1 && errno == ENOENT);
	char sd[320];
	snprintf(sd, sizeof sd, "%s/dossier", dir);
	CHECK(mkdir(sd, 0700) == 0);
	errno = 0;
	CHECK(mh_ecrire_atomique(sd, "x", 1, 0600) == -1 && errno == EISDIR);
	CHECK(compter(dir, &tmp) == 3 && tmp == 0); /* etat.json, victime, dossier */
	CHECK(lire(f, b, sizeof b) == 5 && !strcmp(b, "trois"));

	/* 8. mh_prive_ecrire passe par le même chemin : 0600, pas de reste, lien sous l'ancien nom
	 * temporaire (« <fichier>.<pid>.tmp ») pas suivi */
	char p[320], pl[360];
	snprintf(p, sizeof p, "%s/prive", dir);
	snprintf(pl, sizeof pl, "%s.%ld.tmp", p, (long)getpid());
	CHECK(symlink(v, pl) == 0);
	CHECK(mh_prive_ecrire(p, "abc", 3) == 0 && lire(p, b, sizeof b) == 3 && !strcmp(b, "abc"));
	CHECK(stat(p, &st) == 0 && (st.st_mode & 07777) == 0600);
	CHECK(lire(v, b, sizeof b) == 6 && !strcmp(b, "intact"));
	CHECK(lstat(pl, &st) == 0 && S_ISLNK(st.st_mode) && unlink(pl) == 0);

	umask(masque);
	unlink(p);
	unlink(f);
	unlink(v);
	rmdir(sd);
	CHECK(rmdir(dir) == 0);
	printf("test_ecriture_atomique : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
