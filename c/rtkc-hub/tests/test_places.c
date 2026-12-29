/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Places de connexion par adresse et délai d'un transfert (src/places.c). */
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

#include "places.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

static size_t ip(const char *txt, unsigned char out[16])
{
	return inet_pton(AF_INET, txt, out) == 1 ? 4 : inet_pton(AF_INET6, txt, out) == 1 ? 16 : 0;
}

static mh_place *prendre(mh_places *t, const char *txt)
{
	unsigned char a[16];
	size_t n = ip(txt, a);
	return mh_places_prendre(t, a, n);
}

static bool vide(const mh_places *t)
{
	for (size_t i = 0; i < MH_PLACES_CASES; i++)
		if (t->cases[i])
			return false;
	return true;
}

int main(void)
{
	mh_places t = {.max = 2};
	mh_place *a = prendre(&t, "192.0.2.1"), *b = prendre(&t, "192.0.2.1");
	CHECK(a && a == b);
	CHECK(!prendre(&t, "192.0.2.1"));
	/* la même adresse, écrite en IPv6 */
	CHECK(!prendre(&t, "::ffff:192.0.2.1"));
	mh_places_rendre(&t, b);
	b = prendre(&t, "::ffff:192.0.2.1");
	CHECK(b && a == b);
	mh_place *c = prendre(&t, "192.0.2.2");
	CHECK(c && c != a);
	mh_places_rendre(&t, a);
	a = prendre(&t, "192.0.2.1");
	CHECK(a && !prendre(&t, "192.0.2.1"));
	/* IPv6 : une place par réseau /64, distincte de l'IPv4 qui a les mêmes octets */
	mh_place *d = prendre(&t, "2001:db8:1:2::1"), *e = prendre(&t, "2001:db8:1:2:ffff::9");
	CHECK(d && d == e && !prendre(&t, "2001:db8:1:2::7"));
	mh_place *f = prendre(&t, "2001:db8:1:3::1");
	CHECK(f && f != d);
	mh_place *g = prendre(&t, "c000:201::"), *h = prendre(&t, "192.0.2.3");
	CHECK(g && g != a && g != h);
	mh_places_rendre(&t, a);
	mh_places_rendre(&t, a);
	mh_places_rendre(&t, c);
	mh_places_rendre(&t, d);
	mh_places_rendre(&t, d);
	mh_places_rendre(&t, f);
	mh_places_rendre(&t, g);
	mh_places_rendre(&t, h);
	mh_places_rendre(&t, nullptr);
	CHECK(vide(&t));

	/* beaucoup d'adresses, rendues dans un autre ordre */
	static mh_place *v[5000];
	size_t faux = 0;
	for (uint32_t i = 0; i < 5000; i++) {
		unsigned char x[4] = {10, 0, (unsigned char)(i >> 8), (unsigned char)i};
		v[i] = mh_places_prendre(&t, x, 4);
		faux += !v[i];
	}
	/* une seconde place de chacune : la même, pas celle d'une autre */
	for (uint32_t i = 0; i < 5000; i++) {
		unsigned char x[4] = {10, 0, (unsigned char)(i >> 8), (unsigned char)i};
		mh_place *p = mh_places_prendre(&t, x, 4);
		faux += p != v[i];
		mh_places_rendre(&t, p);
	}
	CHECK(faux == 0);
	for (size_t i = 0; i < 5000; i += 2)
		mh_places_rendre(&t, v[i]);
	for (size_t i = 1; i < 5000; i += 2)
		mh_places_rendre(&t, v[i]);
	CHECK(vide(&t));

	/* sans limite */
	t.max = 0;
	size_t pris = 0;
	while (pris < 1000 && (a = prendre(&t, "198.51.100.1")))
		pris++;
	CHECK(pris == 1000);
	while (pris--)
		mh_places_rendre(&t, a);
	CHECK(vide(&t));

	/* délai : la base, plus une seconde par Kio ; 256 Mio : trois jours, jamais de débordement */
	CHECK(mh_delai_transfert(60, 0) == 60 && mh_delai_transfert(60, 1023) == 60);
	CHECK(mh_delai_transfert(60, 32 * 1024) == 92);
	CHECK(mh_delai_transfert(60, 256ull << 20) == 60 + 262144);
	CHECK(mh_delai_transfert(600, UINT64_MAX) > 0);

	printf("places : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
