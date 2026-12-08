/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Hauteur d'une base (bases_hauteur.h). */
#include <math.h>

#include "bases_hauteur.h"
#include "gnss_codec/gc_geo.h"

bool mh_base_hauteur(double x, double y, double z, double *h)
{
	if (!isfinite(x) || !isfinite(y) || !isfinite(z))
		return false;
	double rayon = sqrt(x * x + y * y + z * z);
	if (!(rayon >= MH_HAUTEUR_RAYON_MIN && rayon <= MH_HAUTEUR_RAYON_MAX))
		return false;
	double v;
	if (sqrt(x * x + y * y) < 1000.0) {
		/* À moins d'un kilomètre de l'axe des pôles, la formule itérative divise par cos(lat)
		 * presque nul : hauteur au-dessus du pôle (demi-petit axe GRS80). */
		v = fabs(z) - 6356752.314140347;
	} else {
		v = gc_ecef_to_llh((gc_ecef){x, y, z}).h;
	}
	if (!isfinite(v))
		return false;
	*h = round(v * 1000.0) / 1000.0;
	return true;
}
