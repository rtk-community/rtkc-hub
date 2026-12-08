/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décompression bzip2 de l'enveloppe « .grib2.bz2 » des fichiers du DWD, écrite de zéro d'après la
 * description publique du format (aucun code de libbzip2 n'est repris ; le hub n'a pas cette
 * bibliothèque et n'en gagne pas).
 *
 * Un flux : « BZh » + niveau 1 à 9 (blocs de niveau × 100 000 octets), des blocs, une fin.
 * Un bloc : somme de contrôle, position d'origine, table des octets présents, 2 à 6 codes de
 * Huffman et leurs sélecteurs (un par 50 symboles), symboles (suites de zéros en base 2 bijective,
 * rangs « déplacer en tête »), puis transformée de Burrows-Wheeler inverse et suites de 4 octets
 * égaux suivies d'un compteur.
 *
 * Entrée hostile : la sortie est plafonnée par l'appelant (bombe de décompression), un bloc ne
 * dépasse jamais sa taille annoncée, toutes les sommes de contrôle sont vérifiées.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "grib2_interne.h"

#define BZ_GROUPES_MAX 6
#define BZ_SYMBOLES_MAX 258
#define BZ_LONGUEUR_MAX 20
#define BZ_PAR_GROUPE 50u

typedef struct {
	uint16_t compte[BZ_LONGUEUR_MAX + 2]; /* nombre de codes par longueur */
	uint16_t symbole[BZ_SYMBOLES_MAX];    /* symboles rangés par longueur puis par rang */
} bz_code;

typedef struct {
	uint8_t *d;
	size_t n, cap, max;
	int code; /* première erreur */
} bz_sortie;

static void bz_err(char *err, size_t n, const char *texte)
{
	if (err && n)
		snprintf(err, n, "bzip2 : %s", texte);
}

static void bz_crc_table(uint32_t t[256])
{
	for (uint32_t i = 0; i < 256; i++) {
		uint32_t c = i << 24;
		for (int k = 0; k < 8; k++)
			c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
		t[i] = c;
	}
}

/* Ajoute `nb` fois l'octet `o`. */
static int bz_ajouter(bz_sortie *s, uint8_t o, size_t nb)
{
	if (s->code)
		return 0;
	if (nb > s->max - s->n) {
		s->code = MH_GRIB2_E_LIMITE;
		return 0;
	}
	if (nb > s->cap - s->n) {
		size_t cap = s->cap ? s->cap : 65536;
		while (cap - s->n < nb) {
			if (cap > s->max / 2) {
				cap = s->max;
				break;
			}
			cap *= 2;
		}
		uint8_t *p = realloc(s->d, cap);
		if (!p) {
			s->code = MH_GRIB2_E_MEMOIRE;
			return 0;
		}
		s->d = p;
		s->cap = cap;
	}
	memset(s->d + s->n, o, nb);
	s->n += nb;
	return 1;
}

static int bz_symbole(g2_bits *b, const bz_code *c, unsigned *sym)
{
	uint32_t code = 0, premier = 0, rang = 0;
	for (unsigned l = 1; l <= BZ_LONGUEUR_MAX; l++) {
		code |= g2_bits_lire(b, 1);
		uint32_t nb = c->compte[l];
		if (code - premier < nb) {
			*sym = c->symbole[rang + (code - premier)];
			return !b->fin;
		}
		rang += nb;
		premier = (premier + nb) << 1;
		code <<= 1;
	}
	return 0;
}

/* Un bloc : décode dans tt (au plus bmax octets), puis écrit la sortie. 0 = succès. */
static const char *bz_bloc(g2_bits *b, uint32_t *tt, size_t bmax, bz_sortie *s, const uint32_t crc_t[256],
			   uint32_t *crc_bloc)
{
	uint32_t crc_attendu = g2_bits_lire(b, 32);
	if (g2_bits_lire(b, 1))
		return "bloc mélangé (ancien format) non pris en charge";
	uint32_t origine = g2_bits_lire(b, 24);

	/* Octets présents : 16 paquets de 16. */
	uint8_t present[256];
	unsigned npresent = 0;
	uint32_t paquets = g2_bits_lire(b, 16);
	for (unsigned i = 0; i < 16; i++) {
		if (!(paquets & (0x8000u >> i)))
			continue;
		uint32_t m = g2_bits_lire(b, 16);
		for (unsigned j = 0; j < 16; j++)
			if (m & (0x8000u >> j))
				present[npresent++] = (uint8_t)(i * 16 + j);
	}
	if (b->fin)
		return "bloc tronqué";
	if (npresent == 0)
		return "aucun octet présent dans le bloc";
	const unsigned alpha = npresent + 2;
	const unsigned fin_bloc = npresent + 1;

	unsigned ngroupes = g2_bits_lire(b, 3);
	unsigned nsel = g2_bits_lire(b, 15);
	if (b->fin || ngroupes < 2 || ngroupes > BZ_GROUPES_MAX || nsel < 1)
		return "nombre de codes ou de sélecteurs invalide";
	uint8_t *sel = malloc(nsel);
	if (!sel) {
		s->code = MH_GRIB2_E_MEMOIRE;
		return "mémoire";
	}
	const char *e = nullptr;
	{
		uint8_t ordre[BZ_GROUPES_MAX] = {0, 1, 2, 3, 4, 5};
		for (unsigned i = 0; i < nsel && !e; i++) {
			unsigned j = 0;
			while (g2_bits_lire(b, 1)) {
				if (++j >= ngroupes) {
					e = "sélecteur invalide";
					break;
				}
			}
			if (e)
				break;
			uint8_t g = ordre[j];
			for (; j > 0; j--)
				ordre[j] = ordre[j - 1];
			ordre[0] = g;
			sel[i] = g;
		}
	}
	bz_code codes[BZ_GROUPES_MAX];
	for (unsigned g = 0; g < ngroupes && !e; g++) {
		uint8_t lg[BZ_SYMBOLES_MAX];
		unsigned cur = g2_bits_lire(b, 5);
		for (unsigned i = 0; i < alpha && !e; i++) {
			for (;;) {
				if (cur < 1 || cur > BZ_LONGUEUR_MAX || b->fin) {
					e = "longueur de code invalide";
					break;
				}
				if (!g2_bits_lire(b, 1))
					break;
				if (g2_bits_lire(b, 1))
					cur--;
				else
					cur++;
			}
			lg[i] = (uint8_t)cur;
		}
		if (e)
			break;
		memset(codes[g].compte, 0, sizeof codes[g].compte);
		for (unsigned i = 0; i < alpha; i++)
			codes[g].compte[lg[i]]++;
		unsigned k = 0;
		for (unsigned l = 1; l <= BZ_LONGUEUR_MAX; l++)
			for (unsigned i = 0; i < alpha; i++)
				if (lg[i] == l)
					codes[g].symbole[k++] = (uint16_t)i;
	}

	/* Symboles : suites (RUNA = 0, RUNB = 1), rangs « déplacer en tête », fin de bloc. */
	uint8_t tete[256];
	uint32_t compte[256] = {0};
	for (unsigned i = 0; i < npresent; i++)
		tete[i] = present[i];
	size_t nbloc = 0;
	uint64_t suite = 0, poids = 1;
	unsigned isel = 0, reste = 0;
	const bz_code *c = nullptr;
	while (!e) {
		if (reste == 0) {
			if (isel >= nsel) {
				e = "sélecteurs épuisés";
				break;
			}
			c = &codes[sel[isel++]];
			reste = BZ_PAR_GROUPE;
		}
		reste--;
		unsigned sym;
		if (!bz_symbole(b, c, &sym)) {
			e = "code de Huffman invalide ou bloc tronqué";
			break;
		}
		if (sym <= 1) {
			suite += poids << sym;
			poids <<= 1;
			if (suite > bmax) {
				e = "bloc plus grand qu'annoncé";
				break;
			}
			continue;
		}
		if (suite) {
			if (suite > bmax - nbloc) {
				e = "bloc plus grand qu'annoncé";
				break;
			}
			const uint8_t o = tete[0];
			compte[o] += (uint32_t)suite;
			for (uint64_t k = 0; k < suite; k++)
				tt[nbloc++] = o;
			suite = 0;
		}
		poids = 1;
		if (sym == fin_bloc)
			break;
		if (nbloc >= bmax) {
			e = "bloc plus grand qu'annoncé";
			break;
		}
		const unsigned r = sym - 1;
		const uint8_t o = tete[r];
		memmove(tete + 1, tete, r);
		tete[0] = o;
		compte[o]++;
		tt[nbloc++] = o;
	}
	free(sel);
	if (e)
		return e;
	if (nbloc == 0 || origine >= nbloc)
		return "position d'origine hors du bloc";

	/* Burrows-Wheeler inverse : tt[i] reçoit dans ses bits hauts le rang de son successeur. */
	uint32_t cumul[256];
	uint32_t somme = 0;
	for (unsigned i = 0; i < 256; i++) {
		cumul[i] = somme;
		somme += compte[i];
	}
	for (size_t i = 0; i < nbloc; i++) {
		const uint32_t o = tt[i] & 0xFFu;
		tt[cumul[o]++] |= (uint32_t)i << 8;
	}
	uint32_t crc = 0xFFFFFFFFu;
	uint32_t pos = tt[origine] >> 8;
	unsigned egaux = 0;
	int dernier = -1;
	for (size_t i = 0; i < nbloc; i++) {
		const uint32_t v = tt[pos];
		const uint8_t o = (uint8_t)(v & 0xFFu);
		pos = v >> 8;
		size_t nb = 1;
		if (egaux == 4) {
			/* compteur de répétitions du dernier octet */
			nb = o;
			egaux = 0;
			if (nb == 0)
				continue;
			if (!bz_ajouter(s, (uint8_t)dernier, nb))
				return "sortie refusée";
			for (size_t k = 0; k < nb; k++)
				crc = (crc << 8) ^ crc_t[(crc >> 24) ^ (uint32_t)dernier];
			continue;
		}
		if ((int)o == dernier) {
			egaux++;
		} else {
			dernier = o;
			egaux = 1;
		}
		if (!bz_ajouter(s, o, 1))
			return "sortie refusée";
		crc = (crc << 8) ^ crc_t[(crc >> 24) ^ o];
	}
	crc = ~crc;
	if (crc != crc_attendu)
		return "somme de contrôle d'un bloc fausse";
	*crc_bloc = crc;
	return nullptr;
}

int mh_grib2_bz2_reconnu(const uint8_t *d, size_t n)
{
	return d && n >= 4 && d[0] == 'B' && d[1] == 'Z' && d[2] == 'h' && d[3] >= '1' && d[3] <= '9';
}

int mh_grib2_bz2_decompresser(const uint8_t *donnees, size_t taille, size_t sortie_max, uint8_t **sortie,
			      size_t *sortie_taille, char *err, size_t err_taille)
{
	if (err && err_taille)
		err[0] = '\0';
	if (sortie)
		*sortie = nullptr;
	if (sortie_taille)
		*sortie_taille = 0;
	if (!donnees || !sortie || !sortie_taille || sortie_max == 0) {
		bz_err(err, err_taille, "argument invalide");
		return MH_GRIB2_E_ARGUMENT;
	}
	if (!mh_grib2_bz2_reconnu(donnees, taille)) {
		bz_err(err, err_taille, "signature « BZh » absente");
		return MH_GRIB2_E_BZ2;
	}
	uint32_t crc_t[256];
	bz_crc_table(crc_t);
	uint32_t *tt = malloc(900000u * sizeof *tt);
	if (!tt) {
		bz_err(err, err_taille, "mémoire");
		return MH_GRIB2_E_MEMOIRE;
	}
	bz_sortie s = {.max = sortie_max};
	g2_bits b;
	g2_bits_init(&b, donnees, taille);
	const char *e = nullptr;
	while (!e) {
		/* en-tête d'un flux */
		if (b.bits - b.pos < 32 || g2_bits_lire(&b, 24) != 0x425A68u) {
			e = "octets inconnus après la fin du flux";
			break;
		}
		uint32_t niveau = g2_bits_lire(&b, 8);
		if (niveau < '1' || niveau > '9') {
			e = "niveau invalide";
			break;
		}
		const size_t bmax = (size_t)(niveau - '0') * 100000u;
		uint32_t crc_flux = 0;
		for (;;) {
			uint32_t haut = g2_bits_lire(&b, 24), bas = g2_bits_lire(&b, 24);
			if (b.fin) {
				e = "flux tronqué";
				break;
			}
			if (haut == 0x314159u && bas == 0x265359u) {
				uint32_t crc = 0;
				e = bz_bloc(&b, tt, bmax, &s, crc_t, &crc);
				if (e)
					break;
				crc_flux = ((crc_flux << 1) | (crc_flux >> 31)) ^ crc;
			} else if (haut == 0x177245u && bas == 0x385090u) {
				uint32_t attendu = g2_bits_lire(&b, 32);
				if (b.fin)
					e = "flux tronqué";
				else if (attendu != crc_flux)
					e = "somme de contrôle du flux fausse";
				break;
			} else {
				e = "marque de bloc inconnue";
				break;
			}
		}
		if (e)
			break;
		g2_bits_aligner(&b);
		if (b.pos == b.bits)
			break;
	}
	free(tt);
	if (e) {
		free(s.d);
		bz_err(err, err_taille, e);
		return s.code ? s.code : (b.fin ? MH_GRIB2_E_TRONQUE : MH_GRIB2_E_BZ2);
	}
	if (!s.d) {
		/* flux vide : un tampon d'un octet, pour que l'appelant ait toujours un pointeur à libérer */
		s.d = malloc(1);
		if (!s.d) {
			bz_err(err, err_taille, "mémoire");
			return MH_GRIB2_E_MEMOIRE;
		}
	}
	*sortie = s.d;
	*sortie_taille = s.n;
	return MH_GRIB2_OK;
}
