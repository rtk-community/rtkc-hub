/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : lecteur de grilles (src/raster.c, propre au hub C). Entrée extérieure : les
 * fichiers des géoïdes et du relief, déposés par l'administrateur ou téléchargés.
 *
 * Premier octet : 0 GeoTIFF ou GTX (reconnu au contenu) ; 1 ASCII Grid ; 2 décodeur LZW seul ;
 * 3 en-tête ASCII Grid seul (index des dalles IGN).
 * Propriétés : jamais de plantage, de lecture hors du tampon ni de fuite ; une valeur rendue est
 * finie ; une interpolation rendue est comprise entre le plus bas et le plus haut des quatre nœuds
 * voisins (à l'arrondi près).
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "raster.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void interroger(mh_rst *r)
{
	const mh_rst_geo *g = mh_rst_geo_de(r);
	double v;
	/* Quelques nœuds, dont les coins. */
	const int64_t L = g->lignes, C = g->colonnes;
	const int64_t nl[] = {0, L - 1, L / 2, L, -1}, nc[] = {0, C - 1, C / 2, C, -1};
	for (size_t i = 0; i < 5; i++)
		for (size_t j = 0; j < 5; j++)
			if (mh_rst_valeur(r, nl[i], nc[j], &v) == MH_RST_OK && !isfinite(v))
				abort();
	/* Points au milieu d'une maille : encadrés par les quatre nœuds. */
	for (int k = 0; k < 6; k++) {
		double fl = (double)(L - 1) * (k / 6.0) + 0.37, fc = (double)(C - 1) * (k / 6.0) + 0.61;
		double x = g->x0 + fc * g->dx, y = g->y0 - fl * g->dy;
		bool glob = mh_rst_global(r);
		if (mh_rst_bilineaire(r, x, y, glob, &v) != MH_RST_OK)
			continue;
		if (!isfinite(v))
			abort();
		if (glob)
			continue; /* l'enroulement change les voisins : pas de contrôle simple */
		/* Coin loin de l'origine devant le pas : la position recalculée peut tomber dans la maille
		 * voisine (arrondi), le contrôle ne vaut plus. */
		if (fmax(fabs(g->x0) + (double)C * g->dx, fabs(g->y0) + (double)L * g->dy) > 1e6 * fmin(g->dx, g->dy))
			continue;
		int64_t l0 = (int64_t)floor(fl), c0 = (int64_t)floor(fc);
		double lo = INFINITY, hi = -INFINITY, w;
		bool tous = true;
		for (int a = 0; a < 2; a++)
			for (int b = 0; b < 2; b++) {
				if (mh_rst_valeur(r, l0 + a, c0 + b, &w) != MH_RST_OK) {
					tous = false;
					continue;
				}
				lo = fmin(lo, w);
				hi = fmax(hi, w);
			}
		double marge = 1e-9 * fmax(1.0, fmax(fabs(lo), fabs(hi)));
		if (tous && (v < lo - marge || v > hi + marge))
			abort();
	}
	(void)mh_rst_bilineaire(r, NAN, 0.0, false, &v);
	(void)mh_rst_bilineaire(r, 1e300, -1e300, true, &v);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	uint8_t mode = data[0] % 4;
	const uint8_t *d = data + 1;
	size_t n = size - 1;
	if (mode == 2) {
		uint8_t out[4096];
		size_t voulu = n ? (size_t)d[0] * 16 % sizeof out : 0;
		(void)mh_rst_lzw(n ? d + 1 : d, n ? n - 1 : 0, out, voulu);
		return 0;
	}
	if (mode == 3) {
		mh_rst_geo g;
		if (mh_rst_asc_entete((const char *)d, n, &g) == MH_RST_OK &&
		    (g.lignes <= 0 || g.colonnes <= 0 || !isfinite(g.x0) || !isfinite(g.y0) || !(g.dx > 0.0) ||
		     !(g.dy > 0.0)))
			abort();
		return 0;
	}
	/* Copie exacte : toute lecture au-delà est vue par ASan. */
	uint8_t *b = malloc(n ? n : 1);
	if (!b)
		return 0;
	memcpy(b, d, n);
	mh_rst *r = nullptr;
	if (mh_rst_tampon(b, n, mode == 1, &r) == MH_RST_OK) {
		const mh_rst_geo *g = mh_rst_geo_de(r);
		if (g->lignes <= 0 || g->colonnes <= 0 || !(g->dx > 0.0) || !(g->dy > 0.0))
			abort();
		interroger(r);
		mh_rst_fermer(r);
	} else if (r)
		abort();
	free(b);
	return 0;
}
