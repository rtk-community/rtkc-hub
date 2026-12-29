/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Cible libFuzzer : aperçus de l'assistant IA (src/ai_apercus.c). L'entrée est une suite de gestes (garder,
 * prendre avec un vrai numéro ou un numéro quelconque, balayer, effacer), de comptes, de questions et
 * d'heures. Propriétés : jamais de plantage ni de fuite ; un aperçu pris rend exactement les octets gardés,
 * à son compte, avec la même question, avant 300 s, une seule fois ; les bornes tiennent toujours.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "ai_apercus.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	struct {
		char num[MH_APERCU_NUMERO + 1];
		mh_ai_apercu_lien l;
		double le;
		uint8_t octet;
		size_t n;
		bool servi;
	} vus[32] = {0};
	size_t nv = 0, p = 0;
	double t = 0;
	while (size - p >= 4) {
		uint8_t geste = data[p], compte = data[p + 1] % 5, q = data[p + 2], arg = data[p + 3];
		p += 4;
		mh_ai_apercu_lien l = {.compte = compte};
		size_t lq = size - p < q % 8u ? size - p : q % 8u;
		if (mh_ai_apercu_demande((const char *)data + p, lq, arg & 1 ? "B" : nullptr, l.demande) != 0 ||
		    mh_ai_apercu_demande(arg & 2 ? "r" : "s", 1, nullptr, l.reglage) != 0)
			abort();
		mh_ai_apercu a;
		switch (geste % 6) {
		case 0:
		case 1: {
			size_t n = 1 + (size_t)arg * 7;
			char *c = malloc(n);
			if (!c || nv == sizeof vus / sizeof vus[0]) {
				free(c);
				break;
			}
			memset(c, q, n);
			a = (mh_ai_apercu){.corps = c, .n = n};
			if (mh_ai_apercu_garder(&l, &a, mh_ai_apercus_tour(), t, vus[nv].num) != 0)
				abort();
			free(c);
			vus[nv].l = l;
			vus[nv].le = t;
			vus[nv].octet = q;
			vus[nv++].n = n;
			break;
		}
		case 2: {
			if (!nv)
				break;
			size_t i = arg % nv;
			if (q & 1)
				l = vus[i].l;
			if (mh_ai_apercu_prendre(vus[i].num, MH_APERCU_NUMERO, &l, t, &a) == MH_APERCU_PRIS) {
				if (vus[i].servi || a.n != vus[i].n || l.compte != vus[i].l.compte || strcmp(l.demande, vus[i].l.demande) ||
				    strcmp(l.reglage, vus[i].l.reglage) || t - vus[i].le >= MH_APERCU_DUREE_S)
					abort();
				for (size_t k = 0; k < a.n; k++)
					if ((uint8_t)a.corps[k] != vus[i].octet)
						abort();
				vus[i].servi = true;
			} else if (a.corps) {
				abort();
			}
			mh_ai_apercu_liberer(&a);
			break;
		}
		case 3:
			if (mh_ai_apercu_prendre((const char *)data + p, size - p, &l, t, &a) == MH_APERCU_PRIS)
				abort();
			break;
		case 4:
			t += arg;
			mh_ai_apercus_balayer(t);
			break;
		default:
			if (q > 200)
				mh_ai_apercus_effacer();
			break;
		}
		size_t n, o;
		mh_ai_apercus_compte(&n, &o);
		if (n > MH_APERCUS_TOTAL || n > 5 * (size_t)MH_APERCUS_PAR_COMPTE || o > MH_APERCUS_OCTETS)
			abort();
	}
	mh_ai_apercus_effacer();
	return 0;
}
