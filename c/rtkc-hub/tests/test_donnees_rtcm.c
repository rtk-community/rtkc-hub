/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Messages RTCM par type (propre au hub C) : paramètres de GET /api/v1/stats/rtcm/counts et
 * collecte « rtcm » (non personnelle). Le comptage par type et les octets : tests/test_qc.c ; la
 * partie en base (mh-qc réel, éteint par défaut, purge à 182 jours, effacement) :
 * tools/essai_donnees_rtcm.py.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "collecte.h"
#include "donnees_rtcm.h"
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

static int lire(const char *q, mh_rtcm_params *p)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = q;
	h.query.n = strlen(q);
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	int st = mh_rtcm_params_lire(&c, p) == 0 ? 200 : c.resp.status;
	mh_resp_free(&c.resp);
	return st;
}

int main(void)
{
	mh_rtcm_params p;
	CHECK(lire("", &p) == 200 && p.heures == 1 && !p.mountpoint);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=24", &p) == 200 && p.heures == 24);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=0", &p) == 200 && p.heures == 1);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=4368", &p) == 200 && p.heures == 4368);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=4369", &p) == 200 && p.heures == MH_RTCM_HEURES_MAX);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=9223372036854775807", &p) == 200 && p.heures == MH_RTCM_HEURES_MAX);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=-1", &p) == 200 && p.heures == 1);
	mh_rtcm_params_free(&p);
	CHECK(lire("mountpoint=GINAN0&hours=2", &p) == 200 && p.mountpoint && !strcmp(p.mountpoint, "GINAN0") &&
	      p.heures == 2);
	mh_rtcm_params_free(&p);
	CHECK(lire("hours=x", &p) == 400);
	CHECK(lire("hours=", &p) == 400);
	CHECK(lire("mountpoint=", &p) == 400);
	CHECK(lire("mountpoint=a%2Fb", &p) == 400);
	CHECK(lire("hours=1&hours=2", &p) == 400);

	/* La collecte existe et n'est pas personnelle. */
	const mh_collecte_def *d = mh_collecte_trouver("rtcm", 4);
	CHECK(d && !d->personnelle && d->titre && d->detail);
	CHECK(!mh_collecte_trouver("rtc", 3));
	CHECK(mh_collectes_nombre() >= 3);
	printf("test_donnees_rtcm : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
