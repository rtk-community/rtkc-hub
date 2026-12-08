/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du fichier du mot de passe généré au premier démarrage (src/premier_mdp.c, propre au hub
 * C ; audit de conservation, décision D5) : fichier neuf en 0600 même avec un umask ouvert,
 * contenu exact, dossier parent créé en 0700, ancien fichier remplacé, lien symbolique jamais
 * suivi, rien de laissé après un échec, effacement et second effacement.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "premier_mdp.h"

static int failures, checks;
static char base[128];

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

static const char MDP[] = "MotDePasseFactice234";

static void chemin(char *out, size_t n, const char *nom)
{
	snprintf(out, n, "%s/%s", base, nom);
}

/* Contenu du fichier (au plus n - 1 octets) ; longueur lue, ou -1. */
static long lire(const char *p, char *out, size_t n)
{
	int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t r = read(fd, out, n - 1);
	close(fd);
	if (r < 0)
		return -1;
	out[r] = '\0';
	return (long)r;
}

static void ecriture_et_droits(void)
{
	char p[256], err[256] = "", lu[64];
	chemin(p, sizeof p, "mdp");
	/* umask grand ouvert, puis fermé à l'écriture : le fichier sort toujours en 0600 */
	mode_t ancien = umask(0);
	CHECK(mh_premier_mdp_ecrire(p, MDP, strlen(MDP), err, sizeof err) == 0);
	struct stat st;
	CHECK(lstat(p, &st) == 0 && S_ISREG(st.st_mode));
	CHECK((st.st_mode & 07777) == 0600);
	CHECK(st.st_uid == geteuid() && st.st_nlink == 1);
	CHECK(lire(p, lu, sizeof lu) == (long)strlen(MDP) + 1);
	CHECK(!strncmp(lu, MDP, strlen(MDP)) && lu[strlen(MDP)] == '\n');
	umask(0777);
	CHECK(mh_premier_mdp_ecrire(p, "AutreMotFactice56789", 20, err, sizeof err) == 0);
	umask(ancien);
	CHECK(lstat(p, &st) == 0 && (st.st_mode & 07777) == 0600);
	/* l'ancien contenu est remplacé, pas complété */
	CHECK(lire(p, lu, sizeof lu) == 21 && !strcmp(lu, "AutreMotFactice56789\n"));
	/* le message d'erreur ne sert pas : resté vide */
	CHECK(err[0] == '\0');
	/* effacement : 1 la première fois, 0 ensuite, plus rien sur le disque */
	CHECK(mh_premier_mdp_effacer(p) == 1);
	CHECK(lstat(p, &st) != 0 && errno == ENOENT);
	CHECK(mh_premier_mdp_effacer(p) == 0);
	CHECK(mh_premier_mdp_effacer(nullptr) == 0);
	CHECK(mh_premier_mdp_effacer("") == 0);
}

static void dossier_parent(void)
{
	char d[256], p[300], err[256] = "";
	chemin(d, sizeof d, "sous-dossier");
	snprintf(p, sizeof p, "%s/mdp", d);
	CHECK(mh_premier_mdp_ecrire(p, MDP, strlen(MDP), err, sizeof err) == 0);
	struct stat st;
	CHECK(stat(d, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 0777) == 0700);
	CHECK(stat(p, &st) == 0 && (st.st_mode & 07777) == 0600);
	CHECK(mh_premier_mdp_effacer(p) == 1);
	CHECK(rmdir(d) == 0);
}

static void lien_symbolique(void)
{
	char cible[256], p[256], err[256] = "", lu[64];
	chemin(cible, sizeof cible, "cible");
	chemin(p, sizeof p, "mdp");
	int fd = open(cible, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	CHECK(fd >= 0);
	if (fd >= 0) {
		CHECK(write(fd, "intact\n", 7) == 7);
		close(fd);
	}
	/* un lien posé à la place du fichier : retiré, la cible n'est ni lue ni réécrite */
	CHECK(symlink(cible, p) == 0);
	CHECK(mh_premier_mdp_ecrire(p, MDP, strlen(MDP), err, sizeof err) == 0);
	struct stat st;
	CHECK(lstat(p, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 07777) == 0600);
	CHECK(lire(cible, lu, sizeof lu) == 7 && !strcmp(lu, "intact\n"));
	CHECK(mh_premier_mdp_effacer(p) == 1);
	/* effacement d'un lien : le lien part, la cible reste entière */
	CHECK(symlink(cible, p) == 0);
	CHECK(mh_premier_mdp_effacer(p) == 1);
	CHECK(lstat(p, &st) != 0 && errno == ENOENT);
	CHECK(lire(cible, lu, sizeof lu) == 7 && !strcmp(lu, "intact\n"));
	CHECK(unlink(cible) == 0);
}

static void echecs(void)
{
	char f[256], p[300], err[256] = "";
	struct stat st;
	/* le « dossier » parent est un fichier ordinaire : refus, rien de créé */
	chemin(f, sizeof f, "pas-un-dossier");
	int fd = open(f, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	CHECK(fd >= 0);
	if (fd >= 0)
		close(fd);
	snprintf(p, sizeof p, "%s/mdp", f);
	CHECK(mh_premier_mdp_ecrire(p, MDP, strlen(MDP), err, sizeof err) == -1);
	CHECK(err[0] != '\0');
	/* le message d'erreur ne contient jamais le mot de passe */
	CHECK(strstr(err, MDP) == nullptr);
	CHECK(lstat(p, &st) != 0);
	CHECK(unlink(f) == 0);
	/* un dossier à la place du fichier : refus, le dossier reste */
	chemin(p, sizeof p, "occupe");
	CHECK(mkdir(p, 0700) == 0);
	err[0] = '\0';
	CHECK(mh_premier_mdp_ecrire(p, MDP, strlen(MDP), err, sizeof err) == -1);
	CHECK(err[0] != '\0' && strstr(err, MDP) == nullptr);
	CHECK(stat(p, &st) == 0 && S_ISDIR(st.st_mode));
	CHECK(mh_premier_mdp_effacer(p) == -1);
	CHECK(rmdir(p) == 0);
	/* arguments vides, chemin trop long */
	CHECK(mh_premier_mdp_ecrire(nullptr, MDP, 20, err, sizeof err) == -1);
	CHECK(mh_premier_mdp_ecrire("", MDP, 20, err, sizeof err) == -1);
	chemin(p, sizeof p, "vide");
	CHECK(mh_premier_mdp_ecrire(p, MDP, 0, err, sizeof err) == -1);
	CHECK(mh_premier_mdp_ecrire(p, nullptr, 20, err, sizeof err) == -1);
	CHECK(lstat(p, &st) != 0);
	static char longc[5000];
	memset(longc, 'a', sizeof longc - 1);
	longc[0] = '/';
	CHECK(mh_premier_mdp_ecrire(longc, MDP, 20, err, sizeof err) == -1);
}

int main(void)
{
	snprintf(base, sizeof base, "/tmp/mh-premier-mdp-XXXXXX");
	const char *tmp = getenv("TMPDIR");
	if (tmp && strlen(tmp) < 80)
		snprintf(base, sizeof base, "%s/mh-premier-mdp-XXXXXX", tmp);
	if (!mkdtemp(base)) {
		perror("mkdtemp");
		return 1;
	}
	ecriture_et_droits();
	dossier_parent();
	lien_symbolique();
	echecs();
	CHECK(rmdir(base) == 0);
	printf("test_premier_mdp : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
