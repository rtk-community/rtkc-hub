/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Durée du journal de vbsd : voir vbs_journal.h. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <jansson.h>

#include "vbs_journal.h"

bool mh_vbsj_reglage_lire(const char *txt, size_t n, mh_vbsj_reglage *r)
{
	if (!txt || n == 0 || n > MH_VBSJ_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		json_t *d = json_object_get(v, "days");
		if (json_is_boolean(a) && json_is_integer(d)) {
			json_int_t j = json_integer_value(d);
			if (j >= 1 && j <= MH_VBSJ_MAX_JOURS) {
				r->enabled = json_is_true(a);
				r->days = (int)j;
				ok = true;
			}
		}
	}
	json_decref(v);
	return ok;
}

int mh_vbsj_jours(const mh_vbsj_reglage *r)
{
	return r->enabled ? r->days : 0;
}

/* Une ligne (sans sa fin) « jours=N » : N en chiffres. -1 si la ligne n'a pas cette forme exacte,
 * sinon la durée retenue (N valable, ou le défaut si N a un zéro en tête ou dépasse 182). */
static int ligne(const char *s, size_t n)
{
	static const char P[] = "jours=";
	const size_t pl = sizeof P - 1;
	if (n <= pl || memcmp(s, P, pl) != 0)
		return -1;
	for (size_t i = pl; i < n; i++)
		if (s[i] < '0' || s[i] > '9')
			return -1;
	size_t k = n - pl;
	const char *d = s + pl;
	if ((k > 1 && d[0] == '0') || k > 3)
		return MH_VBSJ_DEFAUT_JOURS;
	int v = 0;
	for (size_t i = 0; i < k; i++)
		v = v * 10 + (d[i] - '0');
	return v <= MH_VBSJ_MAX_JOURS ? v : MH_VBSJ_DEFAUT_JOURS;
}

int mh_vbsj_conf_lire(const char *txt, size_t n)
{
	size_t i = 0;
	while (txt && i < n) {
		const char *nl = memchr(txt + i, '\n', n - i);
		size_t fin = nl ? (size_t)(nl - txt) : n;
		int v = ligne(txt + i, fin - i);
		if (v >= 0)
			return v;
		i = fin + 1;
	}
	return MH_VBSJ_DEFAUT_JOURS;
}

void mh_vbsj_conf_texte(int jours, char out[16])
{
	if (jours < 0 || jours > MH_VBSJ_MAX_JOURS)
		jours = MH_VBSJ_DEFAUT_JOURS;
	snprintf(out, 16, "jours=%d\n", jours);
}

/* Lit au plus MH_VBSJ_CONF_MAX octets : 1 lu, 0 absent, -1 erreur (errno). */
static int lire(const char *path, char *buf, size_t cap, size_t *n)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return errno == ENOENT ? 0 : -1;
	*n = 0;
	while (*n < cap) {
		ssize_t k = read(fd, buf + *n, cap - *n);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			int e = errno;
			close(fd);
			errno = e;
			return -1;
		}
		if (k == 0)
			break;
		*n += (size_t)k;
	}
	close(fd);
	return 1;
}

int mh_vbsj_conf_etat(const char *dir, int *jours)
{
	char path[4200], buf[MH_VBSJ_CONF_MAX];
	if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, MH_VBSJ_CONF) >= sizeof path) {
		errno = ENAMETOOLONG;
		return -1;
	}
	size_t n = 0;
	int rc = lire(path, buf, sizeof buf, &n);
	if (rc == 1)
		*jours = mh_vbsj_conf_lire(buf, n);
	return rc;
}

int mh_vbsj_conf_ecrire(const char *dir, int jours, char *err, size_t el)
{
	char path[4200], tmp[4200], txt[16], old[MH_VBSJ_CONF_MAX];
	mh_vbsj_conf_texte(jours, txt);
	size_t tl = strlen(txt);
	if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, MH_VBSJ_CONF) >= sizeof path ||
	    (size_t)snprintf(tmp, sizeof tmp, "%s/.%s.tmp", dir, MH_VBSJ_CONF) >= sizeof tmp) {
		snprintf(err, el, "chemin trop long");
		return -1;
	}
	size_t on = 0;
	if (lire(path, old, sizeof old, &on) == 1 && on == tl && memcmp(old, txt, tl) == 0)
		return 0;
	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		snprintf(err, el, "%s : %s", dir, strerror(errno));
		return -1;
	}
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0644);
	if (fd < 0) {
		snprintf(err, el, "%s : %s", tmp, strerror(errno));
		return -1;
	}
	(void)fchmod(fd, 0644); /* lisible par vbsd (autre compte), quel que soit le umask */
	size_t off = 0;
	int e = 0;
	while (off < tl) {
		ssize_t k = write(fd, txt + off, tl - off);
		if (k < 0 && errno == EINTR)
			continue;
		if (k < 0) {
			e = errno;
			break;
		}
		off += (size_t)k;
	}
	if (!e && fsync(fd) != 0)
		e = errno;
	if (close(fd) != 0 && !e)
		e = errno;
	if (!e && rename(tmp, path) != 0)
		e = errno;
	if (e) {
		unlink(tmp);
		snprintf(err, el, "%s : %s", path, strerror(e));
		return -1;
	}
	return 1;
}

bool mh_vbsj_nom_date(const char *nom, int *date)
{
	/* vbsd-AAAA-MM-JJ.log : 5 + 10 + 4 = 19 caractères */
	if (strlen(nom) != 19 || memcmp(nom, "vbsd-", 5) != 0 || memcmp(nom + 15, ".log", 4) != 0 || nom[9] != '-' ||
	    nom[12] != '-')
		return false;
	int v = 0;
	for (int i = 5; i < 15; i++) {
		if (i == 9 || i == 12)
			continue;
		if (nom[i] < '0' || nom[i] > '9')
			return false;
		v = v * 10 + (nom[i] - '0');
	}
	*date = v;
	return true;
}

int mh_vbsj_limite(int64_t now_s, int jours)
{
	if (jours <= 0)
		return 99999999;
	time_t t = (time_t)(now_s - (int64_t)(jours - 1) * 86400);
	struct tm tm;
	if (!gmtime_r(&t, &tm))
		return 99999999;
	return (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

int mh_vbsj_inventaire_lire(const char *dir, int jours, int64_t now_s, mh_vbsj_inventaire *inv)
{
	memset(inv, 0, sizeof *inv);
	DIR *d = opendir(dir);
	if (!d)
		return -1;
	int lim = mh_vbsj_limite(now_s, jours);
	struct dirent *e;
	while ((e = readdir(d))) {
		int date;
		if (!mh_vbsj_nom_date(e->d_name, &date))
			continue;
		struct stat st;
		if (fstatat(dirfd(d), e->d_name, &st, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(st.st_mode))
			continue;
		inv->files++;
		inv->bytes += (int64_t)st.st_size;
		if (!inv->oldest || date < inv->oldest)
			inv->oldest = date;
		if (date > inv->newest)
			inv->newest = date;
		if (date < lim)
			inv->beyond++;
	}
	closedir(d);
	return 0;
}
