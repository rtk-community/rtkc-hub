/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers distincts (propre au hub C) : paramètres de GET /api/v1/stats/rovers/distinct, collecte
 * « rovers_distincts » déclarée personnelle. La partie en base (empreintes salées, sel changé à
 * l'extinction, purge à 182 jours, effacement) : tools/essai_donnees_distincts.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_distincts.h"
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

static int lire(const char *q, mh_distincts_params *p)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_distincts_params_lire(&c, p) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

int main(void)
{
	mh_distincts_params p;
	CHECK(lire("", &p) == 200 && p.jours == 30 && !p.mountpoint);
	mh_distincts_params_free(&p);
	CHECK(lire("days=1", &p) == 200 && p.jours == 1);
	mh_distincts_params_free(&p);
	CHECK(lire("days=0", &p) == 200 && p.jours == 1);
	mh_distincts_params_free(&p);
	CHECK(lire("days=182", &p) == 200 && p.jours == 182);
	mh_distincts_params_free(&p);
	CHECK(lire("days=183", &p) == 200 && p.jours == MH_DISTINCTS_JOURS_MAX);
	mh_distincts_params_free(&p);
	CHECK(lire("days=-9223372036854775808", &p) == 200 && p.jours == 1);
	mh_distincts_params_free(&p);
	CHECK(lire("days=7&mountpoint=CT01_a.b-c", &p) == 200 && p.mountpoint && !strcmp(p.mountpoint, "CT01_a.b-c"));
	mh_distincts_params_free(&p);
	CHECK(lire("days=x", &p) == 400);
	CHECK(lire("days=1.5", &p) == 400);
	CHECK(lire("mountpoint=", &p) == 400);
	CHECK(lire("mountpoint=a%2Fb", &p) == 400);
	CHECK(lire("mountpoint=a%20b", &p) == 400);
	CHECK(lire("days=1&days=2", &p) == 400);

	/* La collecte existe, est déclarée personnelle, à côté de la disponibilité (non personnelle). */
	const mh_collecte_def *d = mh_collecte_trouver("rovers_distincts", 16);
	CHECK(d && d->personnelle && d->titre && d->detail && strstr(d->detail, "sel"));
	const mh_collecte_def *a = mh_collecte_trouver("disponibilite", 13);
	CHECK(a && !a->personnelle);
	CHECK(!mh_collecte_trouver("rovers_distinct", 15));
	CHECK(mh_collectes_nombre() >= 2);
	/* La valeur du réglage, sel compris, se lit toujours (le sel n'est jamais rendu par l'API). */
	bool on = false;
	const char *v = "{\"actif\": true, \"depuis\": \"2026-12-13T00:00:00Z\", \"par\": 1, \"sel\": \"00ff\"}";
	CHECK(mh_collecte_valeur_lire(v, strlen(v), &on) && on);
	printf("test_donnees_distincts : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
