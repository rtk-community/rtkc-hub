/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
#include "places.h"

#include <stdlib.h>
#include <string.h>

#include "garde.h"

size_t mh_places_capacite(size_t demande, uint64_t fichiers)
{
	uint64_t disponibles = fichiers > 2 * MH_FICHIERS_AUTRES ? fichiers - MH_FICHIERS_AUTRES : fichiers / 2;
	return disponibles < demande ? (size_t)disponibles : demande;
}

size_t mh_places_stations(size_t total)
{
	return total / 4 * 3;
}

size_t mh_places_https_stations(size_t total)
{
	/* La première tête distingue les appels de Station des pages. Laisser
	 * aussi de la place pour ouvrir une page sur ce même port HTTPS. */
	size_t marge = total / 8;
	return mh_places_stations(total) - (marge < 8 ? marge : 8);
}

const char *mh_places_signal(const mh_occupation *p, size_t *prises, size_t *limite)
{
	const size_t compte[] = {p->ouvertes, p->stations, p->https_stations};
	const size_t max[] = {p->total, mh_places_stations(p->total), mh_places_https_stations(p->total)};
	static const char *const usage[] = {"back-office", "Stations", "Stations en HTTPS public"};
	for (size_t i = 0; i < sizeof compte / sizeof compte[0]; i++) {
		/* Plafond entier de 4/5. La réserve locale ne gonfle pas le dénominateur. */
		if (max[i] && compte[i] >= max[i] - max[i] / 5) {
			*prises = compte[i];
			*limite = max[i];
			return usage[i];
		}
	}
	return nullptr;
}

struct mh_place {
	unsigned char cle[8]; /* IPv4 (suivie de zéros) ou réseau IPv6 /64 */
	bool v6;
	unsigned n;
	mh_place *suite;
};

static void cle_de(const unsigned char *ip, size_t len, unsigned char cle[8], bool *v6)
{
	unsigned char a[16] = {0};
	memcpy(a, ip, len > sizeof a ? sizeof a : len);
	mh_ip_canonical(a, &len);
	*v6 = len == 16;
	memset(cle, 0, 8);
	memcpy(cle, a, *v6 ? 8 : 4);
}

static size_t case_de(const unsigned char cle[8], bool v6)
{
	uint32_t h = 2166136261u + v6; /* FNV-1a */
	for (size_t i = 0; i < 8; i++)
		h = (h ^ cle[i]) * 16777619u;
	return (h ^ (h >> 16)) % MH_PLACES_CASES;
}

mh_place *mh_places_prendre(mh_places *t, const unsigned char *ip, size_t len)
{
	unsigned char cle[8];
	bool v6;
	cle_de(ip, len, cle, &v6);
	mh_place **tete = &t->cases[case_de(cle, v6)], *p = *tete;
	while (p && (p->v6 != v6 || memcmp(p->cle, cle, sizeof cle) != 0))
		p = p->suite;
	if (p) {
		if (t->max && p->n >= t->max)
			return nullptr;
		p->n++;
		return p;
	}
	p = calloc(1, sizeof *p);
	if (!p)
		return nullptr;
	memcpy(p->cle, cle, sizeof cle);
	p->v6 = v6;
	p->n = 1;
	p->suite = *tete;
	*tete = p;
	return p;
}

void mh_places_rendre(mh_places *t, mh_place *p)
{
	if (!p || --p->n)
		return;
	mh_place **q = &t->cases[case_de(p->cle, p->v6)];
	while (*q != p)
		q = &(*q)->suite;
	*q = p->suite;
	free(p);
}

int64_t mh_delai_transfert(unsigned base_s, uint64_t octets)
{
	return (int64_t)base_s + (int64_t)(octets / 1024);
}
