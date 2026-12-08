/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : réglages de l'altimétrie et calcul de la hauteur (src/altimetrie.c, choix
 * automatique de src/geoide.c, Lambert-93 de src/relief.c ; propres au hub C). Entrées
 * extérieures : le corps du PUT /api/v1/altimetry/settings (administrateur), la valeur gardée en
 * base, la position et la GGA d'un rover.
 *
 * Premier octet : 0 corps JSON appliqué ; 1 valeur gardée relue ; 2 noms (fichier, dossier) ;
 * 3 position et hauteurs (réels bruts).
 * Propriétés : jamais de plantage ni de fuite ; des réglages acceptés se relisent à l'identique
 * depuis leur JSON ; un refus laisse les réglages inchangés ; un nom ou un dossier accepté ne sort
 * jamais du dossier racine ; une hauteur calculée depuis des nombres finis est finie.
 */
#include <jansson.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "altimetrie.h"
#include "geoide.h"
#include "relief.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static double reel(const uint8_t *p)
{
	double x;
	memcpy(&x, p, sizeof x);
	return x;
}

static void aller_retour(const mh_alt_reglages *r)
{
	json_t *j = mh_alt_json(r);
	if (!j)
		return;
	char *t = json_dumps(j, JSON_COMPACT);
	json_decref(j);
	if (!t)
		return;
	mh_alt_reglages r2;
	if (mh_alt_lire(t, strlen(t), &r2) != 0 || !mh_alt_egal(r, &r2))
		abort();
	free(t);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	uint8_t mode = data[0] % 4;
	const char *s = (const char *)data + 1;
	size_t n = size - 1;
	mh_alt_reglages d, r;
	mh_alt_defaut(&d);
	if (mode == 0) {
		json_t *o = json_loadb(s, n, JSON_DECODE_ANY | JSON_REJECT_DUPLICATES, nullptr);
		if (!o)
			return 0;
		r = d;
		char err[200];
		if (mh_alt_appliquer(o, &r, err, sizeof err) == 0)
			aller_retour(&r);
		else if (!mh_alt_egal(&r, &d) || !err[0])
			abort();
		json_decref(o);
	} else if (mode == 1) {
		if (mh_alt_lire(s, n, &r) == 0)
			aller_retour(&r);
		else if (!mh_alt_egal(&r, &d))
			abort();
	} else if (mode == 2) {
		if (mh_gd_nom_ok(s, n) && (memchr(s, '/', n) || n == 0 || s[0] == '.'))
			abort();
		if (mh_alt_dossier_ok(s, n)) {
			if (n == 0 || s[0] == '/' || s[n - 1] == '/' || memchr(s, '\0', n))
				abort();
			for (size_t i = 0; i + 1 < n; i++)
				if (s[i] == '.' && s[i + 1] == '.' && (i == 0 || s[i - 1] == '/') && (i + 2 == n || s[i + 2] == '/'))
					abort();
		}
		(void)mh_gd_id_lire(s, n);
		(void)mh_rel_lire(s, n);
	} else if (n >= 40) {
		const uint8_t *p = data + 1;
		double lat = reel(p), lon = reel(p + 8), alt = reel(p + 16), sep = reel(p + 24), sol = reel(p + 32);
		for (int k = 0; k < 3; k++)
			if (mh_gd_auto_choix(lat, lon, nullptr, nullptr, k) >= MH_GD_N)
				abort();
		double x, y;
		if (mh_lambert93(lat, lon, &x, &y) && (!isfinite(x) || !isfinite(y)))
			abort();
		mh_alt_plan pl;
		mh_alt_planifier(p[0] % 5, p[1] & 1, sep, (mh_alt_datum)(p[2] % 4), &pl);
		if (!pl.base)
			abort();
		double h = mh_alt_hauteur(&pl, alt, sep, sol, 40.0, 45.0);
		if (isfinite(alt) && isfinite(sep) && isfinite(sol) && fabs(alt) < 1e300 && fabs(sep) < 1e300 &&
		    fabs(sol) < 1e300 && !isfinite(h))
			abort();
	}
	return 0;
}
