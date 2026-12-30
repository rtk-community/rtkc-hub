/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Décision d'adoption d'un levé absolu : voir leve_adoption.h. */
#include "leve_adoption.h"

static void ajouter(mh_leve_decision *d, mh_leve_raison r, mh_leve_verdict v)
{
	d->raisons[d->n++] = r;
	if (v > d->verdict)
		d->verdict = v;
}

/* Ni négative ni NaN. */
static bool mesure(double v)
{
	return v >= 0.0;
}

mh_leve_decision mh_leve_juger(const mh_leve_qualite *q)
{
	mh_leve_decision d = {.verdict = MH_LEVE_ACCEPTE};
	/* Deux calculs exactement égaux n'en font qu'un : récepteur sans Galileo, mesures toutes GPS. */
	bool controle = q->controle && mesure(q->ecart_plan_m) && mesure(q->ecart_haut_m) &&
			(q->ecart_plan_m > 0.0 || q->ecart_haut_m > 0.0);
	bool sigma = q->sigma && mesure(q->sigma_plan_m) && mesure(q->sigma_haut_m);
	bool epoques = q->epoques && mesure(q->fixees) && q->total > 0.0 && q->fixees <= q->total;
	bool ecart_refus = controle && (q->ecart_plan_m > MH_LEVE_REFUS_M || q->ecart_haut_m > MH_LEVE_REFUS_M);
	bool sigma_refus = sigma && (q->sigma_plan_m > MH_LEVE_REFUS_M || q->sigma_haut_m > MH_LEVE_REFUS_M);

	if (ecart_refus)
		ajouter(&d, MH_LEVE_ECART_REFUS, MH_LEVE_REFUSE);
	if (sigma_refus)
		ajouter(&d, MH_LEVE_SIGMA_REFUS, MH_LEVE_REFUSE);
	if (controle && !ecart_refus &&
	    (q->ecart_plan_m > MH_LEVE_PLAN_ATTENDU_M || q->ecart_haut_m > MH_LEVE_HAUT_ATTENDU_M))
		ajouter(&d, MH_LEVE_ECART, MH_LEVE_A_CONFIRMER);
	if (!controle)
		ajouter(&d, MH_LEVE_SANS_CONTROLE, MH_LEVE_A_CONFIRMER);
	if (!epoques)
		ajouter(&d, MH_LEVE_FIXEES_INCONNUES, MH_LEVE_A_CONFIRMER);
	else if (!(q->fixees / q->total >= MH_LEVE_PART_FIXEE)) /* infini sur infini : NaN, à confirmer */
		ajouter(&d, MH_LEVE_PEU_FIXEES, MH_LEVE_A_CONFIRMER);
	if (sigma && !sigma_refus &&
	    (q->sigma_plan_m > MH_LEVE_PLAN_ATTENDU_M || q->sigma_haut_m > MH_LEVE_HAUT_ATTENDU_M))
		ajouter(&d, MH_LEVE_SIGMA, MH_LEVE_A_CONFIRMER);
	if (!sigma)
		ajouter(&d, MH_LEVE_SANS_SIGMA, MH_LEVE_A_CONFIRMER);
	return d;
}

const char *mh_leve_verdict_code(mh_leve_verdict v)
{
	return v == MH_LEVE_ACCEPTE ? "ok" : v == MH_LEVE_A_CONFIRMER ? "confirm" : "refused";
}

const char *mh_leve_raison_code(mh_leve_raison r)
{
	switch (r) {
	case MH_LEVE_ECART_REFUS: return "solutions_disagree";
	case MH_LEVE_SIGMA_REFUS: return "sigma_too_high";
	case MH_LEVE_ECART: return "solutions_differ";
	case MH_LEVE_SANS_CONTROLE: return "check_missing";
	case MH_LEVE_PEU_FIXEES: return "few_fixed";
	case MH_LEVE_FIXEES_INCONNUES: return "fixed_unknown";
	case MH_LEVE_SIGMA: return "sigma_high";
	case MH_LEVE_SANS_SIGMA: return "sigma_missing";
	case MH_LEVE_N_RAISONS: break;
	}
	return "unknown";
}
