/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Débits par lien (propre au hub C) : paramètre de GET /api/v1/stats/flows. La partie en base
 * (genres, débits, droits) : tools/essai_donnees_flux.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "donnees_flux.h"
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

static int lire(const char *q, int64_t *m)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_flux_params_lire(&c, m) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

int main(void)
{
	int64_t m;
	CHECK(lire("", &m) == 200 && m == MH_FLUX_MINUTES_DEFAUT);
	CHECK(lire("minutes=1", &m) == 200 && m == 1);
	CHECK(lire("minutes=60", &m) == 200 && m == 60);
	CHECK(lire("minutes=0", &m) == 200 && m == 1);
	CHECK(lire("minutes=-9", &m) == 200 && m == 1);
	CHECK(lire("minutes=1441", &m) == 200 && m == MH_FLUX_MINUTES_MAX);
	CHECK(lire("minutes=9223372036854775807", &m) == 200 && m == MH_FLUX_MINUTES_MAX);
	CHECK(lire("hours=3", &m) == 200 && m == MH_FLUX_MINUTES_DEFAUT);
	CHECK(lire("minutes=x", &m) == 400);
	CHECK(lire("minutes=1.5", &m) == 400);
	CHECK(lire("minutes=", &m) == 400);
	CHECK(lire("minutes=1&minutes=2", &m) == 400);
	printf("test_donnees_flux : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
