/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Bibliothèque d'essai (LD_PRELOAD, tools/essai_publication_demarrage.py) : écarte source.auth puis le repose,
 * comme le démarrage du caster, exactement entre deux étapes de la publication du hub. DEPLACE donne un dossier ;
 * le fichier « openat » ou « linkat » qu'on y pose dit l'étape visée, une seule fois. */
#define _GNU_SOURCE 1
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define NOM "source.auth"

typedef int (*openat_fn)(int, const char *, int, ...);
typedef int (*linkat_fn)(int, const char *, int, const char *, int);

static bool viser(const char *etape, const char *nom)
{
	const char *d = getenv("DEPLACE");
	char p[4096];
	if (!d || strcmp(nom, NOM) != 0)
		return false;
	snprintf(p, sizeof p, "%s/%s", d, etape);
	return unlink(p) == 0;
}

int openat(int dir, const char *nom, int flags, ...)
{
	static openat_fn vrai;
	mode_t mode = 0;
	if (flags & (O_CREAT | O_TMPFILE)) {
		va_list a;
		va_start(a, flags);
		mode = va_arg(a, mode_t);
		va_end(a);
	}
	if (!vrai) {
		void *p = dlsym(RTLD_NEXT, "openat");
		memcpy(&vrai, &p, sizeof p);
	}
	bool ecarte = viser("openat", nom) && renameat(dir, nom, dir, NOM ".ancien") == 0;
	int r = vrai(dir, nom, flags, mode), e = errno;
	if (ecarte)
		(void)renameat(dir, NOM ".ancien", dir, nom);
	errno = e;
	return r;
}

int linkat(int d1, const char *nom, int d2, const char *neuf, int flags)
{
	static linkat_fn vrai;
	if (!vrai) {
		void *p = dlsym(RTLD_NEXT, "linkat");
		memcpy(&vrai, &p, sizeof p);
	}
	bool ecarte = viser("linkat", nom) && renameat(d1, nom, d1, NOM ".ancien") == 0;
	int r = vrai(d1, nom, d2, neuf, flags), e = errno;
	if (ecarte)
		(void)renameat(d1, NOM ".ancien", d1, nom);
	errno = e;
	return r;
}
