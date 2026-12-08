/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Hauteur ellipsoïdale d'une base (src/bases_hauteur.c, propre au hub C) : points connus, aller et
 * retour avec gc_llh_to_ecef, positions refusées.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include "bases_hauteur.h"
#include "gnss_codec/gc_geo.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool proche(double a, double b, double tol)
{
	return fabs(a - b) <= tol;
}

int main(void)
{
	double h = -1.0;
	/* Équateur, méridien d'origine : hauteur = x − demi-grand axe. */
	CHECK(mh_base_hauteur(6378137.0 + 112.0, 0.0, 0.0, &h) && proche(h, 112.0, 1e-6));
	CHECK(mh_base_hauteur(0.0, -(6378137.0 + 5.25), 0.0, &h) && proche(h, 5.25, 1e-6));
	/* Pôle : hauteur = |z| − demi-petit axe (branche près de l'axe). */
	CHECK(mh_base_hauteur(0.0, 0.0, 6356752.314140347 + 30.0, &h) && proche(h, 30.0, 1e-6));
	CHECK(mh_base_hauteur(10.0, 20.0, -(6356752.314140347 + 2.0), &h) && proche(h, 2.0, 1e-3));
	/* Aller et retour en France, de −10 m à 4 800 m, et en mer (hauteur négative). */
	const double pts[][3] = {{47.27, -1.80, 112.0}, {45.83, 6.86, 4808.0}, {43.30, 5.37, -3.5},
				 {48.85, 2.35, 80.123}, {-21.1, 55.5, 2000.0}, {64.0, -21.0, 10.0}};
	for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
		gc_ecef p = gc_llh_to_ecef((gc_llh){pts[i][0], pts[i][1], pts[i][2]});
		CHECK(mh_base_hauteur(p.x, p.y, p.z, &h) && proche(h, round(pts[i][2] * 1000.0) / 1000.0, 1e-3));
	}
	/* Arrondi au millimètre. */
	CHECK(mh_base_hauteur(6378137.0 + 1.23449, 0.0, 0.0, &h) && h == 1.234);
	/* Positions refusées, *h inchangé. */
	h = 7.0;
	CHECK(!mh_base_hauteur(0.0, 0.0, 0.0, &h) && h == 7.0);
	CHECK(!mh_base_hauteur(4201.0, 180.0, 4779.0, &h) && h == 7.0); /* kilomètres au lieu de mètres */
	CHECK(!mh_base_hauteur(6.5e6, 0.0, 0.0, &h) && h == 7.0);	 /* 122 km au-dessus */
	CHECK(!mh_base_hauteur(NAN, 0.0, 6.37e6, &h) && h == 7.0);
	CHECK(!mh_base_hauteur(INFINITY, 0.0, 0.0, &h) && h == 7.0);
	CHECK(!mh_base_hauteur(1e308, 1e308, 1e308, &h) && h == 7.0); /* rayon infini */
	CHECK(mh_base_hauteur(6.3e6, 0.0, 0.0, &h) && proche(h, 6.3e6 - 6378137.0, 1e-6)); /* borne admise */
	printf("bases_hauteur : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
