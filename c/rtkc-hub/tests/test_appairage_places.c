/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Partage des places de l'appairage (src/appairage_places.h). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "appairage_places.h"

static int echecs;

#define VERIFIER(x)                                                   \
	do {                                                          \
		if (!(x)) {                                           \
			printf("ÉCHEC ligne %d : %s\n", __LINE__, #x); \
			echecs++;                                     \
		}                                                     \
	} while (0)

static void proches(void)
{
	static const struct {
		const char *a, *b;
		mh_proche r;
	} t[] = {
		{"192.0.2.1", "192.0.2.1", MH_PROCHE_ADRESSE},
		{"192.0.2.1", "192.0.2.254", MH_PROCHE_RESEAU},
		{"192.0.2.1", "192.0.3.1", MH_PROCHE_NON},
		{"::ffff:192.0.2.1", "192.0.2.1", MH_PROCHE_ADRESSE},
		{"2001:db8:1:2::1", "2001:db8:1:2:ffff::9", MH_PROCHE_ADRESSE},
		{"2001:db8:1:2::1", "2001:db8:1:3::1", MH_PROCHE_RESEAU},
		{"2001:db8:1:2::1", "2001:db8:2:2::1", MH_PROCHE_NON},
		{"2001:db8:1:2::1", "192.0.2.1", MH_PROCHE_NON},
		{"", "", MH_PROCHE_ADRESSE},
		{"", "192.0.2.1", MH_PROCHE_NON},
		{"inconnue", "inconnue", MH_PROCHE_ADRESSE},
		{"192.0.2.1 ", "192.0.2.1", MH_PROCHE_NON},
	};
	for (size_t i = 0; i < sizeof t / sizeof *t; i++) {
		VERIFIER(mh_adresses_proches(t[i].a, t[i].b) == t[i].r);
		VERIFIER(mh_adresses_proches(t[i].b, t[i].a) == t[i].r);
	}
}

static void compte(void)
{
	static char ip[] = "peer_ip", n[] = "count", a[] = "192.0.2.1", b[] = "192.0.2.2", d[] = "198.51.100.1", v2[] = "2", v3[] = "3",
		    v40[] = "40";
	PGresAttDesc at[2] = {{.name = ip, .format = 0, .typid = 25, .typlen = -1, .atttypmod = -1},
			      {.name = n, .format = 0, .typid = 20, .typlen = 8, .atttypmod = -1}};
	PGresult *r = PQmakeEmptyPGresult(nullptr, PGRES_TUPLES_OK);
	mh_places p = mh_places_compter(r, a);
	VERIFIER(p.tout == 0 && p.adresse == 0 && p.reseau == 0);
	VERIFIER(PQsetResultAttrs(r, 2, at));
	char *l[3][2] = {{a, v2}, {b, v3}, {d, v40}};
	for (int i = 0; i < 3; i++)
		for (int k = 0; k < 2; k++)
			VERIFIER(PQsetvalue(r, i, k, l[i][k], (int)strlen(l[i][k])));
	p = mh_places_compter(r, a);
	VERIFIER(p.tout == 45 && p.adresse == 2 && p.reseau == 5);
	p = mh_places_compter(r, "203.0.113.1");
	VERIFIER(p.tout == 45 && p.adresse == 0 && p.reseau == 0);
	PQclear(r);
}

static void places(void)
{
	VERIFIER(mh_places_reseau(100, 3) == 50 && mh_places_reseau(10, 3) == 5 && mh_places_reseau(1, 3) == 3);
	VERIFIER(mh_place_libre((mh_places){0}, 100, 3, false) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){99, 2, 49, 0}, 100, 3, false) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){3, 3, 3, 0}, 100, 3, false) == MH_PLACE_ADRESSE);
	VERIFIER(mh_place_libre((mh_places){50, 0, 50, 0}, 100, 3, false) == MH_PLACE_RESEAU);
	VERIFIER(mh_place_libre((mh_places){50, 0, 0, 0}, 100, 3, false) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){100, 0, 0, 0}, 100, 3, false) == MH_PLACE_TOUT);
	/* Station déjà reliée : dix places de plus, sans compte par adresse ni par réseau. */
	VERIFIER(mh_place_libre((mh_places){100, 3, 50, 0}, 100, 3, true) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){109, 3, 50, 0}, 100, 3, true) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){110, 0, 0, 0}, 100, 3, true) == MH_PLACE_TOUT);
	/* Autant de demandes ouvertes pour sa clé que pour une adresse ; ensuite, comptée comme une Station inconnue. */
	VERIFIER(mh_place_libre((mh_places){.tout = 2, .cle = 2}, 100, 3, true) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){.tout = 109, .adresse = 2, .reseau = 50, .cle = 2}, 100, 3, true) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){.tout = 3, .cle = 3}, 100, 3, true) == MH_PLACE_LIBRE);
	VERIFIER(mh_place_libre((mh_places){.tout = 3, .adresse = 3, .reseau = 3, .cle = 3}, 100, 3, true) == MH_PLACE_ADRESSE);
	VERIFIER(mh_place_libre((mh_places){.tout = 50, .reseau = 50, .cle = 3}, 100, 3, true) == MH_PLACE_RESEAU);
	VERIFIER(mh_place_libre((mh_places){.tout = 100, .cle = 3}, 100, 3, true) == MH_PLACE_TOUT);
	VERIFIER(mh_place_libre((mh_places){.tout = 1, .adresse = 1, .reseau = 1, .cle = 1}, 100, 1, true) == MH_PLACE_ADRESSE);
	VERIFIER(mh_place_libre((mh_places){.tout = 3, .cle = 3}, 100, 3, false) == MH_PLACE_LIBRE);
}

int main(void)
{
	proches();
	compte();
	places();
	printf("test_appairage_places : %d échec(s)\n", echecs);
	return echecs ? EXIT_FAILURE : EXIT_SUCCESS;
}
