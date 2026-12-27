/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Outils des travaux RINEX et PPK sans réseau ni base (rinex_job.h) : systèmes, dossiers,
 * fichiers, tableaux text[] de PostgreSQL. */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "disque_reserve.h"
#include "gnss_engine/ge_rinexqc.h"
#include "rinex_job.h"

#include "mh_common.h"

bool mh_rinex_sys_of(const char *name, size_t n, gc_constellation *out)
{
	static const struct {
		const char *n;
		char c;
	} T[] = {{"GPS", 'G'}, {"GLO", 'R'}, {"GAL", 'E'}, {"BDS", 'C'}, {"QZS", 'J'}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++)
		if (n == 3 && !memcmp(name, T[i].n, 3))
			return gc_sys_from_letter((uint32_t)(unsigned char)T[i].c, out) == GC_OK;
	return false;
}

bool mh_rinex_trop_grand(double duree_s, double pas_s, char *msg, size_t ml)
{
	if (duree_s <= MH_RINEX_MAX_EPOQUES * pas_s)
		return false;
	double heures = MH_RINEX_MAX_EPOQUES * pas_s / 3600.0, pas = ceil(duree_s / MH_RINEX_MAX_EPOQUES);
	snprintf(msg, ml,
		 "trop de mesures en une fois : demander %.4g h au plus à ce pas, ou un pas de %.0f s ou plus pour cette "
		 "durée (too many epochs at once: ask for %.4g h at most at this interval, or %.0f s or more for this duration)",
		 heures, pas, heures, pas);
	return true;
}

int mh_mkdir_p(const char *path)
{
	char p[4096];
	size_t l = strlen(path);
	if (l == 0 || l >= sizeof p) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memcpy(p, path, l + 1);
	for (size_t i = 1; i <= l; i++) {
		if (p[i] != '/' && p[i] != '\0')
			continue;
		char c = p[i];
		p[i] = '\0';
		/* Le dernier niveau (dossier d'un travail) n'est lisible que par le hub : il contient
		 * des positions de rovers. Les niveaux du dessus gardent les droits habituels. */
		if (mkdir(p, c == '\0' ? 0700 : 0755) != 0 && errno != EEXIST)
			return -1;
		p[i] = c;
	}
	struct stat st;
	if (stat(path, &st) != 0)
		return -1;
	if (!S_ISDIR(st.st_mode)) {
		errno = EEXIST;
		return -1;
	}
	return 0;
}

int mh_write_file(const char *path, const void *data, size_t n, char *err, size_t el)
{
	/* Fichiers d'un travail de rover (journal, positions, RINEX) : lisibles par le hub seul,
	 * et jamais écrits à travers un lien symbolique. */
	if (!mh_reserve_permet(path, n)) {
		snprintf(err, el, "%s", MH_RESERVE_TEXTE);
		return -1;
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0) {
		snprintf(err, el, "%s (os error %d)", strerror(errno), errno);
		return -1;
	}
	int e = fchmod(fd, 0600) != 0 ? errno : 0;
	const char *d = data;
	size_t w = 0;
	while (!e && w < n) {
		ssize_t k = write(fd, d + w, n - w);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			e = k < 0 ? errno : EIO;
		else
			w += (size_t)k;
	}
	if (close(fd) != 0 && !e)
		e = errno;
	if (e) {
		(void)unlink(path); /* un fichier coupé ne sert à rien et garde de la place */
		snprintf(err, el, "%s (os error %d)", strerror(e), e);
		return -1;
	}
	return 0;
}

int mh_pg_text_array_parse(const char *s, char ***out, size_t *n)
{
	*out = nullptr;
	*n = 0;
	if (*s != '{')
		return -1;
	s++;
	size_t cap = 0;
	while (*s && *s != '}') {
		mh_buf e;
		mh_buf_init(&e, 0);
		if (*s == '"') {
			s++;
			while (*s && *s != '"') {
				if (*s == '\\' && s[1])
					s++;
				mh_buf_putc(&e, *s++);
			}
			if (*s == '"')
				s++;
		} else {
			while (*s && *s != ',' && *s != '}')
				mh_buf_putc(&e, *s++);
		}
		if (*s == ',')
			s++;
		mh_buf_putc(&e, 0);
		if (*n == cap) {
			size_t nc = cap ? cap * 2 : 8;
			char **v = realloc(*out, nc * sizeof *v);
			if (!v) {
				mh_buf_free(&e);
				goto fail;
			}
			*out = v;
			cap = nc;
		}
		if (mh_buf_failed(&e) || !((*out)[*n] = strdup(e.data))) {
			mh_buf_free(&e);
			goto fail;
		}
		(*n)++;
		mh_buf_free(&e);
	}
	return 0;
fail:
	mh_pg_text_array_free(*out, *n);
	*out = nullptr;
	*n = 0;
	return -1;
}

void mh_pg_text_array_free(char **v, size_t n)
{
	for (size_t i = 0; i < n; i++)
		free(v[i]);
	free(v);
}


json_t *mh_rinex_conformity(const char *obs, size_t n)
{
	ge_obs_report q;
	memset(&q, 0, sizeof q);
	if (ge_check_obs(obs, n, &q) != GC_OK)
		return nullptr;
	json_t *f = json_array();
	for (size_t i = 0; f && i < q.n_findings && i < 10; i++) {
		const ge_finding *x = &q.findings[i];
		if (json_array_append_new(f, json_pack("{s:s, s:I, s:s%}", "level", x->level == GE_LEVEL_ERROR ? "error" : "warning",
							   "line", (json_int_t)x->line, "message", x->message.s ? x->message.s : "",
							   x->message.len)) != 0) {
			json_decref(f);
			f = nullptr;
		}
	}
	size_t slips = 0;
	for (size_t i = 0; i < q.n_sats; i++)
		slips += q.sats[i].slips;
	json_t *v = f ? json_pack("{s:s%, s:b, s:I, s:I, s:o, s:I, s:I}", "version", q.version.s ? q.version.s : "",
				  q.version.len, "conform", q.conform, "errors", (json_int_t)q.errors, "warnings",
				  (json_int_t)q.warnings, "findings", f, "sats", (json_int_t)q.n_sats, "slips", (json_int_t)slips)
		      : nullptr;
	ge_obs_report_free(&q);
	return v;
}
