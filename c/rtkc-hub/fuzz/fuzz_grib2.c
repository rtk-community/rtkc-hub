/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2 (src/grib2*.c) : fichier quelconque venu d'Internet. Rien ne doit planter, fuir ni
 * dépasser les plafonds ; un refus n'a ni fichier ni valeurs ; un champ accepté a autant de valeurs
 * que de points, toutes finies ou manquantes (NaN, comptées), et tout point lu dans la grille est
 * fini ou « manquant ». Un fichier qui commence par « BZh » passe d'abord par la décompression.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "grib2.h"

static void eprouver(const uint8_t *data, size_t size)
{
	static const mh_grib2_limites lim = {.points_max = 1u << 16, .memoire_max = 2u << 20, .champs_max = 64};
	mh_grib2 *f = nullptr;
	char err[128];
	int r = mh_grib2_ouvrir(data, size, &lim, &f, err, sizeof err);
	if (r != MH_GRIB2_OK) {
		if (f || !err[0])
			__builtin_trap();
		return;
	}
	const size_t nc = mh_grib2_nombre(f);
	if (nc == 0 || nc > lim.champs_max)
		__builtin_trap();
	for (size_t k = 0; k < nc; k++) {
		const mh_grib2_champ *c = mh_grib2_champ_n(f, k);
		mh_grib2_valeurs v;
		r = mh_grib2_decoder(f, k, &v, err, sizeof err);
		if (r != MH_GRIB2_OK) {
			if (v.v || v.n || !err[0])
				__builtin_trap();
			continue;
		}
		if (v.n != c->grille.points || v.n > lim.points_max || v.n != (size_t)c->grille.ni * c->grille.nj)
			__builtin_trap();
		size_t nan = 0;
		for (size_t i = 0; i < v.n; i++) {
			if (isnan(v.v[i]))
				nan++;
			else if (!isfinite(v.v[i]))
				__builtin_trap();
		}
		if (nan != v.manquants)
			__builtin_trap();
		/* les quatre coins et le milieu sont dans la grille ; un point entre deux nœuds aussi */
		const uint32_t ci[5] = {0, c->grille.ni - 1, 0, c->grille.ni - 1, c->grille.ni / 2};
		const uint32_t cj[5] = {0, 0, c->grille.nj - 1, c->grille.nj - 1, c->grille.nj / 2};
		for (int q = 0; q < 5; q++) {
			double lat, lon, p = 0;
			size_t rang;
			if (mh_grib2_noeud(&c->grille, ci[q], cj[q], &lat, &lon, &rang) != MH_GRIB2_OK || rang >= v.n)
				__builtin_trap();
			for (int mode = 0; mode < 2; mode++) {
				r = mh_grib2_point(&c->grille, &v, lat, lon, (mh_grib2_interpolation)mode, &p);
				if (isnan(v.v[rang]) ? r != MH_GRIB2_E_MANQUANT : (r != MH_GRIB2_OK || p != v.v[rang]))
					__builtin_trap();
			}
		}
		if (c->grille.ni > 1 && c->grille.nj > 1) {
			double lat, lon, p = 0;
			if (mh_grib2_noeud(&c->grille, 0, 0, &lat, &lon, nullptr) != MH_GRIB2_OK)
				__builtin_trap();
			r = mh_grib2_point(&c->grille, &v, lat + c->grille.pas_j * 0.4, lon + c->grille.pas_i * 0.6,
					   MH_GRIB2_BILINEAIRE, &p);
			if (r != MH_GRIB2_E_MANQUANT && (r != MH_GRIB2_OK || !isfinite(p)))
				__builtin_trap();
		}
		mh_grib2_valeurs_liberer(&v);
	}
	size_t rang;
	r = mh_grib2_trouver(f, &MH_GRIB2_PRESSION_SOL, 0, &rang);
	if (r != MH_GRIB2_E_INTROUVABLE && (r != MH_GRIB2_OK || rang >= nc))
		__builtin_trap();
	mh_grib2_fermer(f);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	static const uint8_t vide = 0;
	if (!data)
		data = &vide;
	if (mh_grib2_bz2_reconnu(data, size)) {
		uint8_t *s = nullptr;
		size_t ns = 0;
		char err[128];
		const size_t max = 1u << 18;
		int r = mh_grib2_bz2_decompresser(data, size, max, &s, &ns, err, sizeof err);
		if (r == MH_GRIB2_OK) {
			if (!s || ns > max)
				__builtin_trap();
			eprouver(s, ns);
		} else if (s || ns || !err[0]) {
			__builtin_trap();
		}
		free(s);
		return 0;
	}
	eprouver(data, size);
	return 0;
}
