/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne (src/interne_faits.c, src/interne_causes.c) : mesures et alertes quelconques, telles qu'une Station ou
 * une base de données abîmée pourrait les donner. Les octets remplissent les nombres un à un, extrêmes compris. Rien
 * ne doit planter, et ce que dit tests/interne_causes_invariants.h doit rester vrai.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../tests/interne_causes_invariants.h"
#include "interne_causes.h"

#include "mh_common.h"

typedef struct {
	const uint8_t *p;
	size_t n;
} flux;

static uint8_t octet(flux *f)
{
	if (!f->n)
		return 0;
	f->n--;
	return *f->p++;
}

/* Petit, courant, ou n'importe lequel des 64 bits. */
static int64_t entier(flux *f)
{
	uint8_t k = octet(f);
	uint64_t v = 0;
	if (k < 200)
		return (int64_t)octet(f) * (k % 40);
	for (int i = 0; i < 8; i++)
		v = v << 8 | octet(f);
	return (int64_t)v;
}

static mh_interne_nombre nombre(flux *f)
{
	bool la = octet(f) & 3;
	return (mh_interne_nombre){la, la ? entier(f) : 0};
}

static mh_interne_trois trois(flux *f)
{
	return (mh_interne_trois)(octet(f) % 3);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	enum { BASES = 6, ALERTES = 12 };
	static const char *const NOMS[BASES] = {"A", "B", "C", "D", "\xff\xfe", ""};
	static char cles[ALERTES][128];
	flux f = {data, size};
	size_t nr, nb = octet(&f) % (BASES + 1), n = octet(&f) % (ALERTES + 1);
	const mh_interne_regle *r = mh_interne_regles(&nr);
	mh_interne_base b[BASES] = {0};
	mh_interne_mesures m[BASES] = {0};
	mh_interne_alerte a[ALERTES] = {0};
	json_t *j[ALERTES] = {0};
	mh_interne_hub h = {.bases_suivies = octet(&f) % 12, .demarre_s = entier(&f)};
	h.relayees = octet(&f) % 12;
	mh_interne_mesures_hub mh = {nombre(&f), nombre(&f), trois(&f), trois(&f), octet(&f) & 1, octet(&f) & 1};
	for (size_t i = 0; i < nb; i++) {
		b[i] = (mh_interne_base){.nom = NOMS[i], .etat = (mh_interne_etat)(octet(&f) % 6), .vue_s = entier(&f)};
		b[i].relayee = octet(&f) & 1;
		m[i] = (mh_interne_mesures){trois(&f), nombre(&f), (mh_interne_reception)(octet(&f) % MH_ITN_RECEPTIONS), nombre(&f),
					    nombre(&f), nombre(&f), nombre(&f), nombre(&f), trois(&f), nombre(&f), nombre(&f),
					    nombre(&f), nombre(&f), nombre(&f), nombre(&f), nombre(&f), nombre(&f), nombre(&f),
					    nombre(&f), nombre(&f), nombre(&f), nombre(&f), nombre(&f), nombre(&f), octet(&f) & 1, nombre(&f),
					    .vue_future = (octet(&f) & 1) != 0};
	}
	for (size_t i = 0; i < n; i++) {
		const char *forme = r[octet(&f) % nr].forme;
		size_t l = strlen(forme);
		snprintf(cles[i], sizeof cles[i], "%.*s%s", (int)(l - (forme[l - 1] == '*')), forme, forme[l - 1] == '*' ? "x" : "");
		uint8_t q = octet(&f);
		a[i] = (mh_interne_alerte){.id = (int64_t)i, .cle = cles[i], .niveau = q & 1 ? "critical" : "warning",
					   .base = nb && q & 6 ? NOMS[q % nb] : nullptr, .ouverte_s = entier(&f),
					   .fermee_s = q & 8 ? entier(&f) : MH_ITN_ABSENT};
		if (q & 16)
			a[i].donnees = j[i] = q & 32 ? json_pack("{s:s, s:s}", "culprit", "base", "other", "A")
						     : json_pack("{s:[s, s, i], s:[s]}", "mountpoints", "A", "B", 3, "sources", "hub");
	}
	mh_interne_dossiers d;
	if (mh_interne_ranger(a, n, b, nb, &h, &d) == 0) {
		mh_interne_entree e = {.a = a, .n = n, .b = b, .m = m, .nb = nb, .hub = &h, .mh = &mh, .d = &d};
		mh_interne_causes c;
		if (mh_interne_chercher(&e, &c) == 0) {
			const char *faute = inv_causes(&e, &c);
			if (faute) {
				fprintf(stderr, "faux : %s\n", faute);
				abort();
			}
			mh_interne_causes_free(&c);
		}
		mh_interne_dossiers_free(&d);
	}
	for (size_t i = 0; i < n; i++)
		json_decref(j[i]);
	return 0;
}
