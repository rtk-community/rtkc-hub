/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : vigie du VBS (src/vbs_vigie.c, propre au hub C).
 * Entrées extérieures : la valeur du réglage lue en base (clé « vbs:vigie ») ; le bloc « vbs: » du
 * caster (caster-vbs.yaml) ; la réponse de vbsd à « GET / » ; la règle et le
 * motif écrits par vbsd (sortie de `vbsd --decide`, déjà fuzzée en amont par fuzz_vbs pour la
 * lecture ligne à ligne), copiés et coupés par le hub.
 * Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; lecture déterministe ;
 * aucune valeur acceptée au-delà de MH_VBSV_REGLAGE_MAX octets ni avec un octet nul ; une valeur
 * refusée laisse le réglage inchangé ; un motif copié reste un préfixe du texte d'origine, coupé à
 * MH_VBSV_TEXTE_MAX octets au plus ; le cache rend ce qui y a été rangé.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "vbs_vigie.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	bool a = true, b = false;
	bool ok1 = mh_vbsv_reglage_lire(s, size, &a);
	bool ok2 = mh_vbsv_reglage_lire(s, size, &b);
	if (ok1 != ok2 || (ok1 && a != b) || (!ok1 && (!a || b)))
		abort();
	if (ok1 && (size > MH_VBSV_REGLAGE_MAX || memchr(s, '\0', size)))
		abort();

	mh_vbsv_fenetre f;
	if (mh_vbsv_fenetre_lire(s, size, &f)) {
		if (size > MH_VBSV_FENETRE_MAX || !(f.min_km >= 0 && f.min_km <= f.max_km) || strlen(f.host) >= sizeof f.host ||
		    (f.has_port && (f.port < 1 || f.port > 65535)))
			abort();
		mh_vbsv_repli r = mh_vbsv_repli_cause(true, true, f.min_km, &f, 1, 0);
		if (r != MH_VBSV_REPLI_REGLE)
			abort(); /* la borne basse est dans la fenêtre */
	} else if (f.has_min || f.has_max || f.host[0]) {
		abort();
	}
	(void)mh_vbsv_reponse_ntrip(s, size);

	/* Texte de vbsd : l'entrée jusqu'au premier octet nul, en règle, motif et nom de cellule. */
	char *t = malloc(size + 1);
	if (!t)
		return 0;
	if (size)
		memcpy(t, data, size);
	t[size] = 0;
	(void)mh_vbsv_regle_texte(t);
	mh_vbs_decision d = {0};
	d.tile = t;
	d.rule = t;
	d.reason = t;
	d.has_clat = d.has_clon = true;
	d.centre_lat = size ? (double)data[0] - 128.0 : 0.0;
	d.centre_lon = size > 1 ? (double)data[1] * 1.5 - 190.0 : 0.0;
	mh_vbsv_cell c;
	if (mh_vbsv_cell_from_decision(&d, &c) == 0) {
		size_t n = strlen(c.reason);
		if (n > MH_VBSV_TEXTE_MAX || strncmp(c.reason, t, n) != 0 || strlen(c.tile) > 64 || strlen(c.rule) > 16)
			abort();
		if (c.has_centre && (c.clat < -90.0 || c.clat > 90.0 || c.clon < -180.0 || c.clon > 180.0))
			abort();
		mh_vbsv_gen g = {{(int64_t)size}};
		double lat = c.has_centre ? c.clat : 0.0, lon = c.has_centre ? c.clon : 0.0;
		if (mh_vbsv_cache_put(mh_vbsv_cache_epoque(), lat, lon, &g, 1000, &c) == 0) {
			mh_vbsv_cell o;
			if (mh_vbsv_cache_get(lat, lon, &g, 1001, &o)) {
				if (strcmp(o.reason, c.reason) != 0 || strcmp(o.tile, c.tile) != 0)
					abort();
				mh_vbsv_cell_free(&o);
			}
		}
		uint64_t ep = mh_vbsv_cache_epoque();
		(void)mh_vbsv_cache_clear();
		if (mh_vbsv_cache_put(ep, lat, lon, &g, 1002, &c) < 0 || mh_vbsv_cache_count() != 0)
			abort(); /* époque d'avant le vidage : jamais rangée */
		mh_vbsv_cell_free(&c);
	} else if (t[0]) {
		abort(); /* un nom de cellule non vide est toujours copié */
	}
	free(t);
	return 0;
}
