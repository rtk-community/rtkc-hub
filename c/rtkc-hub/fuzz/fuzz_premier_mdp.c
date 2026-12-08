/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du fichier du mot de passe généré au premier démarrage (src/premier_mdp.c). Le premier
 * octet choisit ce qui occupe déjà la place (rien, un ancien fichier, un lien symbolique vers un
 * témoin), le reste est le contenu à écrire, octets quelconques. Après l'écriture : fichier
 * ordinaire en 0600, contenu exact suivi d'un saut de ligne, témoin jamais touché ; après
 * l'effacement : plus rien. Tout écart arrête le programme. Fichiers sous $TMPDIR seulement.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "premier_mdp.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static char dossier[160], chemin[200], temoin[200];

static void nettoyer(void)
{
	(void)unlink(chemin);
	(void)unlink(temoin);
	(void)rmdir(dossier);
}

static void preparer(void)
{
	const char *tmp = getenv("TMPDIR");
	snprintf(dossier, sizeof dossier, "%s/mh-fuzz-mdp-XXXXXX", (tmp && strlen(tmp) < 100) ? tmp : "/tmp");
	if (!mkdtemp(dossier))
		abort();
	snprintf(chemin, sizeof chemin, "%s/mdp", dossier);
	snprintf(temoin, sizeof temoin, "%s/temoin", dossier);
	if (atexit(nettoyer) != 0)
		abort();
}

static void poser(const char *p, const char *texte)
{
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, texte, strlen(texte)) != (ssize_t)strlen(texte) || close(fd) != 0)
		abort();
}

static size_t lire(const char *p, char *out, size_t n)
{
	int fd = open(p, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		abort();
	size_t t = 0;
	for (;;) {
		ssize_t r = read(fd, out + t, n - t);
		if (r < 0)
			abort();
		if (r == 0 || t + (size_t)r == n) {
			t += (size_t)r;
			break;
		}
		t += (size_t)r;
	}
	close(fd);
	return t;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!dossier[0])
		preparer();
	if (size < 1)
		return 0;
	unsigned avant = data[0] & 3u;
	const char *mdp = (const char *)data + 1;
	size_t len = size - 1;
	if (len > 4000)
		len = 4000;
	poser(temoin, "temoin");
	if (avant == 1)
		poser(chemin, "ancien contenu plus long que le nouveau, peut-etre");
	else if (avant >= 2 && symlink(temoin, chemin) != 0)
		abort();
	char err[256] = "";
	int rc = mh_premier_mdp_ecrire(chemin, mdp, len, err, sizeof err);
	struct stat st;
	static char lu[4096];
	if (len == 0) {
		/* contenu vide : refus, et ce qui occupait la place n'est pas un mot de passe écrit */
		if (rc != -1 || !err[0])
			abort();
		(void)unlink(chemin);
	} else {
		if (rc != 0 || err[0])
			abort();
		if (lstat(chemin, &st) != 0 || !S_ISREG(st.st_mode) || (st.st_mode & 07777) != 0600 ||
		    st.st_nlink != 1 || (size_t)st.st_size != len + 1)
			abort();
		if (lire(chemin, lu, sizeof lu) != len + 1 || memcmp(lu, mdp, len) != 0 || lu[len] != '\n')
			abort();
		if (mh_premier_mdp_effacer(chemin) != 1)
			abort();
	}
	if (lstat(chemin, &st) == 0 || errno != ENOENT)
		abort();
	if (mh_premier_mdp_effacer(chemin) != 0)
		abort();
	if (lire(temoin, lu, sizeof lu) != 6 || memcmp(lu, "temoin", 6) != 0)
		abort();
	return 0;
}
