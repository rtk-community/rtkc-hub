/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur CCSDS 121.0-B (« Lossless Data Compression », aussi appelé AEC ou Rice adaptatif),
 * écrit de zéro d'après la recommandation publique du CCSDS, pour le template 5.42 du GRIB2
 * (ECMWF open data). Aucun code de libaec ni de szip n'est repris.
 *
 * Le flux est une suite d'intervalles de référence (RSI) de `rsi` blocs de `bloc` échantillons.
 * Chaque bloc commence par un identifiant d'option :
 *   0            faible entropie, puis un bit : 0 = suite de blocs nuls, 1 = seconde extension ;
 *   1 à max-1    découpage : chaque valeur vaut (suite fondamentale << k) + k bits, k = id - 1 ;
 *   max          sans compression : `bloc` échantillons bruts.
 * Avec le prétraitement, le premier échantillon de chaque RSI est une référence brute et les
 * autres sont des écarts au précédent, repliés sur les entiers positifs.
 *
 * LIMITES (voir docs/hub-c/grib2.md) : échantillons NON signés seulement ; blocs de 8, 16, 32 ou
 * 64 ; 1 à 32 bits ; 1 à 4096 blocs par RSI. Options « 3 octets » et « poids fort d'abord » : elles
 * ne décrivent que le rangement en mémoire chez l'encodeur et ne changent pas le flux. Option
 * « bourrage en fin de RSI » : REFUSÉE (aucune référence indépendante pour la vérifier ; ECMWF ne
 * l'emploie pas d'après sa documentation, à confirmer au premier fichier réel).
 */
#include "grib2_interne.h"

/* Nombre de blocs nuls annoncé par la valeur 5 : « jusqu'à la fin du segment ». */
#define AEC_RESTE_DU_SEGMENT 5u
#define AEC_SEGMENT 64u

int mh_grib2_aec_decoder(const uint8_t *entree, size_t taille, const mh_grib2_aec_params *p, uint32_t *sortie,
			 size_t n)
{
	if (!p || (!entree && taille) || (!sortie && n))
		return MH_GRIB2_E_ARGUMENT;
	if (p->bits < 1 || p->bits > 32 || p->rsi < 1 || p->rsi > 4096)
		return MH_GRIB2_E_FORMAT;
	if (p->bloc != 8 && p->bloc != 16 && p->bloc != 32 && p->bloc != 64)
		return MH_GRIB2_E_DONNEES;
	if (p->options & (MH_GRIB2_AEC_SIGNE | MH_GRIB2_AEC_BOURRAGE_RSI))
		return MH_GRIB2_E_DONNEES;

	unsigned idl;
	if (p->bits > 16)
		idl = 5;
	else if (p->bits > 8)
		idl = 4;
	else if (!(p->options & MH_GRIB2_AEC_RESTREINT))
		idl = 3;
	else if (p->bits <= 2)
		idl = 1;
	else if (p->bits <= 4)
		idl = 2;
	else
		return MH_GRIB2_E_DONNEES; /* « restreint » n'existe que pour 1 à 4 bits */
	const uint32_t idmax = (1u << idl) - 1u;
	const uint64_t xmax = 0xFFFFFFFFu >> (32u - p->bits);
	const int pre = (p->options & MH_GRIB2_AEC_PRETRAITEMENT) != 0;

	g2_bits b;
	g2_bits_init(&b, entree, taille);
	size_t fait = 0;
	uint32_t d[64];
	while (fait < n) {
		uint64_t prec = 0;
		unsigned blk = 0;
		while (blk < p->rsi && fait < n) {
			const int ref = pre && blk == 0;
			uint32_t refval = 0;
			unsigned nblocs = 1;
			int nul = 0;
			uint32_t id = g2_bits_lire(&b, idl);
			if (b.fin)
				return MH_GRIB2_E_TRONQUE;
			if (id == 0) {
				uint32_t choix = g2_bits_lire(&b, 1);
				if (ref)
					refval = g2_bits_lire(&b, p->bits);
				if (b.fin)
					return MH_GRIB2_E_TRONQUE;
				if (choix == 0) {
					uint64_t fs;
					if (!g2_bits_unaire(&b, &fs))
						return MH_GRIB2_E_TRONQUE;
					uint64_t zb = fs + 1u;
					const unsigned reste = p->rsi - blk;
					if (zb == AEC_RESTE_DU_SEGMENT) {
						unsigned seg = AEC_SEGMENT - blk % AEC_SEGMENT;
						zb = reste < seg ? reste : seg;
					} else if (zb > AEC_RESTE_DU_SEGMENT) {
						zb--;
					}
					if (zb > reste)
						return MH_GRIB2_E_FORMAT;
					nblocs = (unsigned)zb;
					nul = 1;
				} else {
					/* Seconde extension : une suite fondamentale m code la paire (a, b),
					 * m = (a + b)(a + b + 1) / 2 + b. */
					for (unsigned i = 0; i < p->bloc; i += 2) {
						uint64_t m;
						if (!g2_bits_unaire(&b, &m))
							return MH_GRIB2_E_TRONQUE;
						uint64_t s = 0; /* s = a + b */
						while ((s + 1u) * (s + 2u) / 2u <= m) {
							if (++s > 2u * xmax)
								return MH_GRIB2_E_FORMAT;
						}
						uint64_t sec = m - s * (s + 1u) / 2u;
						if (sec > xmax || s - sec > xmax)
							return MH_GRIB2_E_FORMAT;
						d[i] = (uint32_t)(s - sec);
						d[i + 1] = (uint32_t)sec;
					}
				}
			} else if (id == idmax) {
				for (unsigned i = 0; i < p->bloc; i++)
					d[i] = g2_bits_lire(&b, p->bits);
				if (b.fin)
					return MH_GRIB2_E_TRONQUE;
				refval = d[0];
			} else {
				const unsigned k = id - 1u;
				const unsigned debut = ref ? 1u : 0u;
				if (ref) {
					refval = g2_bits_lire(&b, p->bits);
					if (b.fin)
						return MH_GRIB2_E_TRONQUE;
				}
				for (unsigned i = debut; i < p->bloc; i++) {
					uint64_t fs;
					if (!g2_bits_unaire(&b, &fs))
						return MH_GRIB2_E_TRONQUE;
					if (fs > (xmax >> k))
						return MH_GRIB2_E_FORMAT;
					d[i] = (uint32_t)(fs << k);
				}
				if (k)
					for (unsigned i = debut; i < p->bloc; i++) {
						d[i] |= g2_bits_lire(&b, k);
						if (d[i] > xmax)
							return MH_GRIB2_E_FORMAT;
					}
				if (b.fin)
					return MH_GRIB2_E_TRONQUE;
			}
			for (unsigned z = 0; z < nblocs && fait < n; z++) {
				for (unsigned i = 0; i < p->bloc; i++) {
					uint64_t x;
					const uint64_t dv = nul ? 0 : d[i];
					if (ref && z == 0 && i == 0) {
						x = refval;
					} else if (!pre) {
						x = dv;
					} else {
						/* Inverse du repliement : t = distance au bord le plus proche. */
						const uint64_t haut = xmax - prec;
						const uint64_t t = prec < haut ? prec : haut;
						if (dv > xmax)
							return MH_GRIB2_E_FORMAT;
						if (dv <= 2u * t)
							x = (dv & 1u) ? prec - (dv + 1u) / 2u : prec + dv / 2u;
						else if (t == prec)
							x = dv;
						else
							x = xmax - dv;
					}
					prec = x;
					if (fait < n)
						sortie[fait++] = (uint32_t)x;
				}
			}
			blk += nblocs;
		}
	}
	return MH_GRIB2_OK;
}
