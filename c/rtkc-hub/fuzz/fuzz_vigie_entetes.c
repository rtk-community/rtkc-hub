/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : en-têtes Accept-Encoding et If-None-Match venus du client
 * (src/vigie_entetes.c, GET /vigie/{*name}). Entrée : 1 octet de partage, puis le texte (sans zéro
 * final). Propriétés : jamais de plantage, de lecture hors de l'entrée, de comportement indéfini
 * ni de fuite ; résultat déterministe ; une liste qui désigne l'étiquette la désigne encore
 * précédée d'une autre étiquette ; « gzip;q=0 » en tête refuse toujours gzip si gzip n'est pas
 * nommé ailleurs dans l'entrée.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "vigie_entetes.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	size_t n = size - 1;
	char *s = malloc(n ? n : 1); /* copie exacte : l'assainisseur voit toute lecture au-delà */
	if (!s)
		return 0;
	memcpy(s, data + 1, n);
	const char *etag = (data[0] & 1) ? "\"0123456789abcdef01234567\"" : "\"0123456789abcdef01234567-gz\"";
	bool a = mh_accepte_gzip(s, n), b = mh_accepte_gzip(s, n);
	bool c = mh_etag_correspond(s, n, etag), d = mh_etag_correspond(s, n, etag);
	if (a != b || c != d)
		abort();
	if (c && n > 0 && n < 4000 && s[0] != '*' && s[0] != ' ' && s[0] != '\t' && s[0] != ',') {
		char *t = malloc(n + 8);
		if (t) {
			memcpy(t, "\"zz\", ", 6);
			memcpy(t + 6, s, n);
			if (!mh_etag_correspond(t, n + 6, etag))
				abort();
			free(t);
		}
	}
	if (n < 4000 && !memchr(s, 'g', n) && !memchr(s, 'G', n)) {
		char *t = malloc(n + 16);
		if (t) {
			memcpy(t, "gzip;q=0,", 9);
			memcpy(t + 9, s, n);
			if (mh_accepte_gzip(t, n + 9))
				abort();
			free(t);
		}
	}
	free(s);
	return 0;
}
