/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fuzzing du moteur de correction automatique de la position de référence (src/position_auto.c) :
 * réglages, contexte et points (heures et réels quelconques : non finis, dénormalisés, énormes)
 * tirés des octets. Ni plantage ni comportement indéfini, et trois garanties tenues quelle que soit
 * l'entrée : une correction n'accompagne que l'action « corriger », des réglages invalides ne
 * corrigent jamais, et une correction décidée est toujours finie.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "position_auto.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

typedef struct {
	const uint8_t *d;
	size_t n;
} flux;

static uint64_t u64(flux *f)
{
	uint64_t v = 0;
	size_t k = f->n < 8 ? f->n : 8;
	memcpy(&v, f->d, k);
	f->d += k;
	f->n -= k;
	return v;
}

static uint8_t u8(flux *f)
{
	if (!f->n)
		return 0;
	f->n--;
	return *f->d++;
}

/* a - b sans débordement signé (le résultat fait le tour). */
static int64_t moins(int64_t a, uint64_t b)
{
	return (int64_t)((uint64_t)a - b);
}

/* Un réel : valeur ordinaire (centimètres) ou bits quelconques. */
static double reel(flux *f, bool brut)
{
	uint64_t b = u64(f);
	double v;
	if (brut)
		memcpy(&v, &b, 8);
	else
		v = (double)(int16_t)(b & 0xFFFF) / 10000.0;
	return v;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	flux f = {data, size};
	uint8_t mode = u8(&f);
	mh_pa_reglages r;
	mh_pa_reglages_defaut(&r);
	if (mode & 1) {
		double *reels[13] = {&r.seuil_plan_m,	   &r.seuil_haut_m,	 &r.seuil_saut_m,      &r.niveau_plan_m,
				     &r.niveau_haut_m,	   &r.dispersion_plan_m, &r.dispersion_haut_m, &r.glissement_plan_m,
				     &r.glissement_haut_m, &r.accord_plan_m,	 &r.accord_haut_m,     &r.plafond_m,
				     &r.plafond_depart_m};
		for (size_t i = 0; i < 13; i++)
			*reels[i] = reel(&f, mode & 2);
		uint32_t *entiers[8] = {&r.points_jour0, &r.points_jour,  &r.trou_max_h,	  &r.jours_saut,
					&r.jours_depart, &r.jours_derive, &r.max_corrections_90j, &r.points_controle};
		for (size_t i = 0; i < 8; i++)
			*entiers[i] = (mode & 4) ? (uint32_t)u64(&f) : u8(&f) % 30;
		r.delai_h = (mode & 4) ? (int64_t)u64(&f) : u8(&f) * 40;
	}
	uint8_t drapeaux = u8(&f), options = u8(&f);
	mh_pa_contexte ctx = {
		.maintenant_h = (options & 1) ? (int64_t)u64(&f) : 495000,
		.a_derniere_correction = options & 2,
		.corrections_90j = u8(&f) % 4,
		.a_precedent = options & 4,
		.suspendu = drapeaux & 1,
		.changement_declare = drapeaux & 2,
		.antenne_changee = drapeaux & 4,
		.repere_douteux = drapeaux & 8,
		.qualite_degradee = drapeaux & 16,
		.base_isolee = drapeaux & 32,
		.mode_commun = drapeaux & 64,
		.mise_en_service = drapeaux & 128,
	};
	ctx.derniere_correction_h = (options & 8) ? (int64_t)u64(&f) : moins(ctx.maintenant_h, u8(&f) * 2u);
	for (size_t k = 0; k < 3; k++)
		ctx.precedent[k] = reel(&f, options & 16);

	/* Points : ce qui reste, partagé entre le réseau et le contrôle. */
	static mh_pa_point pts[2][700];
	size_t n[2] = {0, 0};
	while (f.n >= 4 && n[0] < 700 && n[1] < 700) {
		uint8_t c = u8(&f);
		size_t s = (c & 1) && (options & 32);
		mh_pa_point *p = &pts[s][n[s]++];
		/* Âge court (le cas utile) ou heure quelconque. */
		p->h = (c & 2) ? (int64_t)u64(&f) : moins(ctx.maintenant_h, u8(&f) + ((c & 4) ? 256u : 0u));
		bool brut = c & 8;
		p->e = reel(&f, brut);
		p->n = reel(&f, brut);
		p->u = reel(&f, brut);
		/* Paliers : le même point répété sur les heures suivantes (séries longues en peu d'octets). */
		for (unsigned rep = c >> 4; rep && n[s] < 700 && !(c & 2); rep--) {
			pts[s][n[s]] = *p;
			pts[s][n[s]].h = moins(p->h, rep);
			n[s]++;
		}
	}
	mh_pa_decision d;
	mh_pa_decider(pts[0], n[0], pts[1], n[1], &ctx, &r, &d);
	if (d.a_correction != (d.action == MH_PA_CORRIGER))
		abort();
	if (!mh_pa_reglages_valides(&r) && (d.action != MH_PA_OBSERVER || d.motif != MH_PA_M_REGLAGES_INVALIDES))
		abort();
	if (d.a_correction && !(isfinite(d.correction[0]) && isfinite(d.correction[1]) && isfinite(d.correction[2])))
		abort();
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_pa_resume(&d, &ctx, &r, &b);
	mh_pa_cause_texte(&d, &b);
	if (!b.len)
		abort();
	mh_buf_free(&b);
	if (d.a_correction) {
		static const double france[3] = {4433469.9, 362672.7, 4556211.6};
		double p[3];
		mh_pa_nouvelle_position((options & 64) ? ctx.precedent : france, d.correction, p);
		(void)p;
	}
	return 0;
}
