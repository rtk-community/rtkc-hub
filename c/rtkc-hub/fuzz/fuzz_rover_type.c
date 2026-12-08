/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : mouvement, milieu et type deviné des rovers (src/rover_type.c, propre au hub C).
 * Entrées extérieures : les règles du type (corps de PUT /api/v1/rovers/kinds/rules, valeur lue en
 * base), les textes repris dans l'export CSV (points de montage, classes) et, par prudence, les
 * couches GeoJSON (fichiers geo/ vérifiés par leur empreinte, mais lus avec le même soin).
 * Premier octet : 0 règles, 1 champ CSV, 2 couche GeoJSON et un point.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; des règles acceptées
 * s'écrivent puis se relisent à l'identique ; un champ CSV ne commence jamais par = + - @ ni une
 * tabulation, et ses guillemets sont équilibrés ; un point dans une couche donne une distance
 * positive ou infinie.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "rover_type.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	switch (data[0] % 3) {
	case 0: {
		mh_type_regles r, r2;
		char err[256];
		if (mh_type_regles_lire(s, n, &r, err, sizeof err) != 0) {
			if (r.n != 0 || err[0] == '\0')
				abort();
			return 0;
		}
		if (r.n == 0 || r.n > MH_TYPE_REGLES_MAX)
			abort();
		mh_buf a, b;
		mh_buf_init(&a, 0);
		mh_buf_init(&b, 0);
		if (mh_type_regles_json(&r, &a) != 0 || mh_type_regles_lire(a.data, a.len, &r2, err, sizeof err) != 0 ||
		    mh_type_regles_json(&r2, &b) != 0 || a.len != b.len || memcmp(a.data, b.data, a.len) != 0 ||
		    r2.n != r.n)
			abort();
		mh_type_entree e = {.classe = (int)(n % 9) - 1, .dominante = (int)(n % 7), .has_q = true,
				    .qualite = (int)(n % 10), .has_v = true, .v_kmh = (double)(n % 300),
				    .milieu = (mh_milieu)(n % MH_MILIEU_N)};
		int k = mh_type_deviner(&r, &e);
		if (k < -1 || k >= (int)r.n)
			abort();
		mh_buf_free(&a);
		mh_buf_free(&b);
		break;
	}
	case 1: {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_csv_champ(s, n, &b);
		if (b.len > 0) {
			char c0 = b.data[0];
			if (c0 == '=' || c0 == '+' || c0 == '-' || c0 == '@' || c0 == '\t' || c0 == '\r')
				abort();
			size_t q = 0;
			for (size_t i = 0; i < b.len; i++)
				q += b.data[i] == '"';
			if (q % 2)
				abort();
			if (c0 == '"' && (b.len < 2 || b.data[b.len - 1] != '"'))
				abort();
		}
		mh_buf_free(&b);
		break;
	}
	default: {
		if (n < 16)
			return 0;
		double lat, lon;
		memcpy(&lat, s, 8);
		memcpy(&lon, s + 8, 8);
		mh_couche c;
		if (mh_couche_lire(s + 16, n - 16, &c) != 0) {
			if (c.n != 0 || c.z != nullptr)
				abort();
			return 0;
		}
		bool in;
		double d;
		const char *ids[4];
		size_t nid;
		mh_couche_point(&c, lat, lon, 50, &in, &d, ids, 4, &nid);
		if (!(d >= 0.0) || nid > 4)
			abort();
		double mg;
		const char *src;
		mh_milieu m = mh_milieu_sol(&c, nullptr, nullptr, lat, lon, &mg, &src);
		if ((unsigned)m >= MH_MILIEU_N || m == MH_MILIEU_AIR)
			abort();
		double cap = mh_cap_deg(lat, lon, lon, lat);
		if (isfinite(lat) && isfinite(lon) && fabs(lat) <= 90 && fabs(lon) <= 90 && !(cap >= 0.0 && cap < 360.0))
			abort();
		mh_couche_free(&c);
		break;
	}
	}
	return 0;
}
