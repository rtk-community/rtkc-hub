/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Pays, région et département d'une base (src/bases_region.c, propre au hub C) : polygones
 * d'essai (trou, multipolygone, géométries illisibles), puis les fonds de carte livrés avec le hub
 * (dossier geo passé en second argument) sur des lieux connus.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bases_region.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static json_t *lire_txt(const char *s)
{
	return mh_geo_lire(s, strlen(s));
}

static json_t *lire_fichier(const char *dir, const char *nom)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	FILE *f = fopen(p, "rb");
	if (!f)
		return nullptr;
	char *buf = malloc(MH_REGION_GEO_MAX);
	size_t n = buf ? fread(buf, 1, MH_REGION_GEO_MAX, f) : 0;
	fclose(f);
	json_t *v = buf ? mh_geo_lire(buf, n) : nullptr;
	free(buf);
	return v;
}

static const char *id(const json_t *fc, double lat, double lon)
{
	const json_t *p = mh_geo_trouver(fc, lon, lat);
	return p ? json_string_value(json_object_get(p, "id")) : nullptr;
}

static bool eq(const char *a, const char *b)
{
	return a && b && !strcmp(a, b);
}

int main(int argc, char **argv)
{
	/* Carré de 10° avec un trou de 2°, et une île à part (multipolygone). */
	json_t *fc = lire_txt(
	    "{\"type\":\"FeatureCollection\",\"features\":["
	    "{\"type\":\"Feature\",\"properties\":{\"id\":\"A\"},\"geometry\":{\"type\":\"Polygon\",\"coordinates\":"
	    "[[[0,0],[10,0],[10,10],[0,10],[0,0]],[[4,4],[6,4],[6,6],[4,6],[4,4]]]}},"
	    "{\"type\":\"Feature\",\"properties\":{\"id\":\"B\"},\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":"
	    "[[[[20,20],[21,20],[21,21],[20,21]]],[[[30,30],[31,30],[31,31],[30,31]]]]}},"
	    "{\"type\":\"Feature\",\"properties\":{\"id\":\"C\"},\"geometry\":null},"
	    "{\"type\":\"Feature\",\"properties\":{\"id\":\"D\"},\"geometry\":{\"type\":\"Polygon\",\"coordinates\":"
	    "[[[50,50],[\"x\",50],[51,51]]]}}]}");
	CHECK(fc != nullptr);
	CHECK(eq(id(fc, 1, 1), "A"));
	CHECK(id(fc, 5, 5) == nullptr); /* dans le trou */
	CHECK(eq(id(fc, 3.9, 5), "A"));
	CHECK(eq(id(fc, 30.5, 30.5), "B") && eq(id(fc, 20.5, 20.5), "B"));
	CHECK(id(fc, 25, 25) == nullptr);
	CHECK(id(fc, 50.5, 50.2) == nullptr); /* coordonnée illisible : rien */
	CHECK(id(fc, -1, 5) == nullptr && id(fc, 11, 5) == nullptr);
	CHECK(id(fc, NAN, 5) == nullptr);
	json_decref(fc);
	CHECK(lire_txt("[]") == nullptr);
	CHECK(lire_txt("{\"features\":{}}") == nullptr);
	CHECK(lire_txt("{\"features\":[],\"features\":[]}") == nullptr);
	CHECK(mh_geo_lire(nullptr, 0) == nullptr);

	if (argc > 2) {
		json_t *monde = lire_fichier(argv[2], "monde.json"), *fra = lire_fichier(argv[2], "pays/FRA.json"),
		       *pdl = lire_fichier(argv[2], "fr/52.json"), *idf = lire_fichier(argv[2], "fr/11.json"),
		       *bel = lire_fichier(argv[2], "pays/BEL.json");
		CHECK(monde && fra && pdl && idf && bel);
		CHECK(eq(id(monde, 47.218, -1.554), "FRA")); /* Nantes */
		CHECK(eq(id(fra, 47.218, -1.554), "52"));    /* Pays de la Loire */
		CHECK(eq(id(pdl, 47.218, -1.554), "44"));    /* Loire-Atlantique */
		CHECK(eq(id(fra, 48.857, 2.352), "11") && eq(id(idf, 48.857, 2.352), "75")); /* Paris */
		CHECK(eq(id(fra, 45.764, 4.836), "84"));     /* Lyon : Auvergne-Rhône-Alpes */
		CHECK(eq(id(monde, 50.85, 4.35), "BEL"));     /* Bruxelles */
		CHECK(id(bel, 50.85, 4.35) != nullptr);
		CHECK(id(monde, 46.0, -20.0) == nullptr);      /* en plein Atlantique */
		json_decref(monde);
		json_decref(fra);
		json_decref(pdl);
		json_decref(idf);
		json_decref(bel);
	}
	printf("bases_region : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
