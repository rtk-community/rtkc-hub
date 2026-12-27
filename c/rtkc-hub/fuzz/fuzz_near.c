/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : NEAR base par base (src/near.c, propre au hub C). Motif et caster.yaml
 * quelconques, puis aperçu sur des bases et des rovers tirés de l'entrée (positions non finies
 * comprises). Propriétés : motif accepté de 80 caractères au plus, sans contrôle ; avance toujours
 * dans ]0 ; 10 000 000] ; chaque rover compté une fois au plus ; distance finie, d'un demi-tour de la
 * Terre au plus ; un changement qui ne change rien ne déplace personne.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "near.h"
#include "text.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	mh_buf yaml;
	mh_buf_init(&yaml, 0);
	if (!mh_near_bloc((const char *)data, size, 2000, &yaml) && mh_near_avance(yaml.data, yaml.len) != 2000)
		abort();
	mh_buf_free(&yaml);
	mh_buf m;
	mh_buf_init(&m, 0);
	if (mh_near_motif((const char *)data, size, &m) == 0) {
		if (m.len && mh_utf8_chars(m.data, m.len) > MH_NEAR_MOTIF_MAX)
			abort();
		for (size_t i = 0; i < m.len; i++)
			if ((unsigned char)m.data[i] < 0x20)
				abort();
	} else if (m.len) {
		abort();
	}
	mh_buf_free(&m);
	double a = mh_near_avance((const char *)data, size);
	if (!(a > 0.0 && a <= 1e7))
		abort();

	(void)mh_near_droits((const char *)data, size);

	/* Un rover sur deux : compte limité aux bases de rang pair. */
	static const int paires[8] = {0, 2, 4, 6, 8, 10, 12, 14};
	mh_near_base b[16];
	mh_near_rover r[16];
	size_t nb = 0, nr = 0;
	for (size_t i = 0; i + 17 <= size && nb < 16 && nr < 16; i += 17) {
		double la, lo;
		memcpy(&la, data + i, 8);
		memcpy(&lo, data + i + 8, 8);
		uint8_t k = data[i + 16];
		if (k & 1)
			b[nb++] = (mh_near_base){la, lo, k & 2, k & 4};
		else
			r[nr++] = (mh_near_rover){k & 2, la, lo, (int)(k >> 3) - 1, k & 4, paires, 8};
	}
	mh_near_bilan o;
	if (mh_near_simuler(b, nb, r, nr, a, a, 50.0, &o) != 0)
		return 0;
	if (o.total != nr || o.change + o.sans_base + o.inconnus > nr || o.non_retrouves > o.inconnus ||
	    o.au_dela > o.change || !isfinite(o.plus_loin_km) || o.plus_loin_km < 0.0 || o.plus_loin_km > 20016.0)
		abort();
	for (size_t i = 0; i < nb; i++)
		b[i].apres = b[i].avant;
	if (mh_near_simuler(b, nb, r, nr, a, a, 50.0, &o) == 0 && o.change)
		abort();
	return 0;
}
