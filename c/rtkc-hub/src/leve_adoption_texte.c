/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture d'un résultat de levé et textes de la décision : voir leve_adoption_texte.h. */
#include "leve_adoption_texte.h"

#include <math.h>
#include <stdio.h>

static bool trois(const json_t *a, double v[3])
{
	if (!json_is_array(a) || json_array_size(a) != 3)
		return false;
	for (size_t i = 0; i < 3; i++) {
		const json_t *x = json_array_get(a, i);
		if (!json_is_number(x))
			return false;
		v[i] = json_number_value(x);
	}
	return true;
}

mh_leve_qualite mh_leve_lire(const json_t *result)
{
	mh_leve_qualite q = {0};
	double v[3];
	if (trois(json_object_get(result, "check_ge_minus_g_enu"), v)) {
		q.controle = true;
		q.ecart_plan_m = hypot(v[0], v[1]);
		q.ecart_haut_m = fabs(v[2]);
	}
	/* Un écart-type négatif n'a pas de sens : il reste négatif, donc absent pour la décision. */
	if (trois(json_object_get(result, "sigma_enu"), v)) {
		q.sigma = v[0] >= 0.0 && v[1] >= 0.0;
		q.sigma_plan_m = hypot(v[0], v[1]);
		q.sigma_haut_m = v[2];
	}
	const json_t *f = json_object_get(result, "fixed"), *n = json_object_get(result, "solutions");
	if (json_is_number(f) && json_is_number(n)) {
		q.epoques = true;
		q.fixees = json_number_value(f);
		q.total = json_number_value(n);
	}
	return q;
}

/* « 3,42 cm » sous 1 m, « 40,27 m » au-delà ; virgule en français. */
static void longueur(double m, bool en, char out[48])
{
	if (m >= 1e6)
		snprintf(out, 48, "%s", en ? "more than 1000 km" : "plus de 1000 km");
	else if (m < 1.0)
		snprintf(out, 48, "%.2f cm", m * 100.0);
	else
		snprintf(out, 48, "%.2f m", m);
	if (!en)
		for (char *p = out; *p; p++)
			if (*p == '.')
				*p = ',';
}

void mh_leve_texte(const mh_leve_qualite *q, const mh_leve_decision *d, bool en, mh_buf *out)
{
	char a[48], b[48], c[48], e[48];
	longueur(q->ecart_plan_m, en, a);
	longueur(q->ecart_haut_m, en, b);
	longueur(q->sigma_plan_m, en, c);
	longueur(q->sigma_haut_m, en, e);
	for (size_t i = 0; i < d->n; i++) {
		mh_leve_raison r = d->raisons[i];
		if (i)
			mh_buf_puts(out, en ? "; " : " ; ");
		switch (r) {
		case MH_LEVE_ECART_REFUS:
		case MH_LEVE_ECART:
			mh_buf_putf(out,
				    en ? "the two computations (GPS + Galileo, and GPS only) differ by %s horizontally and %s "
					 "in height"
				       : "les deux calculs (GPS + Galileo, et GPS seul) s'écartent de %s en plan et de %s en "
					 "hauteur",
				    a, b);
			break;
		case MH_LEVE_SIGMA_REFUS:
		case MH_LEVE_SIGMA:
			mh_buf_putf(out,
				    en ? "the estimated precision is %s horizontally and %s in height"
				       : "la précision estimée est de %s en plan et de %s en hauteur",
				    c, e);
			break;
		case MH_LEVE_SANS_CONTROLE:
			mh_buf_puts(out, en ? "no second computation could check the position"
					    : "aucun second calcul n'a pu contrôler la position");
			break;
		case MH_LEVE_PEU_FIXEES:
			mh_buf_putf(out,
				    en ? "only %.0f of %.0f epochs are fixed" : "seulement %.0f époques fixées sur %.0f",
				    q->fixees, q->total);
			break;
		case MH_LEVE_FIXEES_INCONNUES:
			mh_buf_puts(out, en ? "the share of fixed epochs is unknown" : "la part d'époques fixées n'est pas connue");
			break;
		case MH_LEVE_SANS_SIGMA:
			mh_buf_puts(out, en ? "the estimated precision is unknown" : "la précision estimée n'est pas connue");
			break;
		case MH_LEVE_N_RAISONS: break;
		}
		/* La limite dépassée, dans les mêmes mots pour l'écart et la précision estimée. */
		if (r == MH_LEVE_ECART_REFUS || r == MH_LEVE_SIGMA_REFUS)
			mh_buf_puts(out, en ? " (limit: 5 cm)" : " (limite : 5 cm)");
		else if (r == MH_LEVE_ECART || r == MH_LEVE_SIGMA)
			mh_buf_puts(out, en ? " (expected: 1 cm and 2 cm)" : " (attendu : 1 cm et 2 cm)");
		else if (r == MH_LEVE_PEU_FIXEES)
			mh_buf_puts(out, en ? " (expected: 80%)" : " (attendu : 80 %)");
	}
}

json_t *mh_leve_avis(const mh_leve_qualite *q, const mh_leve_decision *d)
{
	json_t *codes = json_array(), *avis = nullptr;
	mh_buf fr, en;
	mh_buf_init(&fr, 0);
	mh_buf_init(&en, 0);
	mh_leve_texte(q, d, false, &fr);
	mh_leve_texte(q, d, true, &en);
	bool ok = codes && !mh_buf_failed(&fr) && !mh_buf_failed(&en);
	for (size_t i = 0; ok && i < d->n; i++)
		ok = json_array_append_new(codes, json_string(mh_leve_raison_code(d->raisons[i]))) == 0;
	if (ok)
		avis = json_pack("{s:s, s:O, s:s, s:s}", "verdict", mh_leve_verdict_code(d->verdict), "reasons", codes, "fr",
				 fr.data ? fr.data : "", "en", en.data ? en.data : "");
	json_decref(codes);
	mh_buf_free(&fr);
	mh_buf_free(&en);
	return avis;
}
