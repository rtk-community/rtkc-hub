/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "appairage_places.h"

#include <stdlib.h>
#include <string.h>

#include "garde.h"

#include "mh_common.h"

mh_proche mh_adresses_proches(const char *a, const char *b)
{
	unsigned char x[16], y[16];
	size_t lx = 0, ly = 0;
	if (!mh_ip_parse(a, strlen(a), x, &lx) || !mh_ip_parse(b, strlen(b), y, &ly))
		return strcmp(a, b) == 0 ? MH_PROCHE_ADRESSE : MH_PROCHE_NON;
	mh_ip_canonical(x, &lx);
	mh_ip_canonical(y, &ly);
	if (lx != ly)
		return MH_PROCHE_NON;
	size_t adresse = lx == 4 ? 4 : 8, reseau = lx == 4 ? 3 : 6;
	return memcmp(x, y, adresse) == 0 ? MH_PROCHE_ADRESSE : memcmp(x, y, reseau) == 0 ? MH_PROCHE_RESEAU : MH_PROCHE_NON;
}

mh_places mh_places_compter(const PGresult *r, const char *ip)
{
	mh_places p = {0};
	for (int i = 0; i < PQntuples(r); i++) {
		int64_t n = strtoll(PQgetvalue(r, i, 1), nullptr, 10);
		mh_proche q = mh_adresses_proches(PQgetvalue(r, i, 0), ip);
		p.tout += n;
		if (q == MH_PROCHE_ADRESSE)
			p.adresse += n;
		if (q != MH_PROCHE_NON)
			p.reseau += n;
	}
	return p;
}

int64_t mh_places_reseau(int64_t tout, int64_t par_adresse)
{
	int64_t moitie = tout / 2;
	return moitie > par_adresse ? moitie : par_adresse;
}

mh_place_refus mh_place_libre(mh_places p, int64_t tout, int64_t par_adresse, bool connue)
{
	if (connue && p.cle >= par_adresse)
		return MH_PLACE_CLE;
	if (connue)
		return p.tout < tout + (tout + 9) / 10 ? MH_PLACE_LIBRE : MH_PLACE_TOUT;
	if (p.adresse >= par_adresse)
		return MH_PLACE_ADRESSE;
	if (p.reseau >= mh_places_reseau(tout, par_adresse))
		return MH_PLACE_RESEAU;
	return p.tout < tout ? MH_PLACE_LIBRE : MH_PLACE_TOUT;
}
