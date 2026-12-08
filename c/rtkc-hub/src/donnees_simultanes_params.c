/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Rovers simultanés : lecture des paramètres, sans base (voir donnees_simultanes.h). Essayé par
 * tests/test_donnees_simultanes.c et fuzz/fuzz_donnees_simultanes.c.
 */
#include <stdlib.h>
#include <string.h>

#include "donnees_simultanes.h"
#include "query.h"

#include "mh_common.h"

static int64_t borne(int64_t v, int64_t lo, int64_t hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

bool mh_simult_mountpoint_ok(const char *s, size_t n)
{
	if (!s || n == 0 || n > 100)
		return false;
	for (size_t i = 0; i < n; i++) {
		char c = s[i];
		if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
		      c == '.'))
			return false;
	}
	return true;
}

int64_t mh_simult_pas(int64_t heures)
{
	int64_t h = borne(heures, 1, MH_SIMULT_HEURES_MAX);
	return (h * 60 + MH_SIMULT_POINTS_MAX - 1) / MH_SIMULT_POINTS_MAX;
}

int mh_simult_params_lire(mh_ctx *c, mh_simult_params *p, bool par_jour)
{
	memset(p, 0, sizeof *p);
	p->par_jour = par_jour;
	mh_qfield q[2] = {{.name = par_jour ? "days" : "hours", .type = MH_Q_I64},
			  {.name = "mountpoint", .type = MH_Q_STR}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return -1;
	}
	if (q[1].present && !mh_simult_mountpoint_ok(q[1].s, q[1].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint invalide", 0);
		mh_qfields_free(q, 2);
		return -1;
	}
	if (par_jour) {
		p->jours = borne(q[0].present ? q[0].i : 30, 1, MH_SIMULT_JOURS_MAX);
	} else {
		p->heures = borne(q[0].present ? q[0].i : 24, 1, MH_SIMULT_HEURES_MAX);
		p->pas_min = mh_simult_pas(p->heures);
	}
	if (q[1].present) {
		p->mountpoint = q[1].s;
		q[1].s = nullptr;
	}
	mh_qfields_free(q, 2);
	return 0;
}

void mh_simult_params_free(mh_simult_params *p)
{
	free(p->mountpoint);
	p->mountpoint = nullptr;
}
