/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Contrôle croisé avec une station EPN, partie pure (tro_epn.c) : modèle d'adresse, gzip borné,
 * comparaison époque par époque sur des séries faites à la main (moyennes, écarts et statistiques
 * calculés à la main), réduction hydrostatique recalculée par la formule de Saastamoinen écrite
 * ici indépendamment, lecture d'un produit SINEX-TRO puis comparaison.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "gnss_codec/gc_geo.h"
#include "tro_epn.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #cond);          \
		}                                                                                  \
	} while (0)

#define PRES(a, b, e) (fabs((a) - (b)) <= (e))

/* 14/12/2026 00:00 UTC : jour 348, semaine GPS 2449, jour 1 de la semaine. */
#define J0 1797206400LL

static void adresses(void)
{
	char u[600];
	CHECK(mh_epn_url("https://exemple.invalid/{YYYY}/{DOY}/{SITE}_{YY}{DOY}_{WWWW}{D}_{site4}_{SITE4}.TRO.gz", J0,
			 "ZIMM00CHE", u, sizeof u));
	CHECK(!strcmp(u, "https://exemple.invalid/2026/348/ZIMM00CHE_26348_24491_zimm_ZIMM.TRO.gz"));
	CHECK(mh_epn_url("http://127.0.0.1:8080/p/{WWWW}/x.TRO", J0 + 6 * 86400, "ZIMM", u, sizeof u));
	CHECK(!strcmp(u, "http://127.0.0.1:8080/p/2450/x.TRO"));
	/* 1er janvier 2027 (un vendredi) : jour 001, jour 5 de la semaine GPS */
	CHECK(mh_epn_url("{YYYY}{DOY}{D}", 1798761600LL, "ABCD", u, sizeof u) && !strcmp(u, "20270015"));
	CHECK(mh_epn_modele_ok("https://a.b/{YYYY}/{SITE}"));
	const char *mauvais[] = {"", "{FOO}", "a/{YYYY", "a}b", "a b", "{yyyy}", "x\x7f", "{SITE}{}"};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		CHECK(!mh_epn_modele_ok(mauvais[i]));
		CHECK(!mh_epn_url(mauvais[i], J0, "ZIMM", u, sizeof u));
	}
	CHECK(!mh_epn_modele_ok(nullptr));
	char long_[MH_EPN_MODELE_MAX + 2];
	memset(long_, 'a', sizeof long_ - 1);
	long_[sizeof long_ - 1] = 0;
	CHECK(!mh_epn_modele_ok(long_));
	long_[MH_EPN_MODELE_MAX] = 0;
	CHECK(mh_epn_modele_ok(long_));
	/* station invalide, sortie trop courte, jour avant le temps GPS */
	CHECK(!mh_epn_url("x/{SITE}", J0, "zimm", u, sizeof u));
	CHECK(!mh_epn_url("x/{SITE}", J0, "ZIM", u, sizeof u));
	CHECK(mh_epn_url("x/{YYYY}", J0, "ZIM", u, sizeof u)); /* station non utilisée : pas vérifiée */
	CHECK(!mh_epn_url("abcdef", J0, "ZIMM", u, 6));
	CHECK(mh_epn_url("abcdef", J0, "ZIMM", u, 7) && !strcmp(u, "abcdef"));
	CHECK(!mh_epn_url("{YYYY}", J0, "ZIMM", u, 4));
	CHECK(!mh_epn_url("{YYYY}", 0, "ZIMM", u, sizeof u));
	CHECK(mh_epn_station_ok("ZIMM") && mh_epn_station_ok("ZIMM00CHE") && !mh_epn_station_ok("ZIMM0") &&
	      !mh_epn_station_ok("zimm") && !mh_epn_station_ok("") && !mh_epn_station_ok(nullptr) &&
	      !mh_epn_station_ok("ZIM-"));
}

/* gzip d'un texte (zlib, en-tête gzip). */
static size_t gz(const void *in, size_t n, unsigned char *out, size_t cap)
{
	z_stream z = {0};
	if (deflateInit2(&z, 9, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
		return 0;
	z.next_in = (unsigned char *)(uintptr_t)in;
	z.avail_in = (unsigned)n;
	z.next_out = out;
	z.avail_out = (unsigned)cap;
	int r = deflate(&z, Z_FINISH);
	size_t l = cap - z.avail_out;
	deflateEnd(&z);
	return r == Z_STREAM_END ? l : 0;
}

static void decompression(void)
{
	unsigned char a[256], b[256];
	size_t la = gz("bonjour ", 8, a, sizeof a), lb = gz("le monde\n", 9, b, sizeof b);
	CHECK(la > 0 && lb > 0);
	mh_buf o;
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip(a, la, &o) == 1 && o.len == 8 && !memcmp(o.data, "bonjour ", 8));
	mh_buf_free(&o);
	/* deux membres bout à bout (gzip le permet) */
	unsigned char ab[512];
	memcpy(ab, a, la);
	memcpy(ab + la, b, lb);
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip(ab, la + lb, &o) == 1 && o.len == 17 && !memcmp(o.data, "bonjour le monde\n", 17));
	mh_buf_free(&o);
	/* tronqué, abîmé, membre suivi de déchets */
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip(a, la - 3, &o) == -1);
	mh_buf_free(&o);
	unsigned char c[256];
	memcpy(c, a, la);
	c[12] ^= 0x55;
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip(c, la, &o) == -1);
	mh_buf_free(&o);
	memcpy(c, a, la);
	memcpy(c + la, "zz", 2);
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip(c, la + 2, &o) == -1);
	mh_buf_free(&o);
	/* bombe : 8 Mio de zéros, sortie bornée à 1 Mio */
	size_t gros = (size_t)8 * 1024 * 1024;
	unsigned char *z = calloc(gros, 1), *zz = malloc(65536);
	CHECK(z && zz);
	if (z && zz) {
		size_t lz = gz(z, gros, zz, 65536);
		CHECK(lz > 0 && lz < 65536);
		mh_buf_init(&o, (size_t)1024 * 1024);
		CHECK(mh_epn_gunzip(zz, lz, &o) == -1);
		CHECK(o.len <= (size_t)1024 * 1024);
		mh_buf_free(&o);
		mh_buf_init(&o, (size_t)16 * 1024 * 1024);
		CHECK(mh_epn_gunzip(zz, lz, &o) == 1 && o.len == gros);
		mh_buf_free(&o);
	}
	free(z);
	free(zz);
	/* pas gzip : copié ; « .Z » : refusé ; vide */
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip((const unsigned char *)"%=TRO", 5, &o) == 0 && o.len == 5);
	mh_buf_free(&o);
	mh_buf_init(&o, 4);
	CHECK(mh_epn_gunzip((const unsigned char *)"%=TRO", 5, &o) == -1);
	mh_buf_free(&o);
	mh_buf_init(&o, 1024);
	CHECK(mh_epn_gunzip((const unsigned char *)"\x1f\x9d\x90", 3, &o) == -2);
	CHECK(mh_epn_gunzip((const unsigned char *)"", 0, &o) == 0 && o.len == 0);
	mh_buf_free(&o);
}

/* Saastamoinen, atmosphère standard, écrit ici sans le moteur. */
static double zhd_main(double lat_deg, double h)
{
	double hh = h < -500 ? -500 : h > 10000 ? 10000 : h;
	double p = 1013.25 * pow(1 - 2.2557e-5 * hh, 5.2568);
	return 0.0022768 * p / (1 - 0.00266 * cos(2 * lat_deg * 3.14159265358979323846 / 180) - 0.00028 * hh / 1e3);
}

static void xyz_de(double lat, double lon, double h, double out[3])
{
	gc_ecef e = gc_llh_to_ecef((gc_llh){lat, lon, h});
	out[0] = e.x;
	out[1] = e.y;
	out[2] = e.z;
}

static void comparaison(void)
{
	/* base : une solution toutes les 600 s de J0 à J0 + 7 800 s, ZTD = 2,300 + 0,0005 × i */
	mh_tro_point b[14];
	for (int i = 0; i < 14; i++)
		b[i] = (mh_tro_point){.t = J0 + 600 * i, .ztd = 2.300 + 0.0005 * i, .nsat = 10};
	mh_tro_site sites[2] = {{.code = "ZIMM00CHE", .a_xyz = true}, {.code = "WTZR00DEU"}};
	xyz_de(46.877, 7.465, 956.0, sites[0].xyz);
	double bxyz[3];
	xyz_de(46.9, 7.5, 600.0, bxyz);
	mh_tro_ligne l[] = {
		{.site = 0, .t = J0 + 3600, .a_ztd = true, .ztd = 2.3000},
		{.site = 0, .t = J0 + 7200, .a_ztd = true, .ztd = 2.3100, .a_sigma = true, .sigma = 0.0012},
		{.site = 0, .t = J0 + 10800, .a_ztd = true, .ztd = 2.2900},    /* aucune solution de la base */
		{.site = 0, .t = J0 - 3600, .a_ztd = true, .ztd = 2.0},         /* jour précédent */
		{.site = 0, .t = J0 + 86400, .a_ztd = true, .ztd = 2.0},        /* jour suivant */
		{.site = 1, .t = J0 + 3600, .a_ztd = true, .ztd = 9.0},         /* autre station */
		{.site = 0, .t = J0 + 3600 * 5, .a_ztd = false, .a_sigma = true}, /* ZTD absent */
	};
	mh_tro_fichier f = {.echantillon_s = 3600, .sites = sites, .nsites = 2, .lignes = l,
			    .nlignes = sizeof l / sizeof *l};
	mh_epn_comparaison c;
	CHECK(mh_epn_comparer(b, 14, bxyz, &f, 0, J0, J0 + 86400, &c) == 0);
	CHECK(c.n == 3 && c.sans_base == 1 && c.tronquees == 0 && c.demi_fenetre_s == 1800);
	/* époque J0 + 3 600 : solutions i = 3 à 8 (6), moyenne 2,30275 */
	CHECK(c.lignes[0].t == J0 + 3600 && c.lignes[0].nbase == 6 && PRES(c.lignes[0].base, 2.30275, 1e-12));
	CHECK(PRES(c.lignes[0].ecart, 0.00275, 1e-12) && !c.lignes[0].a_sigma && isnan(c.lignes[0].sigma));
	/* époque J0 + 7 200 : i = 9 à 13 (5), moyenne 2,3055 */
	CHECK(c.lignes[1].nbase == 5 && PRES(c.lignes[1].base, 2.3055, 1e-12) && PRES(c.lignes[1].ecart, -0.0045, 1e-12));
	CHECK(c.lignes[1].a_sigma && c.lignes[1].sigma == 0.0012);
	CHECK(c.lignes[2].nbase == 0 && isnan(c.lignes[2].base) && isnan(c.lignes[2].ecart) &&
	      isnan(c.lignes[2].ecart_reduit));
	/* statistiques à la main */
	CHECK(c.brut.n == 2 && PRES(c.brut.moyenne, -0.000875, 1e-12) && PRES(c.brut.min, -0.0045, 1e-12) &&
	      PRES(c.brut.max, 0.00275, 1e-12));
	CHECK(PRES(c.brut.ecart_type, 0.00725 / sqrt(2.0), 1e-12) && PRES(c.brut.rms, sqrt(1.390625e-5), 1e-12));
	/* réduction : ZHD(base, 600 m) − ZHD(référence, 956 m), formule écrite ici */
	double red = zhd_main(46.9, 600.0) - zhd_main(46.877, 956.0);
	CHECK(c.a_reduction && PRES(c.reduction, red, 1e-7) && red > 0.085 && red < 0.095);
	CHECK(PRES(c.lignes[0].ecart_reduit, 0.00275 - red, 1e-7) && PRES(c.lignes[1].ecart_reduit, -0.0045 - red, 1e-7));
	CHECK(c.reduit.n == 2 && PRES(c.reduit.moyenne, -0.000875 - red, 1e-7) &&
	      PRES(c.reduit.ecart_type, c.brut.ecart_type, 1e-9));
	CHECK(PRES(c.dh_m, -356.0, 1e-3));
	double d = sqrt(pow(bxyz[0] - sites[0].xyz[0], 2) + pow(bxyz[1] - sites[0].xyz[1], 2) +
			pow(bxyz[2] - sites[0].xyz[2], 2)) / 1000;
	CHECK(PRES(c.distance_km, d, 1e-9) && d > 2.5 && d < 4.0);
	mh_epn_liberer(&c);

	/* sans position de la base : écarts bruts seulement */
	double inconnue[3] = {NAN, NAN, NAN};
	CHECK(mh_epn_comparer(b, 14, inconnue, &f, 0, J0, J0 + 86400, &c) == 0);
	CHECK(c.n == 3 && !c.a_reduction && isnan(c.reduction) && isnan(c.distance_km) && c.reduit.n == 0 &&
	      isnan(c.reduit.moyenne) && c.brut.n == 2);
	mh_epn_liberer(&c);
	/* station sans coordonnées : pas de réduction */
	CHECK(mh_epn_comparer(b, 14, bxyz, &f, 1, J0, J0 + 86400, &c) == 0);
	CHECK(c.n == 1 && !c.a_reduction && c.lignes[0].nbase == 6 && PRES(c.lignes[0].ecart, 2.30275 - 9.0, 1e-12));
	CHECK(c.brut.n == 1 && c.brut.ecart_type == 0.0);
	mh_epn_liberer(&c);
	/* base vide, station hors bornes */
	CHECK(mh_epn_comparer(b, 0, bxyz, &f, 0, J0, J0 + 86400, &c) == 0 && c.n == 3 && c.sans_base == 3 &&
	      c.brut.n == 0 && isnan(c.brut.moyenne));
	mh_epn_liberer(&c);
	CHECK(mh_epn_comparer(b, 14, bxyz, &f, 7, J0, J0 + 86400, &c) == 0 && c.n == 0);
	mh_epn_liberer(&c);
	/* intervalle absent du produit : ± 30 min ; intervalle de 300 s : ± 150 s */
	f.echantillon_s = 0;
	CHECK(mh_epn_comparer(b, 14, bxyz, &f, 0, J0, J0 + 86400, &c) == 0 && c.demi_fenetre_s == 1800);
	mh_epn_liberer(&c);
	f.echantillon_s = 300;
	CHECK(mh_epn_comparer(b, 14, bxyz, &f, 0, J0, J0 + 86400, &c) == 0 && c.demi_fenetre_s == 150);
	/* [3 450, 3 750) : la seule solution de 3 600 s */
	CHECK(c.lignes[0].nbase == 1 && PRES(c.lignes[0].base, 2.303, 1e-12));
	mh_epn_liberer(&c);
}

/* Trop d'époques : MH_EPN_LIGNES_MAX gardées, le reste compté. */
static void bornes(void)
{
	size_t n = MH_EPN_LIGNES_MAX + 10;
	mh_tro_ligne *l = calloc(n, sizeof *l);
	mh_tro_site s = {.code = "ABCD"};
	CHECK(l != nullptr);
	if (!l)
		return;
	for (size_t i = 0; i < n; i++)
		l[i] = (mh_tro_ligne){.site = 0, .t = J0 + (int64_t)i * 10, .a_ztd = true, .ztd = 2.0};
	mh_tro_fichier f = {.echantillon_s = 10, .sites = &s, .nsites = 1, .lignes = l, .nlignes = n};
	mh_tro_point p = {.t = J0, .ztd = 2.001};
	double x[3] = {NAN, NAN, NAN};
	mh_epn_comparaison c;
	CHECK(mh_epn_comparer(&p, 1, x, &f, 0, J0, J0 + 86400, &c) == 0);
	CHECK(c.n == MH_EPN_LIGNES_MAX && c.tronquees == 10 && c.lignes[0].nbase == 1 && c.brut.n == 1);
	mh_epn_liberer(&c);
	free(l);
}

/* Bout à bout : produit SINEX-TRO (forme du produit combiné de l'EPN : TROTOT et STDDEV, temps
 * GPS), gzippé, décompressé, lu pour une station, comparé. */
static void produit(void)
{
	static const char txt[] =
		"%=TRO 2.00 EUR 2026:349:00000 EUR 2026:348:00000 2026:349:00000 P MIX\n"
		"+TROP/DESCRIPTION\n"
		" TROPO SAMPLING INTERVAL          3600\n"
		" TIME SYSTEM                      G\n"
		" TROPO PARAMETER NAMES            TROTOT STDDEV\n"
		" TROPO PARAMETER UNITS            1e+03  1e+03\n"
		" TROPO PARAMETER WIDTH            6      6\n"
		"-TROP/DESCRIPTION\n"
		"+SITE/COORDINATES\n"
		"*STATION__ PT SOLN T __DATA_START__ __DATA_END____ __STA_X_____ __STA_Y_____ __STA_Z_____ SYSTEM REMRK\n"
		" ZIMM00CHE  A    1 P 2026:348:00000 2026:349:00000  4331297.348   567555.639  4633133.728 ITRF20 EUR\n"
		"-SITE/COORDINATES\n"
		"+TROP/SOLUTION\n"
		"*SITE_____ ____EPOCH___ TROTOT STDDEV\n"
		" ZIMM00CHE 2026:348:03618 2300.0    1.1\n"
		" WTZR00DEU 2026:348:03618 2400.0    1.0\n"
		" ZIMM00CHE 2026:348:07218 2310.0    1.2\n"
		"-TROP/SOLUTION\n"
		"%=ENDTRO\n";
	unsigned char z[4096];
	size_t lz = gz(txt, sizeof txt - 1, z, sizeof z);
	mh_buf o;
	mh_buf_init(&o, MH_EPN_TEXTE_MAX);
	CHECK(mh_epn_gunzip(z, lz, &o) == 1 && o.len == sizeof txt - 1);
	mh_tro_fichier f;
	char err[160];
	CHECK(mh_tro_lire(o.data, o.len, "ZIMM", &f, err, sizeof err) == 0);
	CHECK(f.nsites == 1 && f.nlignes == 2 && f.lignes[0].t == J0 + 3600 && f.lignes[0].a_sigma);
	mh_tro_point b[14];
	for (int i = 0; i < 14; i++)
		b[i] = (mh_tro_point){.t = J0 + 600 * i, .ztd = 2.300 + 0.0005 * i};
	double x[3] = {4331297.348, 567555.639, 4633133.728 + 10.0};
	mh_epn_comparaison c;
	CHECK(mh_epn_comparer(b, 14, x, &f, 0, J0, J0 + 86400, &c) == 0);
	CHECK(c.n == 2 && PRES(c.lignes[0].ecart, 0.00275, 1e-9) && PRES(c.lignes[1].ecart, -0.0045, 1e-9));
	CHECK(PRES(c.lignes[1].sigma, 0.0012, 1e-12) && c.a_reduction && PRES(c.distance_km, 0.010, 1e-9));
	mh_epn_liberer(&c);
	mh_tro_liberer(&f);
	mh_buf_free(&o);
}

int main(void)
{
	adresses();
	decompression();
	comparaison();
	bornes();
	produit();
	printf("test_tro_epn : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
