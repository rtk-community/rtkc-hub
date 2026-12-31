/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Disponibilité des bases (propre au hub C) : paramètres de GET /api/v1/stats/availability,
 * coupures, dates, réglage des collectes (lecture de la valeur en base, noms connus). La partie en
 * base (relevé, purge à 182 jours, extinction qui efface) : tools/essai_donnees_dispo.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_dispo.h"
#include "http.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Lit `q` ; rend le code HTTP (200 si accepté) et remplit *p (libéré par l'appelant si 200). */
static int lire(const char *q, mh_dispo_params *p)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_dispo_params_lire(&c, p) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

static void params(void)
{
	mh_dispo_params p;
	CHECK(lire("", &p) == 200 && !p.par_jour && p.heures == 24 && p.secondes == 86400 && p.pas == 900 &&
	      !p.mountpoint && !p.pays);
	mh_dispo_params_free(&p);
	CHECK(lire("hours=1", &p) == 200 && p.heures == 1 && p.secondes == 3600);
	mh_dispo_params_free(&p);
	CHECK(lire("hours=0", &p) == 200 && p.heures == 1);
	mh_dispo_params_free(&p);
	CHECK(lire("hours=100000", &p) == 200 && p.heures == MH_DISPO_HEURES_MAX);
	mh_dispo_params_free(&p);
	CHECK(lire("days=30", &p) == 200 && p.par_jour && p.jours == 30 && p.secondes == 30 * 86400 && p.pas == 86400);
	mh_dispo_params_free(&p);
	CHECK(lire("days=183", &p) == 200 && p.jours == 182);
	mh_dispo_params_free(&p);
	CHECK(lire("days=-4&hours=2", &p) == 200 && p.par_jour && p.jours == 1); /* days l'emporte */
	mh_dispo_params_free(&p);
	CHECK(lire("mountpoint=QVNT&country=FRA", &p) == 200 && p.mountpoint && !strcmp(p.mountpoint, "QVNT") &&
	      p.pays && !strcmp(p.pays, "FRA"));
	mh_dispo_params_free(&p);
	CHECK(lire("country=Pays%20Bas", &p) == 200 && !strcmp(p.pays, "Pays Bas"));
	mh_dispo_params_free(&p);
	CHECK(lire("mountpoint=QV%2FNT", &p) == 400);
	CHECK(lire("mountpoint=", &p) == 400);
	CHECK(lire("windows=true&mountpoint=QVNT", &p) == 200 && p.fenetres && !strcmp(p.mountpoint, "QVNT"));
	mh_dispo_params_free(&p);
	CHECK(lire("windows=false&days=7", &p) == 200 && !p.fenetres && p.jours == 7);
	mh_dispo_params_free(&p);
	CHECK(lire("windows=true", &p) == 400);
	CHECK(lire("windows=true&mountpoint=A&hours=24", &p) == 400);
	CHECK(lire("windows=true&mountpoint=A&country=FR", &p) == 400);
	CHECK(lire("windows=true&mountpoint=A&days=7", &p) == 400);
	CHECK(lire("country=FR%3B", &p) == 400);
	CHECK(lire("country=ABCDEFGHIJKLMNOPQ", &p) == 400); /* 17 caractères */
	CHECK(lire("hours=abc", &p) == 400);
	CHECK(lire("days=1.5", &p) == 400);
}

static void coupures(void)
{
	int64_t iv[8][2];
	CHECK(mh_dispo_coupures(nullptr, 0, 900, iv) == 0);
	int64_t a[] = {900, 1800, 2700, 9000, 9900, 18000};
	size_t k = mh_dispo_coupures(a, 6, 900, iv);
	CHECK(k == 3);
	CHECK(iv[0][0] == 900 && iv[0][1] == 3600);
	CHECK(iv[1][0] == 9000 && iv[1][1] == 10800);
	CHECK(iv[2][0] == 18000 && iv[2][1] == 18900);
	int64_t b[] = {1800, 900}; /* pas croissant : deux coupures */
	CHECK(mh_dispo_coupures(b, 2, 900, iv) == 2);
	int64_t c[] = {INT64_MAX - 10};
	CHECK(mh_dispo_coupures(c, 1, 900, iv) == 1 && iv[0][1] == INT64_MAX);
}

static void dates(void)
{
	char t[32];
	CHECK(mh_dispo_date(0, t) && !strcmp(t, "1970-01-01T00:00:00Z"));
	CHECK(mh_dispo_date(1797163200, t) && !strcmp(t, "2026-12-13T12:00:00Z"));
	CHECK(mh_dispo_date(253402300799LL, t) && !strcmp(t, "9999-12-31T23:59:59Z"));
	CHECK(mh_dispo_date(-62167219200LL, t) && !strcmp(t, "0000-01-01T00:00:00Z"));
	CHECK(mh_dispo_date(-59011459200LL, t) && !strcmp(t, "0100-01-01T00:00:00Z"));
	CHECK(!mh_dispo_date(253402300800LL, t) && t[0] == 0);
	CHECK(!mh_dispo_date(INT64_MIN, t));
}

static void reglage(void)
{
	bool a = false;
	CHECK(mh_collecte_valeur_lire("{\"actif\": true}", 15, &a) && a);
	CHECK(mh_collecte_valeur_lire("{\"actif\": false, \"par\": 3}", 26, &a) && !a);
	a = true;
	CHECK(!mh_collecte_valeur_lire("{\"actif\": 1}", 12, &a) && a);
	CHECK(!mh_collecte_valeur_lire("{\"actif\": \"true\"}", 17, &a));
	CHECK(!mh_collecte_valeur_lire("{}", 2, &a));
	CHECK(!mh_collecte_valeur_lire("[true]", 6, &a));
	CHECK(!mh_collecte_valeur_lire("{\"actif\": true, \"actif\": false}", 31, &a)); /* doublon */
	CHECK(!mh_collecte_valeur_lire("{\"actif\": tr", 12, &a));
	CHECK(!mh_collecte_valeur_lire("{\"actif\":\0true}", 15, &a));
	CHECK(!mh_collecte_valeur_lire(nullptr, 0, &a));
	char gros[MH_COLLECTE_VALEUR_MAX + 2];
	memset(gros, ' ', sizeof gros);
	memcpy(gros, "{\"actif\": true}", 15);
	CHECK(mh_collecte_valeur_lire(gros, MH_COLLECTE_VALEUR_MAX, &a));
	CHECK(!mh_collecte_valeur_lire(gros, MH_COLLECTE_VALEUR_MAX + 1, &a));
	/* noms */
	CHECK(mh_collectes_nombre() >= 1);
	const mh_collecte_def *d = mh_collecte_trouver("disponibilite", 13);
	CHECK(d && !strcmp(d->nom, "disponibilite") && !d->personnelle);
	CHECK(!mh_collecte_trouver("disponibilit", 12));
	CHECK(!mh_collecte_trouver("disponibilitee", 14));
	CHECK(!mh_collecte_trouver("disponibilite\0", 14));
	CHECK(!mh_collecte_trouver(nullptr, 0));
	CHECK(!mh_collecte_n(mh_collectes_nombre()));
	for (size_t i = 0; i < mh_collectes_nombre(); i++) {
		const mh_collecte_def *x = mh_collecte_n(i);
		CHECK(x && x->titre[0] && x->detail[0]);
		for (const char *q = x->nom; *q; q++)
			CHECK((*q >= 'a' && *q <= 'z') || *q == '_');
	}
}

int main(void)
{
	params();
	coupures();
	dates();
	reglage();
	printf("test_donnees_dispo : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
