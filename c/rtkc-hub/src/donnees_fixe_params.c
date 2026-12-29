/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * GET /api/v1/rovers/stats?hours=&max_km= : lecture des paramètres, sans base (voir
 * donnees_fixe.h). Essayé par tests/test_donnees_fixe.c et fuzz/fuzz_donnees_fixe.c.
 */
#include <math.h>
#include <string.h>

#include "donnees_fixe.h"
#include "query.h"

#include "mh_common.h"

/* Compte IA : borne de l'histogramme des distances au-dessus de la valeur demandée ; la réponse ne dit ainsi rien
 * de plus fin que cet histogramme. */
static double borne(double km)
{
	static const double BORNES[] = {5, 10, 20, 35, 50};
	for (size_t i = 0; i < sizeof BORNES / sizeof BORNES[0]; i++)
		if (km <= BORNES[i])
			return BORNES[i];
	return MH_FIXE_KM_MAX;
}

int mh_fixe_params_lire(mh_ctx *c, mh_fixe_params *p)
{
	memset(p, 0, sizeof *p);
	mh_qfield q[2] = {{.name = "hours", .type = MH_Q_I64}, {.name = "max_km", .type = MH_Q_F64}};
	if (mh_query(c, q, 2) != 0) {
		mh_qfields_free(q, 2);
		return -1;
	}
	int rc = 0;
	if (q[1].present && !(isfinite(q[1].f) && q[1].f > 0 && q[1].f <= MH_FIXE_KM_MAX)) {
		mh_api_error(c, MH_E_BAD_REQUEST, nullptr, "max_km : plus de 0 et 20000 au plus", 0);
		rc = -1;
	} else {
		if (q[0].present) {
			p->a_heures = true;
			p->heures = q[0].i < 1 ? 1 : q[0].i > MH_FIXE_HEURES_MAX ? MH_FIXE_HEURES_MAX : q[0].i;
		}
		if (q[1].present) {
			p->a_km = true;
			p->max_km = c->agent ? borne(q[1].f) : q[1].f;
		}
		p->actif = p->a_heures || p->a_km;
	}
	mh_qfields_free(q, 2);
	return rc;
}
