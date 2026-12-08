/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Baux d'écriture des jeux de données (crates/storage_lease.rs). Voir storage_lease.h.
 *
 * Extension isolée ici (regles-c.md § 0 bis) : flock(2), hors de POSIX.1-2008 (BSD, Linux). Le
 * Rust prend ses baux avec flock, et le contrôleur de stockage (Python, DatasetLease) aussi : les
 * verrous fcntl de POSIX ne se voient pas d'un flock à l'autre, ils ne seraient pas compatibles.
 */
#define _DEFAULT_SOURCE 1

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "http.h"
#include "storage_lease.h"

#include "mh_common.h"

#include "c_port/rtkc_noms.h"

/* Display d'un std::io::Error du système : « No such file or directory (os error 2) ». */
static void os_error(char *err, size_t el, int e)
{
	snprintf(err, el, "%s (os error %d)", strerror(e), e);
}

static bool id_byte(unsigned char b)
{
	return (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') || b == '_' ||
	       b == '-';
}

/* Ordre d'un BTreeSet<&str> : octets, puis le plus court d'abord. */
static int cmp_id(const char *a, size_t an, const char *b, size_t bn)
{
	int c = memcmp(a, b, an < bn ? an : bn);
	if (c)
		return c;
	return an < bn ? -1 : an > bn;
}

int mh_lease_ids(const char *list, size_t n, size_t off[MH_LEASE_MAX], size_t len[MH_LEASE_MAX],
		 char *err, size_t el)
{
	/* list.split(',') : n virgules donnent n + 1 morceaux */
	size_t parts = 1;
	for (size_t i = 0; i < n; i++)
		parts += list[i] == ',';
	if (parts > MH_LEASE_MAX || n > MH_LEASE_LIST_MAX) {
		snprintf(err, el, "lease budget exceeded");
		return -1;
	}
	size_t pair[MH_LEASE_MAX][2];
	size_t k = 0, start = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i < n && list[i] != ',')
			continue;
		const char *id = list + start;
		size_t l = i - start;
		bool ok = l > 0 && l <= MH_LEASE_ID_MAX &&
			  !(l == strlen("maintenance-gate") && !memcmp(id, "maintenance-gate", l));
		for (size_t j = 0; ok && j < l; j++)
			ok = id_byte((unsigned char)id[j]);
		for (size_t j = 0; ok && j < k; j++)
			ok = !(pair[j][1] == l && !memcmp(list + pair[j][0], id, l));
		if (!ok) {
			snprintf(err, el, "invalid or duplicate dataset ID");
			return -1;
		}
		pair[k][0] = start;
		pair[k][1] = l;
		k++;
		start = i + 1;
	}
	/* tri par insertion (128 identifiants au plus), sans état partagé */
	for (size_t j = 0; j < k; j++) {
		size_t o = pair[j][0], l = pair[j][1], m = j;
		while (m > 0 && cmp_id(list + off[m - 1], len[m - 1], list + o, l) > 0) {
			off[m] = off[m - 1];
			len[m] = len[m - 1];
			m--;
		}
		off[m] = o;
		len[m] = l;
	}
	return (int)k;
}

void mh_leases_release(mh_leases *l)
{
	for (size_t i = 0; i < l->n; i++)
		close(l->fd[i]);
	l->n = 0;
}

/* private_directory : chaque composant ouvert sans suivre de lien, dossier 0700 de l'utilisateur. */
static int private_directory(const char *path, char *err, size_t el)
{
	if (path[0] != '/') {
		snprintf(err, el, "absolute lease directory required");
		return -1;
	}
	int dir = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dir < 0) {
		os_error(err, el, errno);
		return -1;
	}
	char name[4096];
	const char *p = path;
	while (*p) {
		while (*p == '/')
			p++;
		const char *s = p;
		while (*p && *p != '/')
			p++;
		size_t l = (size_t)(p - s);
		if (l == 0)
			break;
		if (l == 1 && s[0] == '.')
			continue; /* Path::components retire « . » */
		if (l == 2 && s[0] == '.' && s[1] == '.') {
			close(dir);
			snprintf(err, el, "ordinary directory required");
			return -1;
		}
		if (l >= sizeof name) {
			/* openat refuserait ce nom (ENAMETOOLONG) */
			close(dir);
			snprintf(err, el, "lease directory unavailable");
			return -1;
		}
		memcpy(name, s, l);
		name[l] = 0;
		int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		close(dir);
		if (fd < 0) {
			snprintf(err, el, "lease directory unavailable");
			return -1;
		}
		dir = fd;
	}
	struct stat st;
	if (fstat(dir, &st) != 0) {
		os_error(err, el, errno);
		close(dir);
		return -1;
	}
	if (st.st_uid != geteuid() || (st.st_mode & 0777) != 0700) {
		close(dir);
		snprintf(err, el, "private owned lease directory required");
		return -1;
	}
	return dir;
}

/* shared_lock : « <id>.lock » ordinaire, 0600, un seul lien, verrou partagé sans attente. */
static int shared_lock(int parent, const char *id, size_t idl, bool inherit, char *err, size_t el)
{
	char name[MH_LEASE_ID_MAX + 8], pinned[128];
	snprintf(name, sizeof name, "%.*s.lock", (int)idl, id);
	int fd = openat(parent, name, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		snprintf(err, el, "preprovisioned dataset lease unavailable");
		return -1;
	}
	struct stat meta, after;
	if (fstat(fd, &meta) != 0) {
		os_error(err, el, errno);
		goto fail;
	}
	if (!S_ISREG(meta.st_mode) || meta.st_uid != geteuid() || (meta.st_mode & 0777) != 0600 ||
	    meta.st_nlink != 1) {
		snprintf(err, el, "private ordinary lease required");
		goto fail;
	}
	if (flock(fd, LOCK_SH | LOCK_NB) != 0) {
		snprintf(err, el, "storage maintenance in progress");
		goto fail;
	}
	snprintf(pinned, sizeof pinned, "/proc/self/fd/%d/%s", parent, name);
	if (lstat(pinned, &after) != 0) {
		os_error(err, el, errno);
		goto fail;
	}
	if (meta.st_dev != after.st_dev || meta.st_ino != after.st_ino) {
		snprintf(err, el, "lease replaced");
		goto fail;
	}
	/* Les enfants qui finissent un enregistrement après la sortie du parent gardent le bail ;
	 * la porte d'entrée n'est jamais transmise. */
	if (inherit && fcntl(fd, F_SETFD, 0) != 0) {
		snprintf(err, el, "child lease inheritance unavailable");
		goto fail;
	}
	return fd;
fail:
	close(fd);
	return -1;
}

int mh_leases_acquire(mh_leases *l, const char *dir, const char *list, char *err, size_t el)
{
	l->n = 0;
	size_t off[MH_LEASE_MAX], len[MH_LEASE_MAX];
	int k = mh_lease_ids(list, strlen(list), off, len, err, el);
	if (k < 0)
		return -1;
	int parent = private_directory(dir, err, el);
	if (parent < 0)
		return -1;
	/* La maintenance prend cette porte en exclusif, arrête les producteurs inscrits, puis prend
	 * leurs baux en exclusif : la porte n'est tenue que pendant l'entrée. */
	int gate = shared_lock(parent, "maintenance-gate", strlen("maintenance-gate"), false, err, el);
	int rc = gate < 0 ? -1 : 0;
	for (int i = 0; rc == 0 && i < k; i++) {
		int fd = shared_lock(parent, list + off[i], len[i], true, err, el);
		if (fd < 0)
			rc = -1;
		else
			l->fd[l->n++] = fd;
	}
	if (gate >= 0)
		close(gate);
	close(parent);
	if (rc != 0)
		mh_leases_release(l);
	return rc;
}

int mh_leases_from_env(mh_leases *l, char *err, size_t el)
{
	l->n = 0;
	/* Noms RTKC_* d'abord, RTKC_* acceptés avec un avertissement (docs/renommage-rtkc.md). */
	static bool av_dir, av_ids;
	const char *dir = rtkc_env_choisir("RTKC_STORAGE_LOCK_DIR", getenv("RTKC_STORAGE_LOCK_DIR"),
					   "RTKC_STORAGE_LOCK_DIR", getenv("RTKC_STORAGE_LOCK_DIR"), &av_dir);
	const char *ids = rtkc_env_choisir("RTKC_STORAGE_DATASETS", getenv("RTKC_STORAGE_DATASETS"),
					   "RTKC_STORAGE_DATASETS", getenv("RTKC_STORAGE_DATASETS"), &av_ids);
	if (!dir && !ids)
		return 0;
	if (!dir || !ids) {
		snprintf(err, el, "both storage lease settings are required");
		return -1;
	}
	if (!mh_utf8_valid(ids, strlen(ids))) {
		snprintf(err, el, "invalid dataset list");
		return -1;
	}
	return mh_leases_acquire(l, dir, ids, err, el) == 0 ? 1 : -1;
}
