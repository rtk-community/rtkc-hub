/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Zones de vbsd (src/vbs_zones.c, propre au hub C) : chaque règle du fichier de la fiche
 * d'interface (§ 3 bis, « Le fichier »), acceptée à sa borne et refusée juste au-delà ; écriture
 * puis relecture à l'identique ; zones du corps JSON (clés, types) ; noms des tuiles de zone et
 * suffixe « zone … km2 » de « vbsd --decide ». Le côté routes (droits, fichier écrit, journal,
 * --zones passé à --decide) est essayé de bout en bout par tools/essai_vbs_zones.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_zones.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static char err[512];

static int lit(const char *s, mh_vbsz_zones *z)
{
	return mh_vbsz_lire(s, strlen(s), z, err, sizeof err);
}

static bool ok(const char *s)
{
	mh_vbsz_zones z;
	int r = lit(s, &z);
	if (r)
		fprintf(stderr, "refusé à tort : « %s » : %s\n", s, err);
	mh_vbsz_free(&z);
	return r == 0;
}

static bool non(const char *s)
{
	mh_vbsz_zones z;
	int r = lit(s, &z);
	if (!r)
		fprintf(stderr, "accepté à tort : « %s »\n", s);
	bool vide = z.n == 0 && z.v == nullptr;
	mh_vbsz_free(&z);
	return r == -1 && vide;
}

static void fichier(void)
{
	mh_vbsz_zones z;
	CHECK(lit("# zones d'essai\n\nzone alpes hex 100 polygon 44.0 5.5 46.5 5.5 46.5 8.0 44.0 8.0 44.0 5.5\r\n"
		  "zone ouest square 625 box 46.0 -5.0 49.0 -1.0 # commentaire\n\tzone centre hexagon 1000 box 45 1 47 4",
		  &z) == 0);
	CHECK(z.n == 3);
	if (z.n == 3) {
		CHECK(!strcmp(z.v[0].nom, "alpes") && !z.v[0].carre && z.v[0].surface == 100 && z.v[0].polygone &&
		      z.v[0].n == 4); /* sommet répété à la fin ignoré */
		CHECK(!strcmp(z.v[1].nom, "ouest") && z.v[1].carre && z.v[1].surface == 625 && !z.v[1].polygone &&
		      z.v[1].lat[0] == 46.0 && z.v[1].lon[1] == -1.0);
		CHECK(!z.v[2].carre && z.v[2].surface == 1000);
		char *t = mh_vbsz_texte(&z);
		CHECK(t && !strncmp(t, "zone alpes hex 100 polygon 44.0000000 5.5000000 ", 48));
		mh_vbsz_zones z2;
		CHECK(t && mh_vbsz_lire(t, strlen(t), &z2, err, sizeof err) == 0 && z2.n == 3);
		char *t2 = z2.n ? mh_vbsz_texte(&z2) : nullptr;
		CHECK(t && t2 && !strcmp(t, t2)); /* relu à l'identique */
		free(t2);
		mh_vbsz_free(&z2);
		free(t);
	}
	mh_vbsz_free(&z);

	/* surface : 25 à 2500, chiffres seulement */
	CHECK(ok("zone a hex 25 box 1 1 2 2"));
	CHECK(ok("zone a square 2500 box 1 1 2 2"));
	CHECK(ok("zone a hex 0100 box 1 1 2 2"));
	CHECK(non("zone a hex 24 box 1 1 2 2"));
	CHECK(non("zone a hex 2501 box 1 1 2 2"));
	CHECK(non("zone a hex +100 box 1 1 2 2"));
	CHECK(non("zone a hex 100.0 box 1 1 2 2"));
	CHECK(non("zone a hex 1,5 box 1 1 2 2"));
	/* forme, mot-clé, nom */
	CHECK(non("zone a triangle 100 box 1 1 2 2"));
	CHECK(non("zone a HEX 100 box 1 1 2 2"));
	CHECK(non("Zone a hex 100 box 1 1 2 2"));
	CHECK(non("zones a hex 100 box 1 1 2 2"));
	CHECK(ok("zone Az_09_abcdefghij hex 100 box 1 1 2 2"));  /* 16 caractères */
	CHECK(non("zone Az_09_abcdefghijk hex 100 box 1 1 2 2")); /* 17 */
	CHECK(non("zone a-b hex 100 box 1 1 2 2"));
	CHECK(non("zone é hex 100 box 1 1 2 2"));
	CHECK(non("zone a hex 100 box 1 1 2 2\nzone A square 100 box 3 3 4 4")); /* nom sans majuscules */
	CHECK(ok("zone a hex 100 box 1 1 2 2\nzone b square 100 box 3 3 4 4"));
	/* box */
	CHECK(non("zone a hex 100 box 2 1 1 2"));
	CHECK(non("zone a hex 100 box 1 2 2 1"));
	CHECK(non("zone a hex 100 box 1 1 1 2"));
	CHECK(non("zone a hex 100 box 1 1 2"));
	CHECK(non("zone a hex 100 box 1 1 2 2 3"));
	CHECK(non("zone a hex 100 rect 1 1 2 2"));
	/* nombres */
	CHECK(ok("zone a hex 100 box 4.5e1 1 4.6E+1 2"));
	CHECK(ok("zone a hex 100 box -1.5 -2. .5 +2"));
	CHECK(non("zone a hex 100 box nan 1 2 2"));
	CHECK(non("zone a hex 100 box 1 1 inf 2"));
	CHECK(non("zone a hex 100 box 0x1 1 2 2"));
	CHECK(non("zone a hex 100 box 1,5 1 2 2"));
	CHECK(non("zone a hex 100 box 1e 1 2 2"));
	CHECK(non("zone a hex 100 box . 1 2 2"));
	/* bornes */
	CHECK(ok("zone a hex 100 box -80 -180 80 -0.5"));
	CHECK(non("zone a hex 100 box -80.0001 1 2 2"));
	CHECK(non("zone a hex 100 box 1 1 80.5 2"));
	CHECK(non("zone a hex 100 box 1 -180.1 2 2"));
	CHECK(ok("zone a hex 100 box 1 -90 2 89.9"));
	CHECK(non("zone a hex 100 box 1 -90 2 90")); /* 180° de longitude */
	/* polygones */
	CHECK(ok("zone p hex 100 polygon 0 0 0 1 1 1"));
	CHECK(ok("zone p hex 100 polygon 0 0 1 1 0 1")); /* autre sens */
	CHECK(non("zone p hex 100 polygon 0 0 0 1"));
	CHECK(non("zone p hex 100 polygon 0 0 0 1 0 0")); /* répété : 2 sommets */
	CHECK(non("zone p hex 100 polygon 0 0 0 1 0 1 1 1")); /* consécutifs égaux */
	CHECK(non("zone p hex 100 polygon 0 0 0 1 0 2")); /* sans surface */
	/* seuil de surface de vbsd (|2A| >= 1e-10 degré²), à la limite : 2A = 0,0001 × 0,000001, qui
	 * vaut en double exactement 1e-10 */
	CHECK(0.0001 * 0.000001 == 1e-10);
	CHECK(ok("zone p hex 100 polygon 0 0 0 0.0001 0.000001 0"));  /* 2A = 1e-10 : accepté */
	CHECK(ok("zone p hex 100 polygon 0 0 0 1e-4 1e-6 0"));        /* même chose */
	CHECK(non("zone p hex 100 polygon 0 0 0 0.0001 0.0000009 0")); /* juste en dessous : refusé */
	CHECK(ok("zone p hex 100 polygon 0 0 0 0.0001 0.0000011 0"));  /* juste au-dessus */
	/* coordonnées arrondies à 7 décimales (celles du fichier écrit) avant les règles : deux sommets
	 * à moins de 5e-8 l'un de l'autre sont le même point, comme pour vbsd qui lit le fichier */
	CHECK(non("zone p hex 100 polygon 0 0 0 1 0.00000001 1 1 1"));
	CHECK(non("zone p hex 100 polygon 0 0 0 1e-10 1 0")); /* 1e-10 devient 0 : sommets confondus */
	{
		/* cas du fuzz : le dernier sommet devient le premier une fois arrondi, il est ignoré dès la
		 * lecture ; le texte écrit puis relu redonne le même texte */
		static const char S[] = "zone alps hex 101 polygon 44.0 5.5 46.5 5.5 46.5 8.0 44.0 8.0 44.0 5.500000049";
		mh_vbsz_zones a, b = {};
		CHECK(lit(S, &a) == 0 && a.n == 1 && a.v[0].n == 4);
		char *t = mh_vbsz_texte(&a), *t2 = nullptr;
		CHECK(t && mh_vbsz_lire(t, strlen(t), &b, err, sizeof err) == 0 && (t2 = mh_vbsz_texte(&b)) && !strcmp(t, t2));
		free(t);
		free(t2);
		mh_vbsz_free(&a);
		mh_vbsz_free(&b);
	}
	/* cas de la relecture : 2A = 5e-11, refusé par vbsd (« no area »), naguère accepté ici */
	CHECK(non("zone tiny hex 100 polygon 45 5 45 5.00001 45.000005 5"));
	CHECK(non("zone p hex 100 polygon 0 0 1 1 1 0 0 1")); /* nœud papillon */
	CHECK(non("zone p hex 100 polygon 0 0 0 2 0 1 1 1")); /* demi-tour */
	CHECK(non("zone p hex 100 polygon 0 0 0 1 1 1 1"));   /* nombre impair */
	CHECK(non("zone p hex 100 polygon 0 0 0 2 1 2 0.5 1 0 1 1 0")); /* se touche */
	/* fichier entier */
	CHECK(non(""));
	CHECK(non("# rien\n\n"));
	CHECK(non("zone a hex 100 box 1 1 2 2\nautre"));
	{
		char b[64] = "zone a hex 100 box 1 1 2 2\n";
		b[5] = '\0';
		CHECK(mh_vbsz_lire(b, 27, &z, err, sizeof err) == -1 && strstr(err, "NUL"));
		mh_vbsz_free(&z);
	}
	/* 64 zones, pas 65 ; 4096 sommets en tout */
	{
		size_t cap = 200000;
		char *b = malloc(cap);
		size_t k = 0;
		for (int i = 0; i < 65; i++)
			k += (size_t)snprintf(b + k, cap - k, "zone z%d hex 100 box %d 1 %.1f 2\n", i, i - 40, i - 39.5);
		CHECK(mh_vbsz_lire(b, k, &z, err, sizeof err) == -1 && strstr(err, "64 zones"));
		mh_vbsz_free(&z);
		size_t k64 = (size_t)(strstr(b, "zone z64") - b);
		CHECK(mh_vbsz_lire(b, k64, &z, err, sizeof err) == 0 && z.n == 64);
		mh_vbsz_free(&z);
		/* 17 polygones de 241 sommets = 4097 */
		k = 0;
		for (int p = 0; p < 17; p++) {
			k += (size_t)snprintf(b + k, cap - k, "zone q%d hex 100 polygon", p);
			for (int i = 0; i < 241; i++) {
				double a = 6.283185307179586 * i / 241;
				k += (size_t)snprintf(b + k, cap - k, " %.6f %.6f", p * 3 - 40 + sin(a),
						      cos(a));
			}
			k += (size_t)snprintf(b + k, cap - k, "\n");
		}
		CHECK(mh_vbsz_lire(b, k, &z, err, sizeof err) == -1 && strstr(err, "4096"));
		mh_vbsz_free(&z);
		/* 257 sommets : refusé ; 256 accepté */
		for (int nv = 256; nv <= 257; nv++) {
			k = (size_t)snprintf(b, cap, "zone r hex 100 polygon");
			for (int i = 0; i < nv; i++) {
				double a = 6.283185307179586 * i / nv;
				k += (size_t)snprintf(b + k, cap - k, " %.6f %.6f", sin(a), cos(a));
			}
			int r = mh_vbsz_lire(b, k, &z, err, sizeof err);
			CHECK(nv == 256 ? r == 0 : r == -1);
			mh_vbsz_free(&z);
		}
		/* ligne de 8192 octets */
		memset(b, ' ', 8200);
		memcpy(b, "zone a hex 100 box 1 1 2 2", 26);
		CHECK(mh_vbsz_lire(b, 8191, &z, err, sizeof err) == 0);
		mh_vbsz_free(&z);
		CHECK(mh_vbsz_lire(b, 8192, &z, err, sizeof err) == -1 && strstr(err, "8191"));
		mh_vbsz_free(&z);
		free(b);
	}
	CHECK(mh_vbsz_lire("zone a hex 100 box 1 1 2 2", MH_VBSZ_FICHIER_MAX + 1, &z, err, sizeof err) == -1);
	CHECK(non("zone a hex 100 box 1 1 2 2\nzone b hex 30 box 1 1 2 2 x") && strstr(err, "ligne 2"));
}

static int dj(const char *js, mh_vbsz_zones *z)
{
	json_error_t e;
	json_t *a = json_loads(js, 0, &e);
	int r = mh_vbsz_depuis_json(a, z, err, sizeof err);
	json_decref(a);
	return r;
}

static void depuis_json(void)
{
	mh_vbsz_zones z;
	CHECK(dj("[{\"name\":\"alpes\",\"shape\":\"hex\",\"area_km2\":100,\"polygon\":[[44,5.5],[46.5,5.5],[46.5,8],[44,8]]},"
		 "{\"name\":\"ouest\",\"shape\":\"square\",\"area_km2\":625,\"box\":[46,-5,49,-1]}]",
		 &z) == 0 &&
	      z.n == 2);
	json_t *j = mh_vbsz_json(&z);
	char *s = j ? json_dumps(j, JSON_COMPACT) : nullptr;
	CHECK(s && strstr(s, "\"box\":[46.0,-5.0,49.0,-1.0]") && strstr(s, "\"polygon\":[[44.0,5.5],"));
	mh_vbsz_zones z2;
	CHECK(j && mh_vbsz_depuis_json(j, &z2, err, sizeof err) == 0 && z2.n == 2);
	char *t1 = mh_vbsz_texte(&z), *t2 = mh_vbsz_texte(&z2);
	CHECK(t1 && t2 && !strcmp(t1, t2));
	free(t1);
	free(t2);
	mh_vbsz_free(&z2);
	free(s);
	json_decref(j);
	mh_vbsz_free(&z);
	const char *mauvais[] = {
		"{}", "[]", "[1]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,2],\"polygon\":[[0,0],[0,1],[1,1]]}]",
		"[{\"name\":\"a\",\"shape\":\"hexagon\",\"area_km2\":100,\"box\":[1,1,2,2]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100.0,\"box\":[1,1,2,2]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":24,\"box\":[1,1,2,2]}]",
		"[{\"name\":\"a b\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,2]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,\"2\"]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,2],\"autre\":1}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[2,1,1,2]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"polygon\":[[0,0],[1,1],[1,0],[0,1]]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,2]},{\"name\":\"A\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[3,3,4,4]}]",
		"[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,1e300]}]",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		int r = dj(mauvais[i], &z);
		if (r == 0)
			fprintf(stderr, "accepté à tort : %s\n", mauvais[i]);
		CHECK(r == -1 && z.n == 0);
		mh_vbsz_free(&z);
	}
	CHECK(dj("[{\"name\":\"a\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[1,1,2,2]},{\"name\":\"b\",\"shape\":\"hex\",\"area_km2\":100,\"box\":[2,1,1,2]}]",
		 &z) == -1 &&
	      !strncmp(err, "zone 2 : ", 9));
	mh_vbsz_free(&z);
}

static void tuiles(void)
{
	mh_vbsz_tuile t;
	CHECK(mh_vbsz_tuile_lire("alpes-H100-1615C1364", &t) && !strcmp(t.nom, "alpes") && !t.carre && t.surface == 100);
	CHECK(mh_vbsz_tuile_lire("ouest-T625-0610C0536", &t) && !strcmp(t.nom, "ouest") && t.carre && t.surface == 625);
	/* NOM de 16 caractères, surface à 4 chiffres, ligne et colonne à 4 chiffres : 32 caractères (la
	 * fiche annonce 31 au plus ; le hub n'en fait pas une règle et accepte jusqu'à 64) */
	CHECK(mh_vbsz_tuile_lire("Az_09_abcdefghij-H2500-1234C0001", &t) && t.surface == 2500);
	CHECK(mh_vbsz_tuile_lire("Az_09_abcdefghij-H2500-12345C00001", &t));
	const char *mauvais[] = {"H0100C0200", "T0001C0002", "alpes-H0100-1615C1364", "alpes-X100-1615C1364",
				 "alpes-H24-1615C1364", "alpes-H100-161C1364", "alpes-H100-1615C136", "alpes-H100-1615-1364",
				 "-H100-1615C1364", "al pes-H100-1615C1364", "Az_09_abcdefghijk-H2500-1234C0001", ""};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!mh_vbsz_tuile_lire(mauvais[i], &t));
	CHECK(!mh_vbsz_tuile_lire(nullptr, &t));
	const char *d = "tile alpes-H100-1615C1364 staid 12 centre 45.10000 6.20000 h 812.0 m zone alpes hex 100 km2\n"
			"R2 SERVE: x\n";
	CHECK(mh_vbsz_decide_zone(d, strlen(d), &t) && !strcmp(t.nom, "alpes") && !t.carre && t.surface == 100);
	const char *d2 = "tile ouest-T625-0610C0536 staid 7 centre 47 -3 h 10 m zone ouest square 625 km2\r\n";
	CHECK(mh_vbsz_decide_zone(d2, strlen(d2), &t) && t.carre && t.surface == 625);
	const char *d3 = "tile H0100C0200 staid 1234 centre 47.10000 -1.50000 h 52.3 m\n";
	CHECK(!mh_vbsz_decide_zone(d3, strlen(d3), &t));
	const char *d4 = "tile a-H100-0001C0001 staid 1 centre 1 1 h 1 m zone a triangle 100 km2\n";
	CHECK(!mh_vbsz_decide_zone(d4, strlen(d4), &t));
	CHECK(!mh_vbsz_decide_zone(nullptr, 0, &t));
}

int main(void)
{
	fichier();
	depuis_json();
	tuiles();
	printf("test_vbs_zones : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
