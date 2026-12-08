/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : chaîne de requête de GET /api/v1/stats/flows (propre au hub C).
 * Propriétés : jamais de plantage ni de fuite ; minutes acceptées toujours de 1 à 1 440 ;
 * sinon réponse 400.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "donnees_flux.h"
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
	int64_t m = -1;
	if (mh_flux_params_lire(&c, &m) == 0) {
		if (m < 1 || m > MH_FLUX_MINUTES_MAX)
			abort();
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_resp_free(&c.resp);
	return 0;
}
