/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : zones de vbsd (src/vbs_zones.c, propre au hub C).
 * Entrées extérieures : le fichier de zones (zones.txt et sa copie en service, dossiers partagés
 * avec le conteneur de vbsd), le réglage en base (clé « vbs:zones », relu par le même chemin
 * que le fichier), les noms de tuiles et la première ligne de « vbsd --decide ».
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture
 * déterministe ; un fichier accepté respecte les bornes de la fiche (1 à 64 zones, surface 25 à
 * 2500, 3 à 256 sommets, latitudes et longitudes bornées) ; écrit puis relu, il est toujours
 * accepté et donne le même texte (coordonnées arrondies à 7 décimales dès la lecture), et ses zones
 * repassées par le JSON aussi ; un refus laisse les zones vides.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_zones.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	char err[512];
	mh_vbsz_zones z, z2;
	int r1 = mh_vbsz_lire(s, size, &z, err, sizeof err);
	int r2 = mh_vbsz_lire(s, size, &z2, err, sizeof err);
	if (r1 != r2 || (r1 == 0 && z.n != z2.n) || (r1 != 0 && (z.n || z.v)))
		abort();
	mh_vbsz_free(&z2);
	if (r1 == 0) {
		if (z.n < 1 || z.n > MH_VBSZ_ZONES_MAX)
			abort();
		for (size_t i = 0; i < z.n; i++) {
			const mh_vbsz_zone *c = &z.v[i];
			if (c->surface < MH_VBSZ_SURFACE_MIN || c->surface > MH_VBSZ_SURFACE_MAX || !c->nom[0] ||
			    (c->polygone && (c->n < 3 || c->n > MH_VBSZ_SOMMETS_MAX)) || (!c->polygone && c->n != 2))
				abort();
			for (size_t j = 0; j < c->n; j++)
				if (!(c->lat[j] >= -80 && c->lat[j] <= 80 && c->lon[j] >= -180 && c->lon[j] <= 180))
					abort();
		}
		char *t = mh_vbsz_texte(&z);
		int rt = t ? mh_vbsz_lire(t, strlen(t), &z2, err, sizeof err) : 0;
		if (t && rt != 0)
			abort(); /* coordonnées déjà arrondies à la lecture : le texte écrit est toujours relu */
		if (t) {
			char *t2 = mh_vbsz_texte(&z2);
			json_t *j = mh_vbsz_json(&z2);
			mh_vbsz_zones z3;
			if (t2 && strcmp(t, t2))
				abort();
			if (j && mh_vbsz_depuis_json(j, &z3, err, sizeof err) == 0) {
				char *t3 = mh_vbsz_texte(&z3);
				if (t3 && t2 && strcmp(t2, t3))
					abort();
				free(t3);
				mh_vbsz_free(&z3);
			} else if (j) {
				abort();
			}
			json_decref(j);
			free(t2);
			mh_vbsz_free(&z2);
		}
		free(t);
	}
	mh_vbsz_free(&z);

	char nom[80];
	size_t n = size < sizeof nom - 1 ? size : sizeof nom - 1;
	memcpy(nom, s, n);
	nom[n] = '\0';
	mh_vbsz_tuile tu;
	if (mh_vbsz_tuile_lire(nom, &tu) && (!tu.nom[0] || tu.surface < MH_VBSZ_SURFACE_MIN || tu.surface > MH_VBSZ_SURFACE_MAX))
		abort();
	if (mh_vbsz_decide_zone(s, size, &tu) && (!tu.nom[0] || tu.surface < MH_VBSZ_SURFACE_MIN))
		abort();
	return 0;
}
