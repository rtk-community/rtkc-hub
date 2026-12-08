/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Historique des écarts SSR (propre au hub C) : paramètres de GET /api/v1/ssr/history, pas des
 * points et collecte « ssr_ecarts » (non personnelle). La partie en base (relevé par mh-poller,
 * éteint par défaut, purge à 182 jours, effacement) : tools/essai_donnees_ssr.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_ssr.h"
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

static int lire(const char *q, mh_ssrh_params *p)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_ssrh_params_lire(&c, p) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

int main(void)
{
	mh_ssrh_params p;
	CHECK(lire("", &p) == 200 && p.heures == 24 && p.source_id == 0 && p.pas_s == 60);
	CHECK(lire("hours=1", &p) == 200 && p.heures == 1 && p.pas_s == 60);
	CHECK(lire("hours=0", &p) == 200 && p.heures == 1);
	CHECK(lire("hours=25", &p) == 200 && p.pas_s == 120);
	CHECK(lire("hours=48", &p) == 200 && p.pas_s == 120);
	CHECK(lire("hours=168", &p) == 200 && p.pas_s == 420);
	CHECK(lire("hours=4368", &p) == 200 && p.heures == 4368 && p.pas_s == 10920);
	CHECK(lire("hours=9223372036854775807", &p) == 200 && p.heures == MH_SSRH_HEURES_MAX);
	CHECK(lire("hours=-5&source_id=7", &p) == 200 && p.heures == 1 && p.source_id == 7);
	CHECK(lire("source_id=0", &p) == 400);
	CHECK(lire("source_id=-1", &p) == 400);
	CHECK(lire("source_id=x", &p) == 400);
	CHECK(lire("hours=x", &p) == 400);
	CHECK(lire("hours=1&hours=2", &p) == 400);
	/* Jamais plus de 1 440 points par source, jamais un pas sous la minute. */
	bool ok = true;
	for (int64_t h = -3; h <= MH_SSRH_HEURES_MAX + 3; h++) {
		int64_t s = mh_ssrh_pas(h), hh = h < 1 ? 1 : h > MH_SSRH_HEURES_MAX ? MH_SSRH_HEURES_MAX : h;
		if (s < 60 || s % 60 != 0 || hh * 3600 / s > 1440)
			ok = false;
	}
	CHECK(ok);

	const mh_collecte_def *d = mh_collecte_trouver("ssr_ecarts", 10);
	CHECK(d && !d->personnelle && d->titre && d->detail);
	CHECK(mh_collectes_nombre() >= 4);
	printf("test_donnees_ssr : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
