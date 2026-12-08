/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Données des pages Rovers de Vigie (src/rover_donnees.c, propre au hub C) : description d'une
 * application (nettoyage, bornes, UTF-8, caractères de commande), type déclaré par un appareil
 * (clé des règles en vigueur, jamais « inconnu ») et noms des mers (lecture stricte du GeoJSON,
 * point dans le polygone, trous). Le côté base et routes est essayé par
 * tools/essai_rover_donnees.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rover_controles.h"
#include "rover_donnees.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* 1, 0 ou -1 ; le texte rendu dans `vu` (vide sinon). */
static int desc(const char *s, size_t n, char *vu, size_t vn)
{
	mh_buf b;
	mh_buf_init(&b, 4096);
	const char *raison = nullptr;
	int r = mh_rd_description(s, n, &b, &raison);
	vu[0] = 0;
	if (r == 1 && b.len < vn) {
		memcpy(vu, b.data, b.len);
		vu[b.len] = 0;
	}
	CHECK((r < 0) == (raison != nullptr));
	mh_buf_free(&b);
	return r;
}

static void descriptions(void)
{
	char vu[1024];
	CHECK(desc("Flotte des géomètres", strlen("Flotte des géomètres"), vu, sizeof vu) == 1 &&
	      !strcmp(vu, "Flotte des géomètres"));
	CHECK(desc("  Tracteurs  ", strlen("  Tracteurs  "), vu, sizeof vu) == 1 && !strcmp(vu, "Tracteurs"));
	CHECK(desc("", 0, vu, sizeof vu) == 0);
	CHECK(desc("   　 ", strlen("   　 "), vu, sizeof vu) == 0);
	/* Caractères de commande, octet nul, saut de ligne, séparateur de ligne Unicode. */
	CHECK(desc("a\nb", 3, vu, sizeof vu) == -1);
	CHECK(desc("a\0b", 3, vu, sizeof vu) == -1);
	CHECK(desc("a\x7f", 2, vu, sizeof vu) == -1);
	CHECK(desc("a b", strlen("a b"), vu, sizeof vu) == -1);
	CHECK(desc("a\xc2\x85", 3, vu, sizeof vu) == -1);
	/* UTF-8 invalide : suite coupée, forme trop longue, moitié de paire, au-delà de U+10FFFF. */
	CHECK(desc("\xc3", 1, vu, sizeof vu) == -1);
	CHECK(desc("\xc0\xaf", 2, vu, sizeof vu) == -1);
	CHECK(desc("\xe0\x80\xaf", 3, vu, sizeof vu) == -1);
	CHECK(desc("\xed\xa0\x80", 3, vu, sizeof vu) == -1);
	CHECK(desc("\xf4\x90\x80\x80", 4, vu, sizeof vu) == -1);
	/* Le balisage passe tel quel : c'est l'affichage qui l'échappe. */
	CHECK(desc("<b>x</b>", 8, vu, sizeof vu) == 1 && !strcmp(vu, "<b>x</b>"));
	/* 120 caractères (dont des accents de 2 octets) : oui ; 121 : non. */
	char l[512] = "";
	for (int i = 0; i < 60; i++)
		strcat(l, "é");
	for (int i = 0; i < 60; i++)
		strcat(l, "a");
	CHECK(desc(l, strlen(l), vu, sizeof vu) == 1 && strlen(vu) == 180);
	strcat(l, "b");
	CHECK(desc(l, strlen(l), vu, sizeof vu) == -1);
	/* Espaces autour d'un texte de 120 caractères : retirés avant de compter. */
	char m[512] = "   ";
	for (int i = 0; i < 120; i++)
		strcat(m, "x");
	strcat(m, "   ");
	CHECK(desc(m, strlen(m), vu, sizeof vu) == 1 && strlen(vu) == 120);
	/* Tampon plafonné : refus propre (« mémoire »). */
	mh_buf b;
	mh_buf_init(&b, 4);
	const char *raison = nullptr;
	CHECK(mh_rd_description("abcdefgh", 8, &b, &raison) == -1 && raison && !strcmp(raison, "mémoire"));
	mh_buf_free(&b);
}

/* Deux « mers » : carré [0,2]×[40,42] avec un trou (îlot) [0.5,1]×[40.5,41] ; MultiPolygon de deux
 * carrés plus au nord. */
static const char MERS[] =
    "{\"type\":\"FeatureCollection\",\"features\":["
    "{\"type\":\"Feature\",\"properties\":{\"id\":\"M1\",\"nom\":\"Mer d'essai\",\"en\":\"Test Sea\"},"
    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,40],[2,40],[2,42],[0,42],[0,40]],"
    "[[0.5,40.5],[1,40.5],[1,41],[0.5,41],[0.5,40.5]]]}},"
    "{\"type\":\"Feature\",\"properties\":{\"id\":\"M2\",\"nom\":\"Manche\",\"en\":\"English Channel\"},"
    "\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":[[[[0,50],[1,50],[1,51],[0,51],[0,50]]],"
    "[[[3,50],[4,50],[4,51],[3,51],[3,50]]]]}}]}";

static int lire(const char *s, mh_rd_mers *m)
{
	return mh_rd_mers_lire(s, strlen(s), m);
}

static void mers(void)
{
	mh_rd_mers m;
	CHECK(lire(MERS, &m) == 0);
	CHECK(m.c.n == 2);
	CHECK(mh_rd_mer(&m, 41.5, 1.5) == 0 && !strcmp(m.nom[0], "Mer d'essai") && !strcmp(m.en[0], "Test Sea"));
	CHECK(mh_rd_mer(&m, 40.75, 0.75) == -1); /* dans le trou */
	CHECK(mh_rd_mer(&m, 50.5, 0.5) == 1 && !strcmp(m.nom[1], "Manche"));
	CHECK(mh_rd_mer(&m, 50.5, 3.5) == 1);
	CHECK(mh_rd_mer(&m, 50.5, 2.0) == -1);
	CHECK(mh_rd_mer(&m, 10.0, 10.0) == -1);
	CHECK(mh_rd_mer(&m, NAN, 1.0) == -1 && mh_rd_mer(&m, 41.0, INFINITY) == -1);
	CHECK(mh_rd_mer(nullptr, 41.0, 1.0) == -1);
	mh_rd_mers_free(&m);
	mh_rd_mers_free(&m); /* deux fois : sans effet */

	/* Refus : propriété manquante, vide, trop longue, non texte, caractère de commande, id trop
	 * long, JSON invalide. Rien n'est gardé. */
	static const char *const mauvais[] = {
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"M\",\"nom\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"M\",\"nom\":\"\",\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"M\",\"nom\":3,\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"M\",\"nom\":\"a\\nb\",\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"M\",\"nom\":"
	    "\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\",\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"id\":\"ABCDEFGHIJKLMNOPQ\",\"nom\":\"y\",\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[{\"type\":\"Feature\",\"properties\":{\"nom\":\"y\",\"en\":\"x\"},"
	    "\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,1],[0,0]]]}}]}",
	    "{\"type\":\"FeatureCollection\",\"features\":[",
	    "[]",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		CHECK(lire(mauvais[i], &m) == -1);
		CHECK(m.nom == nullptr && m.en == nullptr && m.c.n == 0);
		CHECK(mh_rd_mer(&m, 0.5, 0.5) == -1);
	}
}

/* Avec un dossier (geo/ du hub) : le vrai fond des mers, s'il est embarqué. */
static void vrai_fond(const char *dir)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/mers.json", dir);
	FILE *f = fopen(p, "rb");
	if (!f) {
		printf("test_rover_donnees : pas de %s (fond des mers non embarqué), essai sauté\n", p);
		return;
	}
	char *buf = malloc(64u * 1024u * 1024u);
	size_t n = buf ? fread(buf, 1, 64u * 1024u * 1024u, f) : 0;
	fclose(f);
	mh_rd_mers m;
	CHECK(buf && mh_rd_mers_lire(buf, n, &m) == 0);
	if (buf && m.nom) {
		/* Points connus (Natural Earth 5.1.2 simplifié par tools/fond_mers.py), dans les deux langues. */
		static const struct {
			double lat, lon;
			const char *nom, *en;
		} pts[] = {
		    {50.2, -0.5, "Manche", "English Channel"},
		    {49.6, -3.4, "Manche", "English Channel"},
		    {42.0, 5.0, "mer Méditerranée", "Mediterranean Sea"},
		    {38.0, 5.0, "mer Méditerranée", "Mediterranean Sea"},
		    {45.5, -3.0, "golfe de Gascogne", "Bay of Biscay"},
		    {54.5, 3.0, "mer du Nord", "North Sea"},
		    {46.0, -10.0, "océan Atlantique", "Atlantic Ocean"},
		};
		for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
			int k = mh_rd_mer(&m, pts[i].lat, pts[i].lon);
			CHECK(k >= 0 && !strcmp(m.nom[k], pts[i].nom) && !strcmp(m.en[k], pts[i].en));
			if (k >= 0 && (strcmp(m.nom[k], pts[i].nom) || strcmp(m.en[k], pts[i].en)))
				fprintf(stderr, "  %.1f %.1f : %s / %s\n", pts[i].lat, pts[i].lon, m.nom[k], m.en[k]);
		}
		CHECK(mh_rd_mer(&m, 47.5, 2.5) == -1);  /* Loiret, à terre */
		CHECK(mh_rd_mer(&m, 48.86, 2.35) == -1); /* Paris */
		mh_rd_mers_free(&m);
	}
	free(buf);
}

/* Interrupteurs des contrôles (rover_controles.c) : codes exacts, masque, codes inconnus. */
static void controles(void)
{
	CHECK(mh_rc_indice("saut_position", 13) == 0);
	CHECK(mh_rc_indice("reconnexions", 12) == MH_RC_N - 1);
	CHECK(mh_rc_indice("reconnexion", 11) == -1);
	CHECK(mh_rc_indice("reconnexionss", 13) == -1);
	CHECK(mh_rc_indice("gga_absente\0x", 13) == -1);
	CHECK(mh_rc_indice("", 0) == -1);
	CHECK(mh_rc_indice(nullptr, 0) == -1);
	for (int i = 0; i < MH_RC_N; i++) {
		CHECK(mh_rc_indice(MH_RC_CODES[i], strlen(MH_RC_CODES[i])) == i);
		CHECK(!mh_rc_coupe(0, MH_RC_CODES[i]));
		CHECK(mh_rc_coupe(UINT32_C(1) << i, MH_RC_CODES[i]));
		CHECK(!mh_rc_coupe(~(UINT32_C(1) << i), MH_RC_CODES[i]) && mh_rc_coupe(~UINT32_C(0), MH_RC_CODES[i]));
	}
	CHECK(!mh_rc_coupe(~UINT32_C(0), "inconnu"));
	CHECK(!mh_rc_coupe(~UINT32_C(0), nullptr));
}

int main(int argc, char **argv)
{
	controles();
	descriptions();
	mers();
	if (argc > 1)
		vrai_fond(argv[1]);
	printf("test_rover_donnees : %d contrôles, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
