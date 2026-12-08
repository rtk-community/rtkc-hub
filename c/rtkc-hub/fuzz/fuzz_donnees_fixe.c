/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : chaîne de requête de GET /api/v1/rovers/stats, paramètres hours et max_km
 * propres au hub C (mh_fixe_params_lire).
 * Propriétés : jamais de plantage ni de fuite ; valeurs acceptées toujours dans leurs bornes
 * (hours 1 à 24, max_km fini, plus de 0 et 20 000 au plus) ; sinon réponse 400.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "donnees_fixe.h"
#include "http.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_http_head h;
	memset(&h, 0, sizeof h);
	h.query.p = (const char *)data;
	h.query.n = size;
	mh_ctx c;
	memset(&c, 0, sizeof c);
	c.req = &h;
	mh_resp_init(&c.resp);
	mh_fixe_params p;
	if (mh_fixe_params_lire(&c, &p) == 0) {
		if (p.actif != (p.a_heures || p.a_km))
			abort();
		if (p.a_heures && (p.heures < 1 || p.heures > MH_FIXE_HEURES_MAX))
			abort();
		if (p.a_km && !(isfinite(p.max_km) && p.max_km > 0 && p.max_km <= MH_FIXE_KM_MAX))
			abort();
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_resp_free(&c.resp);
	return 0;
}
