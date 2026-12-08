/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing de la surveillance de l'ionosphère (src/iono.c, src/iono_flux.c), entrées extérieures :
 *   octet 0 pair   : produit Kp de la NOAA (réponse d'un serveur extérieur) lu par mh_kp_lire ;
 *                    la série rendue est triée, sans doublon, bornée, chaque Kp entre 0 et 9 ;
 *   octet 0 impair : flux RTCM d'une base, découpé en morceaux à des instants tirés des octets,
 *                    masque d'élévation et position de la base tirés aussi ; chaque bloc ROTI fermé
 *                    doit s'écrire en JSON relisible, ROTI finis et positifs.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "iono_flux.h"
#include "json.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void bloc_verifier(const mh_roti_bloc *b)
{
	if (b->n > MH_ROTI_SATS_MAX)
		abort();
	for (size_t i = 0; i < b->n; i++)
		if (!isfinite(b->v[i].roti) || b->v[i].roti < 0 || b->v[i].n < MH_ROTI_MIN_ROT)
			abort();
	mh_buf j;
	mh_buf_init(&j, (size_t)1 << 20);
	if (mh_roti_bloc_json(b, &j) != 0)
		abort();
	json_t *v = mh_json_parse_serde(j.data ? j.data : "", j.len);
	if (!v || !json_is_object(v) || json_integer_value(json_object_get(v, "n")) != (json_int_t)b->n)
		abort();
	json_decref(v);
	mh_buf_free(&j);
}

static void kp(const uint8_t *data, size_t size)
{
	mh_kp_serie s;
	char err[256];
	if (mh_kp_lire((const char *)data, size, &s, err, sizeof err) != 0)
		return;
	if (s.n > MH_KP_POINTS_MAX)
		abort();
	for (size_t i = 0; i < s.n; i++) {
		if (!(s.p[i].kp >= 0 && s.p[i].kp <= 9) || (i && s.p[i].t <= s.p[i - 1].t))
			abort();
		int g = mh_kp_echelle_g(s.p[i].kp);
		if (g < 0 || g > 5)
			abort();
	}
	mh_kp_liberer(&s);
}

static void flux(const uint8_t *data, size_t size)
{
	mh_iono_flux *f = malloc(sizeof *f);
	if (!f)
		return;
	double masque = size > 1 ? (double)(data[1] % 61) : 0.0;
	mh_iono_flux_init(f, masque);
	if (size > 2 && (data[2] & 1)) {
		const double pos[3] = {4627851.0, 119640.0, 4372993.0};
		mh_iono_flux_station(f, pos);
	}
	int64_t now = 1797206400000;
	size_t i = size > 3 ? 3 : size;
	while (i < size) {
		uint8_t c = data[i++];
		size_t k = (size_t)(c % 113);
		if (k > size - i)
			k = size - i;
		now += (int64_t)(c >> 4) * 700;
		mh_iono_flux_push(f, data + i, k, now);
		i += k;
		mh_roti_bloc b;
		if (mh_roti_prendre(&f->roti, &b))
			bloc_verifier(&b);
	}
	mh_iono_flux_free(f);
	free(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (!size)
		return 0;
	if (data[0] & 1)
		flux(data, size);
	else
		kp(data + 1, size - 1);
	return 0;
}
