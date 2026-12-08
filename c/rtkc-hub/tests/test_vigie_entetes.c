/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * En-têtes de cache et de compression des fichiers Vigie (src/vigie_entetes.c) : Accept-Encoding
 * (gzip accepté ou non, poids, « * », casse, blancs) et If-None-Match (étiquette exacte, liste,
 * W/, « * », listes mal formées). De bout en bout (304, gzip, Vary) : tools/essai_vigie_cache.py.
 */
#include <stdio.h>
#include <string.h>

#include "vigie_entetes.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool gz(const char *s)
{
	return mh_accepte_gzip(s, s ? strlen(s) : 0);
}

static bool inm(const char *s, const char *etag)
{
	return mh_etag_correspond(s, strlen(s), etag);
}

int main(void)
{
	/* Accept-Encoding */
	CHECK(!gz(nullptr));
	CHECK(!gz(""));
	CHECK(gz("gzip"));
	CHECK(gz("GZip"));
	CHECK(gz("x-gzip"));
	CHECK(gz("gzip, deflate, br, zstd"));        /* Chromium */
	CHECK(gz("deflate,gzip"));
	CHECK(gz("  br ,  gzip  "));
	CHECK(gz("gzip;q=1.0"));
	CHECK(gz("gzip; q=0.5"));
	CHECK(gz("gzip;q=0.001"));
	CHECK(gz("gzip;Q=1"));
	CHECK(!gz("gzip;q=0"));
	CHECK(!gz("gzip;q=0.0"));
	CHECK(!gz("gzip;q=0.000"));
	CHECK(!gz("gzip;q=2"));      /* illisible : refusé */
	CHECK(!gz("gzip;q=0.0001")); /* plus de trois décimales */
	CHECK(!gz("gzip;q="));
	CHECK(!gz("gzip;q=abc"));
	CHECK(!gz("gzip;q=1.5"));
	CHECK(gz("gzip;level=9"));   /* autre paramètre ignoré */
	CHECK(gz("*"));
	CHECK(gz("br, *;q=0.1"));
	CHECK(!gz("*;q=0"));
	CHECK(!gz("gzip;q=0, *"));   /* gzip nommé : son poids décide */
	CHECK(gz("*;q=0, gzip"));
	CHECK(!gz("identity"));
	CHECK(!gz("deflate, br"));
	CHECK(!gz("gzipx"));
	CHECK(!gz("xgzip"));
	CHECK(!gz("gzi"));
	CHECK(!gz(",,,"));
	CHECK(!gz(";q=1"));
	CHECK(gz(",gzip,"));
	CHECK(mh_accepte_gzip("gzip, br", 4));       /* longueur respectée */
	CHECK(!mh_accepte_gzip("br, gzip", 3));

	/* If-None-Match */
	const char *e = "\"0123456789abcdef01234567\"";
	CHECK(inm("\"0123456789abcdef01234567\"", e));
	CHECK(inm("W/\"0123456789abcdef01234567\"", e));
	CHECK(inm(" \"x\", \"0123456789abcdef01234567\" ", e));
	CHECK(inm("\"x\",W/\"0123456789abcdef01234567\",\"y\"", e));
	CHECK(inm("*", e));
	CHECK(inm("  * ", e));
	CHECK(!inm("", e));
	CHECK(!inm("\"0123456789abcdef0123456\"", e));
	CHECK(!inm("\"0123456789abcdef01234567-gz\"", e));
	CHECK(inm("\"0123456789abcdef01234567-gz\"", "\"0123456789abcdef01234567-gz\""));
	CHECK(!inm("0123456789abcdef01234567", e)); /* sans guillemets */
	CHECK(!inm("\"0123456789abcdef01234567", e)); /* non fermée */
	CHECK(!inm("\"0123456789abcdef01234567\" x", e)); /* mal formée : réponse complète */
	CHECK(!inm("\"a b\", \"0123456789abcdef01234567\"", e)); /* espace interdite dans une étiquette */
	CHECK(!inm("*, \"0123456789abcdef01234567\"", e));
	CHECK(!inm("w/\"0123456789abcdef01234567\"", e));
	CHECK(!mh_etag_correspond(nullptr, 0, e));
	CHECK(!mh_etag_correspond("*", 1, nullptr));
	CHECK(!mh_etag_correspond(e, strlen(e) - 1, e)); /* longueur respectée */

	printf("test_vigie_entetes : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
