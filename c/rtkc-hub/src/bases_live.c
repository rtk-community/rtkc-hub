/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Bases qui diffusent maintenant (bases_live.h) : lecture de /livesources du caster. Fonction pure,
 * fuzzée (fuzz/fuzz_bases_live.c).
 */
#include <stdlib.h>
#include <string.h>

#include <jansson.h>

#include "bases_live.h"

static int cmp(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

/* Ajoute une copie de `s` (sans octet nul : jansson le garantit après le contrôle de longueur). */
static int add(mh_live_set *set, size_t *cap, const char *s)
{
	if (set->n == *cap) {
		size_t nc = *cap ? *cap * 2 : 16;
		char **nv = realloc(set->v, nc * sizeof *nv);
		if (!nv)
			return -1;
		set->v = nv;
		*cap = nc;
	}
	char *d = strdup(s);
	if (!d)
		return -1;
	set->v[set->n++] = d;
	return 0;
}

/* Nom de la source : `mountpoint` s'il est un texte, sinon la clé ; nullptr si vide ou avec un
 * octet nul. */
static const char *name_of(const char *key, size_t kl, json_t *src)
{
	json_t *m = json_object_get(src, "mountpoint");
	const char *s = key;
	size_t l = strlen(key) == kl ? kl : 0;
	if (json_is_string(m)) {
		s = json_string_value(m);
		if (strlen(s) != json_string_length(m))
			return nullptr;
		l = json_string_length(m);
	}
	return l ? s : nullptr;
}

int mh_live_parse(const char *s, size_t n, mh_live_set *out)
{
	out->v = nullptr;
	out->n = 0;
	json_error_t e;
	json_t *root = json_loadb(s ? s : "", n, JSON_DECODE_ANY | JSON_REJECT_DUPLICATES | JSON_ALLOW_NUL, &e);
	if (!json_is_object(root)) {
		json_decref(root);
		return -1;
	}
	size_t cap = 0;
	int rc = 0;
	const char *nk;
	json_t *node;
	json_object_foreach(root, nk, node) {
		json_t *ls = json_is_object(node) ? json_object_get(node, "livesources") : nullptr;
		if (!json_is_object(ls))
			continue;
		const char *k;
		size_t kl;
		json_t *src;
		json_object_keylen_foreach(ls, k, kl, src) {
			if (!json_is_object(src))
				continue;
			json_t *st = json_object_get(src, "state");
			if (st && !(json_is_string(st) && !strcmp(json_string_value(st), "RUNNING") &&
				    json_string_length(st) == 7))
				continue;
			const char *nm = name_of(k, kl, src);
			if (nm && add(out, &cap, nm) != 0) {
				rc = -1;
				break;
			}
		}
		if (rc)
			break;
	}
	json_decref(root);
	if (rc) {
		mh_live_free(out);
		return -1;
	}
	if (out->n > 1) {
		qsort(out->v, out->n, sizeof *out->v, cmp);
		size_t u = 1;
		for (size_t i = 1; i < out->n; i++) {
			if (strcmp(out->v[i], out->v[u - 1]))
				out->v[u++] = out->v[i];
			else
				free(out->v[i]);
		}
		out->n = u;
	}
	return 0;
}

bool mh_live_has(const mh_live_set *set, const char *mp, size_t n)
{
	if (memchr(mp, 0, n))
		return false;
	size_t lo = 0, hi = set->n;
	while (lo < hi) {
		size_t mid = lo + (hi - lo) / 2;
		const char *v = set->v[mid];
		size_t vl = strlen(v);
		int c = memcmp(v, mp, vl < n ? vl : n);
		if (!c)
			c = vl < n ? -1 : vl > n ? 1 : 0;
		if (!c)
			return true;
		if (c < 0)
			lo = mid + 1;
		else
			hi = mid;
	}
	return false;
}

void mh_live_free(mh_live_set *set)
{
	for (size_t i = 0; i < set->n; i++)
		free(set->v[i]);
	free(set->v);
	set->v = nullptr;
	set->n = 0;
}
