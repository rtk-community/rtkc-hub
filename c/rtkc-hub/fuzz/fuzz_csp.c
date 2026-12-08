/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : relevé de ce qu'une page HTML porte en ligne (src/csp.c, mh_csp_scan) et
 * politique qui en découle, sur une entrée arbitraire (les pages sont lues dans des fichiers au
 * démarrage). Propriétés : jamais de plantage, de lecture hors de l'entrée ni de fuite ; bornes
 * tenues ; résultat déterministe ; chaque source est une empreinte bien formée ; aucune politique
 * ne porte 'unsafe-eval', ni 'unsafe-inline' hors de style-src-attr, ni retour à la ligne.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "csp.h"

#include "mh_common.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void source(const char *s)
{
	if (strlen(s) != 53 || strncmp(s, "'sha256-", 8) != 0 || s[51] != '=' || s[52] != '\'')
		abort();
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	/* Copie de la taille exacte : une lecture au-delà de l'entrée est vue par l'assainisseur. */
	char *html = malloc(size ? size : 1);
	if (!html)
		return 0;
	if (size)
		memcpy(html, data, size);
	static mh_csp_page a, b;
	mh_csp_scan(html, size, &a);
	mh_csp_scan(html, size, &b);
	if (memcmp(&a, &b, sizeof a) != 0)
		abort();
	if (a.n_scripts > MH_CSP_MAX_BLOCS || a.n_styles > MH_CSP_MAX_BLOCS || a.n_attrs > MH_CSP_MAX_ATTRS ||
	    a.n_gestionnaires > MH_CSP_MAX_GEST)
		abort();
	for (size_t i = 0; i < a.n_scripts; i++)
		source(a.scripts[i]);
	for (size_t i = 0; i < a.n_styles; i++)
		source(a.styles[i]);
	for (size_t i = 0; i < a.n_attrs; i++)
		source(a.attrs[i]);
	for (size_t i = 0; i < a.n_gestionnaires; i++)
		source(a.gestionnaires[i]);
	for (int p = 0; p < MH_CSP_NPROFILS; p++) {
		char avis[64];
		char *s = mh_csp_pour((mh_csp_profil)p, html, size, avis, sizeof avis);
		if (!s)
			continue;
		if (strncmp(s, "default-src 'none'", 18) != 0 || strstr(s, "'unsafe-eval'") || strchr(s, '\r') || strchr(s, '\n'))
			abort();
		if ((strstr(s, "wasm") != nullptr) != (p == MH_CSP_PAGE_WASM))
			abort();
		for (const char *u = strstr(s, "'unsafe-inline'"); u; u = strstr(u + 1, "'unsafe-inline'"))
			if (u - s < 17 || strncmp(u - 17, "; style-src-attr ", 17) != 0)
				abort();
		free(s);
	}
	free(html);
	return 0;
}
