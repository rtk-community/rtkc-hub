/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2, valeurs d'un champ : sections 5 (représentation), 6 (bitmap) et 7 (données).
 *
 *   5.0   codage simple : nval entiers de `bits` bits ;
 *   5.2   codage complexe : groupes (référence, largeur, longueur), valeurs manquantes ;
 *   5.3   codage complexe avec différences spatiales d'ordre 1 ou 2 ;
 *   5.42  CCSDS 121.0 (src/grib2_aec.c).
 * Dans tous les cas : valeur = (R + X × 2^E) / 10^D.
 *
 * Entrée hostile : le nombre de points est plafonné avant toute allocation, la mémoire allouée est
 * comptée, chaque lecture de bits est bornée par la section, les sommes d'entiers sont vérifiées.
 *
 * Numéros d'octets : ceux du manuel de l'OMM, à partir de 1 ; l'octet N de la section 5 est s5[N - 1].
 */
#include <math.h>
#include <stdckdint.h>
#include <stdlib.h>
#include <string.h>

#include "grib2_interne.h"

typedef struct {
	double r, e2, d10;
} g2_echelle;

static int g2_echelle_lire(const uint8_t *s5, g2_echelle *e, char *err, size_t en)
{
	const uint32_t brut = g2_u32(s5 + 11);
	float r;
	static_assert(sizeof r == sizeof brut);
	memcpy(&r, &brut, sizeof r);
	e->r = (double)r;
	e->e2 = ldexp(1.0, g2_s16(s5 + 15));
	e->d10 = pow(10.0, -(double)g2_s16(s5 + 17));
	if (!isfinite(e->r) || !isfinite(e->e2) || !isfinite(e->d10) || !(e->e2 > 0.0) || !(e->d10 > 0.0))
		return g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur de référence ou facteurs d'échelle hors du possible");
	return MH_GRIB2_OK;
}

static inline int g2_valeur(const g2_echelle *e, double x, double *y)
{
	*y = (e->r + x * e->e2) * e->d10;
	return isfinite(*y);
}

/* Octets nécessaires pour n éléments de `bits` bits, arrondis à l'octet (sans débordement :
 * n < 2^32 et bits <= 32). */
static uint64_t g2_octets(uint64_t n, unsigned bits)
{
	return (n * bits + 7u) / 8u;
}

/* ---- 5.0 : codage simple -------------------------------------------------------------------- */

static int g2_simple(const g2_champ *c, const g2_echelle *e, double *v, size_t nval, char *err, size_t en)
{
	const unsigned bits = c->pub.bits;
	if (g2_octets(nval, bits) > c->l7)
		return g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "section 7 : %zu octets pour %zu valeurs de %u bits", c->l7,
				 nval, bits);
	g2_bits b;
	g2_bits_init(&b, c->s7, c->l7);
	for (size_t i = 0; i < nval; i++)
		if (!g2_valeur(e, (double)g2_bits_lire(&b, bits), &v[i]))
			return g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur non finie au rang %zu", i);
	return b.fin ? g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "section 7 tronquée") : MH_GRIB2_OK;
}

/* ---- 5.2 et 5.3 : codage complexe ----------------------------------------------------------- */

/* Entier « signe et valeur absolue » de n octets (0 à 4). */
static int64_t g2_signe_n(const uint8_t *p, unsigned n)
{
	if (n == 0)
		return 0;
	uint64_t v = 0;
	for (unsigned i = 0; i < n; i++)
		v = (v << 8) | p[i];
	const uint64_t signe = (uint64_t)1 << (8u * n - 1u);
	return (v & signe) ? -(int64_t)(v & (signe - 1u)) : (int64_t)v;
}

static int g2_complexe(const g2_champ *c, const g2_echelle *e, double *v, size_t nval, size_t *manquants, char *err,
		       size_t en)
{
	const uint8_t *s5 = c->s5;
	const unsigned bits = c->pub.bits;
	const unsigned manq = s5[22];
	const uint64_t ng = g2_u32(s5 + 31);
	const unsigned ref_larg = s5[35], bits_larg = s5[36];
	const uint64_t ref_long = g2_u32(s5 + 37);
	const unsigned increment = s5[41];
	const uint64_t derniere = g2_u32(s5 + 42);
	const unsigned bits_long = s5[46];
	unsigned ordre = 0, oct_diff = 0;
	if (s5[21] != 1)
		return g2_erreur(err, en, MH_GRIB2_E_DONNEES,
				 "codage complexe : découpage des groupes %u non pris en charge (seul le découpage général l'est)",
				 (unsigned)s5[21]);
	if (manq > 2)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "codage complexe : gestion des valeurs manquantes %u inconnue",
				 manq);
	if (bits_larg > 32 || bits_long > 32)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "codage complexe : largeur de champ de plus de 32 bits");
	if (c->pub.modele_donnees == 3) {
		ordre = s5[47];
		oct_diff = s5[48];
		if (ordre < 1 || ordre > 2)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "différences spatiales d'ordre %u (1 ou 2 attendu)",
					 ordre);
		if (oct_diff > 4)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "différences spatiales : %u octets par valeur", oct_diff);
	}
	/* Un groupe porte au moins une valeur : pas plus de groupes que de valeurs. */
	if (ng > nval || (nval > 0 && ng == 0))
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "codage complexe : %llu groupes pour %zu valeurs",
				 (unsigned long long)ng, nval);
	if (nval == 0)
		return MH_GRIB2_OK;

	/* Disposition de la section 7 : [valeurs initiales et minimum], références, largeurs, longueurs
	 * (chaque liste finit sur un octet), puis les valeurs de tous les groupes à la suite. */
	const uint64_t o_ref = ordre ? (uint64_t)(ordre + 1u) * oct_diff : 0;
	const uint64_t o_larg = o_ref + g2_octets(ng, bits);
	const uint64_t o_long = o_larg + g2_octets(ng, bits_larg);
	const uint64_t o_val = o_long + g2_octets(ng, bits_long);
	if (o_val > c->l7)
		return g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "section 7 : %zu octets, %llu nécessaires pour %llu groupes",
				 c->l7, (unsigned long long)o_val, (unsigned long long)ng);
	int64_t initial[2] = {0, 0}, mini = 0;
	if (ordre) {
		initial[0] = g2_signe_n(c->s7, oct_diff);
		if (ordre == 2)
			initial[1] = g2_signe_n(c->s7 + oct_diff, oct_diff);
		mini = g2_signe_n(c->s7 + (size_t)ordre * oct_diff, oct_diff);
	}
	g2_bits b_ref, b_larg, b_long, b_val;
	g2_bits_init(&b_ref, c->s7 + o_ref, (size_t)(o_larg - o_ref));
	g2_bits_init(&b_larg, c->s7 + o_larg, (size_t)(o_long - o_larg));
	g2_bits_init(&b_long, c->s7 + o_long, (size_t)(o_val - o_long));
	g2_bits_init(&b_val, c->s7 + o_val, c->l7 - (size_t)o_val);

	const uint64_t ref_max = 0xFFFFFFFFu >> (32u - (bits ? bits : 1u)) >> (bits ? 0u : 1u);
	size_t fait = 0;
	uint64_t presents = 0; /* valeurs non manquantes déjà vues */
	int64_t p1 = 0, p2 = 0; /* les deux dernières valeurs reconstruites */
	for (uint64_t g = 0; g < ng; g++) {
		const uint64_t ref = g2_bits_lire(&b_ref, bits);
		const uint64_t larg = (uint64_t)ref_larg + g2_bits_lire(&b_larg, bits_larg);
		uint64_t lg = g2_bits_lire(&b_long, bits_long);
		lg = g + 1 == ng ? derniere : ref_long + lg * increment;
		if (larg > 32)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "groupe %llu : largeur de %llu bits",
					 (unsigned long long)g, (unsigned long long)larg);
		if (lg == 0 || lg > nval - fait)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
					 "groupe %llu : longueur %llu, %zu valeurs restantes", (unsigned long long)g,
					 (unsigned long long)lg, nval - fait);
		if (lg * larg > b_val.bits - b_val.pos)
			return g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "section 7 tronquée au groupe %llu",
					 (unsigned long long)g);
		const uint64_t x_max = larg ? 0xFFFFFFFFu >> (32u - (unsigned)larg) : ref_max;
		for (uint64_t k = 0; k < lg; k++, fait++) {
			/* Sans bits (largeur 0), le groupe est constant : c'est sa référence qui dit s'il manque. */
			const uint64_t x = larg ? g2_bits_lire(&b_val, (unsigned)larg) : ref;
			if (manq && (x == x_max || (manq == 2 && x + 1 == x_max))) {
				v[fait] = (double)NAN;
				(*manquants)++;
				continue;
			}
			int64_t q = (int64_t)(larg ? ref + x : ref);
			if (ordre) {
				if (presents < ordre) {
					q = initial[presents];
				} else {
					bool deb = ckd_add(&q, q, mini);
					if (ordre == 1) {
						deb = deb || ckd_add(&q, q, p1);
					} else {
						int64_t deux;
						deb = deb || ckd_mul(&deux, p1, (int64_t)2) || ckd_add(&q, q, deux) ||
						      ckd_sub(&q, q, p2);
					}
					if (deb)
						return g2_erreur(err, en, MH_GRIB2_E_FORMAT,
								 "différences spatiales : débordement au rang %zu", fait);
				}
				p2 = p1;
				p1 = q;
			}
			presents++;
			if (!g2_valeur(e, (double)q, &v[fait]))
				return g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur non finie au rang %zu", fait);
		}
	}
	if (b_ref.fin || b_larg.fin || b_long.fin || b_val.fin)
		return g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "section 7 tronquée");
	if (fait != nval)
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "codage complexe : %zu valeurs dans les groupes, %zu annoncées",
				 fait, nval);
	return MH_GRIB2_OK;
}

/* ---- 5.42 : CCSDS --------------------------------------------------------------------------- */

static int g2_ccsds(const g2_champ *c, const g2_echelle *e, double *v, size_t nval, size_t *utilise, size_t memoire_max,
		    char *err, size_t en)
{
	const unsigned bits = c->pub.bits;
	if (bits == 0) {
		double y;
		if (!g2_valeur(e, 0.0, &y))
			return g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur de référence non finie");
		for (size_t i = 0; i < nval; i++)
			v[i] = y;
		return MH_GRIB2_OK;
	}
	if (nval == 0)
		return MH_GRIB2_OK;
	const mh_grib2_aec_params p = {.bits = bits, .options = c->s5[21], .bloc = c->s5[22], .rsi = g2_u16(c->s5 + 23)};
	size_t octets;
	if (ckd_mul(&octets, nval, sizeof(uint32_t)) || octets > memoire_max - *utilise)
		return g2_erreur(err, en, MH_GRIB2_E_LIMITE, "plafond de mémoire (%zu octets) dépassé", memoire_max);
	uint32_t *x = malloc(octets);
	if (!x)
		return g2_erreur(err, en, MH_GRIB2_E_MEMOIRE, "mémoire insuffisante");
	*utilise += octets;
	int r = mh_grib2_aec_decoder(c->s7, c->l7, &p, x, nval);
	if (r == MH_GRIB2_E_DONNEES)
		r = g2_erreur(err, en, r,
			      "CCSDS : options non prises en charge (options 0x%02x, blocs de %u ; échantillons signés "
			      "refusés, blocs de 8, 16, 32 ou 64)",
			      p.options, p.bloc);
	else if (r != MH_GRIB2_OK)
		r = g2_erreur(err, en, r, "CCSDS : flux %s", r == MH_GRIB2_E_TRONQUE ? "tronqué" : "invalide");
	for (size_t i = 0; r == MH_GRIB2_OK && i < nval; i++)
		if (!g2_valeur(e, (double)x[i], &v[i]))
			r = g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur non finie au rang %zu", i);
	free(x);
	return r;
}

/* ---- Bitmap et point d'entrée --------------------------------------------------------------- */

static inline int g2_bit(const uint8_t *bm, size_t i)
{
	return (bm[i >> 3] >> (7u - (i & 7u))) & 1;
}

static size_t g2_presents(const uint8_t *bm, size_t n)
{
	static const uint8_t quartet[16] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4};
	size_t total = 0;
	const size_t pleins = n / 8;
	for (size_t i = 0; i < pleins; i++)
		total += (size_t)quartet[bm[i] >> 4] + quartet[bm[i] & 15u];
	for (size_t i = pleins * 8; i < n; i++)
		total += (size_t)g2_bit(bm, i);
	return total;
}

static int g2_refus(const g2_champ *c, char *err, size_t en)
{
	const mh_grib2_champ *p = &c->pub;
	if (p->grille.etat != MH_GRIB2_OK) {
		if (p->grille.modele == 101)
			return g2_erreur(err, en, MH_GRIB2_E_GRILLE,
					 "grille non structurée (template 3.101, grille native d'ICON) non prise en charge : "
					 "prendre les fichiers « regular-lat-lon »");
		if (p->grille.modele == 0)
			return g2_erreur(err, en, MH_GRIB2_E_GRILLE,
					 "grille latitude/longitude réduite, prédéfinie ou en quinconce non prise en charge");
		return g2_erreur(err, en, MH_GRIB2_E_GRILLE,
				 "grille du template 3.%u non prise en charge (seule la grille 3.0 l'est)",
				 (unsigned)p->grille.modele);
	}
	if (p->etat_donnees == MH_GRIB2_E_BITMAP)
		return g2_erreur(err, en, MH_GRIB2_E_BITMAP, "bitmap prédéfini (indicateur %u) non pris en charge",
				 (unsigned)p->bitmap);
	if (p->etat_donnees != MH_GRIB2_OK) {
		const char *nom = p->modele_donnees == 40 ? " (JPEG 2000)" : p->modele_donnees == 41 ? " (PNG)" : "";
		return g2_erreur(err, en, MH_GRIB2_E_DONNEES,
				 "représentation des données 5.%u%s non prise en charge (prises en charge : 5.0, 5.2, 5.3, "
				 "5.42)",
				 (unsigned)p->modele_donnees, nom);
	}
	return MH_GRIB2_OK;
}

void mh_grib2_valeurs_liberer(mh_grib2_valeurs *v)
{
	if (!v)
		return;
	free(v->v);
	v->v = nullptr;
	v->n = v->manquants = 0;
}

int mh_grib2_decoder(const mh_grib2 *f, size_t rang, mh_grib2_valeurs *out, char *err, size_t en)
{
	if (err && en)
		err[0] = '\0';
	if (out) {
		out->v = nullptr;
		out->n = out->manquants = 0;
	}
	if (!f || !out || rang >= f->nc)
		return g2_erreur(err, en, MH_GRIB2_E_ARGUMENT, "argument invalide");
	const g2_champ *c = &f->c[rang];
	int r = g2_refus(c, err, en);
	if (r != MH_GRIB2_OK)
		return r;
	const size_t n = c->pub.grille.points;
	const size_t nval = c->pub.valeurs;
	if (n == 0 || n > f->lim.points_max)
		return g2_erreur(err, en, MH_GRIB2_E_LIMITE, "%zu points de grille, plafond %zu", n, f->lim.points_max);
	if (c->bm) {
		if ((uint64_t)c->lbm * 8u < n)
			return g2_erreur(err, en, MH_GRIB2_E_TRONQUE, "bitmap plus court que la grille");
		const size_t presents = g2_presents(c->bm, n);
		if (presents != nval)
			return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "bitmap : %zu points présents, %zu valeurs annoncées",
					 presents, nval);
	} else if (nval != n) {
		return g2_erreur(err, en, MH_GRIB2_E_FORMAT, "%zu valeurs annoncées pour %zu points, sans bitmap", nval, n);
	}
	size_t utilise;
	if (ckd_mul(&utilise, n, sizeof(double)) || utilise > f->lim.memoire_max)
		return g2_erreur(err, en, MH_GRIB2_E_LIMITE, "plafond de mémoire (%zu octets) dépassé",
				 f->lim.memoire_max);
	g2_echelle e;
	r = g2_echelle_lire(c->s5, &e, err, en);
	if (r != MH_GRIB2_OK)
		return r;
	double *v = malloc(utilise);
	if (!v)
		return g2_erreur(err, en, MH_GRIB2_E_MEMOIRE, "mémoire insuffisante");
	size_t manquants = 0;
	switch (c->pub.modele_donnees) {
	case 0:
		if (c->pub.bits == 0) {
			double y;
			r = g2_valeur(&e, 0.0, &y) ? MH_GRIB2_OK
						   : g2_erreur(err, en, MH_GRIB2_E_VALEUR, "valeur de référence non finie");
			for (size_t i = 0; r == MH_GRIB2_OK && i < nval; i++)
				v[i] = y;
		} else {
			r = g2_simple(c, &e, v, nval, err, en);
		}
		break;
	case 2:
	case 3:
		r = g2_complexe(c, &e, v, nval, &manquants, err, en);
		break;
	case 42:
		r = g2_ccsds(c, &e, v, nval, &utilise, f->lim.memoire_max, err, en);
		break;
	default:
		r = g2_erreur(err, en, MH_GRIB2_E_DONNEES, "représentation des données non prise en charge");
		break;
	}
	if (r != MH_GRIB2_OK) {
		free(v);
		return r;
	}
	if (c->bm) {
		/* Étalement sur la grille, de la fin vers le début : la valeur de rang k va au point i >= k. */
		size_t k = nval;
		for (size_t i = n; i-- > 0;) {
			if (g2_bit(c->bm, i)) {
				v[i] = v[--k];
			} else {
				v[i] = (double)NAN;
				manquants++;
			}
		}
	}
	out->v = v;
	out->n = n;
	out->manquants = manquants;
	return MH_GRIB2_OK;
}
