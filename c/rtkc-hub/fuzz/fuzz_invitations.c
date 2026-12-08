/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Fuzz des entrées extérieures des invitations de comptes (corps de création et d'acceptation,
 * stock relu de `settings`) et de la mesure de coupure (instants lus de la base). */
#include <jansson.h>
#include <stdint.h>
#include <string.h>

#include "coupure.h"
#include "invitations.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	json_t *v = json_loadb((const char *)data, size, JSON_DECODE_ANY, nullptr);
	if (v) {
		json_t *l = mh_inv_liste(v), *aj = nullptr;
		(void)mh_inv_creer(l, v, 1, 1800000000, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
				   "ABCDEFGHJKLM", &aj);
		(void)mh_inv_trouver(l, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 1800000001);
		(void)mh_inv_revoquer(l, "ABCDEFGHJKLM", 12, 1800000002);
		(void)mh_inv_purger(l, 1900000000);
		json_t *vue = mh_inv_vue(l, 1800000003);
		json_t *st = mh_inv_stock(l);
		json_decref(vue);
		json_decref(st);
		json_decref(l);
		const char *j, *m;
		size_t jl, ml;
		(void)mh_inv_corps_acceptation(v, &j, &jl, &m, &ml);
		json_decref(v);
	}
	if (size >= 3 * sizeof(double)) {
		double t[64];
		size_t n = (size - 3 * sizeof(double)) / sizeof(double);
		if (n > 64)
			n = 64;
		double b[3];
		memcpy(b, data, sizeof b);
		memcpy(t, data + sizeof b, n * sizeof(double));
		json_t *o = mh_coupure_mesurer(t, n, b[0], b[1], b[2], b[0]);
		json_decref(o);
	}
	return 0;
}
