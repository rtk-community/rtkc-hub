/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers simultanés (propre au hub C) : paramètres de GET /api/v1/stats/network/concurrent et
 * /peaks, pas des tranches. La partie en base (somme des points de montage, pics, droits) :
 * tools/essai_donnees_simultanes.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "donnees_simultanes.h"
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
static int lire(const char *q, bool par_jour, mh_simult_params *p)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_simult_params_lire(&c, p, par_jour) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

static void heures(void)
{
	mh_simult_params p;
	CHECK(lire("", false, &p) == 200 && !p.par_jour && p.heures == 24 && p.pas_min == 1 && !p.mountpoint);
	mh_simult_params_free(&p);
	CHECK(lire("hours=1", false, &p) == 200 && p.heures == 1 && p.pas_min == 1);
	mh_simult_params_free(&p);
	CHECK(lire("hours=0", false, &p) == 200 && p.heures == 1);
	mh_simult_params_free(&p);
	CHECK(lire("hours=-5", false, &p) == 200 && p.heures == 1);
	mh_simult_params_free(&p);
	CHECK(lire("hours=25", false, &p) == 200 && p.heures == 25 && p.pas_min == 2);
	mh_simult_params_free(&p);
	CHECK(lire("hours=168", false, &p) == 200 && p.heures == 168 && p.pas_min == 7);
	mh_simult_params_free(&p);
	CHECK(lire("hours=9223372036854775807", false, &p) == 200 && p.heures == MH_SIMULT_HEURES_MAX);
	mh_simult_params_free(&p);
	/* days n'est pas lu par la route des minutes */
	CHECK(lire("days=7", false, &p) == 200 && p.heures == 24 && p.jours == 0);
	mh_simult_params_free(&p);
	CHECK(lire("hours=24&mountpoint=CT01_a.b-c", false, &p) == 200 && p.mountpoint &&
	      !strcmp(p.mountpoint, "CT01_a.b-c"));
	mh_simult_params_free(&p);
	CHECK(lire("hours=x", false, &p) == 400);
	CHECK(lire("hours=1e3", false, &p) == 400);
	CHECK(lire("mountpoint=", false, &p) == 400);
	CHECK(lire("mountpoint=a%2Fb", false, &p) == 400);
	CHECK(lire("mountpoint=a%00b", false, &p) == 400);
	CHECK(lire("mountpoint=%27%3BDROP", false, &p) == 400);
	char longue[160] = "mountpoint=";
	memset(longue + 11, 'A', 101);
	CHECK(lire(longue, false, &p) == 400);
	longue[11 + 100] = 0;
	CHECK(lire(longue, false, &p) == 200 && p.mountpoint && strlen(p.mountpoint) == 100);
	mh_simult_params_free(&p);
}

static void jours(void)
{
	mh_simult_params p;
	CHECK(lire("", true, &p) == 200 && p.par_jour && p.jours == 30 && p.heures == 0 && !p.mountpoint);
	mh_simult_params_free(&p);
	CHECK(lire("days=1", true, &p) == 200 && p.jours == 1);
	mh_simult_params_free(&p);
	CHECK(lire("days=0", true, &p) == 200 && p.jours == 1);
	mh_simult_params_free(&p);
	CHECK(lire("days=182", true, &p) == 200 && p.jours == 182);
	mh_simult_params_free(&p);
	CHECK(lire("days=183", true, &p) == 200 && p.jours == MH_SIMULT_JOURS_MAX);
	mh_simult_params_free(&p);
	CHECK(lire("hours=3", true, &p) == 200 && p.jours == 30);
	mh_simult_params_free(&p);
	CHECK(lire("days=x", true, &p) == 400);
	CHECK(lire("days=7&mountpoint=a%20b", true, &p) == 400);
}

static void pas(void)
{
	CHECK(mh_simult_pas(1) == 1);
	CHECK(mh_simult_pas(24) == 1);
	CHECK(mh_simult_pas(25) == 2);
	CHECK(mh_simult_pas(48) == 2);
	CHECK(mh_simult_pas(49) == 3);
	CHECK(mh_simult_pas(168) == 7);
	CHECK(mh_simult_pas(INT64_MAX) == 7);
	CHECK(mh_simult_pas(INT64_MIN) == 1);
	for (int64_t h = 1; h <= MH_SIMULT_HEURES_MAX; h++) {
		int64_t s = mh_simult_pas(h);
		/* tient en 1 440 points, et le pas plus fin n'y tiendrait pas */
		CHECK((h * 60 + s - 1) / s <= MH_SIMULT_POINTS_MAX);
		CHECK(s == 1 || (h * 60 + s - 2) / (s - 1) > MH_SIMULT_POINTS_MAX);
	}
}

int main(void)
{
	heures();
	jours();
	pas();
	printf("test_donnees_simultanes : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
