/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pays, région et département gardés en mémoire (src/bases_lieux.c, GET /api/v1/bases-extras) :
 * même résultat que l'ancienne recherche, refaite à chaque requête (reprise ici telle quelle), sur
 * une grille du monde et des lieux connus, au premier appel comme depuis la mémoire ; fonds
 * libérés puis rechargés (tout est oublié) ; mémoire bornée ; plusieurs fils à la fois.
 * Argument : dossier des fichiers statiques du hub (geo/index.json et les fonds).
 */
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_lieux.h"
#include "bases_region.h"
#include "statics_carte.h"

static int failures, checks;
static pthread_mutex_t mu_c = PTHREAD_MUTEX_INITIALIZER;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		pthread_mutex_lock(&mu_c);                                                         \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
		pthread_mutex_unlock(&mu_c);                                                       \
	} while (0)

/* ---- ancienne recherche (routes_bases_extras.c avant la mémoire), reprise telle quelle ---- */
typedef struct {
	json_t *lus;
} fonds;

static const json_t *fond(fonds *f, const char *nom)
{
	json_t *v = json_object_get(f->lus, nom);
	if (v)
		return json_is_null(v) ? nullptr : v;
	const mh_carte_file *cf = mh_carte_find(MH_CARTE_GEO, nom, strlen(nom));
	v = cf ? mh_geo_lire(cf->data, cf->len) : nullptr;
	if (json_object_set_new(f->lus, nom, v ? v : json_null()) != 0)
		return nullptr;
	return v;
}

static json_t *lieu(fonds *f, const char *nom, double lon, double lat, char id[16])
{
	id[0] = 0;
	const json_t *fc = fond(f, nom);
	const json_t *p = fc ? mh_geo_trouver(fc, lon, lat) : nullptr;
	const char *i = p ? json_string_value(json_object_get(p, "id")) : nullptr;
	if (!i)
		return json_null();
	if (strlen(i) < 16)
		memcpy(id, i, strlen(i) + 1);
	const json_t *n = json_object_get(p, "nom");
	return json_pack("{s:s, s:O}", "id", i, "name", json_is_string(n) ? (json_t *)n : json_null());
}

static void localiser(fonds *f, double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16])
{
	char pid[16], did[16], nom[64];
	*pays = lieu(f, "monde.json", lon, lat, pid);
	*reg = json_null();
	*dep = json_null();
	rid[0] = 0;
	snprintf(nom, sizeof nom, "pays/%s.json", pid);
	if (pid[0] && mh_carte_geo_name_ok(nom)) {
		json_decref(*reg);
		*reg = lieu(f, nom, lon, lat, rid);
	}
	snprintf(nom, sizeof nom, "fr/%s.json", rid);
	if (!strcmp(pid, "FRA") && rid[0] && mh_carte_geo_name_ok(nom)) {
		json_decref(*dep);
		*dep = lieu(f, nom, lon, lat, did);
	}
}
/* ---- fin de l'ancienne recherche ---- */

typedef struct {
	double lat, lon;
	json_t *v[3];
	char rid[16];
} attendu;

static attendu *pts;
static size_t npts;

static void ajouter(double lat, double lon)
{
	attendu *t = realloc(pts, (npts + 1) * sizeof *t);
	if (!t)
		abort();
	pts = t;
	pts[npts++] = (attendu){.lat = lat, .lon = lon};
}

static void references(void)
{
	fonds f = {.lus = json_object()};
	for (size_t i = 0; i < npts; i++) {
		for (int k = 0; k < 3; k++)
			json_decref(pts[i].v[k]);
		localiser(&f, pts[i].lat, pts[i].lon, &pts[i].v[0], &pts[i].v[1], &pts[i].v[2], pts[i].rid);
	}
	json_decref(f.lus);
}

/* Résultat de la mémoire pour le point i, comparé à l'ancienne recherche. */
static bool pareil(size_t i)
{
	json_t *v[3];
	char rid[16] = "x";
	mh_lieux_localiser(pts[i].lat, pts[i].lon, &v[0], &v[1], &v[2], rid);
	bool ok = strcmp(rid, pts[i].rid) == 0;
	for (int k = 0; k < 3; k++) {
		ok = ok && v[k] && json_equal(v[k], pts[i].v[k]);
		json_decref(v[k]);
	}
	return ok;
}

static void *fil(void *arg)
{
	size_t d = (size_t)(uintptr_t)arg;
	for (size_t r = 0; r < 3; r++)
		for (size_t i = d; i < npts; i += 2)
			CHECK(pareil(i));
	return nullptr;
}

static size_t non_nuls(int k)
{
	size_t n = 0;
	for (size_t i = 0; i < npts; i++)
		n += !json_is_null(pts[i].v[k]);
	return n;
}

/* Allocateur de jansson qui refuse tout (essai 5). */
static void *refuser(size_t n)
{
	(void)n;
	return nullptr;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage : %s <dossier statique du hub>\n", argv[0]);
		return 2;
	}
	char err[512];
	if (mh_carte_load(argv[1], err, sizeof err) != 0 || mh_carte_count(MH_CARTE_GEO) == 0) {
		fprintf(stderr, "fonds de carte : %s\n", err);
		return 1;
	}
	char code[4];
	mh_lieux_pays(50.85, 4.35, code);
	CHECK(!strcmp(code, "BEL"));
	mh_lieux_pays(48.86, 2.35, code);
	CHECK(!strcmp(code, "FRA"));
	mh_lieux_pays(-23.55, -46.63, code);
	CHECK(!strcmp(code, "BRA"));
	mh_lieux_pays(48.57, 7.8, code);
	CHECK(code[0] == 0); /* frontière */
	mh_lieux_pays(0, -20, code);
	CHECK(code[0] == 0); /* océan */
	mh_lieux_pays(43.30, 5.37, code);
	CHECK(code[0] == 0); /* côte */
	mh_lieux_pays(0, 180, code);
	CHECK(code[0] == 0);
	mh_lieux_pays(NAN, 4, code);
	CHECK(code[0] == 0);
	/* Lieux connus (métropole, Corse, outre-mer, frontières, mer), grille du monde, valeurs
	 * illisibles. */
	static const double connus[][2] = {
		{48.8566, 2.3522},  {45.75, 4.83},     {43.30, 5.37},     {42.70, 9.45},    {41.93, 8.74},
		{16.25, -61.58},    {-21.11, 55.53},   {4.93, -52.33},    {14.61, -61.07},  {-12.78, 45.23},
		{46.20, 6.15},      {50.85, 4.35},     {47.56, 7.59},     {43.73, 7.42},    {42.51, 1.52},
		{51.05, 2.37},      {49.0, -5.0},      {0.0, 0.0},        {-0.0, -0.0},     {89.9, 179.9},
		{-89.9, -179.9},    {45.05, 2.05},     {44.95, 1.95},     {48.85, 2.35},    {40.4168, -3.7038},
	};
	for (size_t i = 0; i < sizeof connus / sizeof connus[0]; i++)
		ajouter(connus[i][0], connus[i][1]);
	for (double la = -58; la <= 72; la += 6.5)
		for (double lo = -175; lo <= 178; lo += 11.3)
			ajouter(la, lo);
	for (double la = 41.2; la <= 51.2; la += 0.37)
		for (double lo = -5.1; lo <= 9.6; lo += 0.53)
			ajouter(la, lo);
	/* Grilles fines le long de frontières et de côtes (Jura et Alpes suisses, Belgique, Manche) : les
	 * contours copiés en tableaux de doubles (bases_lieux.c) donnent le même pays, région, département. */
	for (double la = 45.8; la <= 47.8; la += 0.023)
		for (double lo = 5.8; lo <= 8.2; lo += 0.029)
			ajouter(la, lo);
	for (double la = 49.4; la <= 51.6; la += 0.05)
		for (double lo = 2.0; lo <= 6.5; lo += 0.07)
			ajouter(la, lo);
	for (double la = 48.3; la <= 49.9; la += 0.031)
		for (double lo = -2.0; lo <= 0.5; lo += 0.043)
			ajouter(la, lo);
	ajouter(NAN, 2.0);
	ajouter(45.0, INFINITY);
	ajouter(45.0, 2.0); /* deux fois le même point */
	ajouter(45.0, 2.0);
	references();
	/* L'essai voit bien des pays, des régions et des départements. */
	CHECK(non_nuls(0) > 100 && non_nuls(1) > 50 && non_nuls(2) > 50);
	CHECK(json_is_null(pts[npts - 4].v[0]) && json_is_null(pts[npts - 3].v[0]));

	/* 1. Premier appel puis depuis la mémoire : même résultat que l'ancienne recherche. */
	size_t bornes = 0;
	for (size_t r = 0; r < 2; r++)
		for (size_t i = 0; i < npts; i++) {
			bool ok = pareil(i);
			CHECK(ok);
			if (!ok)
				fprintf(stderr, "  point %zu (%g, %g)\n", i, pts[i].lat, pts[i].lon);
			bornes = bornes > mh_lieux_compte() ? bornes : mh_lieux_compte();
		}
	/* 2. Mémoire bornée : jamais plus de MH_LIEUX_MAX positions (essai : bornée à 50). */
	CHECK(bornes <= MH_LIEUX_MAX && bornes > 0);
	CHECK(npts > 3 * MH_LIEUX_MAX);

	/* 3. Plusieurs fils à la fois. */
	pthread_t th[4];
	for (size_t t = 0; t < 4; t++)
		CHECK(pthread_create(&th[t], nullptr, fil, (void *)(uintptr_t)(t % 2)) == 0);
	for (size_t t = 0; t < 4; t++)
		pthread_join(th[t], nullptr);

	/* 4. Fonds libérés : tout est oublié (plus de pays) ; rechargés : de nouveau les mêmes. */
	mh_carte_free();
	mh_lieux_pays(48.86, 2.35, code);
	CHECK(code[0] == 0);
	json_t *p, *g, *d;
	char rid[16];
	mh_lieux_localiser(48.8566, 2.3522, &p, &g, &d, rid);
	CHECK(json_is_null(p) && json_is_null(g) && json_is_null(d) && rid[0] == 0);
	json_decref(p), json_decref(g), json_decref(d);
	CHECK(mh_lieux_compte() == 1);
	CHECK(mh_carte_load(argv[1], err, sizeof err) == 0);
	for (size_t i = 0; i < npts; i++)
		CHECK(pareil(i));

	mh_lieux_vider();
	CHECK(mh_lieux_compte() == 0);
	CHECK(pareil(0));

	/* 5. Mémoire qui manque pendant la lecture d'un fond (allocations de jansson refusées) : rien n'est
	 * gardé, et l'appel suivant, mémoire revenue, trouve de nouveau le pays (avant : réponse vide gardée). */
	mh_lieux_vider();
	json_set_alloc_funcs(refuser, free);
	mh_lieux_localiser(48.8566, 2.3522, &p, &g, &d, rid);
	json_set_alloc_funcs(malloc, free);
	CHECK(p == nullptr && g == nullptr && d == nullptr && rid[0] == 0);
	CHECK(mh_lieux_compte() == 0);
	CHECK(pareil(0));
	CHECK(!json_is_null(pts[0].v[0]));
	mh_lieux_vider();
	mh_carte_free();
	for (size_t i = 0; i < npts; i++)
		for (int k = 0; k < 3; k++)
			json_decref(pts[i].v[k]);
	free(pts);
	printf("test_bases_lieux : %zu points, %d vérifications, %d échecs\n", npts, checks, failures);
	return failures ? 1 : 0;
}
