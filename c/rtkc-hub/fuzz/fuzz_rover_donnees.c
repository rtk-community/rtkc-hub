/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : données des pages Rovers de Vigie (src/rover_donnees.c, propre au hub C).
 * Entrées extérieures : la description d'une application (corps de PUT
 * /api/v1/rover-apps/{id}/description et de la création) et, par prudence, le GeoJSON des mers (fichier embarqué).
 * Premier octet : 0 description, 1 mers et un point.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; une description
 * acceptée est de l'UTF-8 sans caractère de commande, sans espace au bord, et se relit à
 * l'identique.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rover_donnees.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 2) {
	case 0: {
		mh_buf b, b2;
		mh_buf_init(&b, 0);
		mh_buf_init(&b2, 0);
		const char *raison;
		int r = mh_rd_description(s, n, &b, &raison);
		if (r == 1) {
			if (b.len == 0 || b.data[0] == ' ' || b.data[b.len - 1] == ' ' || memchr(b.data, '\n', b.len))
				abort();
			if (mh_rd_description(b.data, b.len, &b2, &raison) != 1 || b2.len != b.len ||
			    memcmp(b.data, b2.data, b.len))
				abort();
		} else if (r == 0 && b.len != 0) {
			abort();
		}
		mh_buf_free(&b);
		mh_buf_free(&b2);
		break;
	}
	default: {
		if (n < 16)
			return 0;
		double lat, lon;
		memcpy(&lat, s, 8);
		memcpy(&lon, s + 8, 8);
		mh_rd_mers m;
		if (mh_rd_mers_lire(s + 16, n - 16, &m) == 0) {
			int k = mh_rd_mer(&m, lat, lon);
			if (k >= (int)m.c.n || (k >= 0 && (!m.nom[k][0] || !m.en[k][0])))
				abort();
			mh_rd_mers_free(&m);
		}
		break;
	}
	}
	return 0;
}
