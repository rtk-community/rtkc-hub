/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fichier du mot de passe généré au premier démarrage : voir premier_mdp.h.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "premier_mdp.h"

/* Plus long chemin accepté (dossier parent recopié sur la pile). */
enum { CHEMIN_MAX = 4096 };

static int echec(char *err, size_t errlen, const char *quoi, const char *chemin, int e)
{
	snprintf(err, errlen, "fichier du mot de passe du premier démarrage : %s (%s) : %s", quoi,
		 chemin, strerror(e));
	return -1;
}

static int ecrire_tout(int fd, const char *p, size_t n)
{
	while (n > 0) {
		ssize_t w = write(fd, p, n);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		p += (size_t)w;
		n -= (size_t)w;
	}
	return 0;
}

int mh_premier_mdp_ecrire(const char *chemin, const char *mdp, size_t len, char *err, size_t errlen)
{
	if (!chemin || !chemin[0] || !mdp || len == 0) {
		snprintf(err, errlen, "fichier du mot de passe du premier démarrage : chemin ou contenu vide");
		return -1;
	}
	size_t cl = strlen(chemin);
	if (cl >= CHEMIN_MAX)
		return echec(err, errlen, "chemin trop long", "…", ENAMETOOLONG);
	/* Dossier parent : créé en 0700 s'il manque (un seul niveau). */
	const char *barre = strrchr(chemin, '/');
	if (barre && barre != chemin) {
		char parent[CHEMIN_MAX];
		size_t pl = (size_t)(barre - chemin);
		memcpy(parent, chemin, pl);
		parent[pl] = '\0';
		if (mkdir(parent, 0700) != 0 && errno != EEXIST)
			return echec(err, errlen, "dossier impossible à créer", parent, errno);
	}
	/* Ancien fichier ou lien posé là : retiré, jamais suivi ni réécrit. */
	if (unlink(chemin) != 0 && errno != ENOENT)
		return echec(err, errlen, "ancien fichier impossible à retirer", chemin, errno);
	int fd = open(chemin, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return echec(err, errlen, "création refusée", chemin, errno);
	int e = 0;
	if (fchmod(fd, 0600) != 0 || ecrire_tout(fd, mdp, len) != 0 || ecrire_tout(fd, "\n", 1) != 0 ||
	    fsync(fd) != 0)
		e = errno ? errno : EIO;
	if (close(fd) != 0 && e == 0)
		e = errno ? errno : EIO;
	if (e != 0) {
		(void)mh_premier_mdp_effacer(chemin);
		return echec(err, errlen, "écriture incomplète", chemin, e);
	}
	return 0;
}

int mh_premier_mdp_effacer(const char *chemin)
{
	if (!chemin || !chemin[0])
		return 0;
	struct stat st;
	if (lstat(chemin, &st) != 0)
		return errno == ENOENT ? 0 : -1;
	if (S_ISREG(st.st_mode)) {
		/* Au mieux : le contenu est recouvert avant le retrait du nom. */
		int fd = open(chemin, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
		if (fd >= 0) {
			static const char zeros[256] = {0};
			off_t reste = st.st_size < 4096 ? st.st_size : 4096;
			while (reste > 0) {
				size_t n = (size_t)reste < sizeof zeros ? (size_t)reste : sizeof zeros;
				if (ecrire_tout(fd, zeros, n) != 0)
					break;
				reste -= (off_t)n;
			}
			(void)fsync(fd);
			(void)close(fd);
		}
	}
	if (unlink(chemin) != 0)
		return errno == ENOENT ? 0 : -1;
	return 1;
}
