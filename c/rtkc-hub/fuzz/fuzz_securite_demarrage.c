/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de la lecture de HUB_PUBLISHED_ADMIN (securite_demarrage.c) : octets quelconques (nuls,
 * UTF-8 invalide, crochets, adresses très longues). Propriétés : chaque clé commence par
 * « demarrage: », chaque message dit la cause et quoi faire, le compte rendu égale le nombre de
 * rappels, et pas plus d'alertes de publication que de morceaux.
 */
#include <stdlib.h>
#include <string.h>

#include "securite_demarrage.h"

#include "mh_common.h"

struct compte {
	int n;
};

static void note(void *ctx, const char *cle, const char *message)
{
	struct compte *c = ctx;
	if (strncmp(cle, "demarrage:", 10) != 0 || !strstr(message, "Cause probable") ||
	    !strstr(message, "Que faire"))
		abort();
	c->n++;
}

int LLVMFuzzerTestOneInput(const unsigned char *d, size_t n)
{
	char *s = calloc(n ? n : 1, 1);
	if (!s)
		return 0;
	if (n)
		memcpy(s, d, n);
	bool off = n > 0 && (d[0] & 1);
	struct compte c = {0};
	int r = mh_securite_verifier_demarrage(off, s, n, note, &c);
	size_t morceaux = 1;
	for (size_t i = 0; i < n; i++)
		morceaux += s[i] == ',';
	if (r >= 0 && (r != c.n || (size_t)r > morceaux + (off ? 1 : 0)))
		abort();
	free(s);
	return 0;
}
