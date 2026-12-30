/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Réglage, place prise et effacement de l'archive des bases : voir archive_garde.h. */
#include "archive_garde.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "archive.h"
#include "chrono.h"

void mh_archive_resoudre(const char *txt, int64_t env, mh_arch_reglage *out)
{
	*out = (mh_arch_reglage){.jours = env > 0 ? env : 0, .garde = env > 0 ? env : 0};
	if (!txt)
		return;
	*out = (mh_arch_reglage){.reglage = true, .illisible = true};
	size_t n = strnlen(txt, MH_ARCHIVE_REGLAGE_MAX + 1);
	json_t *v = n <= MH_ARCHIVE_REGLAGE_MAX ? json_loadb(txt, n, JSON_REJECT_DUPLICATES, nullptr) : nullptr;
	const json_t *a = json_object_get(v, "actif"), *j = json_object_get(v, "jours");
	json_int_t jours = json_is_integer(j) ? json_integer_value(j) : -1;
	if (json_is_boolean(a) && jours >= (json_is_true(a) ? 1 : 0) && jours <= MH_ARCHIVE_JOURS_MAX) {
		out->illisible = false;
		out->garde = jours;
		out->jours = json_is_true(a) ? jours : 0;
	}
	json_decref(v);
}

/* ------------------------------------------------------------------ dossiers */

static bool est_jour(const char *s)
{
	return strlen(s) == 8 && strspn(s, "0123456789") == 8;
}

static bool est_base(const char *s)
{
	return mh_archive_safe_mount(s, strlen(s)) && strcmp(s, "_jobs") != 0;
}

/* Ouvre un dossier sans suivre de lien ; nullptr et errno sinon. */
static DIR *ouvrir(int parent, const char *nom)
{
	int fd = openat(parent, nom, O_RDONLY | O_NOFOLLOW | O_DIRECTORY | O_CLOEXEC);
	DIR *d = fd >= 0 ? fdopendir(fd) : nullptr;
	if (!d && fd >= 0)
		close(fd);
	return d;
}

/* Début de l'heure d'un fichier « HH.rtcm3[.gz] » du jour `j` ; -1 pour un autre nom. */
static int64_t heure_de(const char *j, const char *f)
{
	if (strlen(f) < 8 || strspn(f, "0123456789") != 2 || (strcmp(f + 2, ".rtcm3") != 0 && strcmp(f + 2, ".rtcm3.gz") != 0))
		return -1;
	int v = (j[0] - '0') * 1000 + (j[1] - '0') * 100 + (j[2] - '0') * 10 + (j[3] - '0');
	return mh_days_from_civil(v, (j[4] - '0') * 10 + (j[5] - '0'), (j[6] - '0') * 10 + (j[7] - '0')) * 86400 +
	       ((f[0] - '0') * 10 + (f[1] - '0')) * 3600;
}

/* ------------------------------------------------------------------ place prise */

static int cmp_jour(const void *a, const void *b)
{
	return strcmp(((const mh_arch_jour *)a)->jour, ((const mh_arch_jour *)b)->jour);
}

static int cmp_place(const void *a, const void *b)
{
	return strcmp(((const mh_arch_place *)a)->mp, ((const mh_arch_place *)b)->mp);
}

/* Ajoute un élément nul à un tableau (doublé au besoin) : son adresse, ou nullptr. */
static void *ajouter(void **v, size_t *n, size_t taille)
{
	if ((*n & (*n - 1)) == 0) { /* 0 ou puissance de deux : plein */
		void *p = realloc(*v, (*n ? *n * 2 : 1) * taille);
		if (!p)
			return nullptr;
		*v = p;
	}
	return memset((char *)*v + (*n)++ * taille, 0, taille);
}

static int mesurer(DIR *base, int64_t now_s, mh_arch_place *p)
{
	struct dirent *e;
	while ((e = readdir(base))) {
		DIR *d = est_jour(e->d_name) ? ouvrir(dirfd(base), e->d_name) : nullptr;
		if (!d)
			continue;
		void *v = p->jours;
		mh_arch_jour *j = ajouter(&v, &p->n, sizeof *j);
		p->jours = v;
		if (!j) {
			closedir(d);
			return -1;
		}
		memcpy(j->jour, e->d_name, 9);
		struct dirent *f;
		while ((f = readdir(d))) {
			struct stat st;
			if (fstatat(dirfd(d), f->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
				continue;
			j->octets += (uint64_t)st.st_size;
			int64_t h = heure_de(j->jour, f->d_name);
			if (h >= 0 && h + 3600 + 3 * 3600 < now_s) {
				p->octets_clos += (uint64_t)st.st_size;
				p->heures_closes++;
			}
		}
		closedir(d);
		p->octets += j->octets;
	}
	if (p->n > 1)
		qsort(p->jours, p->n, sizeof *p->jours, cmp_jour);
	return 0;
}

uint64_t mh_archive_par_jour(const mh_arch_place *p)
{
	return p->heures_closes ? p->octets_clos / p->heures_closes * 24 : 0;
}

void mh_archive_prevoir(const mh_arch_place *p, size_t n, size_t bases, int64_t jours, uint64_t libre, uint64_t reserve,
			mh_arch_prevision *out)
{
	double somme = 0, gardes = 0;
	size_t mesurees = 0;
	for (size_t i = 0; i < n; i++) {
		uint64_t j = mh_archive_par_jour(&p[i]);
		gardes += (double)p[i].octets;
		somme += (double)j;
		mesurees += j > 0;
	}
	double par_jour = (double)bases * (mesurees ? somme / (double)mesurees : (double)MH_ARCHIVE_PAR_JOUR_ESTIME);
	double marge = libre > reserve ? (double)(libre - reserve) : 0;
	*out = (mh_arch_prevision){.par_jour = (uint64_t)par_jour, .estime = !mesurees, .jours = -1};
	if (par_jour > 0 && jours > 0 && par_jour * (double)jours - gardes > marge)
		out->jours = (int64_t)(marge / par_jour);
}

int mh_archive_places(const char *dir, const char *mp, int64_t now_s, mh_arch_place **out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	DIR *r = opendir(dir);
	if (!r)
		return 0;
	int rc = 0;
	struct dirent *e;
	while (rc == 0 && (e = readdir(r))) {
		if (!est_base(e->d_name) || (mp && strcmp(mp, e->d_name) != 0))
			continue;
		DIR *d = ouvrir(dirfd(r), e->d_name);
		if (!d)
			continue;
		void *v = *out;
		mh_arch_place *p = ajouter(&v, n, sizeof *p);
		*out = v;
		if (p)
			memcpy(p->mp, e->d_name, strlen(e->d_name) + 1);
		rc = p ? mesurer(d, now_s, p) : -1;
		closedir(d);
		if (rc == 0 && p->n == 0)
			free((*out)[--*n].jours);
	}
	closedir(r);
	if (rc != 0) {
		mh_archive_places_free(*out, *n);
		*out = nullptr;
		*n = 0;
	} else if (*n > 1) {
		qsort(*out, *n, sizeof **out, cmp_place);
	}
	return rc;
}

void mh_archive_places_free(mh_arch_place *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(p[i].jours);
	free(p);
}

/* ------------------------------------------------------------------ effacement */

/* Fichiers d'un jour, puis le jour ; un sous-dossier inattendu reste (et le jour avec lui). */
static int effacer_jour(int base, const char *jour, uint64_t *octets)
{
	DIR *d = ouvrir(base, jour);
	if (!d) /* lien ou fichier : pas un jour de l'archive */
		return errno == ELOOP || errno == ENOTDIR || errno == ENOENT ? 0 : -1;
	int rc = 0;
	struct dirent *f;
	while ((f = readdir(d))) {
		struct stat st;
		if (!strcmp(f->d_name, ".") || !strcmp(f->d_name, ".."))
			continue;
		bool lu = fstatat(dirfd(d), f->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0;
		if (unlinkat(dirfd(d), f->d_name, 0) == 0)
			*octets += lu && S_ISREG(st.st_mode) ? (uint64_t)st.st_size : 0;
		else if (errno != ENOENT)
			rc = -1;
	}
	closedir(d);
	if (unlinkat(base, jour, AT_REMOVEDIR) != 0 && errno != ENOENT)
		rc = -1;
	return rc;
}

int mh_archive_effacer(const char *dir, const char *mp, uint64_t *octets)
{
	*octets = 0;
	DIR *r = opendir(dir);
	if (!r)
		return errno == ENOENT ? 0 : -1;
	int rc = 0;
	struct dirent *e;
	while ((e = readdir(r))) {
		if (!est_base(e->d_name) || (mp && strcmp(mp, e->d_name) != 0))
			continue;
		DIR *b = ouvrir(dirfd(r), e->d_name);
		if (!b)
			continue; /* lien ou fichier : pas un dossier de l'archive */
		struct dirent *j;
		while ((j = readdir(b)))
			if (est_jour(j->d_name) && effacer_jour(dirfd(b), j->d_name, octets) != 0)
				rc = -1;
		closedir(b);
		(void)unlinkat(dirfd(r), e->d_name, AT_REMOVEDIR); /* seulement s'il est vide */
	}
	closedir(r);
	return rc;
}

/* ------------------------------------------------------------------ levés absolus */

/* « leve-<id>-<base>.rtcm » ; faux pour un autre nom, ou un numéro écrit autrement. */
static bool leve_de(const char *nom, mh_arch_leve *l)
{
	size_t n = strlen(nom);
	if (strncmp(nom, "leve-", 5) != 0 || nom[5] < '1' || nom[5] > '9' || n < 12 || strcmp(nom + n - 5, ".rtcm") != 0)
		return false;
	char *fin;
	errno = 0;
	long long id = strtoll(nom + 5, &fin, 10);
	if (errno || *fin != '-')
		return false;
	const char *mp = fin + 1;
	if (mp >= nom + n - 5)
		return false;
	size_t ml = n - 5 - (size_t)(mp - nom);
	if (!mh_archive_safe_mount(mp, ml))
		return false;
	*l = (mh_arch_leve){.id = id};
	memcpy(l->mp, mp, ml);
	return true;
}

int mh_archive_leves(const char *dir, const char *mp, mh_arch_leve **out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	DIR *d = opendir(dir);
	if (!d)
		return 0;
	const struct dirent *e;
	while ((e = readdir(d))) {
		mh_arch_leve l;
		struct stat st;
		if (!leve_de(e->d_name, &l) || (mp && strcmp(mp, l.mp) != 0) ||
		    fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		l.octets = (uint64_t)st.st_size;
		void *v = *out;
		mh_arch_leve *p = ajouter(&v, n, sizeof *p);
		*out = v;
		if (!p) {
			closedir(d);
			free(*out);
			*out = nullptr;
			*n = 0;
			return -1;
		}
		*p = l;
	}
	closedir(d);
	return 0;
}

int mh_archive_leve_effacer(const char *dir, const mh_arch_leve *l)
{
	char f[4096];
	int k = snprintf(f, sizeof f, "%s/leve-%" PRId64 "-%s.rtcm", dir, l->id, l->mp);
	if (k <= 0 || (size_t)k >= sizeof f)
		return -1;
	return unlink(f) == 0 || errno == ENOENT ? 0 : -1;
}
