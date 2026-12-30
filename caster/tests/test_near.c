// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du choix de la base la plus proche (src/near/near.c, contrat ntrip.md § 2.3) : les 22
// distances écrites par l'actuel (banc 03, 10, 11 ; sondes p3, p13), points connus, antipodes,
// pôles, méridien 180°, égalités, index contre parcours de toute la table, hystérésis, base qui
// devient no-near, base qui apparaît et disparaît, règle de recalcul, position tirée d'une GGA.

#define _POSIX_C_SOURCE 200809L

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commun/gga.h"
#include "harnais.h"
#include "near/near.h"

// Phrase GGA de la forme du banc (banc/banc.py, nmea_gga) pour une position en degrés.
static void gga_banc(double lat, double lon, char *sortie, size_t n)
{
	char corps[200];
	double a = fabs(lat);
	double o = fabs(lon);
	int da = (int)a;
	int dob = (int)o;
	(void)snprintf(corps, sizeof corps, "GPGGA,120000.00,%02d%010.7f,%c,%03d%010.7f,%c,1,12,0.90,100.000,M,47.000,M,,",
		       da, (a - da) * 60, lat >= 0 ? 'N' : 'S', dob, (o - dob) * 60, lon >= 0 ? 'E' : 'W');
	unsigned int s = 0;
	for (const char *p = corps; *p != '\0'; p++) {
		s ^= (unsigned char)*p;
	}
	(void)snprintf(sortie, n, "$%s*%02X", corps, s);
}

[[nodiscard]] static struct near_position rover(double lat, double lon)
{
	char t[256];
	gga_banc(lat, lon, t, sizeof t);
	struct gga g;
	struct near_position p = {NAN, NAN};
	VERIFIE(gga_lire(t, strlen(t), &g));
	VERIFIE(near_position_gga(&g, &p));
	return p;
}

[[nodiscard]] static struct near_position pos(double lat, double lon)
{
	return (struct near_position){(float)lat, (float)lon};
}

static void essai_distances_actuel(void)
{
	// Rover (GGA), base (sourcetable), distance écrite par l'actuel (« dist %.2f »).
	static const double cas[][5] = {
		{50.62, 3.05, 48.85, 2.35, 203140.25},  {50.62, 3.05, 45.76, 4.84, 556413.81},
		{43.31, 5.36, 43.30, 5.37, 1375.39},    {43.31, 5.36, 45.76, 4.84, 275525.62},
		{45.75, 4.83, 45.76, 4.84, 1355.72},    {45.75, 4.83, 43.30, 5.37, 275768.66},
		{48.86, 2.36, 48.85, 2.35, 1331.26},    {48.86, 2.36, 45.76, 4.84, 392096.66},
		{48.87, 2.36, 45.76, 4.84, 393065.66},  {46.0, 4.84, 45.76, 4.84, 26686.96},
		{46.1, 4.84, 45.76, 4.84, 37806.29},    {45.77, 4.85, 45.76, 4.84, 1355.96},
		{45.0, 2.0, 45.0, 2.0, 0.00},           {45.0, 2.0, 45.0, 2.1, 7862.66},
		{45.0, 2.0519, 45.0, 2.1, 3781.94},     {45.0, 2.0519, 45.0, 2.0, 4080.72},
		{45.0, 2.0551, 45.0, 2.1, 3530.33},     {45.0, 2.0551, 45.0, 2.0, 4332.33},
		{45.0, 2.06, 45.0, 2.1, 3145.06},       {45.0, 2.06, 45.0, 2.0, 4717.60},
		{48.851, 2.351, 48.85, 2.35, 133.42},   {48.851, 2.351, 48.80, 2.30, 6789.83},
	};
	for (size_t k = 0; k < sizeof cas / sizeof cas[0]; k++) {
		char obtenu[32];
		char attendu[32];
		float d = near_distance(rover(cas[k][0], cas[k][1]), pos(cas[k][2], cas[k][3]));
		(void)snprintf(obtenu, sizeof obtenu, "%.2f", (double)d);
		(void)snprintf(attendu, sizeof attendu, "%.2f", cas[k][4]);
		VERIFIE_CHAINES(obtenu, attendu);
	}
	// Positions écrites par l'actuel (« dist_table from (50.619999, 3.050000) »).
	char t[64];
	struct near_position p = rover(50.62, 3.05);
	(void)snprintf(t, sizeof t, "%f, %f", (double)p.lat, (double)p.lon);
	VERIFIE_CHAINES(t, "50.619999, 3.050000");
	p = rover(46.1, 4.84);
	(void)snprintf(t, sizeof t, "%f, %f", (double)p.lat, (double)p.lon);
	VERIFIE_CHAINES(t, "46.099998, 4.840000");
	p = rover(48.851, 2.351);
	(void)snprintf(t, sizeof t, "%f, %f", (double)p.lat, (double)p.lon);
	VERIFIE_CHAINES(t, "48.851002, 2.351000");
}

[[nodiscard]] static bool proche(double obtenu, double attendu, double tolerance)
{
	return fabs(obtenu - attendu) <= tolerance;
}

static void essai_points_connus(void)
{
	const double demi_tour = 3.14159265358979323846 * 6371000; // 20 015 086,8 m
	// Un degré de latitude : 111 194,9 m.
	VERIFIE(proche(near_distance(pos(0, 0), pos(1, 0)), 111194.9, 0.5));
	VERIFIE(proche(near_distance(pos(0, 0), pos(0, 1)), 111194.9, 0.5));
	// Symétrie (à l'arrondi de la simple précision près).
	VERIFIE(proche(near_distance(pos(48.85, 2.35), pos(45.76, 4.84)),
		       near_distance(pos(45.76, 4.84), pos(48.85, 2.35)), 0.1));
	VERIFIE(near_distance(pos(12.5, -7.25), pos(12.5, -7.25)) == 0.0f);
	// Antipodes : un demi-tour, quel que soit le point. La formule de l'actuel, en simple
	// précision, y perd jusqu'à quelques kilomètres (1 − h y vaut presque 0) : sans effet sur le
	// choix d'une base, toujours bien plus proche.
	VERIFIE(proche(near_distance(pos(0, 0), pos(0, 180)), demi_tour, 5));
	VERIFIE(proche(near_distance(pos(45, 10), pos(-45, -170)), demi_tour, 5000));
	VERIFIE(proche(near_distance(pos(-33.9, 151.2), pos(33.9, -28.8)), demi_tour, 5000));
	// Presque aux antipodes, h arrondi au-dessus de 1 donnait NaN (trouvé par fuzz_near).
	VERIFIE(proche(near_distance(pos(71.289978f, 87.9144287f), pos(-71.3021774f, -92.1083679f)), demi_tour, 5000));
	// Même cas près du pôle Nord (rover à 88,59° N, base presque à ses antipodes ; fuzz_near
	// du 03/12/2026, graine dans fuzz/graines) : h valait 1,00000012.
	VERIFIE(proche(near_distance(pos(88.5937042f, -179.928589f), pos(-88.5964508f, -0.571306527f)), demi_tour, 5000));
	// Pôles : toutes les longitudes s'y valent ; pôle à pôle, pôle à l'équateur.
	VERIFIE(near_distance(pos(90, 0), pos(90, 123)) < 1.0f);
	VERIFIE(near_distance(pos(-90, -45), pos(-90, 179)) < 1.0f);
	VERIFIE(proche(near_distance(pos(90, 0), pos(-90, 0)), demi_tour, 5));
	VERIFIE(proche(near_distance(pos(90, 0), pos(0, 77)), demi_tour / 2, 5));
	VERIFIE(proche(near_distance(pos(89.99, 0), pos(89.99, 180)), 2 * 0.01 * 111194.9, 1));
	// Méridien 180° : 0,2° de longitude à l'équateur, pas un tour presque entier.
	VERIFIE(proche(near_distance(pos(0, 179.9), pos(0, -179.9)), 0.2 * 111194.9, 1));
	VERIFIE(proche(near_distance(pos(-17.5, 179.99), pos(-17.5, -179.99)), 0.02 * 111194.9 * cos(17.5 * 3.14159265358979 / 180), 2));
	// Longitude 0-360 (sourcetable) : 359,9° vaut -0,1°.
	VERIFIE(proche(near_distance(pos(0, 359.9), pos(0, 0.1)), 0.2 * 111194.9, 1));
}

static void essai_position_gga(void)
{
	struct gga g;
	struct near_position p;
	// Sud et ouest : négatifs.
	const char *t = "$GPGGA,1,3351.000,S,07045.000,W,4,12,0.7,500,M,0,M,,*4A";
	VERIFIE(gga_lire(t, strlen(t), &g));
	VERIFIE(near_position_gga(&g, &p));
	VERIFIE(proche(p.lat, -33.85, 1e-5) && proche(p.lon, -70.75, 1e-5));
	// Qualité 0 (pas de position) : ignorée ; 6, 7, 8 : admises pour NEAR (pas pour les totaux).
	g.qualite = 0;
	VERIFIE(!near_position_gga(&g, &p));
	g.qualite = 9;
	VERIFIE(!near_position_gga(&g, &p));
	for (int q = 1; q <= 8; q++) {
		g.qualite = q;
		VERIFIE(near_position_gga(&g, &p));
	}
	// Pôle et antiméridien.
	g.lat = 90 * GGA_PAR_DEGRE;
	g.lon = -180 * GGA_PAR_DEGRE;
	VERIFIE(near_position_gga(&g, &p));
	VERIFIE(p.lat == 90.0f && p.lon == -180.0f);
}

static void essai_index_et_egalites(void)
{
	int bases[4];
	struct near_candidat c[4] = {
		{pos(45.0, 2.0), "A", &bases[0]},
		{pos(45.0, 3.0), "B", &bases[1]},
		{pos(46.0, 2.5), "C", &bases[2]},
		{pos(44.0, 2.5), "D", &bases[3]},
	};
	struct near_table t;
	VERIFIE(near_table_construire(&t, c, 4));
	struct near_resultat r;
	// À égale distance de A et B (même latitude, longitude au milieu, valeurs exactes en
	// binaire) : l'ordre des candidats.
	near_chercher(&t, pos(45.0, 2.5), &r);
	VERIFIE(r.nb == 2 && r.d[0] == r.d[1] && r.c[0] == &c[0] && r.c[1] == &c[1]);
	near_chercher(&t, pos(45.9, 2.5), &r);
	VERIFIE(r.nb == 2 && r.c[0] == &c[2]);
	near_table_liberer(&t);
	// Un seul candidat ; aucun.
	VERIFIE(near_table_construire(&t, c, 1));
	near_chercher(&t, pos(0, 0), &r);
	VERIFIE(r.nb == 1 && r.c[0] == &c[0]);
	near_table_liberer(&t);
	VERIFIE(near_table_construire(&t, c, 0));
	near_chercher(&t, pos(0, 0), &r);
	VERIFIE(r.nb == 0);
	near_table_liberer(&t);
	// Tous à la même place : égalités partout, l'ordre des candidats tranche.
	struct near_candidat memes[50];
	for (size_t k = 0; k < 50; k++) {
		memes[k] = (struct near_candidat){pos(10, 20), "M", &memes[k]};
	}
	VERIFIE(near_table_construire(&t, memes, 50));
	near_chercher(&t, pos(10.1, 20), &r);
	VERIFIE(r.nb == 2 && r.c[0] == &memes[0] && r.c[1] == &memes[1]);
	near_table_liberer(&t);
}

// De nombreux points sur une même antenne, entourés de quelques bases distinctes.
// Le bloc des valeurs égales au pivot ne doit pas changer le départage des ex aequo.
static void essai_positions_repetees(void)
{
	enum { N = 4096 };
	static struct near_candidat c[N];
	for (size_t k = 0; k < N; k++) {
		c[k] = (struct near_candidat){pos(46, 2), "M", &c[k]};
	}
	c[0].pos = pos(46, 1);
	c[N - 1].pos = pos(46, 3);
	struct near_table t;
	VERIFIE(near_table_construire(&t, c, N));
	for (int lon = 1; lon <= 3; lon++) {
		struct near_position p = pos(46, lon);
		struct near_resultat a;
		struct near_resultat b;
		near_chercher(&t, p, &a);
		near_chercher_lineaire(c, N, p, &b);
		VERIFIE(a.nb == 2 && b.nb == 2 && a.c[0] == b.c[0] && a.c[1] == b.c[1]);
	}
	near_table_liberer(&t);
}

// Cas trouvé par fuzz_near (03/12/2026) : rover près du pôle Nord, deux bases presque à ses
// antipodes. Sans h borné, le parcours de toute la table rendait une distance NaN et l'index une
// autre base. Les coordonnées sont celles tirées par la graine (valeurs exactes en simple précision).
static void essai_pole_presque_antipodes(void)
{
	int bases[4];
	struct near_candidat c[4] = {
		{{-88.5964508f, -0.571306527f}, "A", &bases[0]},
		{{45.0013733f, 0.0f}, "B", &bases[1]},
		{{-88.5964508f, -0.57679981f}, "C", &bases[2]},
		{{0.0f, 0.0f}, "D", &bases[3]},
	};
	struct near_position p = {88.5937042f, -179.928589f};
	struct near_table t;
	VERIFIE(near_table_construire(&t, c, 4));
	struct near_resultat a;
	struct near_resultat b;
	near_chercher(&t, p, &a);
	near_chercher_lineaire(c, 4, p, &b);
	VERIFIE(a.nb == 2 && b.nb == 2);
	for (size_t k = 0; k < 2; k++) {
		VERIFIE(a.c[k] == b.c[k] && a.d[k] == b.d[k] && isfinite(a.d[k]));
	}
	// B (45° N, 0°) est la plus proche ; tout le reste est au-delà de l'équateur.
	VERIFIE(a.c[0] == &c[1]);
	for (size_t k = 0; k < 4; k++) {
		VERIFIE(isfinite(near_distance(p, c[k].pos)));
	}
	near_table_liberer(&t);
}

// Générateur déterministe (essai rejouable).
static uint64_t graine = 88172645463325252ULL;
[[nodiscard]] static double hasard(double bas, double haut)
{
	graine ^= graine << 13;
	graine ^= graine >> 7;
	graine ^= graine << 17;
	return bas + (haut - bas) * (double)(graine >> 11) / 9007199254740992.0;
}

static void essai_index_contre_lineaire(void)
{
	enum { N = 1000, Q = 20000 };
	static struct near_candidat c[N];
	// Moitié en France (bases serrées), moitié sur toute la Terre, pôles et méridien 180° compris.
	for (size_t k = 0; k < N; k++) {
		if (k % 2 == 0) {
			c[k].pos = pos(hasard(42, 51), hasard(-5, 8));
		} else if (k % 50 == 1) {
			c[k].pos = pos(k % 4 == 1 ? 90 : -90, hasard(-180, 180));
		} else if (k % 50 == 3) {
			c[k].pos = pos(hasard(-80, 80), k % 4 == 3 ? 180 : -180);
		} else {
			c[k].pos = pos(hasard(-90, 90), hasard(-180, 180));
		}
		c[k].nom = "X";
		c[k].base = &c[k];
	}
	struct near_table t;
	VERIFIE(near_table_construire(&t, c, N));
	size_t differents = 0;
	for (size_t q = 0; q < Q; q++) {
		struct near_position p = q % 3 == 0 ? pos(hasard(42, 51), hasard(-5, 8)) : pos(hasard(-90, 90), hasard(-180, 180));
		if (q % 97 == 0) {
			p = c[q % N].pos; // sur une base
		}
		struct near_resultat a;
		struct near_resultat b;
		near_chercher(&t, p, &a);
		near_chercher_lineaire(c, N, p, &b);
		if (a.nb != b.nb || a.c[0] != b.c[0] || a.c[1] != b.c[1] || a.d[0] != b.d[0] || a.d[1] != b.d[1]) {
			differents++;
		}
	}
	VERIFIE_ENTIERS(differents, 0);
	near_table_liberer(&t);
}

// Droits des comptes (clé near_respect_rights) : plusieurs index de parties du même tableau, qui se
// recouvrent, cherchés l'un après l'autre, rendent les mêmes bases qu'un parcours de leur réunion ;
// une base présente dans deux d'entre eux n'est rendue qu'une fois.
static void essai_index_partiels(void)
{
	enum { N = 400, Q = 4000 };
	static struct near_candidat c[N];
	static struct near_candidat reunion[N];
	static size_t parties[3][N];
	size_t nb[3] = {0};
	size_t nr = 0;
	for (size_t k = 0; k < N; k++) {
		// Une position sur dix en double : égalités départagées par l'ordre du tableau.
		c[k].pos = k % 10 == 9 ? c[k - 1].pos : pos(hasard(42, 51), hasard(-5, 8));
		c[k].nom = "X";
		c[k].base = &c[k];
		bool dans[3] = {k % 3 == 0, k % 5 == 0, k == 7 || k == 21};
		for (size_t i = 0; i < 3; i++) {
			if (dans[i]) {
				parties[i][nb[i]++] = k;
			}
		}
		if (dans[0] || dans[1] || dans[2]) {
			reunion[nr++] = c[k];
		}
	}
	struct near_table t[3];
	for (size_t i = 0; i < 3; i++) {
		VERIFIE(near_table_construire_choix(&t[i], c, parties[i], nb[i]));
	}
	size_t differents = 0;
	for (size_t q = 0; q < Q; q++) {
		struct near_position p = q % 7 == 0 ? c[q % N].pos : pos(hasard(42, 51), hasard(-5, 8));
		struct near_resultat a = {0};
		struct near_resultat b;
		for (size_t i = 0; i < 3; i++) {
			near_chercher_aussi(&t[(i + q) % 3], p, &a);
		}
		near_chercher_lineaire(reunion, nr, p, &b);
		differents += a.nb != 2 || b.nb != 2 || a.c[0]->base != b.c[0]->base || a.c[1]->base != b.c[1]->base ||
			      a.d[0] != b.d[0] || a.d[1] != b.d[1];
	}
	VERIFIE_ENTIERS(differents, 0);
	// Le même index deux fois, une seule base : rendue une fois. Partie vide : rien.
	size_t une = 7;
	struct near_table seule;
	struct near_table vide;
	VERIFIE(near_table_construire_choix(&seule, c, &une, 1));
	VERIFIE(near_table_construire_choix(&vide, c, &une, 0));
	struct near_resultat r = {0};
	near_chercher_aussi(&vide, c[0].pos, &r);
	VERIFIE_ENTIERS(r.nb, 0);
	near_chercher_aussi(&seule, c[0].pos, &r);
	near_chercher_aussi(&seule, c[0].pos, &r);
	VERIFIE(r.nb == 1 && r.c[0] == &c[7]);
	near_table_liberer(&seule);
	near_table_liberer(&vide);
	for (size_t i = 0; i < 3; i++) {
		near_table_liberer(&t[i]);
	}
}

static void essai_hysteresis(void)
{
	int a = 0;
	int b = 0;
	struct near_candidat ca = {pos(45.0, 2.0), "BA", &a};
	struct near_candidat cb = {pos(45.0, 2.1), "BB", &b};
	struct near_resultat r = {.nb = 2, .c = {&cb, &ca}};
	// Sonde p13 : 298,78 m d'avance pour BB : gardée à 500 m, changée à 100 m.
	r.d[0] = 3781.94f;
	r.d[1] = 4080.72f;
	VERIFIE(near_decider(&r, &a, true, 4080.72f, NEAR_HYSTERESIS_M) == &a);
	VERIFIE(near_decider(&r, &a, true, 4080.72f, 100) == &b);
	// 802 m d'avance : changée à 500 m.
	r.d[0] = 3530.33f;
	r.d[1] = 4332.33f;
	VERIFIE(near_decider(&r, &a, true, 4332.33f, NEAR_HYSTERESIS_M) == &b);
	// Exactement l'hystérésis : gardée (il faut « plus de »).
	r.d[0] = 1000.0f;
	r.d[1] = 1500.0f;
	VERIFIE(near_decider(&r, &a, true, 1500.0f, 500) == &a);
	VERIFIE(near_decider(&r, &a, true, 1500.5f, 500) == &b);
	// Courante qui n'est plus candidate (no-near au rechargement, banc 11) : quittée malgré
	// l'hystérésis, même pour une base 390 km plus loin.
	VERIFIE(near_decider(&r, &a, false, 0, 1e9) == &b);
	// Sans base : la plus proche. La plus proche est déjà la courante : gardée.
	VERIFIE(near_decider(&r, nullptr, false, 0, 500) == &b);
	VERIFIE(near_decider(&r, &b, true, 1000.0f, 500) == &b);
	// Aucun candidat : une courante qui n'est plus candidate est quittée (plus rien à servir) ;
	// encore candidate (index vide faute de mémoire), elle reste.
	struct near_resultat vide = {0};
	VERIFIE(near_decider(&vide, &a, false, 0, 500) == nullptr);
	VERIFIE(near_decider(&vide, &a, true, 1000.0f, 500) == &a);
	VERIFIE(near_decider(&vide, nullptr, false, 0, 500) == nullptr);
}

static void essai_base_apparait_disparait(void)
{
	int ba = 0;
	int bb = 0;
	struct near_candidat c[2] = {{pos(48.85, 2.35), "BASE1", &ba}, {pos(45.76, 4.84), "BASE2", &bb}};
	struct near_position r = rover(48.86, 2.36);
	struct near_table t;
	struct near_resultat res;
	// Seule BASE2 vivante : servie (392 km).
	VERIFIE(near_table_construire(&t, &c[1], 1));
	near_chercher(&t, r, &res);
	void *servie = near_decider(&res, nullptr, false, 0, NEAR_HYSTERESIS_M);
	VERIFIE(servie == &bb);
	near_table_liberer(&t);
	// BASE1 apparaît : 390 km d'avance, bien plus que l'hystérésis.
	VERIFIE(near_table_construire(&t, c, 2));
	near_chercher(&t, r, &res);
	VERIFIE(res.nb == 2 && res.c[0]->base == &ba);
	servie = near_decider(&res, servie, true, near_distance(r, c[1].pos), NEAR_HYSTERESIS_M);
	VERIFIE(servie == &ba);
	near_table_liberer(&t);
	// BASE1 disparaît (ou devient no-near) : plus candidate, BASE2 reprend.
	VERIFIE(near_table_construire(&t, &c[1], 1));
	near_chercher(&t, r, &res);
	servie = near_decider(&res, servie, false, 0, NEAR_HYSTERESIS_M);
	VERIFIE(servie == &bb);
	near_table_liberer(&t);
	// Plus aucune base : rien à choisir.
	VERIFIE(near_table_construire(&t, c, 0));
	near_chercher(&t, r, &res);
	VERIFIE(near_decider(&res, nullptr, false, 0, NEAR_HYSTERESIS_M) == nullptr);
	near_table_liberer(&t);
}

static void essai_recalcul(void)
{
	struct near_position p = pos(48.86, 2.36);
	struct near_position p5m = pos(48.86004, 2.36);   // 4,4 m
	struct near_position p20m = pos(48.86018, 2.36);  // 20 m
	// Sans base : une fois par seconde au plus (le premier calcul est fait par l'appelant).
	VERIFIE(!near_recalcul_du(false, false, false, 999, 0, p, p));
	VERIFIE(!near_recalcul_du(false, false, true, 999, 0, p, p20m));
	VERIFIE(near_recalcul_du(false, false, false, 1000, 0, p, p));
	VERIFIE(near_recalcul_du(false, false, false, 60000, 0, p, p));
	// Avec base : pas avant 10 s.
	VERIFIE(!near_recalcul_du(true, true, false, 9999, 0, p, p20m));
	VERIFIE(near_recalcul_du(true, true, false, 10000, 0, p, p20m));
	// 10 s passées mais moins de 10 m : pas de recalcul ; base plus candidate : recalcul.
	VERIFIE(!near_recalcul_du(true, true, false, 60000, 0, p, p5m));
	VERIFIE(!near_recalcul_du(true, true, false, 60000, 0, p, p));
	VERIFIE(near_recalcul_du(true, false, false, 60000, 0, p, p));
	VERIFIE(!near_recalcul_du(true, false, false, 5000, 0, p, p));
	// Candidates changées (une base est revenue) : recalcul sans déplacement, 10 s au moins après.
	VERIFIE(near_recalcul_du(true, true, true, 60000, 0, p, p));
	VERIFIE(!near_recalcul_du(true, true, true, 5000, 0, p, p));
}

static void essai_lecture_gga(void)
{
	struct gga g;
	const char *t = "$GPGGA,120000.00,4600.0000000,N,00450.4000000,E,4,12,0.90,100.000,M,47.000,M,,*55";
	VERIFIE(gga_lire(t, strlen(t), &g));
	VERIFIE(g.qualite == 4 && g.altitude_lue && g.altitude == 100.0 && g.ondulation == 47.0);
	VERIFIE(g.lat == 46 * GGA_PAR_DEGRE && g.lon == 4 * GGA_PAR_DEGRE + INT64_C(5040000000));
	// Somme fausse, latitude « nan », ligne vide (banc 03 r4) : refusées.
	const char *faux[] = {
		"$GPGGA,120000.00,4851.0000000,N,00221.0000000,E,1,12,0.90,100.000,M,47.000,M,,*00",
		"$GPGGA,120000.00,nan,N,00221.0000000,E,1,12,0.90,100.000,M,47.000,M,,*1C",
		"",
		"$GPGGA,0000000000",
	};
	for (size_t k = 0; k < sizeof faux / sizeof faux[0]; k++) {
		VERIFIE(!gga_lire(faux[k], strlen(faux[k]), &g));
	}
	// Altitude absente ou illisible : la GGA reste valide, sans altitude.
	t = "$GPGGA,1,4600.0,N,00450.4,E,1,12,0.9,,M,47.0,M,,*53";
	VERIFIE(gga_lire(t, strlen(t), &g) && !g.altitude_lue);
	t = "$GPGGA,1,4600.0,N,00450.4,E,1,12,0.9,1e3,M,47.0,M,,*34";
	VERIFIE(gga_lire(t, strlen(t), &g) && !g.altitude_lue);
	t = "$GPGGA,1,4600.0,N,00450.4,E,1,12,0.9,-12.5,M,-3,M,,*65";
	VERIFIE(gga_lire(t, strlen(t), &g) && g.altitude_lue && g.altitude == -12.5 && g.ondulation == -3.0);
	t = "$GPGGA,1,4600.0,N,00450.4,E,1,12,0.9,12,F,47,M,,*45";
	VERIFIE(gga_lire(t, strlen(t), &g) && !g.altitude_lue);
	// Juste les champs requis (jusqu'aux satellites).
	t = "$GPGGA,1,4600.0,N,00450.4,E,1,*46";
	VERIFIE(gga_lire(t, strlen(t), &g) && !g.altitude_lue);
	t = "$GPGGA,1,4600.0,N,00450.4,E,1*6A";
	VERIFIE(!gga_lire(t, strlen(t), &g));
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_distances_actuel);
	ESSAI(essai_points_connus);
	ESSAI(essai_position_gga);
	ESSAI(essai_index_et_egalites);
	ESSAI(essai_positions_repetees);
	ESSAI(essai_index_contre_lineaire);
	ESSAI(essai_pole_presque_antipodes);
	ESSAI(essai_index_partiels);
	ESSAI(essai_hysteresis);
	ESSAI(essai_base_apparait_disparait);
	ESSAI(essai_recalcul);
	ESSAI(essai_lecture_gga);
	return harnais_bilan();
}
