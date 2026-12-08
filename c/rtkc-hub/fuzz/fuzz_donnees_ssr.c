/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : chaîne de requête de GET /api/v1/ssr/history (propre au hub C).
 * Propriétés : jamais de plantage ni de fuite ; hours accepté toujours de 1 à 4368, source_id
 * positif ou absent, pas des points d'au moins 60 s et 1 440 points au plus ; sinon réponse 400.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "donnees_ssr.h"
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
	mh_ssrh_params p;
	if (mh_ssrh_params_lire(&c, &p) == 0) {
		if (p.heures < 1 || p.heures > MH_SSRH_HEURES_MAX || p.source_id < 0)
			abort();
		if (p.pas_s < 60 || p.heures * 3600 / p.pas_s > 1440)
			abort();
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_resp_free(&c.resp);
	return 0;
}
