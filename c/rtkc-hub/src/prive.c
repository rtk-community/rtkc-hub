/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Dossier privé du hub C : voir prive.h. */
#include "prive.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#include "log.h"

#include "mh_common.h"

/* Dossier sûr : vrai dossier (pas un lien), au compte du hub, écrit par lui seul. */
static bool dossier_sur(const char *d)
{
	struct stat st;
	if (lstat(d, &st) != 0)
		return false;
	return S_ISDIR(st.st_mode) && st.st_uid == geteuid() && !(st.st_mode & (S_IWGRP | S_IWOTH));
}

/* Crée chaque élément manquant de `d` (0755 pour les parents, `mode` pour le dernier). */
static int creer(const char *d, mode_t mode)
{
	char p[4096];
	size_t n = strlen(d);
	if (n == 0 || n >= sizeof p)
		return -1;
	memcpy(p, d, n + 1);
	for (size_t i = 1; i <= n; i++)
		if (p[i] == '/' || p[i] == 0) {
			char c = p[i];
			p[i] = 0;
			if (mkdir(p, c ? 0755 : mode) != 0 && errno != EEXIST)
				return -1;
			p[i] = c;
		}
	return 0;
}

int mh_prive_chemin(const mh_config *cfg, const char *nom, char *out, size_t n)
{
	char d[4096];
	const char *run = getenv("MH_RUN_DIR");
	int k;
	if (run && *run)
		k = snprintf(d, sizeof d, "%s", run);
	else
		k = snprintf(d, sizeof d, "%s/_jobs/.prive", cfg && cfg->archive_dir ? cfg->archive_dir : ".");
	if (k <= 0 || (size_t)k >= sizeof d)
		return -1;
	if (!dossier_sur(d) && (creer(d, 0700) != 0 || !dossier_sur(d))) {
		static atomic_bool dit;
		if (!atomic_exchange(&dit, true))
			mh_warn("dossier privé %s : absent, lien, autre propriétaire ou écrit par d'autres "
				"(MH_RUN_DIR) : fichiers d'échange refusés",
				d);
		return -1;
	}
	k = snprintf(out, n, "%s/%s", d, nom);
	return k > 0 && (size_t)k < n ? 0 : -1;
}

int mh_prive_lire(const char *chemin, size_t max, mh_buf *out)
{
	int fd = open(chemin, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return errno == ENOENT ? 1 : -1;
	struct stat st;
	int rc = -1;
	if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid() && (size_t)st.st_size <= max) {
		char b[8192];
		rc = 0;
		for (;;) {
			ssize_t r = read(fd, b, sizeof b);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0 || out->len + (size_t)r > max) {
				rc = -1;
				break;
			}
			if (r == 0)
				break;
			mh_buf_put(out, b, (size_t)r);
		}
		if (mh_buf_failed(out))
			rc = -1;
	}
	close(fd);
	return rc;
}

bool mh_prive_present(const char *chemin)
{
	struct stat st;
	return lstat(chemin, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == geteuid();
}

/* Écriture par fichier temporaire puis renommage (voir prive.h). `sync` : fsync avant de renommer. */
static int ecrire(const char *chemin, const void *p, size_t n, mode_t mode, bool sync)
{
	char tmp[4200];
	const char *base = strrchr(chemin, '/');
	base = base ? base + 1 : chemin;
	int fd = -1;
	/* Nom tiré au hasard, dans le même dossier (le renommage ne change pas de disque) ; caché
	 * (point en tête) pour qu'un programme qui lit le dossier ne le prenne pas pour un vrai fichier. */
	for (int essai = 0; essai < 4 && fd < 0; essai++) {
		unsigned char al[8];
		size_t pris = 0;
		while (pris < sizeof al) {
			ssize_t g = getrandom(al + pris, sizeof al - pris, 0);
			if (g < 0 && errno == EINTR)
				continue;
			if (g <= 0)
				return -1;
			pris += (size_t)g;
		}
		int k = snprintf(tmp, sizeof tmp, "%.*s.%s.%02x%02x%02x%02x%02x%02x%02x%02x.tmp", (int)(base - chemin),
				 chemin, base, al[0], al[1], al[2], al[3], al[4], al[5], al[6], al[7]);
		if (k <= 0 || (size_t)k >= sizeof tmp) {
			errno = ENAMETOOLONG;
			return -1;
		}
		fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, mode);
		if (fd < 0 && errno != EEXIST)
			return -1;
	}
	if (fd < 0)
		return -1;
	const char *c = p;
	bool ok = true;
	while (n && ok) {
		ssize_t w = write(fd, c, n);
		if (w < 0 && errno == EINTR)
			continue;
		ok = w > 0;
		if (ok) {
			c += w;
			n -= (size_t)w;
		} else if (w == 0) {
			errno = EIO;
		}
	}
	if (ok && sync && fsync(fd) != 0)
		ok = false;
	int e = errno;
	if (close(fd) != 0 && ok) {
		ok = false;
		e = errno;
	}
	if (!ok || rename(tmp, chemin) != 0) {
		e = ok ? errno : e;
		(void)unlink(tmp);
		errno = e;
		return -1;
	}
	return 0;
}

int mh_prive_ecrire(const char *chemin, const void *p, size_t n)
{
	/* Fichiers d'échange entre les programmes du hub, réécrits souvent et refaits au besoin :
	 * pas de fsync (comme avant). */
	return ecrire(chemin, p, n, 0600, false);
}

int mh_ecrire_atomique(const char *chemin, const void *p, size_t n, unsigned mode)
{
	return ecrire(chemin, p, n, (mode_t)mode, true);
}
