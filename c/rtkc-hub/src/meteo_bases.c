/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* « Bases couvertes » : partie pure (voir meteo_bases.h). */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "meteo_bases.h"

uint32_t mh_mbases_cases_max(uint32_t quota_jour)
{
	/* Entiers seulement : 0,9 × quota en virgule flottante peut tomber juste sous un entier. */
	return (uint32_t)((uint64_t)quota_jour * 9 * MH_MBASES_CADENCE_S / (10 * 86400));
}

uint64_t mh_mbases_appels_jour(size_t cases)
{
	return (uint64_t)cases * (86400 / MH_MBASES_CADENCE_S);
}

static int ordre(const mh_meteo_cellule *a, const mh_meteo_cellule *b)
{
	if (a->lat_cd != b->lat_cd)
		return a->lat_cd < b->lat_cd ? -1 : 1;
	if (a->lon_cd != b->lon_cd)
		return a->lon_cd < b->lon_cd ? -1 : 1;
	return 0;
}

static int par_cellule(const void *a, const void *b)
{
	return ordre(a, b);
}

static int par_case(const void *a, const void *b)
{
	const mh_mbases_case *x = a, *y = b;
	return ordre(&x->c, &y->c);
}

static int par_besoin(const void *a, const void *b)
{
	const mh_mbases_case *x = a, *y = b;
	if (x->bases != y->bases)
		return x->bases > y->bases ? -1 : 1;
	return ordre(&x->c, &y->c);
}

int mh_mbases_cases(mh_meteo_cellule *cel, size_t n, uint32_t max, mh_mbases_case **out, size_t *no)
{
	*out = nullptr;
	*no = 0;
	if (n == 0)
		return 0;
	mh_mbases_case *v = calloc(n, sizeof *v);
	if (!v)
		return -1;
	qsort(cel, n, sizeof *cel, par_cellule);
	size_t k = 0;
	for (size_t i = 0; i < n; i++) {
		if (k == 0 || ordre(&v[k - 1].c, &cel[i]) != 0)
			v[k++].c = cel[i];
		v[k - 1].bases++;
	}
	qsort(v, k, sizeof *v, par_besoin);
	for (size_t i = 0; i < k && i < max; i++)
		v[i].servie = true;
	qsort(v, k, sizeof *v, par_case);
	*out = v;
	*no = k;
	return 0;
}

const mh_mbases_case *mh_mbases_trouver(const mh_mbases_case *v, size_t n, const mh_meteo_cellule *c)
{
	if (n == 0)
		return nullptr;
	const mh_mbases_case cle = {.c = *c};
	return bsearch(&cle, v, n, sizeof *v, par_case);
}

int mh_mbases_courriel(uint64_t bases, const char *url, mh_buf *objet, mh_buf *corps)
{
	char n[32];
	snprintf(n, sizeof n, "%" PRIu64, bases);
	bool pl = bases > 1;
	mh_buf_puts(objet, "[Hub de RTK Community] météo de vos bases : votre accord est demandé");
	mh_buf_putc(objet, 0);
	mh_buf_puts(corps, "Bonjour,\n\nCe hub peut donner la météo d'un modèle (pression, température, humidité) pour les bases du "
			   "réseau. Une base n'est interrogée que si son propriétaire a donné son accord.\n\n");
	mh_buf_puts(corps, "Vous avez ");
	mh_buf_puts(corps, n);
	mh_buf_puts(corps, pl ? " bases sans accord." : " base sans accord.");
	mh_buf_puts(corps, " Ce courriel n'est pas un accord : sans geste de votre part, rien ne change et rien n'est envoyé "
			   "pour vos bases.\n\nPour lire ce qui serait envoyé, puis donner votre accord ou non, ouvrez la page "
			   "Bases :\n");
	if (url && *url) {
		size_t l = strlen(url);
		while (l > 0 && url[l - 1] == '/')
			l--;
		mh_buf_put(corps, url, l);
		mh_buf_puts(corps, "/vigie/bases.html\n");
	} else {
		mh_buf_puts(corps, "(adresse du hub), rubrique Bases\n");
	}
	mh_buf_puts(corps, "\nVous pourrez retirer votre accord à tout moment. Ce message vous est envoyé parce que vous êtes "
			   "propriétaire d'au moins une base dans le Hub de RTK Community ; il ne sera pas répété avant 7 jours.\n");
	mh_buf_putc(corps, 0);
	return mh_buf_failed(objet) || mh_buf_failed(corps) ? -1 : 0;
}
