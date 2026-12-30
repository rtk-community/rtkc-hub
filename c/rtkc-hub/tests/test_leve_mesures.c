/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Règle N : ce qui se mesure dans les fichiers d'un levé et entre ses positions (src/leve_controle.c). Textes et
 * trames fabriqués ici ; fichiers coupés à chaque octet. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "leve_controle.h"

#include "gnss_codec/gc_frame.h"
#include "gnss_codec/gc_station.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* ---- époques ---- */

#define J348 1481241600 /* 14 décembre 2026, 0 h GPS */

static gc_signal sig(const char *s)
{
	gc_signal g = {0};
	CHECK(gc_signal_parse(s, strlen(s), &g) == GC_OK);
	return g;
}

/* `n` satellites d'un système, avec les signaux donnés (« 1C 2W ») ; `phase` nulle : signal sans phase. */
static void satellites(ge_epoch_obs *e, gc_constellation sys, int n, const char *a, const char *b, double phase)
{
	for (int i = 0; i < n; i++) {
		ge_sat_obs s = {.sat = {sys, (uint8_t)(i + 1)}};
		const char *l[2] = {a, b};
		for (int k = 0; k < 2; k++) {
			if (!l[k])
				continue;
			ge_obs_signal o = {.sig = sig(l[k]), .has_code = true, .has_phase = true, .code = 2.2e7, .phase = k ? phase : 1.1e8};
			CHECK(ge_sat_obs_push(&s, &o) == GC_OK);
		}
		CHECK(ge_epoch_obs_push(e, &s) == GC_OK);
		ge_sat_obs_free(&s);
	}
}

static ge_bias_file biais(ge_epoch debut, ge_epoch fin)
{
	ge_bias_file b = {.osb = calloc(16, sizeof(ge_osb_series)), .n = 0, .cap = 16};
	for (int i = 0; i < 8 && b.osb; i++)
		for (int k = 0; k < 2; k++) {
			ge_osb_series *s = &b.osb[b.n++];
			*s = (ge_osb_series){.sat = {GC_GALILEO, (uint8_t)(i + 1)}, .sig = sig(k ? "5Q" : "1C"), .phase = true, .n = 1, .cap = 1};
			s->v = malloc(sizeof *s->v);
			CHECK(s->v != nullptr);
			if (s->v)
				s->v[0] = (ge_bias_interval){debut, fin, 1.0};
		}
	return b;
}

static void une(mh_leve_compte *c, double t, int gps, int gal, const char *b2, double phase)
{
	ge_epoch_obs e = {.t = ge_epoch_add_secs(ge_epoch_new(J348, 0), t)};
	satellites(&e, GC_GPS, gps, "1C", "2W", phase);
	satellites(&e, GC_GALILEO, gal, "1C", b2, phase);
	CHECK(mh_leve_compter(c, &e) == 0);
	ge_epoch_obs_free(&e);
}

static void epoques(void)
{
	ge_epoch j = ge_epoch_new(J348, 0);
	ge_bias_file b = biais(j, ge_epoch_add_secs(j, 86400));
	mh_leve_mesures m = mh_leve_mesures_vides();
	mh_leve_compte c = {.debut = j, .max = 2880, .biais = &b};
	mh_leve_compte_bilan(&c, &m);
	CHECK(m.epoques == 0 && m.duree_h == 0 && m.trou_h == 0 && m.part_5gps == 0 && m.part_4gal == 0);
	/* Dix époques, dans le désordre ; hors de la journée, hors du pas ou sans satellite : pas comptées. */
	for (int i = 9; i >= 0; i--)
		une(&c, 30.0 * i, i < 7 ? 5 : 4, i < 6 ? 4 : 3, "5Q", 9e7);
	une(&c, -30, 9, 9, "5Q", 9e7);
	une(&c, 86400, 9, 9, "5Q", 9e7);
	une(&c, 315, 9, 9, "5Q", 9e7);
	une(&c, 330.5, 9, 9, "5Q", 9e7);
	une(&c, 330, 0, 0, "5Q", 9e7);
	mh_leve_compte_bilan(&c, &m);
	CHECK(m.epoques == 10 && m.duree_h == 300.0 / 3600.0 && m.trou_h == 0 && m.part_5gps == 0.7 && m.part_4gal == 0.6);
	/* La dernière d'un même pas compte, même si elle est moins bonne. */
	une(&c, 0.4, 4, 0, "5Q", 9e7);
	mh_leve_compte_bilan(&c, &m);
	CHECK(m.epoques == 10 && m.part_5gps == 0.6 && m.part_4gal == 0.5);
	/* Trou de 240 pas : 2 h exactement, sans le bord de fin de journée. */
	une(&c, 30.0 * (9 + 241), 5, 4, "5Q", 9e7);
	mh_leve_compte_bilan(&c, &m);
	CHECK(m.epoques == 11 && m.trou_h == 2.0);
	mh_leve_compte_free(&c);
	/* Une seule fréquence, seconde phase nulle, bande sans biais (E5b), biais finis : rien ne compte. */
	mh_leve_compte d = {.debut = j, .max = 2880, .biais = &b};
	une(&d, 0, 5, 4, "5Q", 0);
	une(&d, 30, 5, 4, "7Q", 9e7);
	une(&d, 60, 5, 4, nullptr, 9e7);
	mh_leve_compte_bilan(&d, &m);
	CHECK(m.epoques == 3 && m.part_5gps == 2.0 / 3.0 && m.part_4gal == 0);
	mh_leve_compte_free(&d);
	/* Biais valables jusqu'à 0 h du lendemain, compris ; après, non. */
	mh_leve_compte k = {.debut = j, .max = 5760, .biais = &b};
	une(&k, 86400, 5, 4, "5Q", 9e7);
	mh_leve_compte_bilan(&k, &m);
	CHECK(m.epoques == 1 && m.part_4gal == 1);
	une(&k, 86430, 5, 4, "5Q", 9e7);
	mh_leve_compte_bilan(&k, &m);
	CHECK(m.epoques == 2 && m.part_4gal == 0.5);
	mh_leve_compte_free(&k);
	/* Base à 60 s : une époque par minute, sans trou. */
	mh_leve_compte l = {.debut = j, .pas_s = 60, .max = 1440};
	for (int i = 0; i < 1380; i++)
		une(&l, 60.0 * i, 5, 4, "5Q", 9e7);
	mh_leve_compte_bilan(&l, &m);
	CHECK(m.duree_h == 23 && m.trou_h == 0 && m.part_4gal == 0);
	mh_leve_compte_free(&l);
	ge_bias_file_free(&b);
}

/* ---- matériel ---- */

/* 60 colonnes puis l'étiquette. */
static void ligne(char *o, size_t cap, const char *contenu, const char *nom)
{
	size_t n = strlen(o);
	snprintf(o + n, cap - n, "%-60s%s\n", contenu, nom);
}
static void entete(char *o, size_t cap, const char *ant)
{
	ligne(o, cap, "     3.04           OBSERVATION DATA    M", "RINEX VERSION / TYPE");
	ligne(o, cap, "ESSAI", "MARKER NAME");
	ligne(o, cap, "1234                SEPT POLARX5        5.5.0", "REC # / TYPE / VERS");
	ligne(o, cap, ant, "ANT # / TYPE");
	ligne(o, cap, "        1.5000        0.0000        0.0000", "ANTENNA: DELTA H/E/N");
	ligne(o, cap, "", "END OF HEADER");
}
#define EPOQUE "> 2026 12 14 00 00 30.0000000  0  1\nG01  22000000.000\n"
#define EVENEMENT(n) "> 2026 12 14 00 01 00.0000000  4  " n "\n"
#define ANT_A "77                  LEIAR25.R3      LEIT"
#define ANT_B "78                  LEIAR25.R3      LEIT"

static bool change(const char *suite_, const char *contenu, const char *nom)
{
	char t[4096] = "";
	entete(t, sizeof t, ANT_A);
	strncat(t, suite_, sizeof t - strlen(t) - 1);
	if (nom)
		ligne(t, sizeof t, contenu, nom);
	mh_leve_materiel m = {0};
	mh_leve_materiel_rinex(&m, t, strlen(t));
	CHECK(!strcmp(m.antenne, "LEIAR25.R3 LEIT"));
	/* Coupé à chaque octet : jamais de lecture hors du texte, jamais un changement inventé. */
	for (size_t n = 0; n <= strlen(t); n++) {
		char *c = malloc(n ? n : 1);
		CHECK(c != nullptr);
		if (!c)
			break;
		memcpy(c, t, n);
		mh_leve_materiel k = {0};
		mh_leve_materiel_rinex(&k, c, n);
		CHECK(!k.change || m.change);
		free(c);
	}
	return m.change;
}

/* Mémoire refusée à la demande (édition des liens avec --wrap=malloc). */
static bool sans_memoire;
void *__real_malloc(size_t n);
void *__wrap_malloc(size_t n);
void *__wrap_malloc(size_t n)
{
	return sans_memoire ? nullptr : __real_malloc(n);
}

/* Les dates d'un produit se lisent sans mémoire à demander : un manque de mémoire n'en fait pas une date illisible. */
static void dates_sans_memoire(void)
{
	static const char clk[] = "AS G01  2026 10 27 00 00  0.000000  1    1.000000000000E-04\n";
	double debut = 1793059200.0, jusqu_a = 0;
	sans_memoire = true;
	bool ok = mh_leve_produit_couvre(MH_LEVE_CLK, clk, sizeof clk - 1, debut, debut, &jusqu_a);
	sans_memoire = false;
	CHECK(ok);
}

static void materiel(void)
{
	CHECK(!change(EPOQUE, "", nullptr));
	CHECK(change(EPOQUE EVENEMENT("1"), ANT_B, "ANT # / TYPE"));
	CHECK(!change(EPOQUE EVENEMENT("1"), ANT_A, "ANT # / TYPE"));
	CHECK(change(EVENEMENT("1"), "        1.6000        0.0000        0.0000", "ANTENNA: DELTA H/E/N"));
	CHECK(!change(EVENEMENT("1"), "        1.5000        0.0000        0.0000", "ANTENNA: DELTA H/E/N"));
	CHECK(change(EVENEMENT("1"), "1234                SEPT POLARX5TR      5.5.0", "REC # / TYPE / VERS"));
	CHECK(!change(EVENEMENT("1"), "1234                SEPT POLARX5        5.6.0", "REC # / TYPE / VERS"));
	CHECK(change(EVENEMENT("1"), "AUTRE", "MARKER NAME"));
	CHECK(change(EVENEMENT("1"), "10001M001", "MARKER NUMBER"));
	CHECK(!change(EVENEMENT("1"), "changement d'antenne", "COMMENT"));
	/* La même ligne dans une époque ordinaire n'est pas un événement. */
	CHECK(!change("> 2026 12 14 00 01 00.0000000  0  1\n", ANT_B, "ANT # / TYPE"));
	/* Second fichier : son en-tête est comparé au premier. */
	char a[1024] = "", b[1024] = "";
	entete(a, sizeof a, ANT_A);
	entete(b, sizeof b, ANT_B);
	mh_leve_materiel m = {0};
	mh_leve_materiel_rinex(&m, a, strlen(a));
	mh_leve_materiel_rinex(&m, a, strlen(a));
	CHECK(!m.change);
	mh_leve_materiel_rinex(&m, b, strlen(b));
	CHECK(m.change);
	CHECK(mh_leve_meme_antenne("LEIAR25.R3      LEIT", " LEIAR25.R3 LEIT ") && !mh_leve_meme_antenne("LEIAR25.R3 LEIT", "LEIAR25.R3 NONE") &&
	      mh_leve_meme_antenne(nullptr, "") && !mh_leve_meme_antenne(nullptr, "ADVNULLANTENNA"));
	/* Sans radôme ou « NONE » : la même antenne, dite au levé ou annoncée d'un fichier à l'autre. */
	CHECK(mh_leve_meme_antenne("ESSAIUNE", "ESSAIUNE        NONE") && mh_leve_meme_antenne("ESSAIUNE        NONE", "ESSAIUNE") &&
	      !mh_leve_meme_antenne("ESSAIUNE", "ESSAIUNE SCIS") && !mh_leve_meme_antenne("ESSAINONE", "ESSAI"));
	a[0] = b[0] = 0;
	entete(a, sizeof a, "ESSAIUNE        NONE");
	entete(b, sizeof b, "ESSAIUNE");
	mh_leve_materiel s = {0};
	mh_leve_materiel_rinex(&s, a, strlen(a));
	mh_leve_materiel_rinex(&s, b, strlen(b));
	CHECK(!s.change);
}

static size_t trame(uint8_t *o, size_t cap, const uint8_t *p, size_t n)
{
	size_t l = 0;
	CHECK(gc_encode_frame(p, n, o, cap, &l) == GC_OK);
	return l;
}
static size_t t1033(uint8_t *o, size_t cap, const char *ant, const char *serie, const char *rec, const char *version)
{
	static gc_receiver_info i;
	memset(&i, 0, sizeof i);
	gc_rtcm_str_set(&i.antenna, ant, strlen(ant));
	gc_rtcm_str_set(&i.antenna_serial, serie, strlen(serie));
	gc_rtcm_str_set(&i.receiver, rec, strlen(rec));
	gc_rtcm_str_set(&i.firmware, version, strlen(version));
	uint8_t p[GC_1033_MAX_LEN];
	size_t n = 0;
	CHECK(gc_encode_1033(&i, p, sizeof p, &n) == GC_OK);
	return trame(o, cap, p, n);
}
static size_t t1008(uint8_t *o, size_t cap, const char *ant, const char *serie)
{
	uint8_t p[128] = {1008 >> 4, (1008 & 15) << 4, 1, (uint8_t)strlen(ant)};
	size_t n = 4 + strlen(ant);
	memcpy(p + 4, ant, strlen(ant));
	p[n++] = 0;
	p[n++] = (uint8_t)strlen(serie);
	memcpy(p + n, serie, strlen(serie));
	return trame(o, cap, p, n + strlen(serie));
}
static size_t t1006(uint8_t *o, size_t cap, unsigned h)
{
	uint8_t p[21] = {1006 >> 4, (1006 & 15) << 4};
	p[19] = (uint8_t)(h >> 8);
	p[20] = (uint8_t)h;
	return trame(o, cap, p, sizeof p);
}

static bool flux_change(size_t (*suite)(uint8_t *, size_t), const char *antenne)
{
	uint8_t f[2048];
	size_t n = t1006(f, sizeof f, 15000);
	n += t1008(f + n, sizeof f - n, "LEIAR25.R3      LEIT", "77");
	n += t1033(f + n, sizeof f - n, "LEIAR25.R3      LEIT", "77", "SEPT POLARX5", "5.5.0");
	n += suite(f + n, sizeof f - n);
	mh_leve_materiel m = {0};
	CHECK(mh_leve_materiel_rtcm(&m, f, n) == 0);
	CHECK(!strcmp(m.antenne, antenne));
	for (size_t k = 0; k < n; k += 7) {
		mh_leve_materiel c = {0};
		CHECK(mh_leve_materiel_rtcm(&c, f, k) == 0 && (!c.change || m.change));
	}
	return m.change;
}
static size_t rien(uint8_t *o, size_t c) { return t1033(o, c, "LEIAR25.R3      LEIT", "77", "SEPT POLARX5", "5.6.0"); }
static size_t autre_hauteur(uint8_t *o, size_t c) { return t1006(o, c, 15001); }
static size_t autre_1008(uint8_t *o, size_t c) { return t1008(o, c, "LEIAR25.R3      LEIT", "78"); }
static size_t autre_1033(uint8_t *o, size_t c) { return t1033(o, c, "LEIAR25.R3      NONE", "77", "SEPT POLARX5", "5.5.0"); }
static size_t autre_recepteur(uint8_t *o, size_t c) { return t1033(o, c, "LEIAR25.R3      LEIT", "77", "TRIMBLE ALLOY", "5.5.0"); }

static void materiel_rtcm(void)
{
	CHECK(!flux_change(rien, "LEIAR25.R3 LEIT"));
	CHECK(flux_change(autre_hauteur, "LEIAR25.R3 LEIT"));
	CHECK(flux_change(autre_1008, "LEIAR25.R3 LEIT"));
	CHECK(flux_change(autre_1033, "LEIAR25.R3 LEIT"));
	CHECK(flux_change(autre_recepteur, "LEIAR25.R3 LEIT"));
}

/* ---- produits ---- */

static bool produit(mh_leve_genre g, const char *texte, const char *jours, mh_leve_famille f)
{
	mh_leve_produit p = {0};
	mh_leve_produit_lire(&p, g, texte, strlen(texte));
	mh_leve_jours j;
	mh_leve_famille v;
	mh_leve_produit_bilan(&p, &j, &v);
	char s[256];
	mh_leve_jours_ecrire(&j, s, sizeof s);
	bool ok = !strcmp(s, jours) && v == f;
	if (!ok)
		fprintf(stderr, "obtenu : %s, %s\n", s, mh_leve_famille_nom(v));
	/* Coupé à chaque octet : le jour lu est le bon, ou inconnu ; jamais un autre. */
	for (size_t n = 0; n <= strlen(texte); n++) {
		char *c = malloc(n ? n : 1);
		CHECK(c != nullptr);
		if (!c)
			break;
		memcpy(c, texte, n);
		mh_leve_produit k = {0};
		mh_leve_produit_lire(&k, g, c, n);
		mh_leve_produit_bilan(&k, &j, &v);
		mh_leve_jours_ecrire(&j, s, sizeof s);
		CHECK(!strcmp(s, "inconnu") || strstr(jours, s) != nullptr);
		free(c);
	}
	return ok;
}

#define SP3(a, b) "#dP2026 12 14\n/* Rapid GNSS orbits and clocks\n*  " a "\nPG01 1 2 3\n*  " b "\nEOF\n"
#define OSB(a, b) " OSB  E219 E36           L5X       " a " " b " ns                -1.24459     0.00000\n"

static void produits(void)
{
	/* CODE ferme ses orbites et ses biais à 0 h du lendemain : ce jour-là n'est pas couvert. */
	CHECK(produit(MH_LEVE_SP3, SP3("2026 12 14  0  0  0.00000000", "2026 12 15  0  0  0.00000000"), "2026-348", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_SP3, SP3("2026 12 14  0  0  0.00000000", "2026 12 15  0  5  0.00000000"), "2026-348,2026-349", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_SP3, SP3("2026 12 31  0  0  0.00000000", "2027  1  2  0  0  0.00000000"), "2026-365,2027-001", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_SP3, SP3("2026 12 14  0  0  0.00000000", "2026 12 14  0  0  0.00000000"), "2026-348", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_SP3, SP3("2026 13 14  0  0  0.00000000", "2026 12 15  0  0  0.00000000"), "inconnu", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_SP3, SP3("2026 12 14  0  0", "2026 12 15  0  0  0.00000000"), "inconnu", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_CLK, "CODE FINAL PRECISE CLOCK\nAR G01  2026 01 01\nAS G01       2026 12 14 00 00  0.000000  1    0.1E-03\n"
				   "AS G01       2026 12 14 23 59 30.000000  1    0.1E-03\n", "2026-348", MH_LEVE_FINAL));
	CHECK(produit(MH_LEVE_CLK, "AS G01       2026 12 14 00 00\n", "inconnu", MH_LEVE_FAMILLE_INCONNUE));
	CHECK(produit(MH_LEVE_BIA, "* CODE'S rapid IAR phase/code OSB results\n" OSB("2026:348:00000", "2026:349:00000"), "2026-348", MH_LEVE_RAPIDE));
	CHECK(produit(MH_LEVE_BIA, OSB("2026:348:00000", "0000:000:00000"), "inconnu", MH_LEVE_FAMILLE_INCONNUE));
	CHECK(produit(MH_LEVE_BIA, OSB("  26:348:00000", "  26:349:00001"), "2026-348,2026-349", MH_LEVE_FAMILLE_INCONNUE));
	CHECK(produit(MH_LEVE_BIA, "final, rapid\n", "inconnu", MH_LEVE_FAMILLE_INCONNUE));
	/* « rapidement » et « finalement » ne sont pas des familles. */
	CHECK(produit(MH_LEVE_SP3, "/* rapidly finalized\n*  2026 12 14  0  0  0.0\n", "2026-348", MH_LEVE_FAMILLE_INCONNUE));
	/* Un très long produit : trop de jours pour être égal à une session. */
	mh_leve_produit p = {0};
	const char *long_ = SP3("1990 01 01  0  0  0.0", "2026 12 15  0  0  0.0");
	mh_leve_produit_lire(&p, MH_LEVE_SP3, long_, strlen(long_));
	CHECK(p.jours.n > MH_LEVE_JOURS_MAX);
	/* Deux fichiers, deux jours ; familles différentes : mélangées. */
	mh_leve_produit d = {0};
	const char *u = SP3("2026 12 15  0  0  0.0", "2026 12 16  0  0  0.0"), *v = SP3("2026 12 14  0  0  0.0", "2026 12 15  0  0  0.0");
	mh_leve_jours j;
	mh_leve_famille f;
	mh_leve_produit_bilan(&d, &j, &f);
	CHECK(j.sans_objet && j.n == 0);
	mh_leve_produit_lire(&d, MH_LEVE_SP3, u, strlen(u));
	mh_leve_produit_lire(&d, MH_LEVE_SP3, v, strlen(v));
	mh_leve_produit_bilan(&d, &j, &f);
	CHECK(j.n == 2 && j.j[0] == 2026348 && j.j[1] == 2026349 && f == MH_LEVE_RAPIDE);
	const char *w = "final\n*  2026 12 14  0  0  0.0\n";
	mh_leve_produit_lire(&d, MH_LEVE_SP3, w, strlen(w));
	mh_leve_produit_bilan(&d, &j, &f);
	CHECK(j.n == 2 && f == MH_LEVE_MELANGE);
}

/* Un produit va-t-il d'un bout à l'autre de la période ? Trou admis : 15 min et une époque. */
static void produits_entiers(void)
{
	static char t[1 << 16];
	const double jour = 20801.0 * 86400.0; /* 14 décembre 2026 */
	for (int g = 0; g < 2; g++)
		for (int cas = 0; cas < 5; cas++) {
			/* 0 : entier ; 1 : arrêté à 6 h ; 2 : trou de 30 min à 8 h ; 3 : commence à 1 h ; 4 : sans la dernière demi-heure. */
			size_t k = 0;
			for (int q = 0; q < 96; q++) {
				int m = 15 * q;
				if ((cas == 1 && m > 360) || (cas == 2 && (m == 480 || m == 495)) || (cas == 3 && m < 60) || (cas == 4 && m > 1410))
					continue;
				k += (size_t)snprintf(t + k, sizeof t - k, g ? "AS G01  2026 12 14 %02d %02d  0.0 1 0.1E-03\n" : "*  2026 12 14 %2d %2d  0.0\n", m / 60, m % 60);
			}
			double fin = 0.0;
			mh_leve_genre genre = g ? MH_LEVE_CLK : MH_LEVE_SP3;
			CHECK(mh_leve_produit_couvre(genre, t, k, jour, jour + 86400.0, &fin) == (cas == 0));
			if (cas == 1)
				CHECK(fabs(fin - jour - 21600.0) < 1e-6);
			/* Seule la période du levé compte. */
			CHECK(mh_leve_produit_couvre(genre, t, k, jour + 3600.0, jour + 21600.0, &fin));
			CHECK(mh_leve_produit_couvre(genre, t, k, jour + 43200.0, jour + 84600.0, &fin) == (cas != 1));
			CHECK(mh_leve_produit_couvre(genre, t, k, jour + 43200.0, jour + 43300.0, &fin) == (cas != 1));
		}
	double fin;
	const char *b = OSB("2026:348:00000", "2026:349:00000"), *c = OSB("2026:348:00000", "2026:348:43200") OSB("2026:348:43200", "2026:349:00000"),
		   *d = OSB("2026:348:00000", "2026:348:43200");
	CHECK(mh_leve_produit_couvre(MH_LEVE_BIA, b, strlen(b), jour, jour + 86400.0, &fin));
	CHECK(mh_leve_produit_couvre(MH_LEVE_BIA, c, strlen(c), jour, jour + 86400.0, &fin));
	CHECK(!mh_leve_produit_couvre(MH_LEVE_BIA, d, strlen(d), jour, jour + 86400.0, &fin));
	CHECK(!mh_leve_produit_couvre(MH_LEVE_SP3, "", 0, jour, jour + 60.0, &fin) && !(fin > jour));
	CHECK(!mh_leve_produit_couvre(MH_LEVE_SP3, "*  2026 13 14 0 0 0.0\n", 23, jour, jour + 60.0, &fin));
}

/* ---- antennes ---- */

static void bloc(char *o, size_t cap, const char *type, const char *bandes)
{
	ligne(o, cap, "", "START OF ANTENNA");
	ligne(o, cap, type, "TYPE / SERIAL NO");
	for (const char *b = bandes; *b; b += 3) {
		char t[16];
		snprintf(t, sizeof t, "   %.3s", b);
		ligne(o, cap, t, "START OF FREQUENCY");
		ligne(o, cap, "      1.00      2.00     90.00", "NORTH / EAST / UP");
		ligne(o, cap, t, "END OF FREQUENCY");
	}
	ligne(o, cap, "", "END OF ANTENNA");
}

static void antennes(void)
{
	char t[8192] = "";
	ligne(t, sizeof t, "", "END OF HEADER");
	bloc(t, sizeof t, "ESSAIUNE        NONE", "G01G02E05");
	bloc(t, sizeof t, "ESSAIUNE        SCIS", "G01G02");
	bloc(t, sizeof t, "ESSAIDEUX       NONE", "G01");
	bloc(t, sizeof t, "BLOCK IIF           G01", "G01G02");
	ge_antex atx;
	CHECK(ge_parse_antex(t, strlen(t), &atx) == GC_OK);
	static const struct {
		const char *nom;
		int table, radome, l1, l2;
	} CAS[] = {{"ESSAIUNE        NONE", 1, 1, 1, 1}, {"ESSAIUNE        SCIS", 1, 1, 1, 1}, {"ESSAIUNE        SPKE", 1, 0, 1, 1},
		   {"ESSAIDEUX", 1, 1, 1, 0},		 {"ESSAITROIS      NONE", 0, 0, 0, 0}, {"ADVNULLANTENNA", 0, 0, 0, 0},
		   {"", 0, 0, 0, 0},			 {nullptr, 0, 0, 0, 0}};
	for (size_t i = 0; i < sizeof CAS / sizeof *CAS; i++) {
		mh_leve_mesures m = mh_leve_mesures_vides();
		mh_leve_antenne_mesurer(&atx, CAS[i].nom, &m);
		CHECK((m.antenne_dans_table == MH_LEVE_OUI) == CAS[i].table && (m.radome_exact == MH_LEVE_OUI) == CAS[i].radome &&
		      (m.etalonnage_l1 == MH_LEVE_OUI) == CAS[i].l1 && (m.etalonnage_l2 == MH_LEVE_OUI) == CAS[i].l2);
	}
	/* Satellites : G01 dans la table ; G02 et E03 non ; G04 sans horloge ; R05 d'un autre système. */
	ge_sp3 sp3 = {0};
	ge_clock_file clk = {0};
	const char *s = "#dP\n*  2026 12 14  0  0  0.0\nPG01  1.0 2.0 3.0\nPG02  1.0 2.0 3.0\nPE03  1.0 2.0 3.0\nPG04  1.0 2.0 3.0\nPR05  1.0 2.0 3.0\n";
	const char *h = "                                                            END OF HEADER\nAS G01 2026 12 14 0 0 0.0 1 1e-4\n"
			"AS G02 2026 12 14 0 0 0.0 1 1e-4\nAS E03 2026 12 14 0 0 0.0 1 1e-4\nAS R05 2026 12 14 0 0 0.0 1 1e-4\n";
	char sp[1024];
	/* Colonnes fixes du SP3 : 14 caractères par valeur. */
	size_t k = (size_t)snprintf(sp, sizeof sp, "#dP\n*  2026 12 14  0  0  0.00000000\n");
	for (const char *p = strstr(s, "PG01"); p && *p; p = strchr(p, '\n') + 1)
		k += (size_t)snprintf(sp + k, sizeof sp - k, "%.4s%14.6f%14.6f%14.6f\n", p, 1.0, 2.0, 3.0);
	CHECK(ge_parse_sp3(sp, k, &sp3, nullptr) == GC_OK && ge_parse_clk(h, strlen(h), &clk) == GC_OK);
	gc_sat v[2];
	CHECK(sp3.n_sats == 5 && mh_leve_satellites_sans_antenne(&sp3, &clk, &atx, ge_epoch_new(J348, 0), v, 2) == 2);
	CHECK(v[0].sys == GC_GPS && v[0].prn == 2 && v[1].sys == GC_GALILEO && v[1].prn == 3);
	CHECK(mh_leve_satellites_sans_antenne(&sp3, &clk, &atx, ge_epoch_new(J348, 0), v, 1) == 2);
	ge_sp3_free(&sp3);
	ge_clock_file_free(&clk);
	ge_antex_free(&atx);
}

/* ---- positions ---- */

#define BX 4506727.331382301
#define BY 315141.0745822487
#define BZ 4487489.830222157
/* Position à `n` mètres vers le nord du point de base, à peu près ; `fix` solutions fixées sur 10. */
static mh_leve_position pos(double z, double mz, double fix)
{
	return (mh_leve_position){.solution = true, .derniere = {BX, BY, BZ + z}, .moyenne = true, .fixee = {BX, BY, BZ + mz},
				  .solutions = 10, .fixees = fix};
}

static double norme(double plan, double haut)
{
	return sqrt(plan * plan + haut * haut);
}

static void ecarts(void)
{
	mh_leve_mesures m = mh_leve_mesures_vides();
	mh_leve_position ge = pos(0, 0.99, 5), g = pos(0.002, 0.98, 5), a = pos(0, 0.1, 4), b = pos(0.03, 0.1, 4), vide = {0};
	/* Moitié des solutions fixées : la moyenne est retenue ; elle est comparée à la dernière solution. */
	mh_leve_ecarts(&ge, &g, false, &a, &b, &m);
	CHECK(fabs(norme(m.ecart_plan_m, m.ecart_haut_m) - 0.01) < 1e-6);
	CHECK(m.moyenne_retenue == MH_LEVE_OUI && fabs(norme(m.moyenne_plan_m, m.moyenne_haut_m) - 0.99) < 1e-6);
	CHECK(fabs(norme(m.moities_plan_m, m.moities_haut_m) - 0.03) < 1e-6);
	/* En dessous : la dernière solution est retenue ; l'écart à la moyenne reste une information. */
	ge.fixees = 4.999;
	mh_leve_ecarts(&ge, &g, false, &a, &b, &m);
	CHECK(m.moyenne_retenue == MH_LEVE_NON && fabs(norme(m.ecart_plan_m, m.ecart_haut_m) - 0.98) < 1e-6);
	CHECK(fabs(norme(m.moyenne_plan_m, m.moyenne_haut_m) - 0.99) < 1e-6);
	/* GPS seul retenu. */
	mh_leve_ecarts(&ge, &g, true, &a, &b, &m);
	CHECK(m.moyenne_retenue == MH_LEVE_OUI && fabs(norme(m.moyenne_plan_m, m.moyenne_haut_m) - 0.978) < 1e-6);
	/* Un calcul ou une moitié sans solution : inconnu, jamais nul. */
	mh_leve_ecarts(&ge, &vide, false, &a, &vide, &m);
	CHECK(isnan(m.ecart_plan_m) && isnan(m.ecart_haut_m) && isnan(m.moities_plan_m) && isnan(m.moities_haut_m));
	mh_leve_ecarts(nullptr, &g, false, nullptr, &b, &m);
	CHECK(isnan(m.ecart_plan_m) && isnan(m.moities_haut_m) && isnan(m.moyenne_plan_m) && m.moyenne_retenue == MH_LEVE_NON);
	/* Plan et hauteur vus au point d'arrivée. */
	double haut, plan, x[3] = {BX * 1.000001, BY * 1.000001, BZ * 1.000001}, y[3] = {BX, BY, BZ};
	mh_leve_ecart(x, y, &plan, &haut);
	CHECK(fabs(haut - 6.3678) < 0.01 && plan < 0.03 && plan > 0.0);
	mh_leve_ecart(y, x, &plan, &haut);
	CHECK(haut > 6.3 && plan < 0.03);
}

int main(void)
{
	epoques();
	dates_sans_memoire();
	materiel();
	materiel_rtcm();
	produits();
	produits_entiers();
	antennes();
	ecarts();
	printf("mesures de la règle N : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
