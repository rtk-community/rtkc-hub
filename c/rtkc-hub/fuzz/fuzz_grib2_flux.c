/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2, les flux de l'intérieur (src/grib2_donnees.c, grib2_aec.c, grib2_bz2.c), que le
 * fuzzing d'un fichier entier (fuzz_grib2) atteint mal à cause des longueurs de section. Le premier
 * octet choisit le mode :
 *   0  flux CCSDS 121.0 quelconque, paramètres tirés de l'entrée ;
 *   1  flux bzip2 quelconque (signature posée d'office) ;
 *   2  sections 5 et 7 quelconques dans un message par ailleurs valide (encodeur d'essai) ;
 *   3  aller-retour : des entiers tirés de l'entrée sont codés par l'encodeur d'essai (5.0, 5.2, 5.3
 *      ou 5.42, avec bitmap et valeurs manquantes) et doivent être relus À L'IDENTIQUE.
 * Rien ne doit planter ; en mode 3, le moindre écart est une erreur.
 */
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "grib2.h"
#include "grib2_interne.h"

#include "../tests/grib2_encodeur.h"

static void en_tete(g2e_tampon *t, uint32_t ni, uint32_t nj)
{
	const g2e_grille g = {.ni = ni, .nj = nj, .la1 = 60000000, .lo1 = 0, .la2 = 60000000 - (int32_t)(nj - 1) * 100000,
			      .lo2 = (int32_t)(ni - 1) * 100000, .di = 100000, .dj = 100000, .drapeaux = 0x30};
	const g2e_produit p = {.categorie = 3, .unite = 1, .type1 = 1, .sans_valeur1 = 1, .type2 = 255};
	(void)g2e_debut(t, 0, 78, 2026, 12, 16, 0, 0, 0);
	g2e_grille_ecrire(t, &g);
	g2e_produit_ecrire(t, &p);
}

static void ccsds(const uint8_t *d, size_t n)
{
	if (n < 6)
		return;
	const mh_grib2_aec_params p = {.bits = 1u + d[0] % 32u, .bloc = 8u << (d[1] % 4u),
				       .rsi = 1u + (((unsigned)d[2] << 8 | d[3]) % 4096u), .options = d[4] & 0x1Fu};
	static uint32_t s[4096];
	const size_t nb = 1u + ((size_t)d[5] * 16u) % 4096u;
	const uint32_t xmax = 0xFFFFFFFFu >> (32u - p.bits);
	int r = mh_grib2_aec_decoder(d + 6, n - 6, &p, s, nb);
	if (r == MH_GRIB2_OK)
		for (size_t i = 0; i < nb; i++)
			if (s[i] > xmax)
				__builtin_trap();
}

static void bz2(const uint8_t *d, size_t n)
{
	uint8_t *e = malloc(n + 4);
	if (!e)
		return;
	memcpy(e, "BZh1", 4);
	memcpy(e + 4, d, n);
	uint8_t *s = nullptr;
	size_t ns = 0;
	char err[100];
	const size_t max = 200000;
	int r = mh_grib2_bz2_decompresser(e, n + 4, max, &s, &ns, err, sizeof err);
	if (r == MH_GRIB2_OK ? (!s || ns > max) : (s || ns || !err[0]))
		__builtin_trap();
	free(s);
	free(e);
}

static void decoder_tout(const g2e_tampon *t, const uint32_t *x, const uint8_t *etat, size_t n)
{
	static const mh_grib2_limites lim = {.points_max = 1u << 14, .memoire_max = 1u << 20};
	mh_grib2 *f = nullptr;
	char err[128];
	int r = mh_grib2_ouvrir(t->d, t->n, &lim, &f, err, sizeof err);
	if (r != MH_GRIB2_OK) {
		/* seule la section 5 quelconque du mode 2 peut être refusée dès l'ouverture (plus de 32 bits) */
		if (x || f || !err[0])
			__builtin_trap();
		return;
	}
	if (mh_grib2_nombre(f) != 1)
		__builtin_trap();
	mh_grib2_valeurs v;
	r = mh_grib2_decoder(f, 0, &v, err, sizeof err);
	if (x) {
		if (r != MH_GRIB2_OK || v.n != n)
			__builtin_trap();
		for (size_t i = 0; i < n; i++) {
			const int manque = etat && etat[i] != G2E_PRESENT;
			if (manque ? !isnan(v.v[i]) : v.v[i] != (double)x[i])
				__builtin_trap();
		}
	} else if (r == MH_GRIB2_OK) {
		size_t nan = 0;
		for (size_t i = 0; i < v.n; i++) {
			if (isnan(v.v[i]))
				nan++;
			else if (!isfinite(v.v[i]))
				__builtin_trap();
		}
		if (v.n != n || nan != v.manquants)
			__builtin_trap();
	} else if (v.v || !err[0]) {
		__builtin_trap();
	}
	mh_grib2_valeurs_liberer(&v);
	mh_grib2_fermer(f);
}

/* Sections 5 et 7 quelconques : d[0] template, d[1] et d[2] taille de la grille, 38 octets de
 * template (octets 12 à 49 de la section 5), puis la section 7. */
static void sections(const uint8_t *d, size_t n)
{
	if (n < 41)
		return;
	static const uint16_t modeles[4] = {0, 2, 3, 42};
	const uint16_t modele = modeles[d[0] % 4u];
	const uint32_t ni = 1u + d[1] % 40u, nj = 1u + d[2] % 40u;
	const size_t corps = modele == 0 ? 10 : modele == 2 ? 36 : modele == 3 ? 38 : 14;
	g2e_tampon t = {0}, s5 = {0};
	en_tete(&t, ni, nj);
	g2e_u32(&s5, ni * nj);
	g2e_u16(&s5, modele);
	g2e_octets(&s5, d + 3, corps);
	g2e_section(&t, 5, s5.d, s5.n);
	const uint8_t sans = 255;
	g2e_section(&t, 6, &sans, 1);
	g2e_section(&t, 7, d + 41, n - 41);
	g2e_fin(&t, 0);
	decoder_tout(&t, nullptr, nullptr, (size_t)ni * nj);
	g2e_liberer(&s5);
	g2e_liberer(&t);
}

static void aller_retour(const uint8_t *d, size_t n)
{
	if (n < 9)
		return;
	static const uint16_t modeles[4] = {0, 2, 3, 42};
	static uint32_t x[2048];
	static uint8_t etat[2048];
	size_t nx = (n - 5) / 4;
	if (nx > 2048)
		nx = 2048;
	g2e_donnees p = {.modele = modeles[d[0] % 4u], .indicateur = (d[1] & 1u) ? 0 : 255, .graine = d[2],
			 .increment = d[3] % 5u, .forcer = G2E_AUTO};
	const int complexe = p.modele == 2 || p.modele == 3;
	/* complexe : valeurs sur 28 bits au plus, références sur 32 (les différences d'ordre 2 et les
	 * codes « manquant » y tiennent toujours) */
	const unsigned bits = complexe ? 1u + d[4] % 28u : 1u + d[4] % 32u;
	p.bits = complexe ? 32 : bits;
	if (complexe) {
		p.manquants = (d[1] >> 1) % 3u;
		p.ordre = 1u + ((d[1] >> 3) & 1u);
	} else if (p.modele == 42) {
		p.options = (d[1] & 2u) ? 0x0e : 0x06;
		if (bits <= 4 && (d[1] & 4u))
			p.options |= 0x10u;
		p.bloc = 8u << ((d[1] >> 3) % 4u);
		p.rsi = 1u + d[2] % 200u;
	}
	for (size_t i = 0; i < nx; i++) {
		uint32_t v;
		memcpy(&v, d + 5 + 4 * i, 4);
		x[i] = (v >> 3) & (0xFFFFFFFFu >> (32u - bits));
		const unsigned h = v & 7u;
		etat[i] = G2E_PRESENT;
		if (p.indicateur == 0 && h == 1)
			etat[i] = G2E_HORS_BITMAP;
		else if (p.manquants >= 1 && h == 2)
			etat[i] = G2E_MANQUANT_1;
		else if (p.manquants == 2 && h == 3)
			etat[i] = G2E_MANQUANT_2;
	}
	g2e_tampon t = {0};
	en_tete(&t, (uint32_t)nx, 1);
	g2e_donnees_ecrire(&t, &p, x, etat, nx);
	g2e_fin(&t, 0);
	decoder_tout(&t, x, etat, nx);
	g2e_liberer(&t);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
	if (size < 1)
		return 0;
	switch (data[0] % 4u) {
	case 0:
		ccsds(data + 1, size - 1);
		break;
	case 1:
		bz2(data + 1, size - 1);
		break;
	case 2:
		sections(data + 1, size - 1);
		break;
	default:
		aller_retour(data + 1, size - 1);
		break;
	}
	return 0;
}
