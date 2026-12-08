/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Textes légaux (src/legal.c) : brouillon quelconque contrôlé, rempli (avec des valeurs tirées de
 * l'entrée), rendu par markdown.c puis contrôlé ; valeur de case quelconque contrôlée pour chaque
 * case. Rien ne doit planter, et un texte accepté ne doit donner qu'un HTML sans image ni lien
 * hors des préfixes permis, ou être refusé par mh_legal_html_refus.
 */
#include <stdint.h>
#include <string.h>

#include "legal.h"
#include "markdown.h"

static const char *val(void *ctx, const mh_legal_case *c)
{
	const char *v = ctx;
	return c->cle[0] < 'm' ? v : nullptr;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	const char *s = (const char *)data;
	for (size_t i = 0; i < mh_legal_cases_n; i++)
		(void)mh_legal_valeur_refus(&mh_legal_cases[i], s, size);
	(void)mh_legal_texte_refus(s, size);
	/* Valeur des cases : la première ligne de l'entrée, si elle est recevable. */
	char v[MH_LEGAL_VALEUR_MAX + 1] = "";
	size_t vl = 0;
	while (vl < size && vl < MH_LEGAL_VALEUR_MAX && s[vl] != '\n')
		vl++;
	memcpy(v, s, vl);
	v[vl] = '\0';
	if (mh_legal_valeur_refus(&mh_legal_cases[0], v, vl) != nullptr)
		v[0] = '\0';
	mh_buf r, h;
	mh_buf_init(&r, (size_t)1024 * 1024);
	mh_buf_init(&h, (size_t)4 * 1024 * 1024);
	mh_legal_bilan b;
	if (mh_legal_remplir(s, size, (size & 1) ? "en" : "fr", val, v, &r, &b) == 0 &&
	    mh_markdown_html(r.data ? r.data : "", r.len, &h) == 0)
		(void)mh_legal_html_refus(h.data ? h.data : "", h.len);
	(void)mh_legal_html_refus(s, size);
	mh_buf_free(&r);
	mh_buf_free(&h);
	return 0;
}
