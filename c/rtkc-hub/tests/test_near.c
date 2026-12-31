/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * NEAR base par base (src/near.c, propre au hub C), partie pure : motif (80 caractères, blancs,
 * contrôles, UTF-8), garde-fou « trop d'antennes déplacées à la fois », écart entre deux positions, avance et droits lus dans caster.yaml,
 * et aperçu : avance de 480 et 520 m, égalité, rover sans position, plus aucune base, situation non
 * retrouvée, compte limité à une liste, distance d'alerte, méridien 180°, 10 000 bases et 10 000 rovers.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "near.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define KM (1.0 / 111.19492664455873) /* degré de latitude par km, sphère de 6 371 km */

static int motif(const char *s, size_t n, const char *attendu)
{
	mh_buf b;
	mh_buf_init(&b, 0);
	int r = mh_near_motif(s, n, &b);
	mh_buf_putc(&b, 0);
	if (attendu && (mh_buf_failed(&b) || strcmp(b.data, attendu) != 0))
		r = 99;
	mh_buf_free(&b);
	return r;
}
#define M(s) (s), sizeof(s) - 1

static void motifs(void)
{
	CHECK(motif(M("antenne en travaux"), "antenne en travaux") == 0);
	CHECK(motif(M(""), "") == 0);
	CHECK(motif(M(" \t \xC2\xA0 "), "") == 0);
	CHECK(motif(M("  mât plié \n"), "mât plié") == 0);
	/* 80 caractères, pas 80 octets. */
	char t[400] = "";
	size_t n = 0;
	for (int i = 0; i < 80; i++, n += 2)
		memcpy(t + n, "é", 2);
	CHECK(motif(t, n, nullptr) == 0);
	memcpy(t + n, "é", 2);
	CHECK(motif(t, n + 2, nullptr) == -1);
	CHECK(motif(M("a\nb"), nullptr) == -2);
	CHECK(motif(M("a\0b"), nullptr) == -2);
	CHECK(motif(M("a\x7F"), nullptr) == -2);
	CHECK(motif(M("a\xC2\x85z"), nullptr) == -2);
	CHECK(motif(M("a\xE2\x80\xAEz"), nullptr) == -2); /* texte retourné */
	CHECK(motif(M("\xFF\xFE"), nullptr) == -2);
	CHECK(motif(M("<b>\"x\"</b>"), "<b>\"x\"</b>") == 0); /* gardé tel quel : l'écran échappe */
}

static void part(void)
{
	CHECK(!mh_near_part_anormale(0, 0));
	CHECK(!mh_near_part_anormale(1, 1)); /* une seule antenne : crue */
	CHECK(!mh_near_part_anormale(1, 3));
	CHECK(mh_near_part_anormale(2, 2));
	CHECK(mh_near_part_anormale(2, 7));
	CHECK(!mh_near_part_anormale(2, 8));
	CHECK(!mh_near_part_anormale(25, 100));
	CHECK(mh_near_part_anormale(26, 100));
	CHECK(mh_near_part_anormale(SIZE_MAX, SIZE_MAX));
	/* Retraits cumulés : la moitié des bases reste toujours à NEAR. */
	CHECK(!mh_near_viderait(0, 0)); /* base sans source : NEAR n'y perd rien */
	CHECK(mh_near_viderait(1, 1)); /* la seule : jamais d'office */
	CHECK(!mh_near_viderait(1, 2));
	CHECK(!mh_near_viderait(1, 3));
	CHECK(mh_near_viderait(2, 3));
	CHECK(!mh_near_viderait(2, 4));
	CHECK(mh_near_viderait(3, 4));
	CHECK(!mh_near_viderait(50, 100));
	CHECK(mh_near_viderait(51, 100));
	CHECK(mh_near_viderait(SIZE_MAX, SIZE_MAX));
}

/* Position donnée par un propriétaire : 500 m au plus de la 1005, 180e méridien et pôles compris. */
static void ecart(void)
{
	double k = KM / 1000.0;
	CHECK(mh_near_ecart_m(48.58, 7.75, 48.58, 7.75) == 0.0);
	CHECK(fabs(mh_near_ecart_m(48.58, 7.75, 48.58 + 499.0 * k, 7.75) - 499.0) < 0.01);
	CHECK(fabs(mh_near_ecart_m(48.58, 7.75, 48.58 + 501.0 * k, 7.75) - 501.0) < 0.01);
	CHECK(fabs(mh_near_ecart_m(60.0, 7.75, 60.0, 7.75 + 800.0 * k) - 400.0) < 0.01);
	CHECK(fabs(mh_near_ecart_m(0.0, 179.999, 0.0, -179.999) - 222.4) < 0.1);
	CHECK(mh_near_ecart_m(12.0, 180.0, 12.0, -180.0) < 0.01);
	CHECK(mh_near_ecart_m(90.0, 0.0, 90.0, 137.0) < 0.01);
	CHECK(fabs(mh_near_ecart_m(-89.999, 10.0, -89.999, -170.0) - 222.4) < 0.1);
	CHECK(fabs(mh_near_ecart_m(43.6, 1.44, 48.58, 7.75) - 735000.0) < 20000.0);
	CHECK(fabs(mh_near_ecart_m(0.0, 0.0, 0.0, 180.0) - 20015087.0) < 1.0);
	CHECK(!(mh_near_ecart_m(NAN, 0.0, 0.0, 0.0) <= MH_NEAR_PROPRIETAIRE_M));
}

static double av(const char *s) { return mh_near_avance(s, strlen(s)); }

static bool dr(const char *s) { return mh_near_droits(s, strlen(s)); }

static void avance(void)
{
	CHECK(av("") == 500.0);
	CHECK(av("listen:\n  - port: 1\n") == 500.0);
	CHECK(av("hysteresis_m:     250.0\n") == 250.0);
	CHECK(av("a: 1\nhysteresis_m: 4000 # large\r\n") == 4000.0);
	CHECK(av("hysteresis_m: 0\n") == 500.0);
	CHECK(av("hysteresis_m: -3\n") == 500.0);
	CHECK(av("hysteresis_m: nan\n") == 500.0);
	CHECK(av("hysteresis_m: 1e9\n") == 500.0);
	CHECK(av("hysteresis_m: 12 13\n") == 500.0);
	CHECK(av("hysteresis_m:") == 500.0);
	/* Celui du bloc vbs n'est pas celui de NEAR. */
	CHECK(av("vbs:\n    hysteresis_m:    900\n") == 500.0);
	/* Droits des comptes : absents, non, comme le caster. */
	CHECK(!dr("") && !dr("listen:\n") && !dr("near_respect_rights:") && !dr("near_respect_rights: false\n"));
	CHECK(dr("a: 1\nnear_respect_rights: true\n") && dr("near_respect_rights:   true  # oui\r\n") && dr("near_respect_rights: true"));
	CHECK(!dr("#near_respect_rights: true\n") && !dr("vbs:\n  near_respect_rights: true\n") && !dr("near_respect_rights: truex\n"));
}

/* Rover qui envoie sa position, sans limite de compte. */
static mh_near_rover ici(double lat, double lon, int base)
{
	return (mh_near_rover){.position = true, .lat = lat, .lon = lon, .base = base};
}

static mh_near_bilan un(const mh_near_base *b, size_t nb, mh_near_rover r)
{
	mh_near_bilan o;
	CHECK(mh_near_simuler(b, nb, &r, 1, 500.0, 500.0, 50.0, &o) == 0);
	CHECK(o.total == 1);
	return o;
}

/* A au km 0, B au km 20, C au km 60, vers le nord. */
static void apercu(void)
{
	mh_near_base t[3] = {{45.0, 3.0, true, true}, {45.0 + 20 * KM, 3.0, true, true}, {45.0 + 60 * KM, 3.0, true, true}};
	mh_near_bilan o = un(t, 3, ici(45.0 + 2 * KM, 3.0, 0));
	CHECK(o.change == 0 && o.inconnus == 0 && o.sans_base == 0 && o.plus_loin_km == 0.0);
	/* A retirée : le rover du km 2 passe sur B, à 18 km. */
	t[0].apres = false;
	o = un(t, 3, ici(45.0 + 2 * KM, 3.0, 0));
	CHECK(o.change == 1 && o.au_dela == 0 && fabs(o.plus_loin_km - 18.0) < 1e-6);
	CHECK(fabs(o.supplement_km - 16.0) < 1e-6);
	/* B retirée aussi : C, à 58 km, au-delà de l'alerte de 50 km. */
	t[1].apres = false;
	o = un(t, 3, ici(45.0 + 2 * KM, 3.0, 0));
	CHECK(o.change == 1 && o.au_dela == 1 && fabs(o.plus_loin_km - 58.0) < 1e-6);
	CHECK(fabs(o.supplement_km - 56.0) < 1e-6);
	/* Plus aucune. */
	t[2].apres = false;
	o = un(t, 3, ici(45.0 + 2 * KM, 3.0, 0));
	CHECK(o.sans_base == 1 && o.change == 0 && o.inconnus == 0);
	/* Rover sans position : inconnu, jamais zéro. */
	o = un(t, 3, (mh_near_rover){.base = 0});
	CHECK(o.inconnus == 1 && o.non_retrouves == 0 && o.change == 0 && o.sans_base == 0);
	o = un(t, 3, ici(NAN, 3.0, 0));
	CHECK(o.inconnus == 1 && o.non_retrouves == 0);

	/* Avance : B plus proche de 480 m puis de 520 m. Le rover reste sur A, puis la situation « servi
	 * par A » n'est plus retrouvée (le caster l'aurait déjà changé). */
	t[0].apres = t[1].apres = t[2].apres = true;
	o = un(t, 3, ici(45.0 + 10.24 * KM, 3.0, 0));
	CHECK(o.change == 0 && o.inconnus == 0);
	o = un(t, 3, ici(45.0 + 10.26 * KM, 3.0, 0));
	CHECK(o.non_retrouves == 1 && o.inconnus == 1);
	/* La même avance sert au retour d'une base : B revient, 480 m puis 520 m plus proche que A. */
	t[1].avant = false;
	o = un(t, 3, ici(45.0 + 10.24 * KM, 3.0, 0));
	CHECK(o.change == 0);
	o = un(t, 3, ici(45.0 + 10.26 * KM, 3.0, 0));
	CHECK(o.change == 1 && fabs(o.plus_loin_km - 9.74) < 1e-6);
	/* Égalité : on ne change pas. */
	o = un(t, 3, ici(45.0 + 10.0 * KM, 3.0, 0));
	CHECK(o.change == 0 && o.inconnus == 0);
	t[1].avant = true;

	/* Rover sans base alors qu'il devrait en avoir une : non retrouvé. */
	o = un(t, 3, ici(45.0, 3.0, -1));
	CHECK(o.non_retrouves == 1);
	/* Aucune base avant : il en reçoit une après. */
	for (int i = 0; i < 3; i++)
		t[i].avant = false;
	o = un(t, 3, ici(45.0, 3.0, -1));
	CHECK(o.change == 1 && o.plus_loin_km < 1e-6);
	/* Relevé d'avant l'arrêt de l'envoi (toutes retirées) : B rendue, le rover y passe. */
	t[0].apres = t[2].apres = false;
	o = un(t, 3, ici(45.0, 3.0, 0));
	CHECK(o.change == 1 && o.inconnus == 0 && fabs(o.plus_loin_km - 20.0) < 1e-6);
	/* Rang de base hors du tableau. */
	o = un(t, 3, ici(45.0, 3.0, 99));
	CHECK(o.change == 1);
	/* Ni base ni rover. */
	CHECK(mh_near_simuler(nullptr, 0, nullptr, 0, 500.0, 500.0, 50.0, &o) == 0 && o.total == 0 && o.inconnus == 0);
	o = un(nullptr, 0, ici(45.0, 3.0, -1));
	CHECK(o.sans_base == 1 && o.inconnus == 0);

	/* Compte limité : NEAR ne choisit que dans sa liste. */
	for (int i = 0; i < 3; i++)
		t[i].avant = t[i].apres = true;
	const int b_seule[1] = {1}, a_et_c[2] = {0, 2};
	mh_near_rover lim = {true, 45.0 + 2 * KM, 3.0, 1, true, b_seule, 1};
	o = un(t, 3, lim); /* servi par B, à 18 km, quand A est à 2 km : attendu */
	CHECK(o.change == 0 && o.inconnus == 0);
	lim.limite = false;
	o = un(t, 3, lim); /* sans la liste, la même situation n'est pas retrouvée */
	CHECK(o.non_retrouves == 1);
	lim.limite = true;
	t[1].apres = false; /* sa seule base retirée : plus rien, même s'il en reste au réseau */
	o = un(t, 3, lim);
	CHECK(o.sans_base == 1 && o.change == 0);
	lim = (mh_near_rover){true, 45.0 + 2 * KM, 3.0, 0, true, a_et_c, 2};
	t[1].apres = true;
	t[0].apres = false; /* A retirée : C, à 58 km, pas B */
	o = un(t, 3, lim);
	CHECK(o.change == 1 && o.au_dela == 1 && fabs(o.plus_loin_km - 58.0) < 1e-6);
	/* Servi par une base hors de sa liste (droit retiré à l'instant) : non retrouvé. */
	lim.base = 1;
	o = un(t, 3, lim);
	CHECK(o.non_retrouves == 1);
	/* Aucune base dans la liste : rien avant, rien après, situation connue. */
	o = un(t, 3, (mh_near_rover){true, 45.0, 3.0, -1, true, nullptr, 0});
	CHECK(o.sans_base == 1 && o.inconnus == 0);

	/* De part et d'autre du 180e méridien : 22 km, pas le tour de la Terre. */
	mh_near_base p[2] = {{0.0, 179.9, true, false}, {0.0, -179.9, true, true}};
	o = un(p, 2, ici(0.0, 179.9, 0));
	CHECK(o.change == 1 && fabs(o.plus_loin_km - 0.2 / KM) < 1e-3);
}

/* 10 000 bases et 10 000 rovers : durée écrite, sans seuil (machine et assainisseurs variables). */
static void grand(void)
{
	enum { N = 10000 };
	mh_near_base *b = calloc(N, sizeof *b);
	mh_near_rover *r = calloc(N, sizeof *r);
	CHECK(b && r);
	if (b && r) {
		for (int i = 0; i < N; i++) {
			b[i] = (mh_near_base){(double)(i / 100) * 0.5, (double)(i % 100), true, i % 10 != 0};
			r[i] = ici(b[i].lat + 0.01, b[i].lon, i);
		}
		mh_near_bilan o;
		clock_t t0 = clock();
		CHECK(mh_near_simuler(b, N, r, N, 500.0, 500.0, 50.0, &o) == 0);
		printf("aperçu, 10 000 bases et 10 000 rovers : %.0f ms\n",
		       1000.0 * (double)(clock() - t0) / CLOCKS_PER_SEC);
		CHECK(o.total == N && o.change == N / 10 && o.inconnus == 0 && o.sans_base == 0 && o.au_dela == N / 10);
	}
	free(b);
	free(r);
}

static void reglage_general(void)
{
	const char *cas[] = {
		"hysteresis_m: 500\n", MH_NEAR_FIN "\n" MH_NEAR_DEBUT "\n",
		MH_NEAR_DEBUT "\nhysteresis_m: 500\n" MH_NEAR_FIN,
		MH_NEAR_DEBUT "\nhysteresis_m: 500\n" MH_NEAR_FIN "\n" MH_NEAR_FIN "\n",
		"hysteresis_m: 500\n" MH_NEAR_DEBUT "\nhysteresis_m: 500\n" MH_NEAR_FIN "\n"};
	mh_buf b;
	mh_buf_init(&b, 0);
	for (size_t i = 0; i < sizeof cas / sizeof *cas; i++)
		CHECK(mh_near_bloc(cas[i], strlen(cas[i]), 1000, &b) == 1 && !b.len);
	const char *yaml = "x:\n  hysteresis_m: 77\n" MH_NEAR_DEBUT "\nhysteresis_m: 500\n" MH_NEAR_FIN "\ny: 5\n";
	CHECK(mh_near_bloc(yaml, strlen(yaml), 2000, &b) == 0);
	CHECK(!strcmp(b.data, "x:\n  hysteresis_m: 77\n" MH_NEAR_DEBUT "\nhysteresis_m:     2000.0\n" MH_NEAR_FIN "\ny: 5\n"));
	mh_buf_reset(&b);
	const char *entete = "CAS;NEAR;\nSTR;NEAR;x\nSTR;NEAR4;y\nSTR;NEARBY;z\nNET;NEAR;";
	mh_near_entete(entete, strlen(entete), false, &b);
	CHECK(!strcmp(b.data, "CAS;NEAR;\nSTR;NEAR4;y\nSTR;NEARBY;z\nNET;NEAR;"));
	mh_buf_reset(&b);
	mh_near_entete(entete, strlen(entete), true, &b);
	CHECK(!strcmp(b.data, entete));
	mh_buf_free(&b);
	mh_near_base bases[2] = {{45, 3, true, true}, {45 + 20 * KM, 3, true, true}};
	mh_near_rover r = ici(45 + 10.5 * KM, 3, 0);
	mh_near_bilan o;
	CHECK(!mh_near_simuler(bases, 2, &r, 1, 2000, 500, 50, &o) && o.change == 1);
	CHECK(!mh_near_simuler(bases, 2, &r, 1, 500, 2000, 50, &o) && o.non_retrouves == 1);
	r.position = false;
	CHECK(!mh_near_simuler(bases, 2, &r, 1, 500, 2000, 50, &o) && o.inconnus == 1);
	CHECK(!mh_near_valide(750, true, 0) && mh_near_valide(75, false, 75) && !mh_near_valide(75, false, 50));
}

int main(void)
{
	reglage_general();
	motifs();
	part();
	ecart();
	avance();
	apercu();
	grand();
	printf("test_near : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
