/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Vigie du VBS : réglage et cache des décisions de vbsd (voir vbs_vigie.h).
 * Écrit en salle blanche à partir de la fiche d'interface de vbsd, sans lecture de son code.
 */
#include <jansson.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_vigie.h"

#include "mh_common.h"

bool mh_vbsv_reglage_lire(const char *txt, size_t n, bool *actif)
{
	if (!txt || n == 0 || n > MH_VBSV_REGLAGE_MAX || memchr(txt, '\0', n))
		return false;
	json_error_t e;
	json_t *v = json_loadb(txt, n, JSON_REJECT_DUPLICATES, &e);
	bool ok = false;
	if (json_is_object(v)) {
		json_t *a = json_object_get(v, "enabled");
		if (json_is_boolean(a)) {
			*actif = json_is_true(a);
			ok = true;
		}
	}
	json_decref(v);
	return ok;
}

void mh_vbsv_cell_free(mh_vbsv_cell *c)
{
	if (!c)
		return;
	free(c->tile);
	free(c->rule);
	free(c->reason);
	memset(c, 0, sizeof *c);
}

/* Copie d'au plus `max` octets d'un texte UTF-8, coupée au début d'un caractère. */
static char *dup_cut(const char *s, size_t max)
{
	size_t n = s ? strlen(s) : 0;
	if (n > max) {
		n = max;
		while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
			n--;
	}
	char *o = malloc(n + 1);
	if (!o)
		return nullptr;
	if (n)
		memcpy(o, s, n);
	o[n] = 0;
	return o;
}

int mh_vbsv_cell_from_decision(const mh_vbs_decision *d, mh_vbsv_cell *out)
{
	memset(out, 0, sizeof *out);
	if (!d || !d->tile || !d->tile[0])
		return -1;
	out->tile = dup_cut(d->tile, 64);
	out->rule = dup_cut(d->rule ? d->rule : "", 16);
	out->reason = dup_cut(d->reason ? d->reason : "", MH_VBSV_TEXTE_MAX);
	if (!out->tile || !out->rule || !out->reason) {
		mh_vbsv_cell_free(out);
		return -1;
	}
	out->served = d->served;
	out->has_staid = d->has_staid;
	out->staid = d->staid;
	out->has_centre = d->has_clat && d->has_clon && isfinite(d->centre_lat) && isfinite(d->centre_lon) &&
			  fabs(d->centre_lat) <= 90.0 && fabs(d->centre_lon) <= 180.0;
	out->clat = out->has_centre ? d->centre_lat : 0.0;
	out->clon = out->has_centre ? d->centre_lon : 0.0;
	out->has_nearest = d->has_nearest && isfinite(d->nearest_km);
	out->nearest_km = out->has_nearest ? d->nearest_km : 0.0;
	return 0;
}

int mh_vbsv_cell_copy(const mh_vbsv_cell *src, mh_vbsv_cell *out)
{
	*out = *src;
	out->tile = dup_cut(src->tile, 64);
	out->rule = dup_cut(src->rule, 16);
	out->reason = dup_cut(src->reason, MH_VBSV_TEXTE_MAX);
	if (!out->tile || !out->rule || !out->reason) {
		mh_vbsv_cell_free(out);
		return -1;
	}
	return 0;
}

/* ------------------------------------------------------------------ cache */

typedef struct {
	bool used;
	int64_t klat, klon; /* micro-degrés, comme l'argument passé à vbsd (%.6f) */
	mh_vbsv_gen gen;
	int64_t at_ms, used_ms;
	mh_vbsv_cell cell;
} entry;

static entry cache[MH_VBSV_CACHE_MAX];
static uint64_t epoque; /* sous le verrou */
static pthread_mutex_t verrou = PTHREAD_MUTEX_INITIALIZER;

static bool key(double lat, double lon, int64_t *a, int64_t *b)
{
	if (!isfinite(lat) || !isfinite(lon) || fabs(lat) > 90.0 || fabs(lon) > 180.0)
		return false;
	*a = (int64_t)llround(lat * 1e6);
	*b = (int64_t)llround(lon * 1e6);
	return true;
}

bool mh_vbsv_cache_get(double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms, mh_vbsv_cell *out)
{
	int64_t a, b;
	if (!key(lat, lon, &a, &b))
		return false;
	bool hit = false;
	pthread_mutex_lock(&verrou);
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++) {
		entry *e = &cache[i];
		if (!e->used || e->klat != a || e->klon != b)
			continue;
		if (memcmp(&e->gen, g, sizeof *g) != 0 || now_ms - e->at_ms > (int64_t)MH_VBSV_TTL_S * 1000 ||
		    now_ms < e->at_ms) {
			/* fichiers de vbsd changés ou décision trop vieille : effacée */
			mh_vbsv_cell_free(&e->cell);
			memset(e, 0, sizeof *e);
			break;
		}
		if (mh_vbsv_cell_copy(&e->cell, out) == 0) {
			e->used_ms = now_ms;
			hit = true;
		}
		break;
	}
	pthread_mutex_unlock(&verrou);
	return hit;
}

uint64_t mh_vbsv_cache_epoque(void)
{
	pthread_mutex_lock(&verrou);
	uint64_t e = epoque;
	pthread_mutex_unlock(&verrou);
	return e;
}

int mh_vbsv_cache_put(uint64_t ep, double lat, double lon, const mh_vbsv_gen *g, int64_t now_ms, const mh_vbsv_cell *c)
{
	int64_t a, b;
	if (!key(lat, lon, &a, &b))
		return 0;
	mh_vbsv_cell cp;
	if (mh_vbsv_cell_copy(c, &cp) != 0)
		return -1;
	pthread_mutex_lock(&verrou);
	if (ep != epoque) {
		/* vidé (extinction) depuis le début de la requête : rien n'est remis */
		pthread_mutex_unlock(&verrou);
		mh_vbsv_cell_free(&cp);
		return 1;
	}
	size_t pick = MH_VBSV_CACHE_MAX;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX && pick == MH_VBSV_CACHE_MAX; i++)
		if (cache[i].used && cache[i].klat == a && cache[i].klon == b)
			pick = i;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX && pick == MH_VBSV_CACHE_MAX; i++)
		if (!cache[i].used)
			pick = i;
	if (pick == MH_VBSV_CACHE_MAX) {
		/* plein : la moins récemment servie part */
		pick = 0;
		for (size_t i = 1; i < MH_VBSV_CACHE_MAX; i++)
			if (cache[i].used_ms < cache[pick].used_ms)
				pick = i;
	}
	entry *e = &cache[pick];
	mh_vbsv_cell_free(&e->cell);
	*e = (entry){.used = true, .klat = a, .klon = b, .gen = *g, .at_ms = now_ms, .used_ms = now_ms, .cell = cp};
	pthread_mutex_unlock(&verrou);
	return 0;
}

size_t mh_vbsv_cache_clear(void)
{
	size_t n = 0;
	pthread_mutex_lock(&verrou);
	epoque++;
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++)
		if (cache[i].used) {
			mh_vbsv_cell_free(&cache[i].cell);
			memset(&cache[i], 0, sizeof cache[i]);
			n++;
		}
	pthread_mutex_unlock(&verrou);
	return n;
}

size_t mh_vbsv_cache_count(void)
{
	size_t n = 0;
	pthread_mutex_lock(&verrou);
	for (size_t i = 0; i < MH_VBSV_CACHE_MAX; i++)
		n += cache[i].used;
	pthread_mutex_unlock(&verrou);
	return n;
}
