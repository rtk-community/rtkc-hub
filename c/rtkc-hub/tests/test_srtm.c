/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altitude du sol d'après les tuiles SRTM (src/srtm.c, propre au hub C).
 *
 *   - VRAIES DONNÉES : extrait de 32 × 32 points (2 048 octets) d'une vraie tuile SRTM1 (N31W008,
 *     massif du Toubkal, jeu public Terrain Tiles d'AWS, source SRTM ; origine et empreintes dans
 *     tests/donnees/srtm/LISEZMOI.md), replacé à sa place dans une tuile creuse de taille réelle ;
 *     altitudes attendues calculées par un oracle indépendant depuis la tuile ENTIÈRE
 *     (tests/donnees/srtm/oracle.py, numpy).
 *   - CAS SYNTHÉTIQUES (nommés « synthétique ») : plan incliné (l'interpolation bilinéaire d'un
 *     plan est exacte), point vide, valeur hors bornes, mer, bords de tuile, noms de tuile, tailles,
 *     tube nommé, dossier, tuile tronquée ou remplacée, cache borné, comptage du dossier.
 *
 *   build/test-srtm-san tests/donnees/srtm
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "srtm.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool proche(double a, double b, double tol)
{
	return fabs(a - b) <= tol;
}

/* ------------------------------------------------------------------ noms, tailles, raisons */

static void noms(void)
{
	char nom[12];
	int la, lo;
	CHECK(mh_srtm_tuile(45.5, 6.5, &la, &lo, nom) && la == 45 && lo == 6 && !strcmp(nom, "N45E006.hgt"));
	CHECK(mh_srtm_tuile(-0.5, -0.5, &la, &lo, nom) && la == -1 && lo == -1 && !strcmp(nom, "S01W001.hgt"));
	CHECK(mh_srtm_tuile(0.0, 0.0, &la, &lo, nom) && !strcmp(nom, "N00E000.hgt"));
	CHECK(mh_srtm_tuile(-90.0, -180.0, &la, &lo, nom) && !strcmp(nom, "S90W180.hgt"));
	CHECK(mh_srtm_tuile(89.9999, 179.9999, &la, &lo, nom) && !strcmp(nom, "N89E179.hgt"));
	CHECK(mh_srtm_tuile(10.0, 180.0, &la, &lo, nom) && lo == 179 && !strcmp(nom, "N10E179.hgt"));
	CHECK(mh_srtm_tuile(31.0596, -7.9156, &la, &lo, nom) && !strcmp(nom, "N31W008.hgt"));
	CHECK(!mh_srtm_tuile(90.0, 0.0, &la, &lo, nom));
	CHECK(!mh_srtm_tuile(-90.0001, 0.0, &la, &lo, nom));
	CHECK(!mh_srtm_tuile(0.0, 180.0001, &la, &lo, nom));
	CHECK(!mh_srtm_tuile(0.0, -180.0001, &la, &lo, nom));
	CHECK(!mh_srtm_tuile(NAN, 0.0, &la, &lo, nom));
	CHECK(!mh_srtm_tuile(0.0, INFINITY, &la, &lo, nom));

	CHECK(mh_srtm_nom_lire("N45E006.hgt", 11, &la, &lo) && la == 45 && lo == 6);
	CHECK(mh_srtm_nom_lire("S90W180.hgt", 11, &la, &lo) && la == -90 && lo == -180);
	CHECK(mh_srtm_nom_lire("N00E000.hgt", 11, &la, &lo) && la == 0 && lo == 0);
	static const char *const faux[] = {"n45e006.hgt", "N45E006.HGT", "N90E000.hgt", "S00E000.hgt", "N00E180.hgt",
					   "N00W000.hgt", "N4aE006.hgt", "N45E006.hgt ", "N45E06.hgt", "X45E006.hgt",
					   "N45X006.hgt", "N45E006.tif", "N45E006hgt.", "N-5E006.hgt", ""};
	for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++)
		CHECK(!mh_srtm_nom_lire(faux[i], strlen(faux[i]), &la, &lo));
	/* Aller-retour sur toutes les tuiles du globe. */
	int bons = 0;
	for (int a = -90; a < 90; a++)
		for (int o = -180; o < 180; o++) {
			int a2, o2, a3, o3;
			if (mh_srtm_tuile(a + 0.5, o + 0.5, &a2, &o2, nom) && mh_srtm_nom_lire(nom, strlen(nom), &a3, &o3) &&
			    a2 == a && o2 == o && a3 == a && o3 == o)
				bons++;
		}
	CHECK(bons == 180 * 360);

	CHECK(mh_srtm_cote(25934402) == MH_SRTM_N1);
	CHECK(mh_srtm_cote(2884802) == MH_SRTM_N3);
	CHECK(mh_srtm_cote(0) == 0 && mh_srtm_cote(25934401) == 0 && mh_srtm_cote(2884803) == 0 && mh_srtm_cote(-1) == 0);

	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_OK), ""));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_DOSSIER), "dossier_absent"));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_ABSENTE), "tuile_absente"));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_ILLISIBLE), "tuile_illisible"));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_VIDE), "point_vide"));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_HORS_BORNES), "valeur_hors_bornes"));
	CHECK(!strcmp(mh_srtm_raison(MH_SRTM_E_POSITION), "position"));
	CHECK(!strcmp(mh_srtm_raison((mh_srtm_etat)99), "tuile_illisible"));
}

/* ------------------------------------------------------------------ tuile synthétique en mémoire */

enum { N3 = MH_SRTM_N3 };
static const size_t T3 = 2u * N3 * N3;

static void poser(uint8_t *t, int cote, int r, int c, int v)
{
	size_t k = 2 * ((size_t)r * (size_t)cote + (size_t)c);
	uint16_t u = (uint16_t)(int16_t)v;
	t[k] = (uint8_t)(u >> 8);
	t[k + 1] = (uint8_t)(u & 0xff);
}

/* Plan synthétique, toujours positif : 4000 + 2 r - 3 c (ligne r depuis le nord, colonne c depuis
 * l'ouest). */
static double plan(double y, double x)
{
	return 4000.0 + 2.0 * y - 3.0 * x;
}

static uint8_t *tuile_plan(void)
{
	uint8_t *t = malloc(T3);
	if (!t)
		return nullptr;
	for (int r = 0; r < N3; r++)
		for (int c = 0; c < N3; c++)
			poser(t, N3, r, c, 4000 + 2 * r - 3 * c);
	return t;
}

static void synthetique_memoire(void)
{
	uint8_t *t = tuile_plan();
	CHECK(t != nullptr);
	if (!t)
		return;
	double h = -1.0;
	const double pas = N3 - 1;
	/* Synthétique : nœuds, milieu de maille, bords et coins de la tuile N10E020. */
	static const double pts[][2] = {{10.5, 20.5}, {10.123456, 20.987654}, {11.0, 20.0}, {10.0, 21.0},
					{10.0, 20.0}, {11.0, 21.0}, {10.0 + 1.0 / 2400, 20.0 + 1.0 / 2400}};
	for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
		double y = (11.0 - pts[i][0]) * pas, x = (pts[i][1] - 20.0) * pas;
		CHECK(mh_srtm_tampon(t, T3, 10, 20, pts[i][0], pts[i][1], false, &h) == MH_SRTM_OK);
		CHECK(proche(h, plan(y, x), 1e-6));
	}
	/* Hors de la tuile, taille fausse. */
	CHECK(mh_srtm_tampon(t, T3, 10, 20, 11.0001, 20.5, false, &h) == MH_SRTM_E_POSITION);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, 10.5, 19.9999, false, &h) == MH_SRTM_E_POSITION);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, NAN, 20.5, false, &h) == MH_SRTM_E_POSITION);
	CHECK(mh_srtm_tampon(t, T3 - 1, 10, 20, 10.5, 20.5, false, &h) == MH_SRTM_E_ILLISIBLE);
	CHECK(mh_srtm_tampon(t, 0, 10, 20, 10.5, 20.5, false, &h) == MH_SRTM_E_ILLISIBLE);

	/* Synthétique : point vide en (600, 600) : les quatre mailles qui le touchent n'ont pas de
	 * chiffre, même au nœud voisin où son poids est nul ; à deux mailles de là, si. */
	poser(t, N3, 600, 600, MH_SRTM_VIDE);
	double lat_v = 11.0 - 600.0 / pas, lon_v = 20.0 + 600.0 / pas;
	CHECK(mh_srtm_tampon(t, T3, 10, 20, lat_v, lon_v, false, &h) == MH_SRTM_E_VIDE);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, lat_v + 0.5 / pas, lon_v - 0.5 / pas, false, &h) == MH_SRTM_E_VIDE);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, lat_v - 0.5 / pas, lon_v + 0.5 / pas, false, &h) == MH_SRTM_E_VIDE);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, lat_v + 2.5 / pas, lon_v, false, &h) == MH_SRTM_OK);
	poser(t, N3, 600, 600, 4000 + 2 * 600 - 3 * 600);

	/* Synthétique : valeur hors bornes. */
	poser(t, N3, 10, 10, 9500);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, 11.0 - 10.5 / pas, 20.0 + 10.5 / pas, false, &h) == MH_SRTM_E_HORS_BORNES);
	poser(t, N3, 10, 10, -12001);
	CHECK(mh_srtm_tampon(t, T3, 10, 20, 11.0 - 10.5 / pas, 20.0 + 10.5 / pas, false, &h) == MH_SRTM_E_HORS_BORNES);
	poser(t, N3, 10, 10, 4000 + 20 - 30);

	/* Synthétique : mer (fond à -40 et -20, côte à +10). Hors mer : moyenne des fonds ; en mer : 0
	 * pour les points négatifs, la côte garde son altitude. */
	poser(t, N3, 0, 0, -40);
	poser(t, N3, 0, 1, -20);
	poser(t, N3, 1, 0, -40);
	poser(t, N3, 1, 1, 10);
	double la_m = 11.0 - 0.5 / pas, lo_m = 20.0 + 0.5 / pas;
	CHECK(mh_srtm_tampon(t, T3, 10, 20, la_m, lo_m, false, &h) == MH_SRTM_OK && proche(h, -22.5, 1e-9));
	CHECK(mh_srtm_tampon(t, T3, 10, 20, la_m, lo_m, true, &h) == MH_SRTM_OK && proche(h, 2.5, 1e-9));

	mh_srtm_voisins v = {.v = {1, 2, 3, MH_SRTM_VIDE}, .fx = 0.5, .fy = 0.5};
	CHECK(!mh_srtm_negatif(&v));
	v.v[0] = -1;
	CHECK(mh_srtm_negatif(&v));
	CHECK(mh_srtm_bilineaire(&v, false, &h) == MH_SRTM_E_VIDE);
	v = (mh_srtm_voisins){.v = {1, 2, 3, 4}, .fx = 1.5, .fy = 0.5};
	CHECK(mh_srtm_bilineaire(&v, false, &h) == MH_SRTM_E_POSITION);
	v.fx = NAN;
	CHECK(mh_srtm_bilineaire(&v, false, &h) == MH_SRTM_E_POSITION);
	free(t);
}

/* ------------------------------------------------------------------ fichiers */

static char dossier[256];

static bool ecrire(const char *nom, const uint8_t *d, size_t n)
{
	char p[320];
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	FILE *f = fopen(p, "wb");
	if (!f)
		return false;
	bool ok = fwrite(d, 1, n, f) == n;
	return fclose(f) == 0 && ok;
}

static void effacer(const char *nom)
{
	char p[320];
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	if (unlink(p) != 0 && rmdir(p) != 0)
		fprintf(stderr, "effacement impossible : %s\n", p);
}

/* VRAIES DONNÉES : extrait de N31W008 replacé dans une tuile SRTM1 creuse (zéros ailleurs). */
enum { EX_R0 = 3368, EX_C0 = 290, EX_N = 32 };

static bool tuile_toubkal(const char *donnees)
{
	char p[512];
	snprintf(p, sizeof p, "%s/N31W008_toubkal_r3368_c290_32x32.bin", donnees);
	FILE *f = fopen(p, "rb");
	if (!f)
		return false;
	uint8_t ex[2 * EX_N * EX_N];
	bool ok = fread(ex, 1, sizeof ex, f) == sizeof ex && fgetc(f) == EOF;
	fclose(f);
	if (!ok)
		return false;
	snprintf(p, sizeof p, "%s/N31W008.hgt", dossier);
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return false;
	ok = ftruncate(fd, 2 * (off_t)MH_SRTM_N1 * MH_SRTM_N1) == 0;
	for (int r = 0; ok && r < EX_N; r++) {
		off_t off = 2 * ((off_t)(EX_R0 + r) * MH_SRTM_N1 + EX_C0);
		ok = pwrite(fd, ex + 2 * r * EX_N, 2 * EX_N, off) == 2 * EX_N;
	}
	return close(fd) == 0 && ok;
}

static void vraies_donnees(mh_srtm_cache *c, const char *donnees)
{
	CHECK(tuile_toubkal(donnees));
	/* Attendus : tests/donnees/srtm/oracle.py sur la tuile entière (ne pas retoucher à la main). */
	static const double att[][3] = {
	    {31.0596, -7.9156, 4117.124800}, /* sommet du Toubkal (coordonnées publiées, arrondies) */
	    {31.060277777777777, -7.915277777777778, 4155.000000}, /* point le plus haut de la tuile */
	    {31.063, -7.9115, 3758.560000},  /* versant nord-est */
	    {31.0562, -7.9112, 3821.718400}, /* versant sud-est */
	    {31.064, -7.919, 3772.760000},   /* nord-ouest de l'extrait */
	    {31.0575, -7.915, 3910.000000},  /* milieu sud, sur un nœud */
	};
	for (size_t i = 0; i < sizeof att / sizeof att[0]; i++) {
		double h = 0.0;
		int cote = 0;
		bool neg = true;
		mh_srtm_etat e = mh_srtm_sol(c, att[i][0], att[i][1], false, 1000, &h, &cote, &neg);
		CHECK(e == MH_SRTM_OK && cote == MH_SRTM_N1 && !neg);
		CHECK(proche(h, att[i][2], 5e-6));
		if (!proche(h, att[i][2], 5e-6))
			fprintf(stderr, "  point %zu : %.6f au lieu de %.6f\n", i, h, att[i][2]);
	}
	/* Un rover à 4 160 m d'altitude GGA au sommet : 42,9 m au-dessus du sol SRTM. */
	double h = 0.0;
	CHECK(mh_srtm_sol(c, 31.0596, -7.9156, false, 1000, &h, nullptr, nullptr) == MH_SRTM_OK &&
	      proche(4160.0 - h, 42.8752, 1e-4));
	effacer("N31W008.hgt");
}

static void fichiers(const char *donnees)
{
	const char *tmp = getenv("TMPDIR");
	snprintf(dossier, sizeof dossier, "%s/test-srtm-XXXXXX", tmp && tmp[0] == '/' ? tmp : "/tmp");
	CHECK(mkdtemp(dossier) != nullptr);

	mh_srtm_cache c;
	double h = 0.0;
	/* Pas de dossier : nul, vide, relatif, trop long. */
	mh_srtm_cache_init(&c, nullptr);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 0, &h, nullptr, nullptr) == MH_SRTM_E_DOSSIER);
	mh_srtm_cache_init(&c, "");
	CHECK(!c.a_dossier);
	mh_srtm_cache_init(&c, "srtm");
	CHECK(!c.a_dossier);
	char long_[600];
	memset(long_, 'a', sizeof long_ - 1);
	long_[0] = '/';
	long_[sizeof long_ - 1] = '\0';
	mh_srtm_cache_init(&c, long_);
	CHECK(!c.a_dossier);
	CHECK(mh_srtm_compter("relatif") == -1);
	CHECK(mh_srtm_compter("/dossier/qui/n/existe/pas") == -1);

	mh_srtm_cache_init(&c, dossier);
	CHECK(c.a_dossier);
	CHECK(mh_srtm_compter(dossier) == 0);
	vraies_donnees(&c, donnees);
	mh_srtm_cache_vider(&c);

	/* Synthétique : tuile SRTM3 N10E020 (plan) sur disque. */
	uint8_t *t = tuile_plan();
	CHECK(t && ecrire("N10E020.hgt", t, T3));
	int cote = 0;
	bool neg = true;
	uint64_t o0 = c.ouvertures;
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 100, &h, &cote, &neg) == MH_SRTM_OK && cote == MH_SRTM_N3 && !neg);
	CHECK(proche(h, plan(600.0, 600.0), 1e-6));
	/* Même tuile : pas de nouvelle ouverture ; au bout de MH_SRTM_CACHE_S secondes, rouverte. */
	CHECK(mh_srtm_sol(&c, 10.25, 20.75, false, 101, &h, nullptr, nullptr) == MH_SRTM_OK);
	CHECK(c.ouvertures == o0 + 1);
	CHECK(mh_srtm_sol(&c, 10.25, 20.75, false, 100 + MH_SRTM_CACHE_S, &h, nullptr, nullptr) == MH_SRTM_OK);
	CHECK(c.ouvertures == o0 + 2);
	/* Horloge qui recule : rouverte aussi. */
	CHECK(mh_srtm_sol(&c, 10.25, 20.75, false, 50, &h, nullptr, nullptr) == MH_SRTM_OK);
	CHECK(c.ouvertures == o0 + 3);

	/* Tuile absente : recherchée de nouveau après MH_SRTM_ABSENT_S secondes seulement. */
	o0 = c.ouvertures;
	CHECK(mh_srtm_sol(&c, 12.5, 20.5, false, 1000, &h, nullptr, nullptr) == MH_SRTM_E_ABSENTE);
	CHECK(mh_srtm_sol(&c, 12.5, 20.5, false, 1001, &h, nullptr, nullptr) == MH_SRTM_E_ABSENTE);
	CHECK(c.ouvertures == o0 + 1);
	CHECK(t && ecrire("N12E020.hgt", t, T3));
	CHECK(mh_srtm_sol(&c, 12.5, 20.5, false, 1000 + MH_SRTM_ABSENT_S - 1, &h, nullptr, nullptr) == MH_SRTM_E_ABSENTE);
	CHECK(mh_srtm_sol(&c, 12.5, 20.5, false, 1000 + MH_SRTM_ABSENT_S, &h, nullptr, nullptr) == MH_SRTM_OK);

	/* Synthétique : mauvaise taille, dossier et tube nommés comme une tuile : illisibles, sans
	 * blocage. */
	CHECK(t && ecrire("N13E020.hgt", t, T3 - 2));
	CHECK(mh_srtm_sol(&c, 13.5, 20.5, false, 2000, &h, nullptr, nullptr) == MH_SRTM_E_ILLISIBLE);
	char p[320];
	snprintf(p, sizeof p, "%s/N14E020.hgt", dossier);
	CHECK(mkdir(p, 0700) == 0);
	CHECK(mh_srtm_sol(&c, 14.5, 20.5, false, 2000, &h, nullptr, nullptr) == MH_SRTM_E_ILLISIBLE);
	snprintf(p, sizeof p, "%s/N15E020.hgt", dossier);
	CHECK(mkfifo(p, 0600) == 0);
	CHECK(mh_srtm_sol(&c, 15.5, 20.5, false, 2000, &h, nullptr, nullptr) == MH_SRTM_E_ILLISIBLE);
	/* Tuile au nom valide, de bonne taille, mais pas lisible du tout (droits) : illisible ou
	 * lisible selon l'utilisateur (root lit tout) ; jamais de plantage. */
	CHECK(t && ecrire("N16E020.hgt", t, T3));
	snprintf(p, sizeof p, "%s/N16E020.hgt", dossier);
	CHECK(chmod(p, 0) == 0);
	mh_srtm_etat e16 = mh_srtm_sol(&c, 16.5, 20.5, false, 2000, &h, nullptr, nullptr);
	CHECK(e16 == MH_SRTM_OK || e16 == MH_SRTM_E_ILLISIBLE);
	/* Fichiers qui ne comptent pas : nom en minuscules, autre extension. */
	CHECK(t && ecrire("n17e020.hgt", t, T3));
	CHECK(t && ecrire("N17E020.hgt.gz", t, 10));
	/* N10E020, N12E020, N16E020 : 3 tuiles valides. */
	CHECK(mh_srtm_compter(dossier) == 3);

	/* Tuile tronquée après son ouverture : lecture courte → illisible (jamais de SIGBUS), puis
	 * relue quand elle redevient bonne. */
	mh_srtm_cache_vider(&c);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3000, &h, nullptr, nullptr) == MH_SRTM_OK);
	snprintf(p, sizeof p, "%s/N10E020.hgt", dossier);
	CHECK(truncate(p, 1000) == 0);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3001, &h, nullptr, nullptr) == MH_SRTM_E_ILLISIBLE);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3002, &h, nullptr, nullptr) == MH_SRTM_E_ILLISIBLE);
	CHECK(t && ecrire("N10E020.hgt", t, T3));
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3001 + MH_SRTM_ABSENT_S, &h, nullptr, nullptr) == MH_SRTM_OK);

	/* Tuile remplacée (renommage, comme le script d'installation) : l'ancienne reste servie, la
	 * nouvelle est lue au bout de MH_SRTM_CACHE_S secondes. */
	if (t) {
		for (int r = 0; r < N3; r++)
			for (int col = 0; col < N3; col++)
				poser(t, N3, r, col, 500);
	}
	CHECK(t && ecrire("N10E020.tmp", t, T3));
	char q[320];
	snprintf(q, sizeof q, "%s/N10E020.tmp", dossier);
	CHECK(rename(q, p) == 0);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3100, &h, nullptr, nullptr) == MH_SRTM_OK &&
	      proche(h, plan(600.0, 600.0), 1e-6));
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 3001 + MH_SRTM_ABSENT_S + MH_SRTM_CACHE_S, &h, nullptr, nullptr) ==
		  MH_SRTM_OK &&
	      proche(h, 500.0, 1e-9));

	/* Cache borné : 40 tuiles différentes (absentes) → jamais plus de MH_SRTM_CACHE entrées ; la
	 * plus anciennement servie part la première. */
	mh_srtm_cache_vider(&c);
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 4000, &h, nullptr, nullptr) == MH_SRTM_OK);
	for (int k = 0; k < 40; k++)
		CHECK(mh_srtm_sol(&c, -30.5, (double)k + 0.5, false, 4001 + k, &h, nullptr, nullptr) == MH_SRTM_E_ABSENTE);
	int pris = 0, ouvertes = 0;
	bool garde_n10 = false;
	for (int k = 0; k < MH_SRTM_CACHE; k++) {
		pris += c.e[k].pris;
		ouvertes += c.e[k].fd >= 0;
		garde_n10 = garde_n10 || (c.e[k].pris && c.e[k].lat0 == 10 && c.e[k].lon0 == 20);
	}
	CHECK(pris == MH_SRTM_CACHE && ouvertes == 0 && !garde_n10);

	/* Vider ferme tout et garde le dossier. */
	CHECK(mh_srtm_sol(&c, 10.5, 20.5, false, 5000, &h, nullptr, nullptr) == MH_SRTM_OK);
	mh_srtm_cache_vider(&c);
	for (int k = 0; k < MH_SRTM_CACHE; k++)
		CHECK(!c.e[k].pris && c.e[k].fd == -1);
	CHECK(c.a_dossier);

	free(t);
	static const char *const tous[] = {"N10E020.hgt", "N12E020.hgt", "N13E020.hgt", "N14E020.hgt", "N15E020.hgt",
					   "N16E020.hgt", "n17e020.hgt", "N17E020.hgt.gz"};
	for (size_t i = 0; i < sizeof tous / sizeof tous[0]; i++)
		effacer(tous[i]);
	CHECK(rmdir(dossier) == 0);
}

int main(int argc, char **argv)
{
	if (argc != 2) {
		fprintf(stderr, "usage : %s tests/donnees/srtm\n", argv[0]);
		return 2;
	}
	noms();
	synthetique_memoire();
	fichiers(argv[1]);
	printf("test_srtm : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
