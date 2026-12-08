/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Pays, région et département d'une position, gardés en mémoire (bases_lieux.h). */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_lieux.h"
#include "bases_region.h"
#include "statics_carte.h"

/* {id, name} d'un niveau : absent (null JSON), ou id et nom (nom nul : null JSON). */
typedef struct {
	char *id;
	char *nom; /* texte du nom (n octets, zéros compris) */
	size_t n;
} niveau;

typedef struct entree {
	struct entree *suiv;
	uint64_t la, lo; /* bits des deux doubles */
	niveau n[3];     /* pays, région, département */
	char rid[16];
} entree;

typedef struct {
	char *nom;
	json_t *fc; /* nul : fond absent ou illisible */
} fond_lu;

enum { SEAUX = 4096 };

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static entree *seaux[SEAUX];
static size_t compte;
static fond_lu *fonds;
static size_t nfonds;
static unsigned long gen_vue;
static bool gen_connue;

static void oublier_positions(void)
{
	for (size_t i = 0; i < SEAUX; i++) {
		for (entree *e = seaux[i], *s; e; e = s) {
			s = e->suiv;
			for (int k = 0; k < 3; k++) {
				free(e->n[k].id);
				free(e->n[k].nom);
			}
			free(e);
		}
		seaux[i] = nullptr;
	}
	compte = 0;
}

static void oublier_tout(void)
{
	oublier_positions();
	for (size_t i = 0; i < nfonds; i++) {
		free(fonds[i].nom);
		json_decref(fonds[i].fc);
	}
	free(fonds);
	fonds = nullptr;
	nfonds = 0;
}

/* Fond `nom` analysé (lu une fois), ou nul. Sous le verrou. */
static const json_t *fond(const char *nom)
{
	for (size_t i = 0; i < nfonds; i++)
		if (!strcmp(fonds[i].nom, nom))
			return fonds[i].fc;
	fond_lu *t = realloc(fonds, (nfonds + 1) * sizeof *t);
	if (!t)
		return nullptr;
	fonds = t;
	char *n = strdup(nom);
	if (!n)
		return nullptr;
	const mh_carte_file *cf = mh_carte_find(MH_CARTE_GEO, nom, strlen(nom));
	fonds[nfonds++] = (fond_lu){.nom = n, .fc = cf ? mh_geo_lire(cf->data, cf->len) : nullptr};
	return fonds[nfonds - 1].fc;
}

/* Niveau du fond `nom` qui contient le point ; id[16] comme avant (vide si rien ou trop long).
 * Faux si la mémoire manque. */
static bool lieu(const char *nom, double lon, double lat, niveau *v, char id[16])
{
	id[0] = 0;
	*v = (niveau){0};
	const json_t *fc = fond(nom);
	const json_t *p = fc ? mh_geo_trouver(fc, lon, lat) : nullptr;
	const char *i = p ? json_string_value(json_object_get(p, "id")) : nullptr;
	if (!i)
		return true;
	if (strlen(i) < 16)
		memcpy(id, i, strlen(i) + 1);
	const json_t *n = json_object_get(p, "nom");
	v->id = strdup(i);
	if (json_is_string(n)) {
		v->n = json_string_length(n);
		v->nom = malloc(v->n + 1);
		if (v->nom)
			memcpy(v->nom, json_string_value(n), v->n + 1);
	}
	return v->id && (!json_is_string(n) || v->nom);
}

/* Même suite qu'avant : pays (monde.json), région (pays/<id>.json), département en France
 * (fr/<région>.json). */
static bool calculer(entree *e, double lat, double lon)
{
	char pid[16], did[16], nom[64];
	if (!lieu("monde.json", lon, lat, &e->n[0], pid))
		return false;
	e->rid[0] = 0;
	snprintf(nom, sizeof nom, "pays/%s.json", pid);
	if (pid[0] && mh_carte_geo_name_ok(nom) && !lieu(nom, lon, lat, &e->n[1], e->rid))
		return false;
	snprintf(nom, sizeof nom, "fr/%s.json", e->rid);
	if (!strcmp(pid, "FRA") && e->rid[0] && mh_carte_geo_name_ok(nom) && !lieu(nom, lon, lat, &e->n[2], did))
		return false;
	return true;
}

static json_t *objet(const niveau *v)
{
	if (!v->id)
		return json_null();
	return json_pack("{s:s, s:o}", "id", v->id, "name", v->nom ? json_stringn(v->nom, v->n) : json_null());
}

static size_t seau(uint64_t la, uint64_t lo)
{
	uint64_t h = la * 0x9E3779B97F4A7C15u ^ (lo + 0x632BE59BD9B4E019u + (la << 6) + (la >> 2));
	h ^= h >> 29;
	return (size_t)(h % SEAUX);
}

void mh_lieux_localiser(double lat, double lon, json_t **pays, json_t **reg, json_t **dep, char rid[16])
{
	uint64_t la, lo;
	memcpy(&la, &lat, sizeof la);
	memcpy(&lo, &lon, sizeof lo);
	*pays = *reg = *dep = nullptr;
	rid[0] = 0;
	pthread_mutex_lock(&mu);
	unsigned long g = mh_carte_generation();
	if (!gen_connue || g != gen_vue) {
		oublier_tout();
		gen_vue = g, gen_connue = true;
	}
	size_t k = seau(la, lo);
	entree *e = seaux[k];
	while (e && (e->la != la || e->lo != lo))
		e = e->suiv;
	if (!e) {
		if (compte >= MH_LIEUX_MAX) {
			oublier_positions();
			k = seau(la, lo);
		}
		e = calloc(1, sizeof *e);
		if (e) {
			e->la = la, e->lo = lo;
			if (calculer(e, lat, lon)) {
				e->suiv = seaux[k];
				seaux[k] = e;
				compte++;
			} else {
				for (int i = 0; i < 3; i++) {
					free(e->n[i].id);
					free(e->n[i].nom);
				}
				free(e);
				e = nullptr;
			}
		}
	}
	if (e) {
		*pays = objet(&e->n[0]);
		*reg = objet(&e->n[1]);
		*dep = objet(&e->n[2]);
		memcpy(rid, e->rid, sizeof e->rid);
	}
	pthread_mutex_unlock(&mu);
}

void mh_lieux_vider(void)
{
	pthread_mutex_lock(&mu);
	oublier_tout();
	gen_connue = false;
	pthread_mutex_unlock(&mu);
}

size_t mh_lieux_compte(void)
{
	pthread_mutex_lock(&mu);
	size_t n = compte;
	pthread_mutex_unlock(&mu);
	return n;
}
