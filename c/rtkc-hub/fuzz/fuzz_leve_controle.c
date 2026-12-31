/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : fichiers d'un levé lus par la règle N (src/leve_controle.c). Le premier octet choisit : RINEX,
 * flux RTCM, SP3, horloges, biais, liste de jours, table d'antennes.
 * Propriétés : jamais de plantage, quelle que soit la coupure ; parts de 0 à 1 ; un produit sans date lisible n'est
 * jamais celui d'un jour donné ; une liste de jours écrite se relit à l'identique ; un fichier quelconque ne suffit
 * jamais à faire accepter un levé.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "leve_controle.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

static void exiger(bool ok)
{
	if (!ok)
		abort();
}

static void rinex(const char *t, size_t n, mh_leve_mesures *m)
{
	mh_leve_materiel mat = {0};
	mh_leve_materiel_rinex(&mat, t, n / 2);
	mh_leve_materiel_rinex(&mat, t, n);
	exiger(strlen(mat.antenne) < sizeof mat.antenne && mh_leve_meme_antenne(mat.antenne, mat.antenne));
	ge_rinex_obs r = {0};
	ge_string e = {0};
	if (ge_parse_rinex_obs(t, n, &r, &e) == GC_OK) {
		mh_leve_compte c = {.max = 2880};
		if (r.n_epochs)
			c.debut = r.epochs[0].t;
		for (size_t i = 0; i < r.n_epochs; i++)
			exiger(mh_leve_compter(&c, &r.epochs[i]) == 0);
		mh_leve_compte_bilan(&c, m);
		exiger(m->part_5gps >= 0 && m->part_5gps <= 1 && m->part_4gal == 0 && m->epoques <= 2880 && m->trou_h >= 0 && m->trou_h < 24);
		mh_leve_compte_free(&c);
		ge_rinex_obs_free(&r);
	}
	ge_string_free(&e);
	m->changement = mat.change ? MH_LEVE_OUI : MH_LEVE_NON;
}

static void produit(mh_leve_genre g, const char *t, size_t n, mh_leve_jours *j, mh_leve_famille *f)
{
	mh_leve_produit p = {0};
	/* Couverture : jamais avant le début demandé, et « couvert » veut dire atteint. */
	double jusqu_a;
	if (mh_leve_produit_couvre(g, t, n, 1.79e9, 1.79e9 + 86400.0, &jusqu_a) && jusqu_a < 1.79e9 + 86400.0 - MH_LEVE_PRODUIT_PAS_S)
		abort();
	if (!(jusqu_a >= 1.79e9))
		abort();
	mh_leve_produit_lire(&p, g, t, n);
	mh_leve_produit_bilan(&p, j, f);
	exiger(!j->sans_objet && (j->n == 0) == p.illisible);
	mh_leve_produit_lire(&p, g, t, n);
	mh_leve_jours k;
	mh_leve_produit_bilan(&p, &k, f);
	exiger(k.n == j->n);
	char s[512];
	mh_leve_jours_ecrire(j, s, sizeof s);
	if (j->n <= MH_LEVE_JOURS_MAX)
		exiger(mh_leve_jours_lire(s, &k) && k.n == j->n && !memcmp(k.j, j->j, k.n * sizeof k.j[0]));
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	const char *t = (const char *)data + 1;
	size_t n = size - 1;
	mh_leve_mesures m = mh_leve_mesures_vides();
	mh_leve_jours j;
	switch (data[0] % 7) {
	case 0: rinex(t, n, &m); break;
	case 1: {
		mh_leve_materiel mat = {0};
		exiger(mh_leve_materiel_rtcm(&mat, data + 1, n) == 0);
		exiger(strlen(mat.antenne) < sizeof mat.antenne);
		break;
	}
	case 2: produit(MH_LEVE_SP3, t, n, &m.jour_orbites, &m.famille_orbites); break;
	case 3: produit(MH_LEVE_CLK, t, n, &m.jour_horloges, &m.famille_horloges); break;
	case 4: produit(MH_LEVE_BIA, t, n, &m.jour_biais, &m.famille_biais); break;
	case 5: {
		char *s = strndup(t, n);
		if (s && mh_leve_jours_lire(s, &j) && j.n && j.n <= MH_LEVE_JOURS_MAX)
			for (size_t i = 1; i < j.n; i++)
				exiger(j.j[i] > j.j[i - 1]);
		free(s);
		break;
	}
	default: {
		ge_antex a;
		if (ge_parse_antex(t, n, &a) == GC_OK) {
			mh_leve_antenne_mesurer(&a, "ESSAIUNE        NONE", &m);
			m.antenne = "ESSAIUNE        NONE";
			ge_antex_free(&a);
		}
	}
	}
	mh_leve_decision d = mh_leve_controler(&m);
	exiger(d.verdict == MH_LEVE_REFUSE && d.n > 0 && d.n <= MH_LEVE_N_RAISONS);
	return 0;
}
