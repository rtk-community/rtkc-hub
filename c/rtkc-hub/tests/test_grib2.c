/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2 (src/grib2*.c, propre au hub C). AUCUN fichier réel, aucun réseau : tous les
 * messages sont fabriqués ici par l'encodeur d'essai (tests/grib2_encodeur.c) à partir d'un champ
 * analytique connu, puis relus.
 *
 *   - chaque template pris en charge (grille 3.0 ; produits 4.0 et 4.8 ; données 5.0, 5.2, 5.3,
 *     5.42), valeurs comparées une à une ;
 *   - limites : 0 bit, 32 bits, bitmap (0, 254, 255), valeurs manquantes, les 16 modes de
 *     balayage, grille décalée, grille qui fait le tour, point sur un nœud ou un bord, hors grille ;
 *   - plusieurs messages et plusieurs champs par message, recherche par identifiant ;
 *   - refus clairs : grilles 3.101 et autres, données 5.40, 5.41, options CCSDS non prises en charge ;
 *   - entrées hostiles : toutes les troncatures, longueurs mensongères, compteurs géants, plafonds,
 *     mutation d'un octet à chaque position, boucle de mutations déterministe ;
 *   - CCSDS et bzip2 : vecteurs indépendants (tests/grib2_vecteurs.h), et pour bzip2 les fichiers
 *     fabriqués par tools/grib2_bz2_vecteurs.py (libbz2 de Python) dans le dossier de --bz2.
 *
 * Emploi : test-grib2 [--graines DOSSIER] [--bz2 DOSSIER]
 *   --graines : écrit des messages d'essai (graines de fuzzing, entrées du script bzip2) et sort.
 */
#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "grib2.h"
#include "grib2_interne.h"

#include "grib2_encodeur.h"
#include "grib2_vecteurs.h"

static int failures, checks;
static long hostiles; /* entrées hostiles éprouvées */

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			if (failures < 60)                                                         \
				fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond); \
		}                                                                                  \
	} while (0)

#define N_ELEM(t) (sizeof(t) / sizeof((t)[0]))

/* ---- Fabrication d'un cas ------------------------------------------------------------------ */

/* Géométrie en millionièmes de degré, indépendante du sens de balayage. */
typedef struct {
	unsigned bal;
	uint32_t ni, nj;
	int32_t sud, ouest, pas_i, pas_j;
} geo;

typedef struct {
	geo q;
	g2e_grille g;
	g2e_produit p;
	g2e_donnees d;
} cas;

static double champ(double lat, double lon)
{
	return 950.0 + 0.5 * lat + 0.25 * lon + 0.01 * lat * lon;
}

static void grille_poser(cas *c, unsigned bal, uint32_t ni, uint32_t nj, double sud, double ouest, double pas_i,
			 double pas_j)
{
	geo *q = &c->q;
	q->bal = bal;
	q->ni = ni;
	q->nj = nj;
	q->sud = (int32_t)lround(sud * 1e6);
	q->ouest = (int32_t)lround(ouest * 1e6);
	q->pas_i = (int32_t)lround(pas_i * 1e6);
	q->pas_j = (int32_t)lround(pas_j * 1e6);
	const int32_t est = (q->ouest + (int32_t)(ni - 1) * q->pas_i) % 360000000;
	const int32_t nord = q->sud + (int32_t)(nj - 1) * q->pas_j;
	c->g = (g2e_grille){.ni = ni, .nj = nj, .drapeaux = 0x30, .balayage = (uint8_t)bal};
	c->g.lo1 = (bal & 0x80u) ? est : q->ouest;
	c->g.lo2 = (bal & 0x80u) ? q->ouest : est;
	c->g.la1 = (bal & 0x40u) ? q->sud : nord;
	c->g.la2 = (bal & 0x40u) ? nord : q->sud;
	c->g.di = (uint32_t)q->pas_i;
	c->g.dj = (uint32_t)q->pas_j;
}

static cas cas_defaut(void)
{
	cas c;
	memset(&c, 0, sizeof c);
	grille_poser(&c, 0x00, 9, 6, 47.5, 5.0, 0.5, 0.5);
	c.p = (g2e_produit){.modele = 0, .categorie = 3, .numero = 0, .unite = 1, .echeance = 6, .type1 = 1,
			    .sans_valeur1 = 1, .type2 = 255};
	c.d = (g2e_donnees){.modele = 0, .bits = 18, .e = 0, .d = 2, .r = 0.0f, .indicateur = 255, .bloc = 32,
			    .rsi = 128, .options = 0x0e, .forcer = G2E_AUTO, .graine = 1};
	return c;
}

/* Nœud (i, j) dans l'ordre de balayage : position (longitude continue depuis l'ouest) et rang. */
static void noeud_attendu(const geo *q, uint32_t i, uint32_t j, double *lat, double *lon, size_t *rang)
{
	const uint32_t ci = (q->bal & 0x80u) ? q->ni - 1 - i : i;
	const uint32_t cj = (q->bal & 0x40u) ? j : q->nj - 1 - j;
	*lon = ((double)q->ouest + (double)ci * q->pas_i) / 1e6;
	*lat = ((double)q->sud + (double)cj * q->pas_j) / 1e6;
	if (q->bal & 0x20u)
		*rang = (size_t)i * q->nj + (((q->bal & 0x10u) && i % 2) ? q->nj - 1 - j : j);
	else
		*rang = (size_t)j * q->ni + (((q->bal & 0x10u) && j % 2) ? q->ni - 1 - i : i);
}

static double valeur_attendue(const g2e_donnees *d, uint32_t x)
{
	return ((double)d->r + (double)x * ldexp(1.0, d->e)) * pow(10.0, -d->d);
}

/* Entiers du champ analytique, rangés dans l'ordre du flux. */
static uint32_t *remplir(const cas *c)
{
	const size_t n = (size_t)c->q.ni * c->q.nj;
	uint32_t *x = calloc(n, sizeof *x);
	if (!x)
		abort();
	for (uint32_t j = 0; j < c->q.nj; j++)
		for (uint32_t i = 0; i < c->q.ni; i++) {
			double lat, lon;
			size_t r;
			noeud_attendu(&c->q, i, j, &lat, &lon, &r);
			const double brut = (champ(lat, lon) * pow(10.0, c->d.d) - (double)c->d.r) / ldexp(1.0, c->d.e);
			x[r] = (uint32_t)llround(brut);
		}
	return x;
}

static void message(g2e_tampon *t, const cas *c, const uint32_t *x, const uint8_t *etat)
{
	const size_t debut = g2e_debut(t, 0, 78, 2026, 12, 16, 6, 0, 0);
	g2e_grille_ecrire(t, &c->g);
	g2e_produit_ecrire(t, &c->p);
	g2e_donnees_ecrire(t, &c->d, x, etat, (size_t)c->q.ni * c->q.nj);
	g2e_fin(t, debut);
}

static int proche(double a, double b, double tol)
{
	return fabs(a - b) <= tol;
}

/* Relit le champ `rang` : valeurs une à une, nœuds, points interpolés. */
static void verifier(const mh_grib2 *f, size_t rang, const cas *c, const uint32_t *x, const uint8_t *etat)
{
	const mh_grib2_champ *ch = mh_grib2_champ_n(f, rang);
	CHECK(ch != nullptr);
	if (!ch)
		return;
	const geo *q = &c->q;
	const size_t n = (size_t)q->ni * q->nj;
	char err[200];
	mh_grib2_valeurs v;
	int r = mh_grib2_decoder(f, rang, &v, err, sizeof err);
	CHECK(r == MH_GRIB2_OK);
	if (r != MH_GRIB2_OK) {
		fprintf(stderr, "  décodage : %s (%s)\n", err, mh_grib2_code_texte(r));
		return;
	}
	CHECK(v.n == n && ch->grille.ni == q->ni && ch->grille.nj == q->nj && ch->grille.etat == MH_GRIB2_OK);
	size_t manquants = 0, ecarts = 0, noeuds = 0;
	const double pas = pow(10.0, -c->d.d) * ldexp(1.0, c->d.e);
	for (uint32_t j = 0; j < q->nj; j++)
		for (uint32_t i = 0; i < q->ni; i++) {
			double lat, lon, la, lo;
			size_t ra, rg;
			noeud_attendu(q, i, j, &lat, &lon, &ra);
			if (mh_grib2_noeud(&ch->grille, i, j, &la, &lo, &rg) != MH_GRIB2_OK || rg != ra ||
			    !proche(la, lat, 1e-9) || !proche(fmod(lo - lon + 720.0, 360.0), 0.0, 1e-9))
				noeuds++;
			const int manque = etat && etat[ra] != G2E_PRESENT;
			manquants += (size_t)manque;
			double lu = 0;
			int rp = mh_grib2_point(&ch->grille, &v, lat, lon, MH_GRIB2_BILINEAIRE, &lu);
			double lu2 = 0;
			int rp2 = mh_grib2_point(&ch->grille, &v, lat, lon, MH_GRIB2_PLUS_PROCHE, &lu2);
			if (manque) {
				ecarts += !isnan(v.v[ra]) || rp != MH_GRIB2_E_MANQUANT || rp2 != MH_GRIB2_E_MANQUANT;
			} else {
				const double att = valeur_attendue(&c->d, x[ra]);
				const double tol = 1e-9 * (1.0 + fabs(att));
				ecarts += !proche(v.v[ra], att, tol) || rp != MH_GRIB2_OK || rp2 != MH_GRIB2_OK ||
					  !proche(lu, att, tol) || !proche(lu2, att, tol);
			}
		}
	CHECK(noeuds == 0);
	CHECK(ecarts == 0);
	CHECK(v.manquants == manquants);
	/* Points quelconques : le champ est bilinéaire dans chaque maille, l'interpolation est donc
	 * exacte à l'arrondi du codage près (un demi-pas par nœud). */
	if (!etat && q->ni > 1 && q->nj > 1) {
		size_t faux = 0;
		uint32_t s = 12345u + (uint32_t)rang;
		for (int k = 0; k < 200; k++) {
			s = s * 1664525u + 1013904223u;
			const double u = (double)(s >> 8) / 16777216.0;
			s = s * 1664525u + 1013904223u;
			const double w = (double)(s >> 8) / 16777216.0;
			const double lon = ((double)q->ouest + u * (double)(q->ni - 1) * q->pas_i) / 1e6;
			const double lat = ((double)q->sud + w * (double)(q->nj - 1) * q->pas_j) / 1e6;
			double lu = 0;
			if (mh_grib2_point(&ch->grille, &v, lat, lon, MH_GRIB2_BILINEAIRE, &lu) != MH_GRIB2_OK ||
			    !proche(lu, champ(lat, lon), 0.51 * pas + 1e-9))
				faux++;
		}
		CHECK(faux == 0);
	}
	mh_grib2_valeurs_liberer(&v);
	CHECK(v.v == nullptr && v.n == 0);
}

/* Fabrique, ouvre et vérifie un cas d'un seul champ. Rend le code d'ouverture. */
static void aller_retour(const cas *c, const uint8_t *etat)
{
	uint32_t *x = remplir(c);
	g2e_tampon t = {0};
	message(&t, c, x, etat);
	mh_grib2 *f = nullptr;
	char err[200];
	int r = mh_grib2_ouvrir(t.d, t.n, nullptr, &f, err, sizeof err);
	CHECK(r == MH_GRIB2_OK && mh_grib2_nombre(f) == 1);
	if (r == MH_GRIB2_OK)
		verifier(f, 0, c, x, etat);
	else
		fprintf(stderr, "  ouverture : %s\n", err);
	mh_grib2_fermer(f);
	g2e_liberer(&t);
	free(x);
}

/* Ouvre un tampon et décode son premier champ : codes rendus. */
static int ouvrir_code(const uint8_t *d, size_t n, const mh_grib2_limites *lim, int *code_decodage, char *err, size_t en)
{
	mh_grib2 *f = nullptr;
	if (code_decodage)
		*code_decodage = -1;
	int r = mh_grib2_ouvrir(d, n, lim, &f, err, en);
	if (r == MH_GRIB2_OK && code_decodage) {
		mh_grib2_valeurs v;
		*code_decodage = mh_grib2_decoder(f, 0, &v, err, en);
		mh_grib2_valeurs_liberer(&v);
	}
	mh_grib2_fermer(f);
	return r;
}

/* ---- Essais : templates -------------------------------------------------------------------- */

static void essai_simple(void)
{
	/* de 1 à 32 bits : entiers pseudo-aléatoires sur toute la plage, échelles E et D variées */
	static const unsigned bits[] = {1, 2, 7, 8, 9, 12, 16, 17, 24, 31, 32};
	for (size_t b = 0; b < N_ELEM(bits); b++) {
		cas c = cas_defaut();
		c.d.bits = bits[b];
		c.d.e = (int)(b % 5) - 2;
		c.d.d = (int)(b % 4) - 1;
		c.d.r = (float)(-125.5 + (double)b);
		const size_t n = (size_t)c.q.ni * c.q.nj;
		uint32_t *x = calloc(n, sizeof *x);
		if (!x)
			abort();
		uint32_t s = 99u + bits[b];
		for (size_t i = 0; i < n; i++) {
			s = s * 1664525u + 1013904223u;
			x[i] = (s ^ (s >> 13)) & (0xFFFFFFFFu >> (32u - bits[b]));
		}
		x[0] = 0;
		x[n - 1] = 0xFFFFFFFFu >> (32u - bits[b]);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.n == n && v.manquants == 0);
		size_t ecarts = 0;
		for (size_t i = 0; v.v && i < n; i++) {
			const double att = valeur_attendue(&c.d, x[i]);
			ecarts += !proche(v.v[i], att, 1e-12 * (1.0 + fabs(att)));
		}
		CHECK(ecarts == 0);
		CHECK(mh_grib2_champ_n(f, 0)->bits == bits[b] && mh_grib2_champ_n(f, 0)->modele_donnees == 0);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* 0 bit : champ constant égal à la valeur de référence, section 7 vide */
	cas c = cas_defaut();
	c.d.bits = 0;
	c.d.r = 101325.0f;
	c.d.d = 0;
	const size_t n = (size_t)c.q.ni * c.q.nj;
	uint32_t *x = calloc(n, sizeof *x);
	if (!x)
		abort();
	g2e_tampon t = {0};
	message(&t, &c, x, nullptr);
	mh_grib2 *f = nullptr;
	CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
	mh_grib2_valeurs v;
	CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.n == n);
	size_t ecarts = 0;
	for (size_t i = 0; v.v && i < n; i++)
		ecarts += v.v[i] != 101325.0;
	CHECK(ecarts == 0);
	double p = 0;
	CHECK(mh_grib2_point(&mh_grib2_champ_n(f, 0)->grille, &v, 48.123, 6.789, MH_GRIB2_BILINEAIRE, &p) ==
		      MH_GRIB2_OK &&
	      p == 101325.0);
	mh_grib2_valeurs_liberer(&v);
	mh_grib2_fermer(f);
	g2e_liberer(&t);
	free(x);
	/* le champ analytique, en codage simple */
	c = cas_defaut();
	aller_retour(&c, nullptr);
}

static void essai_balayage(void)
{
	/* les 16 combinaisons des quatre bits de balayage, sur une grille non carrée */
	for (unsigned k = 0; k < 16; k++) {
		cas c = cas_defaut();
		grille_poser(&c, k << 4, 7, 5, -3.0, 357.5, 0.75, 0.4);
		aller_retour(&c, nullptr);
	}
	/* mêmes modes, pas déduits des coins (drapeaux à 0, pas absents) */
	for (unsigned k = 0; k < 16; k++) {
		cas c = cas_defaut();
		grille_poser(&c, k << 4, 6, 4, 40.0, 0.0, 0.5, 0.25);
		c.g.drapeaux = 0;
		c.g.di = c.g.dj = 0xFFFFFFFFu;
		aller_retour(&c, nullptr);
	}
}

static void essai_grille(void)
{
	char err[200];
	/* angle de base et subdivisions : unités de 1/1000 de degré */
	{
		cas c = cas_defaut();
		grille_poser(&c, 0x40, 5, 4, 10.0, 20.0, 1.0, 2.0);
		c.g.base = 1;
		c.g.sub = 1000;
		c.g.la1 /= 1000;
		c.g.la2 /= 1000;
		c.g.lo1 /= 1000;
		c.g.lo2 /= 1000;
		c.g.di /= 1000;
		c.g.dj /= 1000;
		aller_retour(&c, nullptr);
		/* angle de base sans subdivisions : refus */
		c.g.sub = 0;
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
		free(x);
	}
	/* une seule colonne, une seule ligne, un seul point */
	{
		cas c = cas_defaut();
		grille_poser(&c, 0x00, 1, 5, 44.0, 3.0, 0.5, 0.5);
		aller_retour(&c, nullptr);
		grille_poser(&c, 0x40, 6, 1, 44.0, 3.0, 0.5, 0.5);
		aller_retour(&c, nullptr);
		grille_poser(&c, 0x00, 1, 1, 44.0, 3.0, 0.5, 0.5);
		aller_retour(&c, nullptr);
	}
	/* grille décalée d'un demi-pas : tous les points en i (bits 5 et 6), en j (bit 7), les deux */
	for (unsigned dec = 1; dec < 4; dec++)
		for (unsigned k = 0; k < 4; k++) {
			cas c = cas_defaut();
			const unsigned bal = (k << 6) | ((dec & 1u) ? 0x0Cu : 0u) | ((dec & 2u) ? 0x02u : 0u);
			grille_poser(&c, bal, 6, 5, 30.0, 10.0, 1.0, 0.5);
			/* le fichier annonce les coins NON décalés ; les vrais nœuds sont un demi-pas plus loin
			 * dans le sens du balayage */
			const int si = (bal & 0x80u) ? -1 : 1, sj = (bal & 0x40u) ? 1 : -1;
			if (dec & 1u)
				c.q.ouest += si * c.q.pas_i / 2;
			if (dec & 2u)
				c.q.sud += sj * c.q.pas_j / 2;
			aller_retour(&c, nullptr);
		}
	/* quinconce (une ligne sur deux décalée) et lignes raccourcies : grille refusée, message clair */
	{
		static const unsigned refus[] = {0x08, 0x04, 0x0D};
		for (size_t k = 0; k < N_ELEM(refus); k++) {
			cas c = cas_defaut();
			c.g.balayage = (uint8_t)refus[k];
			uint32_t *x = remplir(&c);
			g2e_tampon t = {0};
			message(&t, &c, x, nullptr);
			int rd;
			CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK);
			CHECK(rd == MH_GRIB2_E_GRILLE && strstr(err, "quinconce"));
			g2e_liberer(&t);
			free(x);
		}
	}
	/* grille mondiale de 2° qui fait le tour, première longitude à 180° (comme ECMWF) */
	{
		cas c = cas_defaut();
		grille_poser(&c, 0x00, 180, 5, -4.0, 180.0, 2.0, 2.0);
		c.d.bits = 20;
		const size_t n = (size_t)c.q.ni * c.q.nj;
		uint32_t *x = calloc(n, sizeof *x);
		if (!x)
			abort();
		for (size_t i = 0; i < n; i++)
			x[i] = (uint32_t)(1000 * (i / 180) + (i % 180) * 3);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->grille.periodique == 1);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK);
		double p = 0;
		/* ligne 0 = 4° N. Colonne 0 à 180° E, colonne 90 à 0°, colonne 179 à 178° E. */
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 180.0, 0, &p) == MH_GRIB2_OK && proche(p, 0.0, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, -180.0, 0, &p) == MH_GRIB2_OK && proche(p, 0.0, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 0.0, 0, &p) == MH_GRIB2_OK && proche(p, 2.70, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 360.0, 0, &p) == MH_GRIB2_OK && proche(p, 2.70, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 178.0, 0, &p) == MH_GRIB2_OK && proche(p, 5.37, 1e-9));
		/* entre la dernière colonne (178° E, 5,37) et la première (180°, 0,00) : la couture */
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 179.0, 0, &p) == MH_GRIB2_OK && proche(p, 2.685, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 179.5, 0, &p) == MH_GRIB2_OK && proche(p, 5.37 * 0.25, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 179.9, MH_GRIB2_PLUS_PROCHE, &p) == MH_GRIB2_OK &&
		      proche(p, 0.0, 1e-9));
		/* à un cheveu à l'ouest de la couture : c'est la première colonne, pas la dernière */
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 179.99999999999997, 0, &p) == MH_GRIB2_OK &&
		      proche(p, 0.0, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 4.0, 179.99999999999997, MH_GRIB2_PLUS_PROCHE, &p) == MH_GRIB2_OK &&
		      proche(p, 0.0, 1e-9));
		CHECK(mh_grib2_point(&ch->grille, &v, 3.0, -179.0, 0, &p) == MH_GRIB2_OK &&
		      proche(p, (0.0 + 0.03 + 10.0 + 10.03) / 4, 1e-9));
		/* toujours bornée en latitude */
		CHECK(mh_grib2_point(&ch->grille, &v, 4.01, 10.0, 0, &p) == MH_GRIB2_E_HORS_GRILLE);
		CHECK(mh_grib2_point(&ch->grille, &v, -4.01, 10.0, 0, &p) == MH_GRIB2_E_HORS_GRILLE);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* bords, coins, hors grille : jamais une valeur inventée */
	{
		cas c = cas_defaut(); /* 47,5 à 50 N, 5 à 9 E, pas de 0,5 */
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_grille *g = &mh_grib2_champ_n(f, 0)->grille;
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK);
		double p = -1;
		static const double dedans[][2] = {{47.5, 5.0}, {47.5, 9.0}, {50.0, 5.0}, {50.0, 9.0}, {47.5, 7.3},
						   {50.0, 7.3}, {48.2, 5.0}, {48.2, 9.0}, {48.75, 7.25}};
		for (size_t k = 0; k < N_ELEM(dedans); k++) {
			CHECK(mh_grib2_point(g, &v, dedans[k][0], dedans[k][1], 0, &p) == MH_GRIB2_OK &&
			      proche(p, champ(dedans[k][0], dedans[k][1]), 0.0051));
			CHECK(mh_grib2_point(g, &v, dedans[k][0], dedans[k][1] - 360.0, 0, &p) == MH_GRIB2_OK);
		}
		/* sur un bord à l'arrondi des calculs près (10^-13 degré dehors) : c'est le bord */
		static const double au_bord[][2] = {{48.0, 4.9999999999999}, {48.0, 9.0000000000001},
						    {47.4999999999999, 7.0}, {50.0000000000001, 7.0}};
		for (size_t k = 0; k < N_ELEM(au_bord); k++)
			CHECK(mh_grib2_point(g, &v, au_bord[k][0], au_bord[k][1], 0, &p) == MH_GRIB2_OK &&
			      proche(p, champ(au_bord[k][0], au_bord[k][1]), 0.0051));
		static const double dehors[][2] = {{47.4999, 7.0}, {50.0001, 7.0}, {48.0, 4.9999}, {48.0, 9.0001},
						   {-48.0, 7.0}, {48.0, 187.0}, {48.0, -7.0},	 {90.0, 7.0},
						   {-90.0, 7.0}, {91.0, 7.0}};
		for (size_t k = 0; k < N_ELEM(dehors); k++) {
			p = -1;
			CHECK(mh_grib2_point(g, &v, dehors[k][0], dehors[k][1], 0, &p) == MH_GRIB2_E_HORS_GRILLE &&
			      p == -1);
			CHECK(mh_grib2_point(g, &v, dehors[k][0], dehors[k][1], MH_GRIB2_PLUS_PROCHE, &p) ==
			      MH_GRIB2_E_HORS_GRILLE);
		}
		/* arguments invalides */
		CHECK(mh_grib2_point(g, &v, (double)NAN, 7.0, 0, &p) == MH_GRIB2_E_ARGUMENT);
		CHECK(mh_grib2_point(g, &v, 48.0, (double)INFINITY, 0, &p) == MH_GRIB2_E_ARGUMENT);
		CHECK(mh_grib2_point(g, &v, 48.0, 7.0, (mh_grib2_interpolation)7, &p) == MH_GRIB2_E_ARGUMENT);
		CHECK(mh_grib2_point(nullptr, &v, 48.0, 7.0, 0, &p) == MH_GRIB2_E_ARGUMENT);
		CHECK(mh_grib2_point(g, &v, 48.0, 7.0, 0, nullptr) == MH_GRIB2_E_ARGUMENT);
		mh_grib2_valeurs court = {.v = v.v, .n = v.n - 1};
		CHECK(mh_grib2_point(g, &court, 48.0, 7.0, 0, &p) == MH_GRIB2_E_ARGUMENT);
		double la, lo;
		size_t rg;
		CHECK(mh_grib2_noeud(g, 9, 0, &la, &lo, &rg) == MH_GRIB2_E_HORS_GRILLE);
		CHECK(mh_grib2_noeud(g, 0, 6, &la, &lo, &rg) == MH_GRIB2_E_HORS_GRILLE);
		/* plus proche voisin : à 48,74 N 7,26 E le nœud le plus proche est 48,5 N 7,5 E */
		CHECK(mh_grib2_point(g, &v, 48.74, 7.26, MH_GRIB2_PLUS_PROCHE, &p) == MH_GRIB2_OK &&
		      proche(p, champ(48.5, 7.5), 0.0051));
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* grilles refusées avec un message clair ; le champ reste listé */
	{
		static const struct {
			unsigned modele, liste, source;
			const char *mot;
		} refus[] = {{101, 0, 0, "3.101"}, {1, 0, 0, "3.1 "}, {40, 0, 0, "3.40"}, {0, 2, 0, "réduite"},
			     {0, 0, 1, "prédéfinie"}};
		for (size_t k = 0; k < N_ELEM(refus); k++) {
			cas c = cas_defaut();
			c.g.modele = (uint16_t)refus[k].modele;
			c.g.liste = (uint8_t)refus[k].liste;
			c.g.source = (uint8_t)refus[k].source;
			uint32_t *x = remplir(&c);
			g2e_tampon t = {0};
			message(&t, &c, x, nullptr);
			mh_grib2 *f = nullptr;
			CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, err, sizeof err) == MH_GRIB2_OK);
			const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
			CHECK(ch && ch->grille.etat == MH_GRIB2_E_GRILLE && ch->categorie == 3);
			mh_grib2_valeurs v;
			CHECK(mh_grib2_decoder(f, 0, &v, err, sizeof err) == MH_GRIB2_E_GRILLE && v.v == nullptr);
			CHECK(strstr(err, refus[k].mot) != nullptr);
			if (refus[k].modele == 101)
				CHECK(strstr(err, "regular-lat-lon") != nullptr);
			double p;
			mh_grib2_valeurs faux = {.v = &p, .n = 1};
			CHECK(ch && mh_grib2_point(&ch->grille, &faux, 48.0, 7.0, 0, &p) == MH_GRIB2_E_GRILLE);
			mh_grib2_fermer(f);
			g2e_liberer(&t);
			free(x);
		}
	}
	/* grilles incohérentes : refus de tout le fichier */
	{
		for (int k = 0; k < 7; k++) {
			cas c = cas_defaut();
			switch (k) {
			case 0:
				c.g.lo2 += 400000; /* dernière longitude à près d'un pas de l'attendu */
				break;
			case 1:
				c.g.la2 -= 400000;
				break;
			case 2:
				c.g.balayage = 0x40; /* annoncé du sud au nord, latitudes du nord au sud */
				break;
			case 3:
				c.g.di = 0;
				break;
			case 4:
				c.g.la1 = 91000000;
				break;
			case 5:
				c.g.ni = 0;
				break;
			default:
				c.g.di = 90000000; /* 9 points à 90° : plus d'un tour */
				break;
			}
			uint32_t *x = remplir(&c);
			g2e_tampon t = {0};
			message(&t, &c, x, nullptr);
			if (k == 5) /* l'encodeur a écrit 0 point : remettre le compte du cas pour ne tester que Ni */
				t.d[16 + 21 + 9] = 54;
			CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_FORMAT);
			CHECK(strstr(err, "grille") != nullptr);
			g2e_liberer(&t);
			free(x);
		}
		/* Ni × Nj différent du nombre de points annoncé */
		cas c = cas_defaut();
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		t.d[16 + 21 + 9] = 55;
		CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
		free(x);
	}
}

static void essai_produit(void)
{
	/* 4.0 : unités de temps, échéance négative, niveaux */
	static const struct {
		unsigned unite;
		int32_t echeance;
		int connue;
		int64_t secondes;
	} temps[] = {{0, 90, 1, 5400},	{1, 6, 1, 21600},   {2, 2, 1, 172800}, {10, 4, 1, 43200}, {11, 3, 1, 64800},
		     {12, 1, 1, 43200}, {13, 45, 1, 45},    {1, -3, 1, -10800}, {3, 1, 0, 0},	  {4, 1, 0, 0},
		     {255, 0, 0, 0}};
	/* 2026-12-16 06:00:00 UTC */
	const int64_t ref = 1797400800LL;
	for (size_t k = 0; k < N_ELEM(temps); k++) {
		cas c = cas_defaut();
		c.p.unite = (uint8_t)temps[k].unite;
		c.p.echeance = temps[k].echeance;
		c.p.type1 = 103;
		c.p.sans_valeur1 = 0;
		c.p.echelle1 = 0;
		c.p.valeur1 = 2;
		c.p.coordonnees = (uint16_t)(k % 3);
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->reference == ref && ch->etat_produit == MH_GRIB2_OK && ch->modele_produit == 0);
		CHECK(ch && ch->unite_temps == temps[k].unite && ch->echeance == temps[k].echeance);
		CHECK(ch && ch->echeance_connue == temps[k].connue && ch->validite_connue == temps[k].connue);
		CHECK(ch && (!temps[k].connue ||
			     (ch->echeance_s == temps[k].secondes && ch->validite == ref + temps[k].secondes)));
		CHECK(ch && ch->niveau_type == 103 && ch->niveau_connu && ch->niveau == 2.0 && ch->niveau2_type == 255 &&
		      !ch->niveau2_connu);
		CHECK(ch && ch->discipline == 0 && ch->centre == 78 && ch->sens_reference == 1 && !ch->intervalle);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* niveaux : facteur d'échelle positif, négatif, valeur négative, couche entre deux surfaces */
	{
		cas c = cas_defaut();
		c.p.type1 = 100;
		c.p.sans_valeur1 = 0;
		c.p.echelle1 = -2;
		c.p.valeur1 = 850; /* 850 × 10² Pa */
		c.p.type2 = 106;
		c.p.echelle2 = 3;
		c.p.valeur2 = -1500; /* -1,5 m */
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->niveau_type == 100 && ch->niveau_connu && proche(ch->niveau, 85000.0, 1e-6));
		CHECK(ch && ch->niveau2_type == 106 && ch->niveau2_connu && proche(ch->niveau2, -1.5, 1e-9));
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* 4.8 : cumul sur 3 h, fin de l'intervalle */
	{
		cas c = cas_defaut();
		c.p.modele = 8;
		c.p.categorie = 1;
		c.p.numero = 52;
		c.p.echeance = 3;
		c.p.fin[0] = 2026;
		c.p.fin[1] = 12;
		c.p.fin[2] = 16;
		c.p.fin[3] = 12;
		c.p.statistique = 1;
		c.p.duree_unite = 1;
		c.p.duree = 3;
		aller_retour(&c, nullptr);
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->modele_produit == 8 && ch->etat_produit == MH_GRIB2_OK && ch->intervalle == 1);
		CHECK(ch && ch->statistique == 1 && ch->duree == 3 && ch->duree_unite == 1);
		CHECK(ch && ch->echeance_s == 10800 && ch->validite_connue && ch->validite == ref + 21600);
		CHECK(ch && ch->categorie == 1 && ch->numero == 52);
		mh_grib2_fermer(f);
		/* fin d'intervalle impossible (30 février) : validité inconnue, pas inventée */
		const size_t s4 = 16 + 21 + 72;
		CHECK(t.d[s4 + 4] == 4 && t.d[s4 + 36] == 12 && t.d[s4 + 37] == 16);
		t.d[s4 + 36] = 2;
		t.d[s4 + 37] = 30;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && !ch->validite_connue && ch->validite == 0);
		mh_grib2_fermer(f);
		/* aucun intervalle annoncé : refus */
		t.d[s4 + 41] = 0;
		CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, nullptr, 0) == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
		free(x);
	}
	/* produit non pris en charge (4.1, ensemble) : listé, catégorie et numéro lus, valeurs décodables,
	 * mais introuvable par niveau */
	{
		cas c = cas_defaut();
		c.p.modele = 1;
		c.p.categorie = 0;
		c.p.numero = 0;
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->etat_produit == MH_GRIB2_E_PRODUIT && ch->modele_produit == 1 && ch->categorie == 0 &&
		      ch->numero == 0 && !ch->niveau_connu && !ch->validite_connue);
		size_t rang = 99;
		CHECK(mh_grib2_trouver(f, &MH_GRIB2_TEMPERATURE_2M, 0, &rang) == MH_GRIB2_E_INTROUVABLE && rang == 99);
		const mh_grib2_id sans_niveau = {0, 0, 0, -1, 0, 0.0};
		CHECK(mh_grib2_trouver(f, &sans_niveau, 0, &rang) == MH_GRIB2_OK && rang == 0);
		verifier(f, 0, &c, x, nullptr);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
		free(x);
	}
	/* dates de référence : 29 février d'une année bissextile ou non, mois 13, heure 24 */
	{
		static const struct {
			int a, m, j, h;
			int ok;
			int64_t t;
		} dates[] = {{2024, 2, 29, 0, 1, 1709164800LL}, {2026, 2, 29, 0, 0, 0}, {2000, 2, 29, 12, 1, 951825600LL},
			     {2100, 2, 29, 0, 0, 0},		 {2026, 13, 1, 0, 0, 0}, {2026, 12, 31, 24, 0, 0},
			     {1970, 1, 1, 0, 1, 0},		 {2026, 4, 31, 0, 0, 0}, {2026, 0, 1, 0, 0, 0},
			     {1969, 12, 31, 23, 1, -3600}};
		for (size_t k = 0; k < N_ELEM(dates); k++) {
			cas c = cas_defaut();
			uint32_t *x = remplir(&c);
			g2e_tampon t = {0};
			const size_t debut = g2e_debut(&t, 0, 98, dates[k].a, dates[k].m, dates[k].j, dates[k].h, 0, 0);
			g2e_grille_ecrire(&t, &c.g);
			g2e_produit_ecrire(&t, &c.p);
			g2e_donnees_ecrire(&t, &c.d, x, nullptr, 54);
			g2e_fin(&t, debut);
			mh_grib2 *f = nullptr;
			int r = mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0);
			CHECK(r == (dates[k].ok ? MH_GRIB2_OK : MH_GRIB2_E_FORMAT));
			CHECK(!dates[k].ok || (mh_grib2_champ_n(f, 0) && mh_grib2_champ_n(f, 0)->reference == dates[k].t));
			mh_grib2_fermer(f);
			g2e_liberer(&t);
			free(x);
		}
	}
}

static void essai_bitmap(void)
{
	char err[200];
	cas c = cas_defaut();
	const size_t n = (size_t)c.q.ni * c.q.nj;
	uint8_t *etat = calloc(n, 1);
	if (!etat)
		abort();
	static const uint16_t modeles[] = {0, 2, 3, 42};
	/* motifs : un point sur trois absent, tout présent, un seul présent, tout absent */
	for (int motif = 0; motif < 4; motif++)
		for (size_t m = 0; m < N_ELEM(modeles); m++) {
			for (size_t i = 0; i < n; i++)
				etat[i] = motif == 0   ? (i % 3 == 1 ? G2E_HORS_BITMAP : G2E_PRESENT)
					  : motif == 1 ? G2E_PRESENT
					  : motif == 2 ? (i == 17 ? G2E_PRESENT : G2E_HORS_BITMAP)
						       : G2E_HORS_BITMAP;
			c.d.modele = modeles[m];
			c.d.ordre = 2;
			c.d.bits = modeles[m] == 2 || modeles[m] == 3 ? 20 : 18;
			c.d.indicateur = 0;
			aller_retour(&c, etat);
		}
	/* interpolation près d'un trou : un nœud manquant de poids nul ne gêne pas, sinon erreur */
	{
		c = cas_defaut();
		c.d.indicateur = 0;
		memset(etat, 0, n);
		etat[1 * 9 + 4] = G2E_HORS_BITMAP; /* ligne 1 (49,5 N), colonne 4 (7 E) */
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		message(&t, &c, x, etat);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, 0);
		CHECK(ch && ch->bitmap == 0 && ch->valeurs == n - 1);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.manquants == 1);
		double p = -1;
		CHECK(mh_grib2_point(&ch->grille, &v, 49.5, 7.0, 0, &p) == MH_GRIB2_E_MANQUANT && p == -1);
		CHECK(mh_grib2_point(&ch->grille, &v, 49.6, 7.1, 0, &p) == MH_GRIB2_E_MANQUANT && p == -1);
		CHECK(mh_grib2_point(&ch->grille, &v, 49.5, 6.9, 0, &p) == MH_GRIB2_E_MANQUANT);
		/* sur l'arête voisine (colonne 3) et sur le nœud voisin : le trou a un poids nul */
		CHECK(mh_grib2_point(&ch->grille, &v, 49.7, 6.5, 0, &p) == MH_GRIB2_OK &&
		      proche(p, champ(49.7, 6.5), 0.0051));
		CHECK(mh_grib2_point(&ch->grille, &v, 49.5, 6.5, 0, &p) == MH_GRIB2_OK);
		CHECK(mh_grib2_point(&ch->grille, &v, 50.0, 7.0, 0, &p) == MH_GRIB2_OK);
		/* plus proche voisin : manquant seulement si le nœud le plus proche l'est */
		CHECK(mh_grib2_point(&ch->grille, &v, 49.6, 7.1, MH_GRIB2_PLUS_PROCHE, &p) == MH_GRIB2_E_MANQUANT);
		CHECK(mh_grib2_point(&ch->grille, &v, 49.8, 7.1, MH_GRIB2_PLUS_PROCHE, &p) == MH_GRIB2_OK);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		/* le nombre de valeurs ne correspond plus au bitmap : refus au décodage */
		const size_t s5 = 16 + 21 + 72 + 34;
		CHECK(t.d[s5 + 4] == 5 && t.d[s5 + 8] == n - 1);
		t.d[s5 + 8] = (uint8_t)n;
		int rd;
		CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_FORMAT);
		t.d[s5 + 8] = (uint8_t)(n - 1);
		/* bitmap prédéfini (indicateur 3) : refus clair */
		const size_t s6 = s5 + 21;
		CHECK(t.d[s6 + 4] == 6 && t.d[s6 + 5] == 0);
		t.d[s6 + 5] = 3;
		CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_BITMAP);
		CHECK(strstr(err, "bitmap") != nullptr);
		/* bitmap « déjà défini » sans bitmap avant lui */
		t.d[s6 + 5] = 254;
		CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
		free(x);
	}
	/* bitmap plus court que la grille */
	{
		c = cas_defaut();
		uint32_t *x = remplir(&c);
		g2e_tampon t = {0};
		const size_t debut = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
		g2e_grille_ecrire(&t, &c.g);
		g2e_produit_ecrire(&t, &c.p);
		g2e_tampon tmp = {0};
		g2e_donnees_ecrire(&tmp, &c.d, x, nullptr, n);
		g2e_octets(&t, tmp.d, 21); /* section 5 */
		static const uint8_t bm[] = {0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}; /* 48 bits pour 54 points */
		g2e_section(&t, 6, bm, sizeof bm);
		g2e_octets(&t, tmp.d + 21 + 6, tmp.n - 27);
		g2e_fin(&t, debut);
		CHECK(ouvrir_code(t.d, t.n, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_TRONQUE);
		g2e_liberer(&tmp);
		g2e_liberer(&t);
		free(x);
	}
	free(etat);
}

static void essai_complexe(void)
{
	/* champ analytique : 5.2 et 5.3 (ordres 1 et 2), sans et avec valeurs manquantes, plusieurs
	 * découpages en groupes */
	cas c = cas_defaut();
	grille_poser(&c, 0x00, 23, 17, 41.0, 354.0, 0.6, 0.35);
	const size_t n = (size_t)c.q.ni * c.q.nj;
	uint8_t *etat = calloc(n, 1);
	if (!etat)
		abort();
	for (unsigned modele = 2; modele <= 3; modele++)
		for (unsigned ordre = 1; ordre <= (modele == 3 ? 2u : 1u); ordre++)
			for (unsigned manq = 0; manq <= 2; manq++)
				for (unsigned graine = 0; graine < 12; graine++) {
					c.d.modele = (uint16_t)modele;
					c.d.ordre = ordre;
					c.d.manquants = manq;
					c.d.graine = graine;
					c.d.increment = graine % 4;
					c.d.bits = 20;
					uint32_t s = graine * 7919u + manq;
					for (size_t i = 0; i < n; i++) {
						s = s * 1664525u + 1013904223u;
						const unsigned h = (s >> 20) % 100;
						etat[i] = G2E_PRESENT;
						if (manq && graine % 3 != 2) {
							/* trous isolés et plages entières manquantes */
							if (h < 7 || (i / 29) % 5 == 3)
								etat[i] = G2E_MANQUANT_1;
							else if (manq == 2 && (h < 12 || (i / 31) % 6 == 2))
								etat[i] = G2E_MANQUANT_2;
						}
					}
					if (manq && graine == 5)
						memset(etat, G2E_MANQUANT_1, n); /* tout manque */
					if (manq && graine == 7) {
						memset(etat, G2E_MANQUANT_1, n); /* une seule valeur présente */
						etat[n / 2] = G2E_PRESENT;
					}
					aller_retour(&c, manq ? etat : nullptr);
				}
	free(etat);
	/* entiers quelconques sur 1 à 30 bits, ordre 0, 1, 2 : relus à l'identique */
	for (unsigned bits = 1; bits <= 30; bits += (bits < 4 ? 1 : 5))
		for (unsigned ordre = 0; ordre <= 2; ordre++) {
			c = cas_defaut();
			grille_poser(&c, 0x00, 40, 25, 0.0, 0.0, 0.1, 0.1);
			c.d.modele = ordre ? 3 : 2;
			c.d.ordre = ordre;
			c.d.bits = 32;
			c.d.d = 0;
			c.d.graine = bits + ordre;
			uint32_t x[1000];
			uint32_t s = bits * 31u + ordre;
			for (size_t i = 0; i < 1000; i++) {
				s = s * 1664525u + 1013904223u;
				x[i] = (s >> 2) & (0xFFFFFFFFu >> (32u - bits));
				if (i % 97 > 60)
					x[i] = x[i - 1]; /* plages constantes : groupes de largeur 0 */
			}
			g2e_tampon t = {0};
			message(&t, &c, x, nullptr);
			mh_grib2 *f = nullptr;
			CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
			mh_grib2_valeurs v;
			CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.n == 1000);
			size_t ecarts = 0;
			for (size_t i = 0; v.v && i < 1000; i++)
				ecarts += v.v[i] != (double)x[i];
			CHECK(ecarts == 0);
			mh_grib2_valeurs_liberer(&v);
			mh_grib2_fermer(f);
			g2e_liberer(&t);
		}
	/* champ constant : tous les groupes de largeur 0 */
	c = cas_defaut();
	c.d.modele = 3;
	c.d.ordre = 2;
	c.d.bits = 20;
	{
		uint32_t x[54];
		for (int i = 0; i < 54; i++)
			x[i] = 4242;
		g2e_tampon t = {0};
		message(&t, &c, x, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.v && v.v[0] == 42.42 && v.v[53] == 42.42);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		/* découpage « ligne par ligne » (octet 22 = 0) : refus clair */
		const size_t s5 = 16 + 21 + 72 + 34;
		CHECK(t.d[s5 + 21] == 1);
		t.d[s5 + 21] = 0;
		int rd;
		char err[200];
		CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_DONNEES);
		g2e_liberer(&t);
	}
}

static void essai_ccsds(void)
{
	static const unsigned bits[] = {1, 2, 4, 8, 9, 12, 16, 17, 24, 32};
	static const unsigned blocs[] = {8, 16, 32, 64};
	static const unsigned rsis[] = {1, 2, 128, 4096};
	static const unsigned options[] = {0x0e, 0x08, 0x00, 0x18, 0x10, 0x04};
	static const int forcer[] = {G2E_AUTO, G2E_BRUT, 0, 3, G2E_SECONDE};
	cas c = cas_defaut();
	grille_poser(&c, 0x00, 31, 19, 41.0, 354.0, 0.6, 0.35);
	c.d.modele = 42;
	const size_t n = (size_t)c.q.ni * c.q.nj;
	uint32_t *x = calloc(n, sizeof *x);
	if (!x)
		abort();
	unsigned tour = 0;
	for (size_t b = 0; b < N_ELEM(bits); b++)
		for (size_t k = 0; k < N_ELEM(blocs); k++)
			for (size_t o = 0; o < N_ELEM(options); o++)
				for (size_t fo = 0; fo < N_ELEM(forcer); fo++, tour++) {
					const uint32_t xmax = 0xFFFFFFFFu >> (32u - bits[b]);
					c.d.bits = bits[b];
					c.d.bloc = blocs[k];
					c.d.rsi = rsis[tour % N_ELEM(rsis)];
					c.d.options = options[o];
					c.d.forcer = forcer[fo];
					c.d.d = 0;
					/* données : marche lente avec plages constantes (blocs nuls), sauts aux bornes */
					uint32_t s = tour * 2654435761u + 7u;
					uint32_t v0 = xmax / 2;
					const int petit = forcer[fo] != G2E_AUTO && forcer[fo] != G2E_BRUT;
					for (size_t i = 0; i < n; i++) {
						s = s * 1664525u + 1013904223u;
						const unsigned h = (s >> 16) & 0xFFu;
						if ((i / 97) % 3 == 1) {
							/* plage constante */
						} else if (h < 4 && !petit) {
							v0 = (h & 1u) ? xmax : 0;
						} else if (h < 8 && !petit) {
							v0 = s & xmax;
						} else {
							uint32_t pas = (s >> 8) % 4;
							if (pas > xmax)
								pas = xmax;
							if ((s & 1u) && v0 <= xmax - pas)
								v0 += pas;
							else if (v0 >= pas)
								v0 -= pas;
						}
						/* sans prétraitement, un découpage forcé à peu de bits exige de petites valeurs */
						x[i] = petit && !(options[o] & 0x08u) ? (v0 % 7) & xmax : v0;
					}
					g2e_tampon t = {0};
					message(&t, &c, x, nullptr);
					mh_grib2 *f = nullptr;
					CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
					mh_grib2_valeurs v;
					int r = mh_grib2_decoder(f, 0, &v, nullptr, 0);
					/* « restreint » n'existe que pour 1 à 4 bits (sans effet au-delà de 8) */
					if ((options[o] & 0x10u) && bits[b] > 4 && bits[b] <= 8) {
						CHECK(r == MH_GRIB2_E_DONNEES && v.v == nullptr);
						mh_grib2_fermer(f);
						g2e_liberer(&t);
						continue;
					}
					CHECK(r == MH_GRIB2_OK && v.n == n);
					size_t ecarts = 0;
					for (size_t i = 0; v.v && i < n; i++)
						ecarts += v.v[i] != (double)x[i];
					CHECK(ecarts == 0);
					mh_grib2_valeurs_liberer(&v);
					mh_grib2_fermer(f);
					g2e_liberer(&t);
				}
	free(x);
	/* « reste du segment » ailleurs qu'en début de segment : 10 blocs quelconques, puis des zéros
	 * jusqu'au 64e bloc et au-delà (RSI de 128 et de 4096 blocs de 8), sans et avec prétraitement */
	for (unsigned k = 0; k < 4; k++) {
		uint32_t z[1000];
		for (unsigned i = 0; i < 1000; i++)
			z[i] = i < 80 ? 100 + (i * 37) % 50 : 0;
		const unsigned opt = (k & 1u) ? 0x08 : 0x00, rsi = (k & 2u) ? 4096 : 128;
		g2e_tampon t = {0};
		g2e_ccsds(&t, z, 1000, 8, 8, rsi, opt, G2E_AUTO);
		const mh_grib2_aec_params p = {.bits = 8, .bloc = 8, .rsi = rsi, .options = opt};
		uint32_t lu[1000];
		CHECK(t.n < 120); /* les zéros tiennent bien en quelques codes */
		CHECK(mh_grib2_aec_decoder(t.d, t.n, &p, lu, 1000) == MH_GRIB2_OK && memcmp(lu, z, sizeof z) == 0);
		g2e_liberer(&t);
	}
	/* le champ analytique en 5.42, options d'ECMWF (0x0e), 16 et 24 bits */
	c = cas_defaut();
	c.d.modele = 42;
	aller_retour(&c, nullptr);
	c.d.bits = 24;
	grille_poser(&c, 0x40, 40, 30, -10.0, 350.0, 0.25, 0.25);
	aller_retour(&c, nullptr);
	/* 0 bit : champ constant, section 7 vide */
	c = cas_defaut();
	c.d.modele = 42;
	c.d.bits = 0;
	c.d.r = 273.0f;
	c.d.d = 0;
	{
		uint32_t zeros[54] = {0};
		g2e_tampon t = {0};
		message(&t, &c, zeros, nullptr);
		mh_grib2 *f = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, nullptr, 0) == MH_GRIB2_OK);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(f, 0, &v, nullptr, 0) == MH_GRIB2_OK && v.v && v.v[0] == 273.0 && v.v[53] == 273.0);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(f);
		g2e_liberer(&t);
	}
	/* options refusées avec un message clair : échantillons signés, bourrage de RSI, bloc de 12,
	 * « restreint » avec 5 à 8 bits */
	{
		static const struct {
			unsigned options, bloc, bits;
		} refus[] = {{0x0f, 32, 16}, {0x2e, 32, 16}, {0x0e, 12, 16}, {0x1e, 32, 7}};
		for (size_t k = 0; k < N_ELEM(refus); k++) {
			c = cas_defaut();
			c.d.modele = 42;
			c.d.d = 0;
			uint32_t petits[54];
			for (int i = 0; i < 54; i++)
				petits[i] = (uint32_t)i;
			c.d.bits = 16;
			g2e_tampon t = {0};
			message(&t, &c, petits, nullptr);
			const size_t s5 = 16 + 21 + 72 + 34;
			CHECK(t.d[s5 + 4] == 5 && t.d[s5 + 21] == 0x0e && t.d[s5 + 22] == 32 && t.d[s5 + 19] == 16);
			t.d[s5 + 21] = (uint8_t)refus[k].options;
			t.d[s5 + 22] = (uint8_t)refus[k].bloc;
			t.d[s5 + 19] = (uint8_t)refus[k].bits;
			int rd;
			char err[300];
			CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_DONNEES);
			CHECK(strstr(err, "CCSDS") != nullptr);
			g2e_liberer(&t);
		}
	}
}

/* Décodeur CCSDS seul : vecteurs de libaec, flux fabriqués bit à bit, erreurs. */
static void essai_ccsds_direct(void)
{
	uint32_t s[256];
#define VECTEUR(nom, bits_, bloc_, rsi_, opt_)                                                         \
	do {                                                                                           \
		const mh_grib2_aec_params p = {.bits = bits_, .bloc = bloc_, .rsi = rsi_, .options = opt_}; \
		const size_t nv = N_ELEM(nom##_X);                                                     \
		CHECK(mh_grib2_aec_decoder(nom, sizeof nom, &p, s, nv) == MH_GRIB2_OK);                \
		CHECK(memcmp(s, nom##_X, sizeof nom##_X) == 0);                                        \
		/* toute troncature est refusée ou rend le même début (les derniers bits sont du bourrage) */ \
		for (size_t l = 0; l < sizeof nom; l++) {                                              \
			int r = mh_grib2_aec_decoder(nom, l, &p, s, nv);                               \
			CHECK(r == MH_GRIB2_E_TRONQUE || r == MH_GRIB2_E_FORMAT ||                     \
			      (r == MH_GRIB2_OK && memcmp(s, nom##_X, sizeof nom##_X) == 0));          \
		}                                                                                      \
		CHECK(mh_grib2_aec_decoder(nom, sizeof nom / 2, &p, s, nv) != MH_GRIB2_OK);            \
	} while (0)
	VECTEUR(AEC_A, 4, 8, 1, 0x08);
	VECTEUR(AEC_B, 16, 16, 4, 0x0e);
	VECTEUR(AEC_C, 3, 8, 128, 0x00);
	VECTEUR(AEC_D, 24, 32, 128, 0x0e);
#undef VECTEUR
	/* flux écrits à la main, 8 bits, blocs de 8, sans prétraitement (identifiant de 3 bits) */
	const mh_grib2_aec_params p8 = {.bits = 8, .bloc = 8, .rsi = 4, .options = 0};
	g2e_tampon t = {0};
	/* un bloc sans compression (id 7), puis « 3 blocs nuls » (id 0, bit 0, suite 001) */
	g2e_bits(&t, 7, 3);
	for (unsigned i = 0; i < 8; i++)
		g2e_bits(&t, 200 + i, 8);
	g2e_bits(&t, 0, 3);
	g2e_bits(&t, 0, 1);
	g2e_bits(&t, 1, 3);
	g2e_aligner(&t);
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 32) == MH_GRIB2_OK);
	CHECK(s[0] == 200 && s[7] == 207 && s[8] == 0 && s[31] == 0);
	/* 33 échantillons : il en manque un */
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 33) == MH_GRIB2_E_TRONQUE);
	g2e_liberer(&t);
	/* « 4 blocs nuls » alors qu'il n'en reste que 3 dans le RSI : compteur menteur */
	g2e_bits(&t, 7, 3);
	for (unsigned i = 0; i < 8; i++)
		g2e_bits(&t, i, 8);
	g2e_bits(&t, 0, 4);
	g2e_bits(&t, 1, 4);
	g2e_aligner(&t);
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 40) == MH_GRIB2_E_FORMAT);
	g2e_liberer(&t);
	/* « reste du segment » (suite 00001) au début d'un RSI de 4 blocs : 4 blocs nuls */
	g2e_bits(&t, 0, 4);
	g2e_bits(&t, 1, 5);
	g2e_bits(&t, 7, 3);
	for (unsigned i = 0; i < 8; i++)
		g2e_bits(&t, 9, 8);
	g2e_aligner(&t);
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 40) == MH_GRIB2_OK && s[31] == 0 && s[32] == 9 && s[39] == 9);
	g2e_liberer(&t);
	/* découpage k = 2 (id 3) : suite fondamentale trop longue pour 8 bits (64 zéros) */
	g2e_bits(&t, 3, 3);
	g2e_bits(&t, 0, 32);
	g2e_bits(&t, 0, 32);
	g2e_bits(&t, 1, 1);
	g2e_bits(&t, 0xFFFFFFFFu, 32);
	g2e_bits(&t, 0xFFFFFFFFu, 32);
	g2e_aligner(&t);
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 8) == MH_GRIB2_E_FORMAT);
	g2e_liberer(&t);
	/* découpage k = 0 (id 1) : une valeur de 300 ne tient pas sur 8 bits ; 255 tient */
	for (unsigned fs = 255; fs <= 300; fs += 45) {
		g2e_bits(&t, 1, 3);
		for (unsigned i = 0; i < fs / 30; i++)
			g2e_bits(&t, 0, 30);
		g2e_bits(&t, 1, fs % 30 + 1);
		g2e_bits(&t, 0x7Fu, 7); /* sept valeurs nulles */
		g2e_aligner(&t);
		int r = mh_grib2_aec_decoder(t.d, t.n, &p8, s, 8);
		CHECK(fs == 255 ? (r == MH_GRIB2_OK && s[0] == 255 && s[1] == 0 && s[7] == 0) : r == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
	}
	/* seconde extension : paire (300, 0) impossible sur 8 bits */
	g2e_bits(&t, 0, 3);
	g2e_bits(&t, 1, 1);
	for (int i = 0; i < 1410; i++)
		g2e_bits(&t, 0, 32); /* m = 45150 = 300 × 301 / 2 */
	g2e_bits(&t, 0, 30);
	g2e_bits(&t, 1, 1);
	g2e_aligner(&t);
	CHECK(mh_grib2_aec_decoder(t.d, t.n, &p8, s, 8) == MH_GRIB2_E_FORMAT);
	g2e_liberer(&t);
	/* rien que des zéros : suite fondamentale jamais finie */
	uint8_t zeros[64] = {0};
	const mh_grib2_aec_params pre = {.bits = 16, .bloc = 32, .rsi = 128, .options = 0x0e};
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &pre, s, 200) == MH_GRIB2_E_TRONQUE);
	CHECK(mh_grib2_aec_decoder(zeros, 0, &pre, s, 1) == MH_GRIB2_E_TRONQUE);
	CHECK(mh_grib2_aec_decoder(nullptr, 0, &pre, s, 0) == MH_GRIB2_OK);
	/* paramètres impossibles */
	mh_grib2_aec_params q = pre;
	q.bits = 0;
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &q, s, 1) == MH_GRIB2_E_FORMAT);
	q.bits = 33;
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &q, s, 1) == MH_GRIB2_E_FORMAT);
	q = pre;
	q.rsi = 0;
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &q, s, 1) == MH_GRIB2_E_FORMAT);
	q.rsi = 4097;
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &q, s, 1) == MH_GRIB2_E_FORMAT);
	q = pre;
	q.bloc = 0;
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, &q, s, 1) == MH_GRIB2_E_DONNEES);
	CHECK(mh_grib2_aec_decoder(zeros, sizeof zeros, nullptr, s, 1) == MH_GRIB2_E_ARGUMENT);
}

/* ---- Essais : fichiers de plusieurs messages ----------------------------------------------- */

/* Les cinq grandeurs utiles, un message chacune, un codage différent chacune. */
static void fichier_meteo(g2e_tampon *t, cas cs[5], uint32_t *xs[5])
{
	static const struct {
		unsigned cat, num, type1;
		int val1, sans;
		unsigned type2;
		uint16_t donnees;
	} v[5] = {{3, 0, 1, 0, 1, 255, 0}, {0, 0, 103, 2, 0, 255, 2}, {0, 6, 103, 2, 0, 255, 3}, {1, 1, 103, 2, 0, 255, 42},
		  {1, 64, 1, 0, 1, 8, 3}};
	for (int k = 0; k < 5; k++) {
		cs[k] = cas_defaut();
		grille_poser(&cs[k], (unsigned)(k % 4) << 6, 12, 9, 44.0, 2.0, 0.25, 0.25);
		cs[k].p.categorie = (uint8_t)v[k].cat;
		cs[k].p.numero = (uint8_t)v[k].num;
		cs[k].p.type1 = (uint8_t)v[k].type1;
		cs[k].p.valeur1 = v[k].val1;
		cs[k].p.sans_valeur1 = v[k].sans;
		cs[k].p.type2 = (uint8_t)v[k].type2;
		cs[k].p.sans_valeur2 = 1;
		cs[k].d.modele = v[k].donnees;
		cs[k].d.ordre = 2;
		cs[k].d.bits = 20;
		cs[k].d.d = 2 - k % 2;
		xs[k] = remplir(&cs[k]);
		message(t, &cs[k], xs[k], nullptr);
	}
}

static void essai_plusieurs(void)
{
	cas cs[5];
	uint32_t *xs[5];
	g2e_tampon t = {0};
	fichier_meteo(&t, cs, xs);
	mh_grib2 *f = nullptr;
	char err[200];
	CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, err, sizeof err) == MH_GRIB2_OK);
	CHECK(mh_grib2_nombre(f) == 5 && mh_grib2_champ_n(f, 5) == nullptr && mh_grib2_nombre(nullptr) == 0);
	const mh_grib2_id *ids[5] = {&MH_GRIB2_PRESSION_SOL, &MH_GRIB2_TEMPERATURE_2M, &MH_GRIB2_ROSEE_2M,
				     &MH_GRIB2_HUMIDITE_2M, &MH_GRIB2_VAPEUR_INTEGREE};
	size_t decalage = 0;
	for (size_t k = 0; k < 5; k++) {
		size_t rang = 99;
		CHECK(mh_grib2_trouver(f, ids[k], 0, &rang) == MH_GRIB2_OK && rang == k);
		CHECK(mh_grib2_trouver(f, ids[k], k + 1, &rang) == MH_GRIB2_E_INTROUVABLE);
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, k);
		CHECK(ch && ch->message == k && ch->decalage == decalage && memcmp(t.d + ch->decalage, "GRIB", 4) == 0);
		decalage += (size_t)g2_u64(t.d + decalage + 8);
		verifier(f, k, &cs[k], xs[k], nullptr);
	}
	size_t rang = 99;
	CHECK(mh_grib2_trouver(f, &MH_GRIB2_ALTITUDE_SOL, 0, &rang) == MH_GRIB2_E_INTROUVABLE && rang == 99);
	const mh_grib2_id t10 = {0, 0, 0, 103, 1, 10.0}; /* température à 10 m : absente */
	CHECK(mh_grib2_trouver(f, &t10, 0, &rang) == MH_GRIB2_E_INTROUVABLE);
	const mh_grib2_id tout = {-1, -1, -1, -1, 0, 0.0};
	CHECK(mh_grib2_trouver(f, &tout, 3, &rang) == MH_GRIB2_OK && rang == 3);
	CHECK(mh_grib2_trouver(f, nullptr, 0, &rang) == MH_GRIB2_E_ARGUMENT);
	mh_grib2_valeurs v;
	CHECK(mh_grib2_decoder(f, 5, &v, err, sizeof err) == MH_GRIB2_E_ARGUMENT && v.v == nullptr);
	mh_grib2_fermer(f);
	/* plafond du nombre de champs */
	mh_grib2_limites lim = {.champs_max = 4};
	CHECK(mh_grib2_ouvrir(t.d, t.n, &lim, &f, err, sizeof err) == MH_GRIB2_E_LIMITE && f == nullptr);
	lim.champs_max = 5;
	CHECK(mh_grib2_ouvrir(t.d, t.n, &lim, &f, err, sizeof err) == MH_GRIB2_OK);
	mh_grib2_fermer(f);
	/* des octets inconnus entre deux messages, ou après le dernier : refus */
	g2e_tampon u = {0};
	const size_t l0 = (size_t)g2_u64(t.d + 8);
	g2e_octets(&u, t.d, l0);
	g2e_octets(&u, "\0\0\0\0", 4);
	g2e_octets(&u, t.d + l0, t.n - l0);
	CHECK(mh_grib2_ouvrir(u.d, u.n, nullptr, &f, err, sizeof err) == MH_GRIB2_E_FORMAT && strstr(err, "GRIB"));
	g2e_liberer(&u);
	g2e_octets(&u, t.d, t.n);
	g2e_octets(&u, "fin", 3);
	CHECK(mh_grib2_ouvrir(u.d, u.n, nullptr, &f, err, sizeof err) == MH_GRIB2_E_TRONQUE);
	g2e_liberer(&u);
	g2e_liberer(&t);

	/* un seul message, plusieurs champs : section locale, puis reprise en 4 (même grille, bitmap
	 * « déjà défini »), en 3 (nouvelle grille) et en 2 */
	{
		const size_t debut = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
		g2e_section(&t, 2, (const uint8_t *)"usage local", 11);
		g2e_grille_ecrire(&t, &cs[0].g);
		const size_t n = 108;
		uint8_t etat[108];
		for (size_t i = 0; i < n; i++)
			etat[i] = i % 5 == 2 ? G2E_HORS_BITMAP : G2E_PRESENT;
		cas a = cs[0];
		a.d.indicateur = 0;
		g2e_produit_ecrire(&t, &a.p);
		g2e_donnees_ecrire(&t, &a.d, xs[0], etat, n);
		cas b = cs[1];
		b.q = cs[0].q;
		b.d.indicateur = 254;
		uint32_t *xb = remplir(&b);
		g2e_produit_ecrire(&t, &b.p);
		g2e_donnees_ecrire(&t, &b.d, xb, etat, n);
		g2e_grille_ecrire(&t, &cs[2].g);
		g2e_produit_ecrire(&t, &cs[2].p);
		g2e_donnees_ecrire(&t, &cs[2].d, xs[2], nullptr, n);
		g2e_section(&t, 2, nullptr, 0);
		g2e_grille_ecrire(&t, &cs[3].g);
		g2e_produit_ecrire(&t, &cs[3].p);
		g2e_donnees_ecrire(&t, &cs[3].d, xs[3], nullptr, n);
		g2e_fin(&t, debut);
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, err, sizeof err) == MH_GRIB2_OK && mh_grib2_nombre(f) == 4);
		verifier(f, 0, &a, xs[0], etat);
		verifier(f, 1, &b, xb, etat);
		verifier(f, 2, &cs[2], xs[2], nullptr);
		verifier(f, 3, &cs[3], xs[3], nullptr);
		CHECK(mh_grib2_champ_n(f, 1) && mh_grib2_champ_n(f, 1)->bitmap == 254 &&
		      mh_grib2_champ_n(f, 3)->message == 0);
		mh_grib2_fermer(f);
		free(xb);
		g2e_liberer(&t);
		/* bitmap « déjà défini » après un changement de grille : il ne vaut plus */
		const size_t d2 = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
		g2e_grille_ecrire(&t, &cs[0].g);
		g2e_produit_ecrire(&t, &a.p);
		g2e_donnees_ecrire(&t, &a.d, xs[0], etat, n);
		g2e_grille_ecrire(&t, &cs[0].g);
		g2e_produit_ecrire(&t, &b.p);
		g2e_donnees_ecrire(&t, &b.d, xs[0], etat, n);
		g2e_fin(&t, d2);
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &f, err, sizeof err) == MH_GRIB2_E_FORMAT);
		g2e_liberer(&t);
	}
	for (int k = 0; k < 5; k++)
		free(xs[k]);
}

/* ---- Essais : entrées hostiles ------------------------------------------------------------- */

/* Ouvre, décode tout, lit des points. Rien ne doit planter ; ce qui est accepté est cohérent. */
static int eprouver(const uint8_t *d, size_t n, const mh_grib2_limites *lim)
{
	hostiles++;
	mh_grib2 *f = nullptr;
	char err[160];
	int r = mh_grib2_ouvrir(d, n, lim, &f, err, sizeof err);
	if (r != MH_GRIB2_OK) {
		if (f != nullptr || err[0] == '\0')
			CHECK(!"ouverture refusée sans message, ou fichier rendu malgré l'erreur");
		return r;
	}
	int premier = MH_GRIB2_OK;
	for (size_t k = 0; k < mh_grib2_nombre(f); k++) {
		const mh_grib2_champ *ch = mh_grib2_champ_n(f, k);
		mh_grib2_valeurs v;
		int rd = mh_grib2_decoder(f, k, &v, err, sizeof err);
		if (rd != MH_GRIB2_OK) {
			if (v.v != nullptr || err[0] == '\0')
				CHECK(!"décodage refusé sans message, ou valeurs rendues malgré l'erreur");
			if (premier == MH_GRIB2_OK)
				premier = rd;
			continue;
		}
		size_t nan = 0, infinis = 0;
		for (size_t i = 0; i < v.n; i++) {
			nan += isnan(v.v[i]) != 0;
			infinis += isinf(v.v[i]) != 0;
		}
		if (v.n != ch->grille.points || nan != v.manquants || infinis)
			CHECK(!"champ accepté incohérent");
		double lat, lon, p;
		if (mh_grib2_noeud(&ch->grille, ch->grille.ni / 2, ch->grille.nj / 2, &lat, &lon, nullptr) == MH_GRIB2_OK) {
			int rp = mh_grib2_point(&ch->grille, &v, lat, lon, MH_GRIB2_BILINEAIRE, &p);
			if (rp != MH_GRIB2_OK && rp != MH_GRIB2_E_MANQUANT)
				CHECK(!"un nœud de la grille est refusé");
			rp = mh_grib2_point(&ch->grille, &v, lat + ch->grille.pas_j / 3, lon + ch->grille.pas_i / 3,
					    MH_GRIB2_BILINEAIRE, &p);
			if (rp == MH_GRIB2_OK && !isfinite(p))
				CHECK(!"valeur non finie rendue");
		}
		mh_grib2_valeurs_liberer(&v);
	}
	mh_grib2_fermer(f);
	return premier;
}

/* Messages de base des essais hostiles : un par codage. */
#define N_BASES 7
static void bases_hostiles(g2e_tampon b[N_BASES])
{
	uint8_t etat[54];
	for (int k = 0; k < N_BASES; k++) {
		cas c = cas_defaut();
		memset(etat, 0, sizeof etat);
		const uint8_t *e = nullptr;
		switch (k) {
		case 0:
			break;
		case 1:
			c.d.modele = 2;
			c.d.bits = 20;
			c.d.manquants = 2;
			for (int i = 0; i < 54; i++)
				etat[i] = i % 7 == 3 ? G2E_MANQUANT_1 : i % 11 == 5 ? G2E_MANQUANT_2 : G2E_PRESENT;
			e = etat;
			break;
		case 2:
			c.d.modele = 3;
			c.d.ordre = 2;
			c.d.bits = 20;
			break;
		case 3:
			c.d.modele = 42;
			break;
		case 4:
			c.d.indicateur = 0;
			for (int i = 0; i < 54; i++)
				etat[i] = i % 4 == 1 ? G2E_HORS_BITMAP : G2E_PRESENT;
			e = etat;
			break;
		case 5:
			c.p.modele = 8;
			c.p.fin[0] = 2026;
			c.p.fin[1] = 12;
			c.p.fin[2] = 16;
			c.p.fin[3] = 9;
			c.d.modele = 3;
			c.d.ordre = 1;
			c.d.bits = 20;
			c.d.manquants = 1;
			etat[20] = etat[21] = G2E_MANQUANT_1;
			e = etat;
			break;
		default:
			c.d.modele = 42;
			c.d.options = 0x08;
			c.d.bloc = 8;
			c.d.rsi = 2;
			c.d.bits = 24;
			break;
		}
		uint32_t *x = remplir(&c);
		b[k] = (g2e_tampon){0};
		message(&b[k], &c, x, e);
		free(x);
	}
}

static void essai_hostile(void)
{
	char err[200];
	mh_grib2 *f = nullptr;
	/* arguments et tampons dégénérés */
	CHECK(mh_grib2_ouvrir(nullptr, 0, nullptr, &f, err, sizeof err) == MH_GRIB2_E_ARGUMENT);
	CHECK(mh_grib2_ouvrir((const uint8_t *)"", 0, nullptr, nullptr, err, sizeof err) == MH_GRIB2_E_ARGUMENT);
	CHECK(mh_grib2_ouvrir((const uint8_t *)"", 0, nullptr, &f, err, sizeof err) == MH_GRIB2_E_TRONQUE && !f);
	CHECK(mh_grib2_ouvrir((const uint8_t *)"GRIB", 4, nullptr, &f, err, sizeof err) == MH_GRIB2_E_TRONQUE);
	CHECK(mh_grib2_ouvrir((const uint8_t *)"<html>erreur 404</html>", 23, nullptr, &f, err, sizeof err) ==
	      MH_GRIB2_E_FORMAT);
	mh_grib2_fermer(nullptr);
	mh_grib2_valeurs_liberer(nullptr);
	CHECK(strcmp(mh_grib2_code_texte(MH_GRIB2_OK), "succès") == 0 && mh_grib2_code_texte(12345) != nullptr);
	for (int k = 0; k <= MH_GRIB2_E_BZ2; k++)
		CHECK(strcmp(mh_grib2_code_texte(k), "code inconnu") != 0);

	g2e_tampon b[N_BASES];
	bases_hostiles(b);
	for (int k = 0; k < N_BASES; k++) {
		CHECK(eprouver(b[k].d, b[k].n, nullptr) == MH_GRIB2_OK);
		/* toutes les troncatures : jamais acceptées */
		size_t acceptees = 0, sans_tronque = 0;
		for (size_t l = 0; l < b[k].n; l++) {
			/* copie exacte, pour qu'ASan voie toute lecture au-delà de l */
			uint8_t *copie = malloc(l ? l : 1);
			if (!copie)
				abort();
			memcpy(copie, b[k].d, l);
			int r = eprouver(copie, l, nullptr);
			acceptees += r == MH_GRIB2_OK;
			sans_tronque += r != MH_GRIB2_E_TRONQUE;
			free(copie);
		}
		CHECK(acceptees == 0);
		CHECK(sans_tronque == 0);
		/* chaque octet remplacé par 5 valeurs : rien ne plante, ce qui est accepté reste cohérent */
		uint8_t *m = malloc(b[k].n);
		if (!m)
			abort();
		memcpy(m, b[k].d, b[k].n);
		const mh_grib2_limites lim = {.points_max = 1u << 16, .memoire_max = 4u << 20};
		for (size_t pos = 0; pos < b[k].n; pos++) {
			const uint8_t o = m[pos];
			const uint8_t essais[5] = {0x00, 0xFF, (uint8_t)(o ^ 0x01u), (uint8_t)(o ^ 0x80u), (uint8_t)(o + 1u)};
			for (int e = 0; e < 5; e++) {
				m[pos] = essais[e];
				(void)eprouver(m, b[k].n, &lim);
			}
			m[pos] = o;
		}
		/* boucle de mutations déterministe : 1 à 4 octets, parfois une troncature */
		uint32_t s = 2026u + (uint32_t)k;
		for (int it = 0; it < 6000; it++) {
			memcpy(m, b[k].d, b[k].n);
			s = s * 1664525u + 1013904223u;
			const unsigned nb = 1 + (s >> 28) % 4;
			for (unsigned j = 0; j < nb; j++) {
				s = s * 1664525u + 1013904223u;
				const size_t pos = (s >> 8) % b[k].n;
				s = s * 1664525u + 1013904223u;
				m[pos] = (uint8_t)((s >> 30) == 0 ? (m[pos] ^ (1u << ((s >> 8) & 7u))) : (s >> 16));
			}
			s = s * 1664525u + 1013904223u;
			const size_t l = (s >> 29) == 0 ? (s >> 4) % (b[k].n + 1) : b[k].n;
			(void)eprouver(m, l, &lim);
		}
		free(m);
	}

	/* --- longueurs mensongères, sur le message simple (sections à 16, 37, 109, 143, 164, 170) --- */
	const size_t s1 = 16, s3 = 37, s4 = 109, s5 = 143, s6 = 164, s7 = 170;
	uint8_t *m = malloc(b[0].n + 8);
	if (!m)
		abort();
#define RETABLIR() memcpy(m, b[0].d, b[0].n)
	RETABLIR();
	CHECK(m[s1 + 4] == 1 && m[s3 + 4] == 3 && m[s4 + 4] == 4 && m[s5 + 4] == 5 && m[s6 + 4] == 6 && m[s7 + 4] == 7);
	/* édition 1 */
	m[7] = 1;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_EDITION);
	RETABLIR();
	/* longueur totale : un octet de plus (tronqué), un de moins (fin « 7777 » absente), nulle, géante */
	m[15]++;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_TRONQUE);
	m[15] -= 2;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	memset(m + 8, 0, 8);
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	memset(m + 8, 0xFF, 8);
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_TRONQUE);
	RETABLIR();
	/* fin « 7777 » abîmée */
	m[b[0].n - 1] = '8';
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	RETABLIR();
	/* chaque section : longueur géante, nulle, 4, un de plus, un de moins */
	static const size_t sections[] = {16, 37, 109, 143, 164, 170};
	for (size_t k = 0; k < N_ELEM(sections); k++) {
		static const uint32_t faux[] = {0xFFFFFFFFu, 0x80000000u, 0, 4, 0x7FFFFFFFu};
		for (size_t j = 0; j < N_ELEM(faux); j++) {
			RETABLIR();
			m[sections[k]] = (uint8_t)(faux[j] >> 24);
			m[sections[k] + 1] = (uint8_t)(faux[j] >> 16);
			m[sections[k] + 2] = (uint8_t)(faux[j] >> 8);
			m[sections[k] + 3] = (uint8_t)faux[j];
			CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
		}
		RETABLIR();
		m[sections[k] + 3]++;
		CHECK(eprouver(m, b[0].n, nullptr) != MH_GRIB2_OK);
		RETABLIR();
		m[sections[k] + 3]--;
		CHECK(eprouver(m, b[0].n, nullptr) != MH_GRIB2_OK);
	}
	/* numéros de section : inconnu, dans le désordre */
	static const uint8_t numeros[] = {0, 8, 9, 255, 1, 2, 3, 5, 7};
	for (size_t j = 0; j < N_ELEM(numeros); j++) {
		RETABLIR();
		m[s4 + 4] = numeros[j];
		CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	}
	/* compteurs géants : nombre de valeurs (section 5) */
	RETABLIR();
	memset(m + s5 + 5, 0xFF, 4);
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	/* plus de 32 bits par valeur */
	RETABLIR();
	m[s5 + 19] = 33;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	m[s5 + 19] = 255;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	/* 19 bits au lieu de 18 : la section 7 est trop courte */
	RETABLIR();
	m[s5 + 19] = 19;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_TRONQUE);
	/* facteurs d'échelle impossibles, référence non finie */
	RETABLIR();
	m[s5 + 15] = 0x7F;
	m[s5 + 16] = 0xFF; /* E = 32767 */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	RETABLIR();
	m[s5 + 17] = 0x7F;
	m[s5 + 18] = 0xFF; /* D = 32767 */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	RETABLIR();
	m[s5 + 17] = 0xFF;
	m[s5 + 18] = 0xFF; /* D = -32767 */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	RETABLIR();
	m[s5 + 11] = 0x7F;
	m[s5 + 12] = 0x80; /* R = +infini */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	m[s5 + 12] = 0xC0; /* R = NaN */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	/* R et E à la limite : la somme déborde en cours de route */
	RETABLIR();
	m[s5 + 11] = 0x7F;
	m[s5 + 12] = 0x7F;
	m[s5 + 13] = m[s5 + 14] = 0xFF; /* plus grand float */
	m[s5 + 15] = 0x03;
	m[s5 + 16] = 0xF0; /* E = 1008 */
	m[s5 + 17] = 0x80;
	m[s5 + 18] = 0xFA; /* D = -250 */
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_VALEUR);
	/* représentations refusées avec leur nom */
	static const struct {
		unsigned modele;
		const char *mot;
	} refus[] = {{40, "JPEG 2000"}, {41, "PNG"}, {4, "5.4 "}, {50, "5.50"}, {200, "5.200"}, {65535, "5.65535"}};
	for (size_t j = 0; j < N_ELEM(refus); j++) {
		RETABLIR();
		m[s5 + 9] = (uint8_t)(refus[j].modele >> 8);
		m[s5 + 10] = (uint8_t)refus[j].modele;
		int rd;
		CHECK(ouvrir_code(m, b[0].n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_DONNEES);
		CHECK(strstr(err, refus[j].mot) != nullptr);
	}
	/* un template plus long que la section : 5.3 annoncé dans une section 5 de 21 octets */
	RETABLIR();
	m[s5 + 10] = 3;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	RETABLIR();
	m[s5 + 10] = 42;
	CHECK(eprouver(m, b[0].n, nullptr) == MH_GRIB2_E_FORMAT);
	/* plafonds : points, mémoire */
	RETABLIR();
	{
		mh_grib2_limites lim = {.points_max = 53};
		CHECK(eprouver(m, b[0].n, &lim) == MH_GRIB2_E_LIMITE);
		lim.points_max = 54;
		CHECK(eprouver(m, b[0].n, &lim) == MH_GRIB2_OK);
		lim = (mh_grib2_limites){.memoire_max = 54 * 8 - 1};
		CHECK(eprouver(m, b[0].n, &lim) == MH_GRIB2_E_LIMITE);
		lim.memoire_max = 54 * 8;
		CHECK(eprouver(m, b[0].n, &lim) == MH_GRIB2_OK);
		/* CCSDS : le tampon des entiers compte aussi (54 × 4 octets de plus) */
		lim.memoire_max = 54 * 12 - 1;
		CHECK(eprouver(b[3].d, b[3].n, &lim) == MH_GRIB2_E_LIMITE);
		lim.memoire_max = 54 * 12;
		CHECK(eprouver(b[3].d, b[3].n, &lim) == MH_GRIB2_OK);
	}
	free(m);
#undef RETABLIR

	/* --- bombe : 4 milliards de points annoncés dans 200 octets (0 bit par valeur) --- */
	{
		cas c = cas_defaut();
		c.g.ni = c.g.nj = 65535;
		c.g.lo1 = 0;
		c.g.lo2 = 359994507;
		c.g.di = 5493;
		c.g.la1 = 89997253;
		c.g.la2 = -89997253;
		c.g.dj = 2747;
		c.g.drapeaux = 0; /* pas déduits des coins */
		g2e_tampon t = {0};
		const size_t debut = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
		g2e_grille_ecrire(&t, &c.g);
		g2e_produit_ecrire(&t, &c.p);
		static const uint8_t s5c[] = {0xFF, 0xFE, 0x00, 0x01, 0, 0, 0x47, 0xC5, 0xE6, 0x80, 0, 0, 0, 0, 0, 0};
		static const uint8_t s6c[] = {255};
		g2e_section(&t, 5, s5c, sizeof s5c);
		g2e_section(&t, 6, s6c, 1);
		g2e_section(&t, 7, nullptr, 0);
		g2e_fin(&t, debut);
		int rd;
		CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_LIMITE);
		CHECK(strstr(err, "plafond") != nullptr);
		hostiles++;
		/* avec un plafond de points énorme, c'est le plafond de mémoire qui arrête */
		mh_grib2_limites lim = {.points_max = SIZE_MAX, .memoire_max = 1u << 20};
		CHECK(ouvrir_code(t.d, t.n, &lim, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_LIMITE);
		hostiles++;
		g2e_liberer(&t);
	}

	/* --- codage complexe : compteurs menteurs (base 2 : 5.3 ordre 2 ; base 1 : 5.2) --- */
	{
		uint8_t *c3 = malloc(b[2].n);
		if (!c3)
			abort();
#define RETABLIR() memcpy(c3, b[2].d, b[2].n)
		RETABLIR();
		CHECK(c3[s5 + 4] == 5 && c3[s5 + 10] == 3 && c3[s5 + 47] == 2);
		memset(c3 + s5 + 31, 0xFF, 4); /* nombre de groupes géant */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		memset(c3 + s5 + 31, 0, 4); /* aucun groupe */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 35] = 200; /* référence des largeurs : 200 bits */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 36] = 33; /* largeurs codées sur 33 bits */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 46] = 40;
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		memset(c3 + s5 + 42, 0xFF, 4); /* longueur du dernier groupe géante */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		memset(c3 + s5 + 42, 0, 4); /* dernier groupe vide */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		memset(c3 + s5 + 37, 0xFF, 4); /* référence des longueurs géante */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 41] = 255; /* pas des longueurs : les groupes dépassent le nombre de valeurs */
		CHECK(eprouver(c3, b[2].n, nullptr) != MH_GRIB2_OK);
		RETABLIR();
		c3[s5 + 22] = 3; /* gestion des valeurs manquantes inconnue */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 47] = 3; /* ordre 3 */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		c3[s5 + 47] = 0;
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		RETABLIR();
		c3[s5 + 48] = 5; /* 5 octets par valeur initiale */
		CHECK(eprouver(c3, b[2].n, nullptr) == MH_GRIB2_E_FORMAT);
		free(c3);
#undef RETABLIR
		/* différences d'ordre 2 qui débordent : 160 000 points, un groupe de largeur 0, minimum
		 * de 2^31 - 1 ajouté à chaque pas (la somme double dépasse 2^63) */
		cas c = cas_defaut();
		grille_poser(&c, 0x00, 400, 400, 0.0, 0.0, 0.01, 0.01);
		g2e_tampon t = {0};
		const size_t debut = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
		g2e_grille_ecrire(&t, &c.g);
		g2e_produit_ecrire(&t, &c.p);
		g2e_tampon s = {0};
		g2e_u32(&s, 160000);
		g2e_u16(&s, 3);
		g2e_u32(&s, 0);
		g2e_u16(&s, 0);
		g2e_u16(&s, 0);
		g2e_u8(&s, 0); /* 0 bit */
		g2e_u8(&s, 0);
		g2e_u8(&s, 1);
		g2e_u8(&s, 0);
		g2e_u32(&s, 0);
		g2e_u32(&s, 0);
		g2e_u32(&s, 1); /* un groupe */
		g2e_u8(&s, 0);
		g2e_u8(&s, 0);
		g2e_u32(&s, 0);
		g2e_u8(&s, 1);
		g2e_u32(&s, 160000);
		g2e_u8(&s, 0);
		g2e_u8(&s, 2);
		g2e_u8(&s, 4);
		g2e_section(&t, 5, s.d, s.n);
		g2e_liberer(&s);
		static const uint8_t s6c[] = {255};
		g2e_section(&t, 6, s6c, 1);
		static const uint8_t s7c[] = {0, 0, 0, 0, 0, 0, 0, 0, 0x7F, 0xFF, 0xFF, 0xFF};
		g2e_section(&t, 7, s7c, sizeof s7c);
		g2e_fin(&t, debut);
		int rd;
		CHECK(ouvrir_code(t.d, t.n, nullptr, &rd, err, sizeof err) == MH_GRIB2_OK && rd == MH_GRIB2_E_FORMAT);
		CHECK(strstr(err, "débordement") != nullptr);
		hostiles++;
		/* le même avec un minimum de 1 : sommes de 0 à 12,8 milliards, sans débordement */
		t.d[t.n - 4 - 4] = 0;
		t.d[t.n - 4 - 3] = 0;
		t.d[t.n - 4 - 2] = 0;
		t.d[t.n - 4 - 1] = 1;
		mh_grib2 *g = nullptr;
		CHECK(mh_grib2_ouvrir(t.d, t.n, nullptr, &g, err, sizeof err) == MH_GRIB2_OK);
		mh_grib2_valeurs v;
		CHECK(mh_grib2_decoder(g, 0, &v, err, sizeof err) == MH_GRIB2_OK && v.n == 160000);
		/* valeur de rang n : (n - 1) n / 2 */
		CHECK(v.v && v.v[0] == 0 && v.v[1] == 0 && v.v[2] == 1 && v.v[3] == 3 &&
		      v.v[159999] == 159998.0 * 159999.0 / 2.0);
		mh_grib2_valeurs_liberer(&v);
		mh_grib2_fermer(g);
		g2e_liberer(&t);
	}
	/* --- ordre des sections --- */
	{
		cas c = cas_defaut();
		uint32_t *x = remplir(&c);
		g2e_tampon d = {0}; /* sections 5, 6, 7 */
		g2e_donnees_ecrire(&d, &c.d, x, nullptr, 54);
		for (int k = 0; k < 6; k++) {
			g2e_tampon t = {0};
			const size_t debut = g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
			switch (k) {
			case 0: /* produit avant la grille */
				g2e_produit_ecrire(&t, &c.p);
				g2e_grille_ecrire(&t, &c.g);
				g2e_octets(&t, d.d, d.n);
				break;
			case 1: /* pas de produit */
				g2e_grille_ecrire(&t, &c.g);
				g2e_octets(&t, d.d, d.n);
				break;
			case 2: /* pas de données */
				g2e_grille_ecrire(&t, &c.g);
				g2e_produit_ecrire(&t, &c.p);
				break;
			case 3: /* section 7 absente */
				g2e_grille_ecrire(&t, &c.g);
				g2e_produit_ecrire(&t, &c.p);
				g2e_octets(&t, d.d, 21 + 6);
				break;
			case 4: /* aucune section après la 1 */
				break;
			default: /* deux sections 1 */
				t.n = debut;
				(void)g2e_debut(&t, 0, 78, 2026, 12, 16, 6, 0, 0);
				g2e_octets(&t, t.d + 16, 21);
				g2e_grille_ecrire(&t, &c.g);
				g2e_produit_ecrire(&t, &c.p);
				g2e_octets(&t, d.d, d.n);
				break;
			}
			g2e_fin(&t, debut);
			CHECK(eprouver(t.d, t.n, nullptr) == MH_GRIB2_E_FORMAT);
			g2e_liberer(&t);
		}
		g2e_liberer(&d);
		free(x);
	}
	for (int k = 0; k < N_BASES; k++)
		g2e_liberer(&b[k]);
}

/* ---- Essais : unités ----------------------------------------------------------------------- */

static void essai_unites(void)
{
	double y = -1;
	CHECK(mh_grib2_pa_vers_hpa(101325.0, &y) == MH_GRIB2_OK && proche(y, 1013.25, 1e-12));
	CHECK(mh_grib2_pa_vers_hpa(0.0, &y) == MH_GRIB2_OK && y == 0.0);
	y = -1;
	CHECK(mh_grib2_pa_vers_hpa(-1.0, &y) == MH_GRIB2_E_VALEUR && y == -1);
	CHECK(mh_grib2_pa_vers_hpa((double)NAN, &y) == MH_GRIB2_E_VALEUR && y == -1);
	CHECK(mh_grib2_pa_vers_hpa(1.0, nullptr) == MH_GRIB2_E_VALEUR);
	CHECK(mh_grib2_k_vers_c(273.15, &y) == MH_GRIB2_OK && proche(y, 0.0, 1e-12));
	CHECK(mh_grib2_k_vers_c(288.15, &y) == MH_GRIB2_OK && proche(y, 15.0, 1e-12));
	y = -1;
	CHECK(mh_grib2_k_vers_c(-0.1, &y) == MH_GRIB2_E_VALEUR && y == -1);
	CHECK(mh_grib2_k_vers_c((double)INFINITY, &y) == MH_GRIB2_E_VALEUR);
	/* Magnus (Alduchov et Eskridge) : valeurs calculées à la main.
	 * t = 20 °C, td = 10 °C : exp(17,625×10/253,04 - 17,625×20/263,04) = exp(0,696530 - 1,340100) = 52,54 % */
	CHECK(mh_grib2_humidite_relative(293.15, 283.15, &y) == MH_GRIB2_OK && proche(y, 52.54, 0.01));
	CHECK(mh_grib2_humidite_relative(293.15, 293.15, &y) == MH_GRIB2_OK && proche(y, 100.0, 1e-9));
	/* t = 0 °C, td = -10 °C : exp(-176,25/233,04) = exp(-0,756308) = 46,94 % */
	CHECK(mh_grib2_humidite_relative(273.15, 263.15, &y) == MH_GRIB2_OK && proche(y, 46.94, 0.01));
	/* point de rosée un peu au-dessus de la température (arrondi du fichier) : 100 % ; nettement : erreur */
	CHECK(mh_grib2_humidite_relative(293.15, 293.40, &y) == MH_GRIB2_OK && y == 100.0);
	y = -1;
	CHECK(mh_grib2_humidite_relative(293.15, 294.15, &y) == MH_GRIB2_E_VALEUR && y == -1);
	CHECK(mh_grib2_humidite_relative(400.0, 283.15, &y) == MH_GRIB2_E_VALEUR);
	CHECK(mh_grib2_humidite_relative(293.15, 100.0, &y) == MH_GRIB2_E_VALEUR);
	CHECK(mh_grib2_humidite_relative((double)NAN, 283.15, &y) == MH_GRIB2_E_VALEUR);
	/* inverse */
	CHECK(mh_grib2_point_de_rosee(293.15, 52.54, &y) == MH_GRIB2_OK && proche(y, 283.15, 0.01));
	CHECK(mh_grib2_point_de_rosee(293.15, 100.0, &y) == MH_GRIB2_OK && proche(y, 293.15, 1e-9));
	y = -1;
	CHECK(mh_grib2_point_de_rosee(293.15, 0.0, &y) == MH_GRIB2_E_VALEUR && y == -1);
	CHECK(mh_grib2_point_de_rosee(293.15, -5.0, &y) == MH_GRIB2_E_VALEUR);
	CHECK(mh_grib2_point_de_rosee(293.15, 101.0, &y) == MH_GRIB2_E_VALEUR);
	CHECK(mh_grib2_point_de_rosee(500.0, 50.0, &y) == MH_GRIB2_E_VALEUR);
	/* aller-retour sur toute la plage */
	size_t ecarts = 0;
	for (double t = 200.0; t <= 330.0; t += 2.5)
		for (double h = 1.0; h <= 100.0; h += 3.0) {
			double td, h2;
			if (mh_grib2_point_de_rosee(t, h, &td) != MH_GRIB2_OK)
				continue;
			/* un point de rosée sous -80 °C sort du domaine : refusé, pas inventé */
			int r = mh_grib2_humidite_relative(t, td, &h2);
			ecarts += r == MH_GRIB2_OK ? !proche(h, h2, 1e-6) : td > 193.15 + 1e-9;
		}
	CHECK(ecarts == 0);
}

/* ---- Essais : bzip2 ------------------------------------------------------------------------ */

static uint8_t *lire_fichier(const char *chemin, size_t *n)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	uint8_t *d = nullptr;
	size_t cap = 0, lu = 0;
	for (;;) {
		if (lu == cap) {
			cap = cap ? cap * 2 : 65536;
			uint8_t *p = realloc(d, cap);
			if (!p)
				abort();
			d = p;
		}
		size_t k = fread(d + lu, 1, cap - lu, f);
		if (k == 0)
			break;
		lu += k;
	}
	fclose(f);
	*n = lu;
	return d;
}

static void essai_bz2(const char *dossier)
{
	char err[200];
	uint8_t *s = nullptr;
	size_t ns = 0;
	const size_t nt = strlen(BZ_TEXTE);
	/* vecteur de libbz2 */
	CHECK(mh_grib2_bz2_reconnu(BZ_VECTEUR, sizeof BZ_VECTEUR) == 1);
	CHECK(mh_grib2_bz2_reconnu((const uint8_t *)"GRIB", 4) == 0 && mh_grib2_bz2_reconnu(nullptr, 0) == 0);
	CHECK(mh_grib2_bz2_reconnu((const uint8_t *)"BZh0", 4) == 0 && mh_grib2_bz2_reconnu((const uint8_t *)"BZh", 3) == 0);
	CHECK(mh_grib2_bz2_decompresser(BZ_VECTEUR, sizeof BZ_VECTEUR, 1u << 20, &s, &ns, err, sizeof err) == MH_GRIB2_OK);
	CHECK(ns == 3 * nt && s && memcmp(s, BZ_TEXTE, nt) == 0 && memcmp(s + 2 * nt, BZ_TEXTE, nt) == 0);
	free(s);
	/* plafond de sortie : exactement la taille, puis un octet de moins */
	CHECK(mh_grib2_bz2_decompresser(BZ_VECTEUR, sizeof BZ_VECTEUR, 3 * nt, &s, &ns, err, sizeof err) == MH_GRIB2_OK);
	free(s);
	CHECK(mh_grib2_bz2_decompresser(BZ_VECTEUR, sizeof BZ_VECTEUR, 3 * nt - 1, &s, &ns, err, sizeof err) ==
		      MH_GRIB2_E_LIMITE &&
	      s == nullptr && ns == 0);
	CHECK(mh_grib2_bz2_decompresser(BZ_VECTEUR, sizeof BZ_VECTEUR, 0, &s, &ns, err, sizeof err) == MH_GRIB2_E_ARGUMENT);
	CHECK(mh_grib2_bz2_decompresser(BZ_VECTEUR, sizeof BZ_VECTEUR, 100, nullptr, &ns, err, sizeof err) ==
	      MH_GRIB2_E_ARGUMENT);
	/* fichier vide */
	CHECK(mh_grib2_bz2_decompresser(BZ_VIDE, sizeof BZ_VIDE, 100, &s, &ns, err, sizeof err) == MH_GRIB2_OK && ns == 0 &&
	      s != nullptr);
	free(s);
	/* deux flux collés ; octets inconnus après la fin */
	{
		uint8_t deux[2 * sizeof BZ_VECTEUR + 3];
		memcpy(deux, BZ_VECTEUR, sizeof BZ_VECTEUR);
		memcpy(deux + sizeof BZ_VECTEUR, BZ_VECTEUR, sizeof BZ_VECTEUR);
		memcpy(deux + 2 * sizeof BZ_VECTEUR, "xyz", 3);
		CHECK(mh_grib2_bz2_decompresser(deux, 2 * sizeof BZ_VECTEUR, 1u << 20, &s, &ns, err, sizeof err) ==
			      MH_GRIB2_OK &&
		      ns == 6 * nt && memcmp(s + 5 * nt, BZ_TEXTE, nt) == 0);
		free(s);
		CHECK(mh_grib2_bz2_decompresser(deux, sizeof deux, 1u << 20, &s, &ns, err, sizeof err) != MH_GRIB2_OK &&
		      s == nullptr);
	}
	/* toutes les troncatures : refusées */
	size_t acceptees = 0;
	for (size_t l = 0; l < sizeof BZ_VECTEUR; l++) {
		uint8_t *copie = malloc(l ? l : 1);
		if (!copie)
			abort();
		memcpy(copie, BZ_VECTEUR, l);
		int r = mh_grib2_bz2_decompresser(copie, l, 1u << 20, &s, &ns, err, sizeof err);
		acceptees += r == MH_GRIB2_OK;
		if (r != MH_GRIB2_OK && (s != nullptr || err[0] == '\0'))
			CHECK(!"refus sans message ou tampon rendu");
		free(s);
		free(copie);
		hostiles++;
	}
	CHECK(acceptees == 0);
	/* chaque bit inversé : refusé (sommes de contrôle), ou sortie identique (bits de bourrage) */
	size_t fausses = 0, refusees = 0;
	uint8_t m[sizeof BZ_VECTEUR];
	for (size_t bit = 0; bit < 8 * sizeof BZ_VECTEUR; bit++) {
		memcpy(m, BZ_VECTEUR, sizeof m);
		m[bit / 8] ^= (uint8_t)(0x80u >> (bit % 8));
		int r = mh_grib2_bz2_decompresser(m, sizeof m, 1u << 20, &s, &ns, err, sizeof err);
		if (r == MH_GRIB2_OK)
			fausses += ns != 3 * nt || memcmp(s, BZ_TEXTE, nt) != 0 || memcmp(s + nt, BZ_TEXTE, nt) != 0 ||
				   memcmp(s + 2 * nt, BZ_TEXTE, nt) != 0;
		else
			refusees++;
		free(s);
		hostiles++;
	}
	CHECK(fausses == 0);
	CHECK(refusees > 8 * sizeof BZ_VECTEUR - 16);
	/* boucle de mutations déterministe */
	uint32_t g = 4242;
	for (int it = 0; it < 4000; it++) {
		memcpy(m, BZ_VECTEUR, sizeof m);
		for (int j = 0; j < 3; j++) {
			g = g * 1664525u + 1013904223u;
			m[4 + (g >> 8) % (sizeof m - 4)] = (uint8_t)(g >> 24);
		}
		int r = mh_grib2_bz2_decompresser(m, sizeof m, 4096, &s, &ns, err, sizeof err);
		if (r == MH_GRIB2_OK && ns > 4096)
			CHECK(!"plafond de sortie dépassé");
		free(s);
		hostiles++;
	}
	if (!dossier) {
		fprintf(stderr, "test_grib2 : sans --bz2, les fichiers de libbz2 ne sont pas relus\n");
		return;
	}
	/* fichiers de tools/grib2_bz2_vecteurs.py : X et X.bz2 */
	DIR *dir = opendir(dossier);
	CHECK(dir != nullptr);
	size_t paires = 0, gribs = 0;
	struct dirent *e;
	while (dir && (e = readdir(dir)) != nullptr) {
		const size_t ln = strlen(e->d_name);
		if (ln < 5 || strcmp(e->d_name + ln - 4, ".bz2") != 0)
			continue;
		char cz[600], cb[600];
		snprintf(cz, sizeof cz, "%s/%s", dossier, e->d_name);
		snprintf(cb, sizeof cb, "%s/%.*s", dossier, (int)(ln - 4), e->d_name);
		size_t nz = 0, nb = 0;
		uint8_t *z = lire_fichier(cz, &nz), *brut = lire_fichier(cb, &nb);
		CHECK(z != nullptr && brut != nullptr);
		if (!z || !brut) {
			free(z);
			free(brut);
			continue;
		}
		int r = mh_grib2_bz2_decompresser(z, nz, nb + 1, &s, &ns, err, sizeof err);
		CHECK(r == MH_GRIB2_OK && ns == nb && (nb == 0 || memcmp(s, brut, nb) == 0));
		if (r != MH_GRIB2_OK)
			fprintf(stderr, "  %s : %s\n", e->d_name, err);
		paires++;
		/* un message GRIB2 dans son enveloppe : mêmes champs, mêmes valeurs que sans enveloppe */
		if (r == MH_GRIB2_OK && ln > 10 && strcmp(e->d_name + ln - 10, ".grib2.bz2") == 0) {
			mh_grib2 *fa = nullptr, *fb = nullptr;
			CHECK(mh_grib2_ouvrir(s, ns, nullptr, &fa, nullptr, 0) == MH_GRIB2_OK);
			CHECK(mh_grib2_ouvrir(brut, nb, nullptr, &fb, nullptr, 0) == MH_GRIB2_OK);
			CHECK(mh_grib2_nombre(fa) == mh_grib2_nombre(fb) && mh_grib2_nombre(fa) > 0);
			for (size_t k = 0; fa && fb && k < mh_grib2_nombre(fa); k++) {
				mh_grib2_valeurs va, vb;
				int ra = mh_grib2_decoder(fa, k, &va, nullptr, 0), rb = mh_grib2_decoder(fb, k, &vb, nullptr, 0);
				CHECK(ra == rb && va.n == vb.n && va.manquants == vb.manquants);
				if (ra == MH_GRIB2_OK && rb == MH_GRIB2_OK && va.n == vb.n)
					CHECK(memcmp(va.v, vb.v, va.n * sizeof(double)) == 0);
				mh_grib2_valeurs_liberer(&va);
				mh_grib2_valeurs_liberer(&vb);
			}
			mh_grib2_fermer(fa);
			mh_grib2_fermer(fb);
			gribs++;
		}
		/* plafond : un octet de moins que la taille réelle */
		if (r == MH_GRIB2_OK && nb > 1) {
			uint8_t *s2 = nullptr;
			size_t n2 = 0;
			int rl = mh_grib2_bz2_decompresser(z, nz, nb - 1, &s2, &n2, err, sizeof err);
			CHECK(rl == MH_GRIB2_E_LIMITE);
			if (rl != MH_GRIB2_E_LIMITE)
				fprintf(stderr, "  %s : plafond, code %d (%s)\n", e->d_name, rl, err);
			free(s2);
		}
		free(s);
		free(z);
		free(brut);
	}
	if (dir)
		closedir(dir);
	CHECK(paires >= 12);
	CHECK(gribs >= 5);
	printf("test_grib2 : bzip2, %zu fichiers de libbz2 relus à l'identique, dont %zu messages GRIB2\n", paires, gribs);
}

/* ---- Graines ------------------------------------------------------------------------------- */

static void ecrire(const char *dossier, const char *nom, const uint8_t *d, size_t n)
{
	char chemin[600];
	snprintf(chemin, sizeof chemin, "%s/%s", dossier, nom);
	FILE *f = fopen(chemin, "wb");
	if (!f || fwrite(d, 1, n, f) != n || fclose(f) != 0) {
		fprintf(stderr, "écriture impossible : %s\n", chemin);
		exit(2);
	}
}

/* Messages d'essai : un par codage, un fichier de cinq messages. */
static void graines(const char *dossier)
{
	g2e_tampon b[N_BASES];
	bases_hostiles(b);
	static const char *noms[N_BASES] = {"simple.grib2",	 "complexe-manquants.grib2", "complexe-ordre2.grib2",
					    "ccsds.grib2",	 "bitmap.grib2",	     "intervalle-ordre1.grib2",
					    "ccsds-petits-blocs.grib2"};
	for (int k = 0; k < N_BASES; k++) {
		ecrire(dossier, noms[k], b[k].d, b[k].n);
		g2e_liberer(&b[k]);
	}
	cas cs[5];
	uint32_t *xs[5];
	g2e_tampon t = {0};
	fichier_meteo(&t, cs, xs);
	ecrire(dossier, "cinq-messages.grib2", t.d, t.n);
	g2e_liberer(&t);
	for (int k = 0; k < 5; k++)
		free(xs[k]);
}

int main(int argc, char **argv)
{
	const char *dossier_bz2 = nullptr;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--graines") == 0 && i + 1 < argc) {
			graines(argv[++i]);
			return 0;
		}
		if (strcmp(argv[i], "--bz2") == 0 && i + 1 < argc) {
			dossier_bz2 = argv[++i];
		} else {
			fprintf(stderr, "emploi : %s [--graines DOSSIER] [--bz2 DOSSIER]\n", argv[0]);
			return 2;
		}
	}
	essai_simple();
	essai_balayage();
	essai_grille();
	essai_produit();
	essai_bitmap();
	essai_complexe();
	essai_ccsds();
	essai_ccsds_direct();
	essai_plusieurs();
	essai_hostile();
	essai_unites();
	essai_bz2(dossier_bz2);
	printf("test_grib2 : %d vérifications, %d échec(s), %ld entrées hostiles éprouvées\n", checks, failures, hostiles);
	return failures ? 1 : 0;
}
