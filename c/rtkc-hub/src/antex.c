/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Noms des antennes récepteur connues du hub (ppp::load_antex, Antex::receiver_names) : le fichier
 * PPP_ANTEX et tous les autres « *.atx » de son dossier, lus comme textfile::read_lossy et analysés
 * par le port C de gnss-engine (ge_parse_antex). Sans réseau ni base : outil mh-gnss et oracle.
 */
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_engine/ge_products.h"
#include "text.h"

#include "mh_common.h"

/* Plafond de lecture d'un fichier ANTEX (igs20.atx fait ~ 20 Mio) */
#define ATX_MAX ((size_t)256 * 1024 * 1024)

/* textfile::read_lossy puis parse_antex : 0 et l'ANTEX, -1 si la lecture échoue. */
static int read_antex(const char *path, ge_antex *out)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return -1;
	char *b = nullptr;
	size_t n = 0, cap = 0;
	int rc = 0;
	for (;;) {
		if (n == cap) {
			size_t nc = cap ? cap * 2 : 65536;
			if (nc > ATX_MAX) {
				rc = -1;
				break;
			}
			char *x = realloc(b, nc);
			if (!x) {
				rc = -1;
				break;
			}
			b = x;
			cap = nc;
		}
		size_t k = fread(b + n, 1, cap - n, f);
		n += k;
		if (k == 0) {
			if (ferror(f))
				rc = -1;
			break;
		}
	}
	fclose(f);
	char *t = nullptr;
	size_t tl = 0;
	if (rc == 0 && (t = malloc(3 * n + 1)) && gc_utf8_lossy((const uint8_t *)(b ? b : ""), n, t, 3 * n + 1, &tl) == 0) {
		*out = (ge_antex){0};
		rc = ge_parse_antex(t, tl, out) == 0 ? 0 : -1;
	} else {
		rc = -1;
	}
	free(t);
	free(b);
	return rc;
}

/* Comparaison de chemins comme Path::eq (composants : « // », « . » intermédiaires et « / » final
 * ignorés). */
static void norm_path(const char *p, char *out, size_t cap)
{
	size_t o = 0;
	bool abs = p[0] == '/';
	if (abs && o + 1 < cap)
		out[o++] = '/';
	bool first = true;
	for (const char *s = p; *s;) {
		while (*s == '/')
			s++;
		const char *e = strchr(s, '/');
		size_t l = e ? (size_t)(e - s) : strlen(s);
		if (!l)
			break;
		bool cur = l == 1 && s[0] == '.';
		if (!cur || (first && !abs)) {
			if (o && out[o - 1] != '/' && o + 1 < cap)
				out[o++] = '/';
			for (size_t i = 0; i < l && o + 1 < cap; i++)
				out[o++] = s[i];
		}
		first = false;
		s += l;
	}
	out[o] = '\0';
}

/* Path::extension() == « atx » sans casse ASCII */
static bool atx_ext(const char *name)
{
	if (!strcmp(name, ".."))
		return false;
	const char *dot = strrchr(name, '.');
	if (!dot || dot == name)
		return false;
	const char *x = dot + 1;
	return strlen(x) == 3 && (x[0] | 32) == 'a' && (x[1] | 32) == 't' && (x[2] | 32) == 'x';
}

static int cmp_str(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void mh_antex_names_free(char **names, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(names[i]);
	free(names);
}

int mh_antex_load_names(const char *env, char ***names, size_t *n)
{
	*names = nullptr;
	*n = 0;
	if (!env)
		return 0;
	size_t a, l;
	mh_trim_unicode(env, strlen(env), &a, &l);
	if (!l)
		return 0;
	char *main = strndup(env + a, l);
	if (!main)
		return -1;
	ge_antex atx = {0};
	if (read_antex(main, &atx) != 0)
		atx = (ge_antex){0}; /* « PCO/PCV récepteur ignorés » : ANTEX vide */
	/* main.parent() : dossier du fichier ; "" (nom seul) ne se lit pas, comme read_dir("") */
	char *slash = strrchr(main, '/');
	char *dir = nullptr;
	if (slash) {
		dir = strndup(main, slash == main ? 1 : (size_t)(slash - main));
		/* un chemin qui finit par « / » : Path::parent() porte sur le composant précédent */
	}
	char **extra = nullptr;
	size_t nx = 0, cx = 0;
	int rc = 0;
	DIR *d = dir && slash[1] ? opendir(dir) : nullptr;
	if (d) {
		char nm[4096], nj[4096];
		norm_path(main, nm, sizeof nm);
		for (struct dirent *e; (e = readdir(d));) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
				continue;
			if (!atx_ext(e->d_name))
				continue;
			char p[4096];
			if ((size_t)snprintf(p, sizeof p, "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name) >= sizeof p)
				continue;
			norm_path(p, nj, sizeof nj);
			if (!strcmp(nj, nm))
				continue;
			if (nx == cx) {
				size_t nc = cx ? cx * 2 : 16;
				char **x = realloc(extra, nc * sizeof *x);
				if (!x) {
					rc = -1;
					break;
				}
				extra = x;
				cx = nc;
			}
			if (!(extra[nx] = strdup(p))) {
				rc = -1;
				break;
			}
			nx++;
		}
		closedir(d);
	}
	if (rc == 0 && nx)
		qsort(extra, nx, sizeof *extra, cmp_str);
	for (size_t i = 0; rc == 0 && i < nx; i++) {
		ge_antex o = {0};
		if (read_antex(extra[i], &o) == 0) {
			if (ge_antex_merge_receivers(&atx, &o) != 0)
				rc = -1;
			ge_antex_free(&o);
		}
	}
	if (rc == 0 && (atx.n_receivers || atx.n_sats)) {
		ge_strings s = {0};
		if (ge_antex_receiver_names(&atx, &s) != 0) {
			rc = -1;
		} else {
			*names = calloc(s.n + 1, sizeof **names);
			if (!*names)
				rc = -1;
			for (size_t i = 0; rc == 0 && i < s.n; i++) {
				if (!((*names)[i] = strndup(s.v[i].s ? s.v[i].s : "", s.v[i].len))) {
					rc = -1;
					break;
				}
				*n = i + 1;
			}
			ge_strings_free(&s);
		}
	}
	if (rc != 0) {
		mh_antex_names_free(*names, *n);
		*names = nullptr;
		*n = 0;
	}
	ge_antex_free(&atx);
	mh_antex_names_free(extra, nx);
	free(dir);
	free(main);
	return rc;
}

/* survey::ANTEX (OnceLock) : chargé au premier appel. */
static pthread_once_t once = PTHREAD_ONCE_INIT;
static char **g_names;
static size_t g_n;

static void load_once(void)
{
	if (mh_antex_load_names(getenv("PPP_ANTEX"), &g_names, &g_n) != 0) {
		g_names = nullptr;
		g_n = 0;
	}
}

void mh_antex_names(char ***names, size_t *n)
{
	pthread_once(&once, load_once);
	*names = g_names;
	*n = g_n;
}
