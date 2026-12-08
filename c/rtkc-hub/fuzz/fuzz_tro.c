/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture SINEX-TRO (src/tro.c) : fichier quelconque (les produits publics de référence sont des
 * entrées extérieures). Rien ne doit planter ; un fichier accepté a des sites et des lignes
 * cohérents (rang de site valide, valeurs finies), et le filtre d'un site n'en garde jamais plus.
 * Puis écriture : les octets servent aussi de points (instant, ZTD, satellites), le fichier écrit
 * doit se relire avec autant de lignes que de points gardés, aux mêmes instants.
 */
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "tro.h"

static void verifier(const mh_tro_fichier *f)
{
	for (size_t i = 0; i < f->nlignes; i++) {
		const mh_tro_ligne *l = &f->lignes[i];
		if (l->site >= f->nsites || (l->a_ztd && !isfinite(l->ztd)) || (l->a_sigma && !isfinite(l->sigma)))
			__builtin_trap();
	}
	for (size_t i = 0; i < f->nsites; i++)
		if (strlen(f->sites[i].code) > 9)
			__builtin_trap();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	mh_tro_fichier f, g;
	char err[256];
	int r = mh_tro_lire(s, size, nullptr, &f, err, sizeof err);
	if (r == 0) {
		verifier(&f);
		if (f.nsites > 0) {
			char site[10];
			memcpy(site, f.sites[0].code, sizeof site);
			if (mh_tro_lire(s, size, site, &g, err, sizeof err) != 0 || g.nlignes > f.nlignes)
				__builtin_trap();
			verifier(&g);
			mh_tro_liberer(&g);
		}
	} else if (f.nlignes || f.nsites || f.lignes || f.sites) {
		__builtin_trap();
	}
	mh_tro_liberer(&f);

	/* écriture puis relecture : 12 octets par point */
	size_t n = size / 12 > 2000 ? 2000 : size / 12;
	static mh_tro_point p[2000];
	int64_t jour = 1797206400LL, t = jour;
	for (size_t i = 0; i < n; i++) {
		uint32_t a, b, c;
		memcpy(&a, data + 12 * i, 4);
		memcpy(&b, data + 12 * i + 4, 4);
		memcpy(&c, data + 12 * i + 8, 4);
		t += 1 + a % 120;
		p[i].t = t;
		p[i].ztd = (double)b / 1e6 - 100.0;
		p[i].nsat = (int32_t)(c % 200) - 1;
	}
	mh_tro_meta m = {.agence = "MLP", .site = "FUZZ00XXX", .jour = jour, .cree = jour, .echantillon_s = 30,
			 .a_position = size % 2 == 0, .xyz = {4201000.0, 177000.0, 4779000.0}};
	mh_buf b;
	mh_buf_init(&b, 1 << 22);
	if (mh_tro_ecrire(&m, p, n, &b) != 0)
		__builtin_trap();
	size_t gardes = 0;
	for (size_t i = 0; i < n; i++)
		gardes += p[i].t <= jour + 86400 && p[i].ztd > 0;
	if (mh_tro_lire(b.data, b.len, nullptr, &f, err, sizeof err) != 0 || f.nlignes != gardes)
		__builtin_trap();
	for (size_t i = 0, j = 0; i < n && j < f.nlignes; i++) {
		if (p[i].t > jour + 86400 || !(p[i].ztd > 0))
			continue;
		const mh_tro_ligne *l = &f.lignes[j++];
		if (l->t != p[i].t || !l->a_ztd || fabs(l->ztd - p[i].ztd) > 0.0000501)
			__builtin_trap();
	}
	mh_tro_liberer(&f);
	mh_buf_free(&b);
	return 0;
}
