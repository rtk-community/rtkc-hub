/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/flows : lecture des paramètres, sans base (voir donnees_flux.h). Essayé par
 * tests/test_donnees_flux.c et fuzz/fuzz_donnees_flux.c.
 */
#include "donnees_flux.h"
#include "query.h"

#include "mh_common.h"

int mh_flux_params_lire(mh_ctx *c, int64_t *minutes)
{
	mh_qfield q[1] = {{.name = "minutes", .type = MH_Q_I64}};
	*minutes = MH_FLUX_MINUTES_DEFAUT;
	if (mh_query(c, q, 1) != 0) {
		mh_qfields_free(q, 1);
		return -1;
	}
	if (q[0].present)
		*minutes = q[0].i < 1 ? 1 : q[0].i > MH_FLUX_MINUTES_MAX ? MH_FLUX_MINUTES_MAX : q[0].i;
	mh_qfields_free(q, 1);
	return 0;
}
