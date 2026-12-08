/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/rtcm/counts : lecture des paramètres, sans base (voir donnees_rtcm.h).
 * Essayé par tests/test_donnees_rtcm.c et fuzz/fuzz_donnees_rtcm.c.
 */
#include <stdlib.h>
#include <string.h>

#include "donnees_distincts.h"
#include "donnees_rtcm.h"
#include "query.h"

#include "mh_common.h"

int mh_rtcm_params_lire(mh_ctx *c, mh_rtcm_params *p)
{
	memset(p, 0, sizeof *p);
	mh_qfield q[2] = {{.name = "hours", .type = MH_Q_I64}, {.name = "mountpoint", .type = MH_Q_STR}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return -1;
	}
	if (q[1].present && !mh_distincts_mountpoint_ok(q[1].s, q[1].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint invalide", 0);
		mh_qfields_free(q, 2);
		return -1;
	}
	int64_t h = q[0].present ? q[0].i : MH_RTCM_HEURES_DEFAUT;
	p->heures = h < 1 ? 1 : h > MH_RTCM_HEURES_MAX ? MH_RTCM_HEURES_MAX : h;
	if (q[1].present) {
		p->mountpoint = q[1].s;
		q[1].s = nullptr;
	}
	mh_qfields_free(q, 2);
	return 0;
}

void mh_rtcm_params_free(mh_rtcm_params *p)
{
	free(p->mountpoint);
	p->mountpoint = nullptr;
}
