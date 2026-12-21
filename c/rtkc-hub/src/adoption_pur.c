/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Partie pure du contrôle de la diffusion des adoptions (adoption_diffusion.h) : lecture de la
 * 1005/1006 d'un flux RTCM, comparaison à la position adoptée. Essai : tests/test_adoption.c. */
#include "adoption_diffusion.h"

#include <math.h>

#include "gnss_codec/gc_station.h"

#include "mh_common.h"

int mh_adoption_premiere_du_framer(gc_framer *fr, double pos[3])
{
	gc_frame f;
	while (gc_framer_next_frame(fr, &f) == GC_OK) {
		uint16_t ty = gc_frame_msg_type(f.raw, f.len);
		if (ty != 1005 && ty != 1006)
			continue;
		size_t off, pl;
		gc_frame_payload(f.raw, f.len, &off, &pl);
		gc_station_position p;
		if (gc_decode_1005(f.raw + off, pl, &p) != GC_OK)
			continue;
		pos[0] = p.x;
		pos[1] = p.y;
		pos[2] = p.z;
		return 1;
	}
	return 0;
}

int mh_adoption_premiere_1005(const uint8_t *flux, size_t n, double pos[3])
{
	gc_framer fr;
	gc_framer_init(&fr);
	int rc = n && gc_framer_push(&fr, flux, n) == GC_OK ? mh_adoption_premiere_du_framer(&fr, pos) : 0;
	gc_framer_free(&fr);
	return rc;
}

bool mh_adoption_conforme(const double lu[3], const double adopte[3])
{
	for (int k = 0; k < 3; k++)
		if (!(fabs(lu[k] - adopte[k]) <= MH_ADOPTION_TOLERANCE_M))
			return false;
	return true;
}

