/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Partie pure du contrôle de la diffusion des adoptions (src/adoption_pur.c) : première
 * 1005/1006 d'un flux RTCM (trames coupées, CRC faux, autres messages devant), tolérance de 1 mm
 * par axe (NaN refusé). De bout en bout : tools/essai_adoption_ppp.py.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "adoption_diffusion.h"
#include "gnss_codec/gc_station.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Trame 1005 (ou 1006 avec hauteur) encadrée ; longueur, 0 si échec. */
static size_t trame_1005(double x, double y, double z, bool h, uint8_t *out, size_t cap)
{
	gc_station_position p = {.msg_type = h ? 1006 : 1005, .station_id = 42, .gps = true, .x = x, .y = y, .z = z,
				 .has_antenna_height = h, .antenna_height = 1.5};
	uint8_t pl[GC_1005_MAX_LEN];
	size_t n = 0, m = 0;
	if (gc_encode_1005(&p, pl, sizeof pl, &n) != GC_OK || gc_encode_frame(pl, n, out, cap, &m) != GC_OK)
		return 0;
	return m;
}

/* Trame d'un autre message (1230, charge quelconque). */
static size_t trame_autre(uint8_t *out, size_t cap)
{
	uint8_t pl[8] = {0x4C, 0xE0, 0x2A, 0, 0, 0, 0, 0};
	size_t m = 0;
	return gc_encode_frame(pl, sizeof pl, out, cap, &m) == GC_OK ? m : 0;
}

int main(void)
{
	const double r1[3] = {4627851.1, 119639.95, 4372993.08};
	uint8_t flux[512];
	double pos[3];
	size_t a = trame_autre(flux, sizeof flux);
	CHECK(a > 0);
	size_t b = trame_1005(r1[0], r1[1], r1[2], false, flux + a, sizeof flux - a);
	CHECK(b > 0);
	/* Autre message devant, puis la 1005 : position relue à 0,1 mm près. */
	CHECK(mh_adoption_premiere_1005(flux, a + b, pos) == 1);
	CHECK(mh_adoption_conforme(pos, r1));
	CHECK(fabs(pos[0] - r1[0]) < 1e-4 && fabs(pos[1] - r1[1]) < 1e-4 && fabs(pos[2] - r1[2]) < 1e-4);
	/* Trame coupée : aucune position. */
	CHECK(mh_adoption_premiere_1005(flux, a + b - 1, pos) == 0);
	/* Flux vide, autre message seul : aucune position. */
	CHECK(mh_adoption_premiere_1005(flux, 0, pos) == 0);
	CHECK(mh_adoption_premiere_1005(flux, a, pos) == 0);
	/* CRC faux : trame écartée. */
	uint8_t faux[512];
	memcpy(faux, flux, a + b);
	faux[a + b - 1] ^= 0x01;
	CHECK(mh_adoption_premiere_1005(faux, a + b, pos) == 0);
	/* 1006 (hauteur d'antenne) : même position. */
	size_t c = trame_1005(r1[0], r1[1], r1[2], true, flux, sizeof flux);
	CHECK(c > 0 && mh_adoption_premiere_1005(flux, c, pos) == 1 && mh_adoption_conforme(pos, r1));
	/* Deux 1005 : la première compte. */
	const double r0[3] = {4627851.0, 119640.0, 4372993.0};
	size_t d = trame_1005(r0[0], r0[1], r0[2], false, flux, sizeof flux);
	size_t e = trame_1005(r1[0], r1[1], r1[2], false, flux + d, sizeof flux - d);
	CHECK(d > 0 && e > 0 && mh_adoption_premiere_1005(flux, d + e, pos) == 1 && !mh_adoption_conforme(pos, r1) &&
	      mh_adoption_conforme(pos, r0));
	/* Tolérance : 1 mm par axe (0,9 mm admis, 1,1 mm refusé) ; NaN et infinis refusés. */
	double l[3] = {r1[0] + 0.0009, r1[1] - 0.0009, r1[2]};
	CHECK(mh_adoption_conforme(l, r1));
	l[2] = r1[2] + 0.0011;
	CHECK(!mh_adoption_conforme(l, r1));
	l[2] = NAN;
	CHECK(!mh_adoption_conforme(l, r1));
	l[2] = INFINITY;
	CHECK(!mh_adoption_conforme(l, r1));
	printf("test_adoption : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
