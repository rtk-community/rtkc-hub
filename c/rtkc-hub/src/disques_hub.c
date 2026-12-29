/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Disques qui portent des données du hub : voir disques_hub.h. */
#include "disques_hub.h"

#include <pthread.h>
#include <stdlib.h>
#include <sys/sysmacros.h>
#include <time.h>

/* Un même disque vu d'ici et par l'agent n'a qu'une entrée. */
static void noter(mh_disques *l, const mh_place *p, const char *nom)
{
	size_t i = 0;
	while (i < l->n && l->d[i].place.dev != p->dev)
		i++;
	if (i == MH_DISQUES_MAX)
		return;
	mh_disque *d = &l->d[i];
	if (i == l->n) {
		l->n++;
		d->place = *p;
		d->noms[0] = '\0';
	}
	size_t k = strlen(d->noms);
	if (strstr(d->noms, nom) || k + strlen(nom) + 3 > sizeof d->noms)
		return;
	snprintf(d->noms + k, sizeof d->noms - k, "%s%s", k ? ", " : "", nom);
}

/* Dossiers du hub vus d'ici : pas besoin de l'agent. */
void mh_disques_locaux(mh_disques *l, const mh_config *cfg)
{
	const char *leves = getenv("SURVEY_DIR"); /* même règle que mh_survey_dir (survey.c) */
	const struct {
		const char *chemin, *nom;
	} t[] = {{cfg->archive_dir, "data/archive"},
		 {leves ? leves : "/var/lib/hub/surveys", "data/surveys"},
		 {cfg->updates_dir, "data/updates"},
		 {"/var/lib/hub/records", "data/records"}};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		struct stat st;
		mh_place p;
		if (t[i].chemin && *t[i].chemin && stat(t[i].chemin, &st) == 0 && mh_place_chemin(t[i].chemin, &p) == 0)
			noter(l, &p, t[i].nom);
	}
}

void mh_disques_volumes(mh_disques *l, const json_t *volumes)
{
	json_t *e, *x;
	size_t i, k;
	json_array_foreach(volumes, i, e)
	{
		json_t *t = json_object_get(e, "total_bytes"), *f = json_object_get(e, "free_bytes"),
		       *d = json_object_get(e, "dev");
		if (!json_is_integer(t) || !json_is_integer(f) || !json_is_integer(d) || json_integer_value(t) <= 0 ||
		    json_integer_value(f) < 0)
			continue;
		mh_place p = {(uint64_t)json_integer_value(d), (uint64_t)json_integer_value(t), (uint64_t)json_integer_value(f)};
		json_array_foreach(json_object_get(e, "data"), k, x)
			if (json_is_string(x) && json_string_length(x) <= 40)
				noter(l, &p, json_string_value(x));
	}
}

void mh_disque_cle(const mh_disque *d, char out[64])
{
	snprintf(out, 64, MH_RESERVE_CLE "%u:%u", major((dev_t)d->place.dev), minor((dev_t)d->place.dev));
}

void mh_disque_message(const mh_disque *d, char out[400])
{
	char q[96];
	mh_place_texte(&d->place, q, sizeof q);
	snprintf(out, 400, "disque presque plein (%s) : %s ; le hub n'y écrit plus de gros fichier", d->noms, q);
}

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static mh_disques releve; /* de l'agent */
static int64_t releve_s;

static int64_t mono_s(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (int64_t)t.tv_sec;
}

void mh_disques_retenir(const json_t *volumes)
{
	mh_disques l = {.n = 0};
	mh_disques_volumes(&l, volumes);
	pthread_mutex_lock(&mu);
	releve = l;
	releve_s = mono_s();
	pthread_mutex_unlock(&mu);
}

bool mh_disques_bas(const mh_config *cfg)
{
	mh_disques l = {.n = 0};
	pthread_mutex_lock(&mu);
	if (releve.n && mono_s() - releve_s < 600)
		l = releve;
	pthread_mutex_unlock(&mu);
	bool bas = false;
	for (int tour = 0; tour < 2 && !bas; tour++) {
		for (size_t i = 0; i < l.n; i++)
			bas = bas || mh_reserve_suspendre(l.d[i].place.total, l.d[i].place.libre, false);
		l.n = 0;
		if (!tour)
			mh_disques_locaux(&l, cfg);
	}
	return bas;
}
