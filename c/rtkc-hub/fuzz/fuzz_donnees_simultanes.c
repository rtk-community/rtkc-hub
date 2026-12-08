/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : chaîne de requête de GET /api/v1/stats/network/concurrent et /peaks (propres
 * au hub C), lue par mh_simult_params_lire pour les deux routes.
 * Propriétés : jamais de plantage ni de fuite ; paramètres acceptés toujours dans leurs bornes,
 * pas cohérent avec la fenêtre, point de montage accepté toujours conforme ; sinon réponse 400.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "donnees_simultanes.h"
#include "http.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	for (int j = 0; j < 2; j++) {
		mh_http_head h;
		memset(&h, 0, sizeof h);
		h.query.p = (const char *)data;
		h.query.n = size;
		mh_ctx c;
		memset(&c, 0, sizeof c);
		c.req = &h;
		mh_resp_init(&c.resp);
		mh_simult_params p;
		if (mh_simult_params_lire(&c, &p, j == 1) == 0) {
			if (j ? (p.jours < 1 || p.jours > MH_SIMULT_JOURS_MAX || p.heures != 0)
			      : (p.heures < 1 || p.heures > MH_SIMULT_HEURES_MAX || p.pas_min != mh_simult_pas(p.heures) ||
				 (p.heures * 60 + p.pas_min - 1) / p.pas_min > MH_SIMULT_POINTS_MAX))
				abort();
			if (p.mountpoint && !mh_simult_mountpoint_ok(p.mountpoint, strlen(p.mountpoint)))
				abort();
			mh_simult_params_free(&p);
		} else if (c.resp.status != 400) {
			abort();
		}
		mh_resp_free(&c.resp);
	}
	return 0;
}
