/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : entrées extérieures de la disponibilité des bases (propre au hub C).
 *   - chaîne de requête de GET /api/v1/stats/availability (mh_dispo_params_lire) ;
 *   - valeur du réglage d'une collecte lue en base (mh_collecte_valeur_lire) et nom de collecte
 *     pris dans l'adresse (mh_collecte_trouver) ;
 *   - quarts d'heure muets quelconques (mh_dispo_coupures) et dates (mh_dispo_date).
 * Propriétés : jamais de plantage ni de fuite ; paramètres acceptés toujours dans leurs bornes,
 * textes acceptés toujours conformes ; sinon réponse 400 ; coupures au plus aussi nombreuses que
 * les quarts d'heure, chacune non vide et dans l'ordre de l'entrée.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "collecte.h"
#include "donnees_dispo.h"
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
	mh_dispo_params p;
	if (mh_dispo_params_lire(&c, &p) == 0) {
		if (p.par_jour ? (p.jours < 1 || p.jours > MH_DISPO_JOURS_MAX || p.secondes != p.jours * 86400 ||
				  p.pas != 86400)
			       : (p.heures < 1 || p.heures > MH_DISPO_HEURES_MAX || p.secondes != p.heures * 3600 ||
				  p.pas != 900))
			abort();
		if (p.mountpoint && !mh_dispo_mountpoint_ok(p.mountpoint, strlen(p.mountpoint)))
			abort();
		if (p.pays && !mh_dispo_pays_ok(p.pays, strlen(p.pays)))
			abort();
		mh_dispo_params_free(&p);
	} else if (c.resp.status != 400) {
		abort();
	}
	mh_resp_free(&c.resp);

	bool a = false, b = true;
	bool ra = mh_collecte_valeur_lire((const char *)data, size, &a);
	bool rb = mh_collecte_valeur_lire((const char *)data, size, &b);
	if (ra != rb || (ra && a != b) || (ra && size > MH_COLLECTE_VALEUR_MAX))
		abort();
	const mh_collecte_def *d = mh_collecte_trouver((const char *)data, size);
	if (d && (strlen(d->nom) != size || memcmp(d->nom, data, size)))
		abort();

	size_t n = size / sizeof(int64_t);
	int64_t *m = calloc(n + 1, sizeof *m), (*iv)[2] = calloc(n + 1, sizeof *iv);
	if (m && iv) {
		memcpy(m, data, n * sizeof *m);
		int64_t pas = n ? (m[0] & 0xffff) + 1 : 900;
		size_t k = mh_dispo_coupures(m, n, pas, iv);
		if (k > n)
			abort();
		for (size_t i = 0; i < k; i++) {
			if (iv[i][1] < iv[i][0])
				abort();
			char t[32];
			(void)mh_dispo_date(iv[i][0], t);
			if (strlen(t) >= 32)
				abort();
		}
	}
	free(m);
	free(iv);
	return 0;
}
