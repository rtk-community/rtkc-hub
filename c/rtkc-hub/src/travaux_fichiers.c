/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fichiers des travaux RINEX et PPK des rovers : voir travaux_fichiers.h. */
#include "travaux_fichiers.h"

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "outils_routes.h"

#include "mh_common.h"

#define ID_LEN 16 /* mh_random_token(id, 16) */
#define RAMASSER_APRES_S 3600

static bool alnum(const char *s)
{
	if (!*s)
		return false;
	for (const char *p = s; *p; p++)
		if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')))
			return false;
	return true;
}

void mh_travail_effacer(const mh_config *cfg, const char *id)
{
	char dir[1024];
	int k = alnum(id) ? snprintf(dir, sizeof dir, "%s/_jobs/%s", cfg->archive_dir, id) : -1;
	if (k <= 0 || (size_t)k >= sizeof dir)
		return;
	int fd = open(dir, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC); /* un vrai dossier, pas un lien */
	DIR *dd = fd >= 0 ? fdopendir(fd) : nullptr;
	if (!dd) {
		if (fd >= 0)
			close(fd);
		return;
	}
	const struct dirent *e;
	while ((e = readdir(dd))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		char f[1300];
		k = snprintf(f, sizeof f, "%s/%s", dir, e->d_name);
		if (k > 0 && (size_t)k < sizeof f)
			(void)unlink(f);
	}
	closedir(dd);
	(void)rmdir(dir);
}

size_t mh_travaux_ramasser(mh_db *db, const mh_config *cfg)
{
	char racine[1024];
	int k = snprintf(racine, sizeof racine, "%s/_jobs", cfg->archive_dir);
	DIR *dd = k > 0 && (size_t)k < sizeof racine ? opendir(racine) : nullptr;
	if (!dd)
		return 0;
	time_t limite = time(nullptr) - RAMASSER_APRES_S;
	size_t n = 0;
	const struct dirent *e;
	while ((e = readdir(dd))) {
		struct stat st;
		/* Seulement un vrai dossier (pas un lien) au nom d'un travail : _jobs contient aussi le
		 * dossier privé du hub (prive.h). */
		if (strlen(e->d_name) != ID_LEN || !alnum(e->d_name) ||
		    fstatat(dirfd(dd), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISDIR(st.st_mode) ||
		    st.st_mtime > limite)
			continue;
		const char *v[1] = {e->d_name};
		static const unsigned t[1] = {MH_OID_TEXT};
		PGresult *r = mh_qt(db,
				    "SELECT EXISTS (SELECT 1 FROM ppk_jobs WHERE id = $1)"
				    " OR EXISTS (SELECT 1 FROM rinex_jobs WHERE id = $1)",
				    1, v, nullptr, t);
		bool ok = mh_db_ok(r) && PQntuples(r) == 1, connu = ok && mh_db_bool(r, 0, 0);
		PQclear(r);
		if (!ok)
			break; /* base injoignable : rien n'est effacé sans réponse */
		if (connu)
			continue;
		mh_travail_effacer(cfg, e->d_name);
		n++;
	}
	closedir(dd);
	return n;
}
