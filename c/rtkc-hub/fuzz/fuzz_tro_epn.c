/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle EPN (src/tro_epn.c) : produit téléchargé quelconque (entrée extérieure), compressé ou
 * non. Décompression bornée, lecture, comparaison à une série de la base faite des octets ; le
 * début des octets sert aussi de modèle d'adresse (réglage de l'administrateur). Rien ne doit
 * planter ; la sortie respecte ses bornes ; les statistiques sont cohérentes.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "tro_epn.h"

#define J0 1797206400LL

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* modèle d'adresse : les 600 premiers octets jusqu'au premier zéro */
	char modele[601], url[700];
	size_t lm = size < 600 ? size : 600;
	memcpy(modele, data, lm);
	modele[lm] = 0;
	if (mh_epn_url(modele, J0, "ZIMM00CHE", url, sizeof url)) {
		if (!mh_epn_modele_ok(modele) || strlen(url) >= sizeof url)
			__builtin_trap();
	}
	mh_buf o;
	mh_buf_init(&o, (size_t)4 * 1024 * 1024);
	int g = mh_epn_gunzip(data, size, &o);
	if (o.len > (size_t)4 * 1024 * 1024 || (g == 0 && (o.len != size || (size && memcmp(o.data, data, size)))))
		__builtin_trap();
	if (g >= 0) {
		mh_tro_fichier f;
		char err[256];
		if (mh_tro_lire(o.data ? o.data : "", o.len, nullptr, &f, err, sizeof err) == 0) {
			mh_tro_point b[32];
			size_t nb = 0;
			for (size_t i = 0; i + 1 < size && nb < 32; i += 2) {
				b[nb] = (mh_tro_point){.t = J0 + (int64_t)nb * 600 + data[i], .ztd = 2.0 + data[i + 1] / 1000.0};
				nb++;
			}
			double x[3] = {4331297.348, 567555.639, 4633133.728};
			for (size_t s = 0; s < f.nsites && s < 4; s++) {
				mh_epn_comparaison c;
				if (mh_epn_comparer(b, nb, x, &f, s, J0 - 86400, J0 + 2 * 86400, &c) != 0)
					continue;
				if (c.n > MH_EPN_LIGNES_MAX || c.brut.n > c.n || c.reduit.n > c.n || c.sans_base > c.n ||
				    (c.brut.n && !(c.brut.min <= c.brut.max)) || c.demi_fenetre_s <= 0)
					__builtin_trap();
				for (size_t i = 0; i < c.n; i++)
					if (c.lignes[i].nbase > nb)
						__builtin_trap();
				mh_epn_liberer(&c);
			}
		}
		mh_tro_liberer(&f);
	}
	mh_buf_free(&o);
	return 0;
}
