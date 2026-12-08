/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Module Météo-France du socle des sources météo (src/meteo_france.c) sur des réponses SYNTHÉTIQUES,
 * écrites d'après la documentation du portail : JSON et CSV, valeurs « null », champs manquants,
 * stations sans pression, unités Pa et K, station voisine à repli, distance, âge, altitude, 300
 * réponses aléatoires comparées à un calcul indépendant, réglages, descripteur du module (mention
 * « Météo-France », licence, nature « obs »). Aucun réseau. Format NON VÉRIFIÉ à la source, à confirmer
 * au premier appel réel.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "meteo_france.h"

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

#define NOW 1797206400LL /* 14/12/2026 00:00 UTC */

static uint64_t graine = 0x2026121602ULL;
static uint64_t alea(void)
{
	graine = graine * 6364136223846793005ULL + 1442695040888963407ULL;
	return graine >> 11;
}
static double uniforme(double a, double b)
{
	return a + (b - a) * ((double)(alea() & 0xFFFFFF) / (double)0x1000000);
}

static void iso(int64_t t, char out[32])
{
	time_t tt = (time_t)t;
	struct tm g;
	gmtime_r(&tt, &g);
	strftime(out, 32, "%Y-%m-%dT%H:%M:00.000Z", &g);
}

/* Cellule de (48,80 ; 2,30) au pas de 0,1° ; centre = (48,80 ; 2,30). */
static const mh_meteo_cellule CEL = {.lat_cd = 4880, .lon_cd = 230, .pas_cd = 10};

static mh_meteo_an lire(const char *s, mh_meteo_obs *o, mh_mf_choix *ch, double h_base, const mh_mf_params *pp)
{
	mh_mf_params p;
	if (pp)
		p = *pp;
	else
		mh_mf_params_defaut(&p);
	char err[120];
	mh_meteo_an r = mh_mf_analyser(s, strlen(s), NOW, &CEL, &p, h_base, o, ch, err, sizeof err);
	if (r != MH_METEO_AN_OK && (o->a_p || o->a_t || o->a_rh || o->a_h || o->t_valid))
		CHECK(!"valeur gardée alors que la réponse n'est pas acceptée");
	CHECK(strlen(err) < sizeof err);
	if (r != MH_METEO_AN_OK)
		CHECK(err[0] != 0);
	return r;
}

/* Une station JSON : quantités <0 pour « null », NAN-like pour « absent » avec le drapeau. */
static void station_json(char *out, size_t n, const char *id, double lat, double lon, int64_t t, const char *pres,
			 const char *temp, const char *u, const char *alt)
{
	char tm[32];
	iso(t, tm);
	snprintf(out, n, "{\"geo_id_insee\":\"%s\",\"lat\":%.4f,\"lon\":%.4f,\"validity_time\":\"%s\",\"pres\":%s,\"t\":%s,"
		 "\"u\":%s,\"pmer\":101700,\"td\":null%s%s}",
		 id, lat, lon, tm, pres, temp, u, alt ? ",\"altitude\":" : "", alt ? alt : "");
}

static void de_base(void)
{
	mh_meteo_obs o;
	mh_mf_choix ch;
	char a[512], b[512], c[512], js[2048];

	/* la plus proche n'a pas de pression : repli sur la suivante */
	station_json(a, sizeof a, "78000001", 48.81, 2.31, NOW - 600, "null", "281.35", "87", "100");
	station_json(b, sizeof b, "78000002", 48.90, 2.40, NOW - 600, "100950", "281.35", "87.5", "115");
	station_json(c, sizeof c, "78000003", 49.30, 2.90, NOW - 600, "101200", "280", "80", "50");
	snprintf(js, sizeof js, "[%s,%s,%s]", a, b, c);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK);
	CHECK(!strcmp(ch.station, "78000002") && ch.n_enreg == 3 && ch.n_sans_pression == 1);
	CHECK(o.a_p && fabs(o.p_hpa - 1009.5) < 1e-9);      /* Pa en hPa */
	CHECK(o.a_t && fabs(o.t_c - 8.2) < 1e-9);           /* K en °C */
	CHECK(o.a_rh && o.rh_pct == 87.5);                  /* % tel quel */
	CHECK(o.a_h && o.h_ref_m == 115.0);                 /* altitude de la station */
	CHECK(o.t_valid == NOW - 600 && ch.age_s == 600 && ch.t_valid == o.t_valid);
	CHECK(ch.dist_km > 10 && ch.dist_km < 20 && isnan(ch.ecart_alt_m) && ch.a_alt && ch.alt_m == 115.0);

	/* température nulle, humidité absente : absentes, jamais inventées ; pas d'altitude : inconnue */
	snprintf(js, sizeof js, "[{\"geo_id_insee\":\"1\",\"lat\":48.8,\"lon\":2.3,\"validity_time\":\"2026-12-13T23:54:00Z\","
		 "\"pres\":99000,\"t\":null}]");
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && o.a_p && o.p_hpa == 990.0 && !o.a_t && !o.a_rh && !o.a_h);
	CHECK(ch.dist_km < 0.01 && !ch.a_alt);

	/* aucune station avec pression : pas de donnée (jamais de valeur de repli) */
	station_json(a, sizeof a, "1", 48.81, 2.31, NOW - 600, "null", "281", "87", nullptr);
	snprintf(js, sizeof js, "[%s,%s]", a, a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE && ch.n_sans_pression == 2 && !o.a_p);
	CHECK(lire("[]", &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE);
	CHECK(lire("  \n[ ]  ", &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE);

	/* rejetées en bloc */
	CHECK(lire("{}", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("{\"a\":1}", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("[1,2,3]", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE); /* rien de lisible */
	CHECK(lire("[{\"lat\":1", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("[{\"lat\":48.8,\"lat\":2}]", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE); /* doublon de clé */
	CHECK(lire("<html>erreur</html>", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
}

static void ecartees(void)
{
	mh_meteo_obs o;
	mh_mf_choix ch;
	char a[512], b[512], js[1100];
	station_json(b, sizeof b, "B", 49.0, 2.5, NOW - 300, "100000", "285", "70", "80");

	/* pression en hPa par erreur (1009 « Pa ») : hors bornes, station écartée, jamais corrigée */
	station_json(a, sizeof a, "A", 48.80, 2.30, NOW - 300, "1009.5", "285", "70", "80");
	snprintf(js, sizeof js, "[%s,%s]", a, b);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && !strcmp(ch.station, "B") && ch.n_invalides == 1);
	CHECK(lire(a, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE); /* un objet seul, pas un tableau */
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE && ch.n_invalides == 1); /* rien de lisible */

	/* valeur en texte : illisible */
	snprintf(js, sizeof js, "[{\"lat\":48.8,\"lon\":2.3,\"validity_time\":\"2026-12-13T23:54:00Z\",\"pres\":\"100950\"}]");
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);

	/* température hors des bornes (déjà en °C : 8,2) : absente, la station est gardée ; humidité 140 % idem */
	station_json(a, sizeof a, "A", 48.80, 2.30, NOW - 300, "100950", "8.2", "140", "80");
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && o.a_p && !o.a_t && !o.a_rh && o.a_h);

	/* trop loin : (49,6 ; 3,2) est à plus de 90 km */
	station_json(a, sizeof a, "A", 49.6, 3.2, NOW - 300, "100950", "285", "70", "80");
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE && ch.n_loin == 1);
	mh_mf_params p;
	mh_mf_params_defaut(&p);
	p.dist_max_km = 200;
	CHECK(lire(js, &o, &ch, NAN, &p) == MH_METEO_AN_OK && ch.dist_km > 80 && ch.dist_km < 120);
	p.dist_max_km = 1;
	station_json(a, sizeof a, "A", 48.81, 2.30, NOW - 300, "100950", "285", "70", "80"); /* 1,1 km */
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, &p) == MH_METEO_AN_SANS_DONNEE && ch.n_loin == 1);

	/* trop ancienne (4 h) : écartée ; dans le futur : illisible ; date absente ou fausse : illisible */
	station_json(a, sizeof a, "A", 48.80, 2.30, NOW - 4 * 3600, "100950", "285", "70", "80");
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE && ch.n_vieilles == 1);
	station_json(a, sizeof a, "A", 48.80, 2.30, NOW + 3600, "100950", "285", "70", "80");
	snprintf(js, sizeof js, "[%s]", a);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	snprintf(js, sizeof js, "[{\"lat\":48.8,\"lon\":2.3,\"pres\":100950}]");
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	snprintf(js, sizeof js, "[{\"lat\":48.8,\"lon\":2.3,\"validity_time\":\"hier\",\"pres\":100950}]");
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);

	/* écart d'altitude : seulement si la hauteur de la base est connue */
	station_json(a, sizeof a, "A", 48.80, 2.30, NOW - 300, "100950", "285", "70", "500");
	station_json(b, sizeof b, "B", 48.95, 2.45, NOW - 300, "100500", "285", "70", "130");
	snprintf(js, sizeof js, "[%s,%s]", a, b);
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && !strcmp(ch.station, "A"));
	CHECK(lire(js, &o, &ch, 120.0, nullptr) == MH_METEO_AN_OK && !strcmp(ch.station, "B") && ch.n_alt == 1 &&
	      fabs(ch.ecart_alt_m - 10.0) < 1e-9);

	/* position de la station absente ou hors bornes : écartée */
	snprintf(js, sizeof js, "[{\"validity_time\":\"2026-12-13T23:54:00Z\",\"pres\":100950},"
		 "{\"lat\":95,\"lon\":2.3,\"validity_time\":\"2026-12-13T23:54:00Z\",\"pres\":100950}]");
	CHECK(lire(js, &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE && ch.n_invalides == 2);
}

static void csv(void)
{
	mh_meteo_obs o;
	mh_mf_choix ch;
	const char *c1 = "geo_id_insee;lat;lon;validity_time;t;u;pres\n"
			 "78000001;48.81;2.31;2026-12-13T23:54:00Z;281.35;87;\n"
			 "78000002;48.90;2.40;2026-12-13T23:54:00.000Z;281.35;;100950\n"
			 "78000003;49.30;2.90;2026-12-13T23:54:00Z;280;80;101200\n";
	CHECK(lire(c1, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && !strcmp(ch.station, "78000002") && ch.n_sans_pression == 1);
	CHECK(fabs(o.p_hpa - 1009.5) < 1e-9 && o.a_t && fabs(o.t_c - 8.2) < 1e-9 && !o.a_rh);
	const char *c2 = "\xEF\xBB\xBFlat,lon,validity_time,pres,t,u,altitude\r\n48.8,2.3,2026-12-13T23:54:00Z,null,null,null,null\r\n"
			 "48.85,2.35,2026-12-13T23:54:00Z,100000,290,60,120\r\n";
	CHECK(lire(c2, &o, &ch, NAN, nullptr) == MH_METEO_AN_OK && o.p_hpa == 1000.0 && o.h_ref_m == 120.0);
	CHECK(lire("lat;lon;pres\n48.8;2.3;100000\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE); /* pas de date */
	CHECK(lire("lat;lon;validity_time;pres\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_SANS_DONNEE);
	CHECK(lire("lat;lon;validity_time;pres\n48.8;2.3;2026-12-13T23:54:00Z;abc\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("lat;lon;validity_time;pres\n48.8;2.3;2026-12-13T23:54:00Z\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("lat;lon;validity_time;pres\n48,8;2,3;2026-12-13T23:54:00Z;100000\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("lat;lon;validity_time;pres\n48.8;2.3;2026-12-13T23:54:00Z;0x10\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
	CHECK(lire("lat;lon;validity_time;pres\n48.8;2.3;2026-12-13T23:54:00Z;nan\n", &o, &ch, NAN, nullptr) == MH_METEO_AN_REJETEE);
}

/* Distance de grand cercle, calcul INDÉPENDANT du module (loi des cosinus sphérique). */
static double dist_ref(double la1, double lo1, double la2, double lo2)
{
	const double r = 3.14159265358979323846 / 180.0;
	double c = sin(la1 * r) * sin(la2 * r) + cos(la1 * r) * cos(la2 * r) * cos((lo2 - lo1) * r);
	if (c > 1)
		c = 1;
	if (c < -1)
		c = -1;
	return 6371.0088 * acos(c);
}

static void aleatoire(void)
{
	static char js[200000];
	for (int essai = 0; essai < 300; essai++) {
		int ns = 1 + (int)(alea() % 60);
		size_t k = 0;
		k += (size_t)snprintf(js + k, sizeof js - k, "[");
		double meilleure = 1e9, ps = 0;
		for (int i = 0; i < ns; i++) {
			double la = uniforme(46.0, 51.0), lo = uniforme(-1.0, 6.0), d;
			bool a_pres = alea() % 3 != 0;
			double pa = uniforme(95000, 102000);
			char pres[40], tm[32];
			if (a_pres)
				snprintf(pres, sizeof pres, "%.0f", pa);
			else
				snprintf(pres, sizeof pres, "null");
			iso(NOW - 300, tm);
			k += (size_t)snprintf(js + k, sizeof js - k,
					      "%s{\"lat\":%.5f,\"lon\":%.5f,\"validity_time\":\"%s\",\"pres\":%s,\"t\":%.2f}",
					      i ? "," : "", la, lo, tm, pres, uniforme(260, 305));
			char b[24];
			snprintf(b, sizeof b, "%.5f", la);
			double la2 = atof(b);
			snprintf(b, sizeof b, "%.5f", lo);
			double lo2 = atof(b);
			d = dist_ref(48.8, 2.3, la2, lo2);
			if (a_pres && d <= 30.0 && d < meilleure) {
				meilleure = d;
				ps = nearbyint(pa) / 100.0;
			}
		}
		snprintf(js + k, sizeof js - k, "]");
		mh_meteo_obs o;
		mh_mf_choix ch;
		mh_meteo_an r = lire(js, &o, &ch, NAN, nullptr);
		if (meilleure < 1e8) {
			/* écart de 1e-6 km toléré entre deux calculs de distance ; un ex æquo ne se produit pas ici */
			CHECK(r == MH_METEO_AN_OK && fabs(o.p_hpa - ps) < 1e-9 && fabs(ch.dist_km - meilleure) < 1e-6);
		} else {
			CHECK(r == MH_METEO_AN_SANS_DONNEE && !o.a_p);
		}
	}
}

static void reglages_module(void)
{
	mh_mf_params p, q;
	mh_mf_params_defaut(&p);
	CHECK(mh_mf_params_ok(&p) && p.dist_max_km == MH_MF_DIST_DEFAUT_KM);
	q = p;
	q.dist_max_km = 0.5;
	CHECK(!mh_mf_params_ok(&q) && !mh_mf_params_poser(&q));
	q = p;
	q.dist_max_km = NAN;
	CHECK(!mh_mf_params_ok(&q));
	q = p;
	q.age_max_s = 10;
	CHECK(!mh_mf_params_ok(&q));
	q = p;
	q.ecart_alt_max_m = 5000;
	CHECK(!mh_mf_params_ok(&q));
	q = p;
	q.dist_max_km = 5;
	CHECK(mh_mf_params_poser(&q));
	mh_mf_params r;
	mh_mf_params_lire(&r);
	CHECK(r.dist_max_km == 5);
	/* la forme appelée par le socle utilise ces réglages : la station à 15 km n'est plus acceptée */
	char a[512], js[600], err[100];
	station_json(a, sizeof a, "A", 48.93, 2.30, NOW - 300, "100950", "285", "70", "80");
	snprintf(js, sizeof js, "[%s]", a);
	mh_meteo_obs o;
	CHECK(mh_meteo_france_analyser_cellule(js, strlen(js), NOW, &CEL, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE);
	CHECK(mh_mf_params_poser(&p));
	CHECK(mh_meteo_france_analyser_cellule(js, strlen(js), NOW, &CEL, &o, err, sizeof err) == MH_METEO_AN_OK);
	CHECK(mh_meteo_france_analyser_cellule(js, strlen(js), NOW, nullptr, &o, err, sizeof err) == MH_METEO_AN_REJETEE);

	/* descripteur : mention de source, licence, nature « observation » */
	const mh_meteo_module *m = mh_meteo_module_trouver("meteo-france");
	CHECK(m != nullptr);
	if (!m)
		return;
	CHECK(strstr(m->licence, "Météo-France") && strstr(m->licence, "Etalab 2.0") && strstr(m->licence, "mise à jour"));
	CHECK(!strcmp(m->kind, "obs") && !strcmp(m->nom, "Météo-France"));
	CHECK(m->max_reponse >= (size_t)16 * 1024 * 1024);
	CHECK(strstr(m->aide_adresse, "NON VÉRIFIÉE") && !strstr(m->aide_adresse, "apikey=") && !strstr(m->aide_adresse, "token"));
	/* l'interface actuelle ne donne pas la cellule : refus net, jamais de station choisie au hasard */
	CHECK(m->analyser(js, strlen(js), NOW, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !o.a_p && err[0]);
	mh_meteo_reglage_module rm;
	mh_meteo_reglage_module_defaut(&rm);
	CHECK(rm.url[0] == 0 && rm.cle_fichier[0] == 0 && rm.cle_mode == MH_CLE_AUCUNE); /* aucune adresse ni clé par défaut */
	/* un gabarit avec la clé dans l'adresse est refusé (la clé va en en-tête « apikey ») */
	CHECK(!mh_meteo_gabarit_ok("https://e.invalid/p?lat={lat}&lon={lon}&apikey=abc", err, sizeof err));
}

int main(void)
{
	de_base();
	ecartees();
	csv();
	aleatoire();
	reglages_module();
	printf("test_meteo_france : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
