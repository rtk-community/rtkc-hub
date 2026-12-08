/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement des bases (src/mouvement.c, propre au hub C ; protocole gelé
 * docs/hub-c/mouvement-bases-protocole.md) : bases SYNTHÉTIQUES de vitesse connue sur plusieurs
 * plaques, bruit pseudo-aléatoire de graine fixe, cas limites. Ces essais vérifient le calcul, pas
 * les seuils (aucune donnée réelle).
 */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"
#include "mouvement.h"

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

/* Générateur de graine fixe (xorshift64*) et loi normale (Box-Muller). */
static uint64_t graine = 0x9E3779B97F4A7C15u;
static double uniforme(void)
{
	graine ^= graine >> 12;
	graine ^= graine << 25;
	graine ^= graine >> 27;
	return ((double)((graine * 0x2545F4914F6CDD1Du) >> 11) + 0.5) / 9007199254740992.0;
}
static double normale(void)
{
	return sqrt(-2.0 * log(uniforme())) * cos(2.0 * 3.14159265358979323846 * uniforme());
}

/* Série synthétique : base en (lat, lon), vitesse (ve, vn) mm/an, `jours` points journaliers
 * (un tous les `pas` jours), bruit horizontal `bruit_mm`. */
static size_t serie(mh_mv_point *p, double lat, double lon, double ve, double vn, int jours, int pas, double bruit_mm)
{
	gc_ecef c = gc_llh_to_ecef((gc_llh){lat, lon, 120.0});
	double la = lat * 3.14159265358979323846 / 180.0, lo = lon * 3.14159265358979323846 / 180.0;
	double ue[3] = {-sin(lo), cos(lo), 0}, un[3] = {-sin(la) * cos(lo), -sin(la) * sin(lo), cos(la)};
	size_t n = 0;
	for (int d = 0; d < jours; d += pas) {
		double t = d / 365.25;
		double e = (ve * t + bruit_mm * normale()) / 1000.0, nn = (vn * t + bruit_mm * normale()) / 1000.0;
		p[n].jour = 20000.0 + d;
		p[n].x = c.x + e * ue[0] + nn * un[0];
		p[n].y = c.y + e * ue[1] + nn * un[1];
		p[n].z = c.z + e * ue[2] + nn * un[2];
		n++;
	}
	return n;
}

static void biais(void)
{
	/* 182,625 jours : demi-période, pente maximale 9,73 mm/an pour 2 mm, moyenne quadratique /√2. */
	CHECK(proche(mh_mv_biais_saison(0.5, 2.0), 2.0 * 12.0 / 0.125 * (2.0 / (4.0 * 3.14159265358979323846 * 3.14159265358979323846)) / sqrt(2.0), 1e-9));
	CHECK(proche(mh_mv_biais_saison(120.0 / 365.25, 2.0), 7.97, 0.02));
	CHECK(proche(mh_mv_biais_saison(182.0 / 365.25, 2.0), 6.89, 0.02));
	/* Durée nulle : limite (dérivée maximale), pas de division par zéro. */
	CHECK(isfinite(mh_mv_biais_saison(0.0, 2.0)));
	CHECK(isnan(mh_mv_biais_saison(NAN, 2.0)));
}

static void plaques(void)
{
	double ve, vn;
	/* Recoupement indépendant (calcul séparé des mêmes pôles, sans ORB : ITRF2014-PMM n'en a
	 * pas), à 0,1 mm/an près ; stations de référence connues. */
	const struct {
		int k;
		double lat, lon, ve, vn;
	} cas[] = {{3, 49.14, 12.88, 20.29, 15.39},   /* EURA, Wettzell */
		   {6, 42.6, -71.5, -15.30, 6.10},     /* NOAM, Westford */
		   {2, -35.4, 149.0, 18.45, 55.32},    /* AUST, Canberra */
		   {8, 19.8, -155.5, -62.48, 34.69},   /* PCFC, Mauna Kea */
		   {9, -15.9, -47.9, -3.81, 12.43},    /* SOAM, Brasília */
		   {7, -25.9, 27.7, 17.75, 18.22},     /* NUBI, Hartebeesthoek */
		   {4, 13.0, 77.5, 42.12, 34.87}};     /* INDI, Bangalore */
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		gc_ecef c = gc_llh_to_ecef((gc_llh){cas[i].lat, cas[i].lon, 0});
		double pos[3] = {c.x, c.y, c.z};
		CHECK(mh_mv_vitesse_plaque(cas[i].k, pos, &ve, &vn));
		CHECK(proche(ve, cas[i].ve, 0.1) && proche(vn, cas[i].vn, 0.1));
	}
	double pos[3] = {NAN, 0, 0};
	CHECK(!mh_mv_vitesse_plaque(3, pos, &ve, &vn));
	CHECK(!mh_mv_vitesse_plaque(-1, pos, &ve, &vn) && !mh_mv_vitesse_plaque(MH_MV_PLAQUES, pos, &ve, &vn));
	CHECK(!strcmp(mh_mv_plaques[3], "EURA"));
	/* Pays : métropole ou terres lointaines, pays en limite de plaques. */
	CHECK(mh_mv_plaque_pays("FRA", 47.3, -1.8) == 3);
	CHECK(mh_mv_plaque_pays("FRA", 4.9, -52.3) == -1); /* Guyane */
	CHECK(mh_mv_plaque_pays("ESP", 28.1, -15.4) == -1); /* Canaries (Nubie) */
	CHECK(mh_mv_plaque_pays("USA", 40.0, -100.0) == -1);
	CHECK(mh_mv_plaque_pays("ITA", 43.0, 12.0) == -1);
	CHECK(mh_mv_plaque_pays("CAN", 45.5, -73.6) == 6);
	CHECK(mh_mv_plaque_pays("AUS", -35.3, 149.1) == 2);
	CHECK(mh_mv_plaque_pays(nullptr, 0, 0) == -1 && mh_mv_plaque_pays("FRA", NAN, 0) == -1);
}

static void estimation(void)
{
	static mh_mv_point p[800];
	mh_mv_vitesse v;
	/* Sans bruit : vitesse exacte. */
	size_t n = serie(p, 47.27, -1.80, 18.0, 16.0, 180, 1, 0.0);
	CHECK(mh_mv_estimer(p, n, &v) == 0);
	CHECK(v.estimee && !v.raison && mh_mv_mesurable(&v));
	CHECK(proche(v.ve, 18.0, 1e-3) && proche(v.vn, 16.0, 1e-3));
	CHECK(v.jours == 180 && proche(v.duree_j, 179.0, 1e-9) && v.ecartes == 0);
	CHECK(proche(v.lat, 47.27, 1e-6) && proche(v.lon, -1.80, 1e-6));
	/* Avec bruit de 3 mm : vitesse à 3 σ près. */
	n = serie(p, -33.9, 151.2, 20.0, 55.0, 180, 1, 3.0);
	CHECK(mh_mv_estimer(p, n, &v) == 0 && mh_mv_mesurable(&v));
	CHECK(proche(v.ve, 20.0, 3.0 * v.sig_e + 1e-9) && proche(v.vn, 55.0, 3.0 * v.sig_n + 1e-9));
	CHECK(v.sig_e > 0.5 && v.sig_e < 2.0);
	/* Ordre quelconque : même résultat. */
	mh_mv_vitesse v2;
	for (size_t i = 0; i < n / 2; i++) {
		mh_mv_point t = p[i];
		p[i] = p[n - 1 - i];
		p[n - 1 - i] = t;
	}
	CHECK(mh_mv_estimer(p, n, &v2) == 0 && proche(v2.ve, v.ve, 1e-9) && proche(v2.vn, v.vn, 1e-9));
	/* Valeurs aberrantes : 6 jours décalés de 80 mm, écartés, vitesse inchangée. */
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 180, 1, 2.0);
	for (size_t i = 20; i < 140; i += 20)
		p[i].x += 0.080;
	CHECK(mh_mv_estimer(p, n, &v) == 0 && mh_mv_mesurable(&v));
	CHECK(v.ecartes >= 6 && v.jours == (int)n - v.ecartes);
	CHECK(proche(v.ve, 18.0, 1.5) && proche(v.vn, 16.0, 1.5));
	/* Valeurs non finies et positions hors de la Terre : ignorées. */
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 180, 1, 0.0);
	p[n] = (mh_mv_point){20500.0, NAN, 0, 0};
	p[n + 1] = (mh_mv_point){INFINITY, p[0].x, p[0].y, p[0].z};
	p[n + 2] = (mh_mv_point){20501.0, 1.0, 2.0, 3.0};
	CHECK(mh_mv_estimer(p, n + 3, &v) == 0 && v.jours == (int)n && proche(v.ve, 18.0, 1e-3));
	/* Cas limites. */
	CHECK(mh_mv_estimer(p, 0, &v) == 0 && !v.estimee && !strcmp(v.raison, "aucune_position"));
	CHECK(mh_mv_estimer(&p[n + 2], 1, &v) == 0 && !strcmp(v.raison, "aucune_position"));
	CHECK(mh_mv_estimer(p, 2, &v) == 0 && !v.estimee && !strcmp(v.raison, "trop_peu_de_jours"));
	for (int i = 0; i < 10; i++)
		p[i].jour = 20000.0;
	CHECK(mh_mv_estimer(p, 10, &v) == 0 && !v.estimee && !strcmp(v.raison, "dates_egales"));
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 100, 1, 1.0);
	CHECK(mh_mv_estimer(p, n, &v) == 0 && v.estimee && !strcmp(v.raison, "historique_court") &&
	      !mh_mv_mesurable(&v));
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 180, 4, 1.0); /* 45 jours sur 176 */
	CHECK(mh_mv_estimer(p, n, &v) == 0 && v.estimee && !strcmp(v.raison, "trop_peu_de_jours"));
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 120, 2, 1.0); /* 60 jours sur 118 : trop court */
	CHECK(mh_mv_estimer(p, n, &v) == 0 && !strcmp(v.raison, "historique_court"));
	n = serie(p, 47.27, -1.80, 18.0, 16.0, 121, 2, 1.0); /* 61 jours sur 120 : juste mesurable */
	CHECK(mh_mv_estimer(p, n, &v) == 0 && mh_mv_mesurable(&v));
	/* 120 jours exactement, à des jours de calendrier réels (jours depuis 1970) : la durée est
	 * comptée en jours, sans aller-retour par les années (qui donnait 119,999… et
	 * « historique_court » pour certaines dates). */
	bool tous = true;
	for (double j0 = 20000.0; tous && j0 < 21000.0; j0 += 1.0) {
		n = serie(p, 47.27, -1.80, 18.0, 16.0, 121, 1, 1.0);
		for (size_t i = 0; i < n; i++)
			p[i].jour += j0 - 20000.0;
		mh_mv_vitesse w;
		tous = mh_mv_estimer(p, n, &w) == 0 && w.duree_j == 120.0 && mh_mv_mesurable(&w);
	}
	CHECK(tous);
}

/* Base mesurée sur 180 jours, bruit de 2 mm, vitesse de sa plaque plus (de, dn). */
static void base(mh_mv_base *b, double lat, double lon, int plaque, double de, double dn, bool mobile)
{
	static mh_mv_point p[400];
	memset(b, 0, sizeof *b);
	gc_ecef c = gc_llh_to_ecef((gc_llh){lat, lon, 0});
	double pos[3] = {c.x, c.y, c.z}, ve = 0, vn = 0;
	if (plaque >= 0 && !mh_mv_vitesse_plaque(plaque, pos, &ve, &vn))
		abort();
	if (plaque < 0) /* hors table : vitesse de l'Amérique du Nord, sans plaque déclarée */
		(void)mh_mv_vitesse_plaque(6, pos, &ve, &vn);
	size_t n = serie(p, lat, lon, ve + de, vn + dn, 180, 1, 2.0);
	if (mh_mv_estimer(p, n, &b->v) != 0)
		abort();
	b->plaque = plaque;
	b->mobile = mobile;
}

static void evaluation(void)
{
	mh_mv_base b[16];
	/* Quatre bases dans l'ouest de la France, à moins de 150 km les unes des autres ; la quatrième
	 * glisse de 20 mm/an vers l'est : vue par ses voisines, pas par la plaque (trop imprécise). */
	base(&b[0], 47.27, -1.80, 3, 0, 0, false);
	base(&b[1], 47.80, -1.20, 3, 0, 0, false);
	base(&b[2], 46.90, -0.60, 3, 0, 0, false);
	base(&b[3], 47.40, -0.90, 3, 20.0, 0, false);
	/* Une base mobile (navire) au milieu : jamais voisine, jamais mesurée. */
	base(&b[4], 47.30, -1.50, 3, 0, 0, true);
	/* Australie, Canada, Afrique du Sud, Brésil : seules, comparées à leur plaque. */
	base(&b[5], -35.3, 149.1, 2, 0, 0, false);
	base(&b[6], 45.5, -73.6, 6, 0, 0, false);
	base(&b[7], -25.9, 27.7, 7, 0, 0, false);
	base(&b[8], -15.9, -47.9, 9, 0, 0, false);
	/* Australie, loin de la première : glisse de 40 mm/an vers le nord, vue par la plaque. */
	base(&b[9], -31.9, 115.9, 2, 0, 40.0, false);
	/* États-Unis : ni plaque ni voisines. */
	base(&b[10], 39.0, -105.0, -1, 0, 0, false);
	/* Historique trop court. */
	static mh_mv_point p[200];
	memset(&b[11], 0, sizeof b[11]);
	size_t n = serie(p, 47.5, -1.4, 18, 16, 60, 1, 2.0);
	CHECK(mh_mv_estimer(p, n, &b[11].v) == 0);
	b[11].plaque = 3;
	CHECK(mh_mv_evaluer(b, 12) == 0);

	for (int i = 0; i < 3; i++) {
		CHECK(b[i].etat == MH_MV_COMME && !strcmp(b[i].comparaison, "voisines") && b[i].voisines == 3);
		CHECK(b[i].a_plaque && b[i].plaque_v.etat == MH_MV_COMME);
		CHECK(b[i].principal.sigma < 6.0);
	}
	CHECK(b[3].etat == MH_MV_AUTREMENT && !strcmp(b[3].comparaison, "voisines") && b[3].voisines == 3);
	CHECK(proche(b[3].principal.ecart, 20.0, 3.0));
	/* Vue par la plaque seule, la même base n'est pas « autrement » : la plaque est trop imprécise
	 * sur 180 jours (biais saisonnier), d'où la comparaison aux voisines. */
	CHECK(b[3].a_plaque && b[3].plaque_v.etat != MH_MV_AUTREMENT);
	CHECK(b[4].etat == MH_MV_NON_MESURE && !strcmp(b[4].raison, "mobile"));
	for (int i = 5; i <= 8; i++) {
		CHECK(b[i].etat == MH_MV_COMME && !strcmp(b[i].comparaison, "plaque") && b[i].voisines == 0);
		CHECK(b[i].principal.ecart < 5.0);
	}
	CHECK(b[9].etat == MH_MV_AUTREMENT && !strcmp(b[9].comparaison, "plaque"));
	CHECK(proche(b[9].principal.ecart, 40.0, 4.0));
	CHECK(b[10].etat == MH_MV_NON_MESURE && !strcmp(b[10].raison, "sans_reference") && !b[10].a_plaque);
	CHECK(b[11].etat == MH_MV_NON_MESURE && !strcmp(b[11].raison, "historique_court"));
	CHECK(!strcmp(mh_mv_etat_texte(MH_MV_COMME), "comme") && !strcmp(mh_mv_etat_texte(MH_MV_AUTREMENT), "autrement") &&
	      !strcmp(mh_mv_etat_texte(MH_MV_NON_MESURE), "non_mesure"));

	/* Deux voisines seulement : la plaque prend le relais. */
	base(&b[0], 47.27, -1.80, 3, 0, 0, false);
	base(&b[1], 47.80, -1.20, 3, 0, 0, false);
	base(&b[2], 46.90, -0.60, 3, 0, 0, false);
	CHECK(mh_mv_evaluer(b, 3) == 0);
	CHECK(b[0].voisines == 2 && !strcmp(b[0].comparaison, "plaque") && b[0].etat == MH_MV_COMME);
	/* Une voisine imprécise (3 σ des moindres carrés au-delà de 10 mm/an) ne compte pas. */
	base(&b[3], 47.40, -0.90, 3, 0, 0, false);
	b[3].v.sig_e = 5.0;
	CHECK(mh_mv_evaluer(b, 4) == 0 && b[0].voisines == 2);
	/* Aucune base. */
	CHECK(mh_mv_evaluer(b, 0) == 0);
}

static void comparaison(void)
{
	mh_mv_vitesse v = {.estimee = true, .ve = 20, .vn = 10, .sig_e = 0.1, .sig_n = 0.1, .duree_j = 365.25 * 2.5};
	mh_mv_verdict r;
	/* 2,5 ans : biais saisonnier presque nul ; écart de 6 mm/an au-dessus de 3 σ et de 5 mm/an. */
	mh_mv_comparer(&v, 14, 10, 0.5, 0.5, 2.0, &r);
	CHECK(r.etat == MH_MV_AUTREMENT && proche(r.ecart, 6.0, 1e-9) && proche(r.de, 6.0, 1e-9));
	/* 4 mm/an : sous le plancher de 5 mm/an. */
	mh_mv_comparer(&v, 16, 10, 0.5, 0.5, 2.0, &r);
	CHECK(r.etat == MH_MV_COMME);
	/* Très imprécis, petit écart : non mesuré. */
	v.sig_e = v.sig_n = 5.0;
	mh_mv_comparer(&v, 19, 10, 0.5, 0.5, 2.0, &r);
	CHECK(r.etat == MH_MV_NON_MESURE && !strcmp(r.raison, "imprecis"));
	/* Très imprécis, écart énorme : quand même « autrement ». */
	mh_mv_comparer(&v, -60, 10, 0.5, 0.5, 2.0, &r);
	CHECK(r.etat == MH_MV_AUTREMENT);
	v.ve = NAN;
	mh_mv_comparer(&v, 0, 0, 0, 0, 2.0, &r);
	CHECK(r.etat == MH_MV_NON_MESURE);
}

int main(void)
{
	biais();
	plaques();
	estimation();
	evaluation();
	comparaison();
	printf("test_mouvement : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
