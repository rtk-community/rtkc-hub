/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Partie interne du décodeur GRIB2 (src/grib2*.c) : lecture d'octets et de bits bornée, décodeur
 * CCSDS 121.0. N'est inclus que par le décodeur, ses essais et ses cibles de fuzzing.
 */
#ifndef MH_GRIB2_INTERNE_H
#define MH_GRIB2_INTERNE_H

#include <stddef.h>
#include <stdint.h>

#include "grib2.h"

/* ---- Octets gros-boutistes (l'appelant a vérifié la place) ---------------------------------- */

static inline uint32_t g2_u16(const uint8_t *p)
{
	return ((uint32_t)p[0] << 8) | p[1];
}
static inline uint32_t g2_u32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
static inline uint64_t g2_u64(const uint8_t *p)
{
	return ((uint64_t)g2_u32(p) << 32) | g2_u32(p + 4);
}

/* ---- Lecteur de bits, poids fort d'abord ---------------------------------------------------- */

/* Une lecture au-delà de la fin ne lit rien, rend 0 et pose `fin` (erreur collante). */
typedef struct {
	const uint8_t *d;
	uint64_t bits; /* taille en bits */
	uint64_t pos;  /* position en bits */
	int fin;
} g2_bits;

static inline void g2_bits_init(g2_bits *b, const uint8_t *d, size_t n)
{
	b->d = d;
	b->bits = (uint64_t)n * 8u;
	b->pos = 0;
	b->fin = 0;
}

/* nb de 0 à 32. */
static inline uint32_t g2_bits_lire(g2_bits *b, unsigned nb)
{
	if (nb == 0)
		return 0;
	if (nb > 32 || b->bits - b->pos < nb) {
		b->fin = 1;
		return 0;
	}
	size_t o = (size_t)(b->pos >> 3);
	unsigned besoin = (unsigned)(b->pos & 7u) + nb;
	unsigned noct = (besoin + 7u) / 8u;
	uint64_t v = 0;
	for (unsigned k = 0; k < noct; k++)
		v = (v << 8) | b->d[o + k];
	v >>= noct * 8u - besoin;
	b->pos += nb;
	return (uint32_t)(v & (0xFFFFFFFFu >> (32u - nb)));
}

/* Compte les bits à 0 jusqu'au premier bit à 1 (consommé). 0 si la fin est atteinte avant. */
static inline int g2_bits_unaire(g2_bits *b, uint64_t *zeros)
{
	uint64_t z = 0;
	while (b->pos < b->bits) {
		unsigned r = (unsigned)(b->pos & 7u);
		unsigned reste = (unsigned)(b->d[b->pos >> 3] << r) & 0xFFu;
		if (reste == 0) {
			z += 8u - r;
			b->pos += 8u - r;
			continue;
		}
		unsigned k = 0;
		while (!(reste & 0x80u)) {
			reste <<= 1;
			k++;
		}
		b->pos += k + 1u;
		*zeros = z + k;
		return 1;
	}
	b->fin = 1;
	return 0;
}

static inline void g2_bits_aligner(g2_bits *b)
{
	b->pos = (b->pos + 7u) & ~(uint64_t)7u;
	if (b->pos > b->bits)
		b->pos = b->bits;
}

/* ---- Fichier ouvert (src/grib2.c) et décodage des valeurs (src/grib2_donnees.c) --------------- */

/* Un champ : sa description publique et l'emplacement de ses sections dans le tampon. */
typedef struct {
	mh_grib2_champ pub;
	const uint8_t *s5; /* section 5 entière */
	size_t l5;
	const uint8_t *bm; /* bits du bitmap (indicateur 0, ou 254 : celui d'un champ précédent) */
	size_t lbm;
	const uint8_t *s7; /* données de la section 7, sans son en-tête */
	size_t l7;
} g2_champ;

struct mh_grib2 {
	const uint8_t *d;
	size_t n;
	mh_grib2_limites lim;
	g2_champ *c;
	size_t nc, cap;
};

/* Écrit une phrase dans `err` (facultatif) et rend `code`. */
int g2_erreur(char *err, size_t n, int code, const char *fmt, ...) __attribute__((format(printf, 4, 5)));

/* Entier « signe et valeur absolue » du GRIB2 : le bit de poids fort est le signe. */
static inline int32_t g2_s16(const uint8_t *p)
{
	uint32_t v = g2_u16(p);
	return (v & 0x8000u) ? -(int32_t)(v & 0x7FFFu) : (int32_t)v;
}
static inline int64_t g2_s32(const uint8_t *p)
{
	uint32_t v = g2_u32(p);
	return (v & 0x80000000u) ? -(int64_t)(v & 0x7FFFFFFFu) : (int64_t)v;
}

/* ---- CCSDS 121.0 (« AEC »), src/grib2_aec.c ------------------------------------------------- */

/* Options du codage (octet 22 du template 5.42), mêmes valeurs que dans les fichiers. */
#define MH_GRIB2_AEC_SIGNE 0x01u	/* échantillons signés : REFUSÉ */
#define MH_GRIB2_AEC_3_OCTETS 0x02u	/* rangement en mémoire chez l'encodeur : sans effet sur le flux */
#define MH_GRIB2_AEC_POIDS_FORT 0x04u	/* idem : sans effet sur le flux */
#define MH_GRIB2_AEC_PRETRAITEMENT 0x08u /* prédicteur à retard d'un échantillon */
#define MH_GRIB2_AEC_RESTREINT 0x10u	/* identifiants courts pour 1 à 4 bits */
#define MH_GRIB2_AEC_BOURRAGE_RSI 0x20u /* chaque intervalle de référence finit sur un octet : REFUSÉ */

typedef struct {
	unsigned bits;	  /* bits par échantillon, 1 à 32 */
	unsigned bloc;	  /* échantillons par bloc : 8, 16, 32 ou 64 */
	unsigned rsi;	  /* blocs par intervalle de référence, 1 à 4096 */
	unsigned options; /* MH_GRIB2_AEC_* */
} mh_grib2_aec_params;

/* Décode exactement `n` échantillons non signés. Rend MH_GRIB2_OK, MH_GRIB2_E_DONNEES (option non
 * prise en charge), MH_GRIB2_E_TRONQUE ou MH_GRIB2_E_FORMAT. Aucune allocation. */
[[nodiscard]] int mh_grib2_aec_decoder(const uint8_t *entree, size_t taille, const mh_grib2_aec_params *p,
				       uint32_t *sortie, size_t n);

#endif
