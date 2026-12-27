/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "versions_etiquette.h"

#include <string.h>

/* Nombre de 1 à 5 chiffres sans zéro de tête, puis avance. */
static bool nombre(const char **p, const char *fin, unsigned *v)
{
	const char *d = *p;
	*v = 0;
	while (*p < fin && **p >= '0' && **p <= '9' && *p - d < 6)
		*v = *v * 10 + (unsigned)(*(*p)++ - '0');
	return *p > d && *p - d <= 5 && (*d != '0' || *p - d == 1);
}

bool mh_vh_etiquette(const char *s, size_t n, mh_vh_rang *r)
{
	static const char RC[] = "-rc.";
	if (!s || n < 6 || n >= MH_VH_ETIQUETTE_MAX || *s != 'v')
		return false;
	const char *p = s + 1, *fin = s + n;
	mh_vh_rang x = {{0, 0, 0, 1, 0}};
	for (int k = 0; k < 3; k++) {
		if (k > 0 && (p >= fin || *p++ != '.'))
			return false;
		if (!nombre(&p, fin, &x.n[k]))
			return false;
	}
	if (p < fin) {
		if ((size_t)(fin - p) < sizeof RC || memcmp(p, RC, sizeof RC - 1) != 0)
			return false;
		p += sizeof RC - 1;
		x.n[3] = 0;
		if (!nombre(&p, fin, &x.n[4]) || x.n[4] == 0 || p != fin)
			return false;
	}
	*r = x;
	return true;
}

int mh_vh_comparer(const mh_vh_rang *a, const mh_vh_rang *b)
{
	for (int k = 0; k < 5; k++)
		if (a->n[k] != b->n[k])
			return a->n[k] < b->n[k] ? -1 : 1;
	return 0;
}

const char *mh_vh_demandee(const char *action)
{
	mh_vh_rang r;
	size_t p = sizeof MH_VH_INSTALLER - 1;
	if (!action || strncmp(action, MH_VH_INSTALLER, p) != 0 || !mh_vh_etiquette(action + p, strlen(action + p), &r))
		return nullptr;
	return action + p;
}

const char *mh_vh_installee(const char *etiquette, const char *programme)
{
	mh_vh_rang r;
	size_t p = strlen(programme);
	/* Le relevé de la machine peut dater d'avant une mise à jour : une autre version ne compte pas. */
	if (!etiquette || !mh_vh_etiquette(etiquette, strlen(etiquette), &r) || r.n[3] != 0 ||
	    strncmp(etiquette + 1, programme, p) != 0 || etiquette[1 + p] != '-')
		return programme;
	return etiquette + 1;
}
