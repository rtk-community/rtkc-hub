/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/stats/rovers/distinct : lecture des paramètres, sans base (voir
 * donnees_distincts.h). Essayé par tests/test_donnees_distincts.c et fuzz/fuzz_donnees_distincts.c.
 */
#include <stdlib.h>
#include <string.h>

#include "donnees_distincts.h"
#include "query.h"

#include "mh_common.h"

bool mh_distincts_mountpoint_ok(const char *s, size_t n)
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

int mh_distincts_params_lire(mh_ctx *c, mh_distincts_params *p)
{
	memset(p, 0, sizeof *p);
	mh_qfield q[2] = {{.name = "days", .type = MH_Q_I64}, {.name = "mountpoint", .type = MH_Q_STR}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return -1;
	}
	if (q[1].present && !mh_distincts_mountpoint_ok(q[1].s, q[1].len)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "mountpoint invalide", 0);
		mh_qfields_free(q, 2);
		return -1;
	}
	int64_t j = q[0].present ? q[0].i : MH_DISTINCTS_JOURS_DEFAUT;
	p->jours = j < 1 ? 1 : j > MH_DISTINCTS_JOURS_MAX ? MH_DISTINCTS_JOURS_MAX : j;
	if (q[1].present) {
		p->mountpoint = q[1].s;
		q[1].s = nullptr;
	}
	mh_qfields_free(q, 2);
	return 0;
}

void mh_distincts_params_free(mh_distincts_params *p)
{
	free(p->mountpoint);
	p->mountpoint = nullptr;
}
