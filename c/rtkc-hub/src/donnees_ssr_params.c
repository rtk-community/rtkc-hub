/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/ssr/history : lecture des paramètres, sans base (voir donnees_ssr.h). Essayé par
 * tests/test_donnees_ssr.c et fuzz/fuzz_donnees_ssr.c.
 */
#include <string.h>

#include "donnees_ssr.h"
#include "query.h"

#include "mh_common.h"

int64_t mh_ssrh_pas(int64_t heures)
{
	if (heures < 1)
		heures = 1;
	if (heures > MH_SSRH_HEURES_MAX)
		heures = MH_SSRH_HEURES_MAX;
	return 60 * ((heures + 23) / 24);
}

int mh_ssrh_params_lire(mh_ctx *c, mh_ssrh_params *p)
{
	memset(p, 0, sizeof *p);
	mh_qfield q[2] = {{.name = "hours", .type = MH_Q_I64}, {.name = "source_id", .type = MH_Q_I64}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return -1;
	}
	if (q[1].present && q[1].i < 1) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "source_id invalide", 0);
		mh_qfields_free(q, 2);
		return -1;
	}
	int64_t h = q[0].present ? q[0].i : MH_SSRH_HEURES_DEFAUT;
	p->heures = h < 1 ? 1 : h > MH_SSRH_HEURES_MAX ? MH_SSRH_HEURES_MAX : h;
	p->source_id = q[1].present ? q[1].i : 0;
	p->pas_s = mh_ssrh_pas(p->heures);
	mh_qfields_free(q, 2);
	return 0;
}
