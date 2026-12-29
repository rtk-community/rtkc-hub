/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/rovers/stats?hours=&max_km= (propres au hub C) : lecture des deux paramètres. La
 * partie en base (fenêtre, part de chaque session, distance, droits) : tools/essai_donnees_fixe.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "donnees_fixe.h"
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

static int lire_par(const char *q, mh_fixe_params *p, bool ia)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	c.agent = ia;
	mh_resp_init(&c.resp);
	int st = mh_fixe_params_lire(&c, p) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

static int lire(const char *q, mh_fixe_params *p)
{
	return lire_par(q, p, false);
}

int main(void)
{
	mh_fixe_params p;
	/* sans les deux paramètres : la route du Rust, inchangée */
	CHECK(lire("", &p) == 200 && !p.actif && !p.a_heures && !p.a_km);
	CHECK(lire("days=30&mountpoint=CT01", &p) == 200 && !p.actif);
	CHECK(lire("hours=1", &p) == 200 && p.actif && p.a_heures && p.heures == 1 && !p.a_km);
	CHECK(lire("hours=24", &p) == 200 && p.heures == 24);
	CHECK(lire("hours=0", &p) == 200 && p.heures == 1);
	CHECK(lire("hours=-3", &p) == 200 && p.heures == 1);
	CHECK(lire("hours=25", &p) == 200 && p.heures == MH_FIXE_HEURES_MAX);
	CHECK(lire("hours=9223372036854775807", &p) == 200 && p.heures == MH_FIXE_HEURES_MAX);
	CHECK(lire("hours=x", &p) == 400);
	CHECK(lire("hours=1.5", &p) == 400);
	CHECK(lire("max_km=20", &p) == 200 && p.actif && p.a_km && p.max_km == 20.0 && !p.a_heures);
	CHECK(lire("max_km=0.5", &p) == 200 && p.max_km == 0.5);
	CHECK(lire("max_km=20000", &p) == 200 && p.max_km == 20000.0);
	CHECK(lire("max_km=20000.001", &p) == 400);
	CHECK(lire("max_km=0", &p) == 400);
	CHECK(lire("max_km=-1", &p) == 400);
	CHECK(lire("max_km=inf", &p) == 400);
	CHECK(lire("max_km=nan", &p) == 400);
	CHECK(lire("max_km=1e400", &p) == 400);
	CHECK(lire("max_km=x", &p) == 400);
	CHECK(lire("max_km=", &p) == 400);
	CHECK(lire("hours=1&max_km=20", &p) == 200 && p.a_heures && p.a_km && p.heures == 1 && p.max_km == 20.0);
	CHECK(lire("hours=1&hours=2", &p) == 400);
	/* compte IA : bornes de l'histogramme des distances seulement */
	static const struct {
		const char *q;
		double km;
	} ia[] = {{"max_km=0.5", 5},	{"max_km=5", 5},   {"max_km=12.4", 20},	   {"max_km=12.6", 20},
		  {"max_km=20.001", 35}, {"max_km=50", 50}, {"max_km=50.1", 20000}, {"max_km=100", 20000}};
	for (size_t i = 0; i < sizeof ia / sizeof ia[0]; i++)
		CHECK(lire_par(ia[i].q, &p, true) == 200 && p.a_km && p.max_km == ia[i].km);
	CHECK(lire_par("hours=6", &p, true) == 200 && !p.a_km);
	printf("test_donnees_fixe : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
