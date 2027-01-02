/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mode démonstration (src/demo.c, propre au hub C) : bases et rovers fictifs.
 * Vérifie, sans base de données :
 *   - les 12 bases (France et Europe), leurs états variés (une dégradée, une muette) ;
 *   - les 20 rovers : vitesses et altitudes de chaque type dans les bornes voulues par le
 *     propriétaire (tracteur, drone, bateau, avion…), solutions variées (fixé, flottant, DGNSS) ;
 *   - le déterminisme (même heure, mêmes valeurs) et le mouvement doux d'une minute à l'autre ;
 *   - les ajouts aux réponses JSON : chaque objet porte « demo »: true, positions arrondies à
 *     0,001°, filtres et pagination de la liste des bases, numéros de session fictifs.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "demo.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

/* Heure fixe de l'essai : lundi 21 décembre 2026, 10:00 UTC. */
static const int64_t T0 = 1797847200;

static bool arrondi3(double v)
{
	double k = v * 1000.0;
	return fabs(k - round(k)) < 1e-6;
}

static double ecart_m(const mh_demo_etat *a, const mh_demo_etat *b)
{
	double dn = (a->lat - b->lat) * 111320.0;
	double de = (a->lon - b->lon) * 111320.0 * cos(a->lat * 3.14159265358979323846 / 180.0);
	return sqrt(dn * dn + de * de);
}

static void essai_bases(void)
{
	int degradees = 0, muettes = 0, france = 0, europe = 0;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		const mh_demo_base *b = &mh_demo_bases[i];
		CHECK(strncmp(b->mp, "DEMO", 4) == 0);
		CHECK(strstr(b->lieu, "fictive") != nullptr);
		CHECK(mh_demo_base_mp(b->mp, strlen(b->mp)) == i);
		for (int j = 0; j < i; j++)
			CHECK(strcmp(mh_demo_bases[j].mp, b->mp) != 0);
		degradees += !strcmp(b->etat, "degraded");
		muettes += b->silence_s > 0;
		CHECK(mh_demo_diffuse(i) == (b->silence_s == 0));
		if (!strcmp(b->pays, "FRA"))
			france++;
		else
			europe++;
		CHECK(b->lat > 41.0 && b->lat < 51.5 && b->lon > -5.5 && b->lon < 9.0);
	}
	CHECK(degradees == 1);
	CHECK(muettes == 1);
	CHECK(france >= 9);
	CHECK(europe >= 2);
	CHECK(mh_demo_base_mp("DEMO99", 6) == -1);
	CHECK(mh_demo_base_mp("DEMO0", 5) == -1);
	int clients = 0;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++)
		clients += mh_demo_clients(i);
	CHECK(clients == MH_DEMO_NB_ROVERS);
}

/* Bornes de vitesse (km/h) et d'altitude (m) d'un type, vérifiées sur une semaine de minutes. */
static void bornes(const char *kind, double vmin, double vmax, double amin, double amax, bool agl)
{
	int vus = 0;
	for (int i = 0; i < MH_DEMO_NB_ROVERS; i++) {
		if (strcmp(mh_demo_rovers[i].kind, kind))
			continue;
		vus++;
		for (int64_t t = T0; t < T0 + 7 * 86400; t += 613) {
			mh_demo_etat e;
			mh_demo_rover_a(i, t, &e);
			double h = agl ? e.agl : e.alt;
			if (e.v_kmh < vmin || e.v_kmh > vmax || h < amin || h > amax) {
				fprintf(stderr, "%s à %lld : %.1f km/h, %.1f m\n", mh_demo_rovers[i].nom, (long long)t, e.v_kmh,
					h);
				CHECK(false);
				break;
			}
		}
	}
	CHECK(vus > 0);
}

static void essai_rovers(void)
{
	/* Bornes de la demande du propriétaire. */
	bornes("agricole", 5.0, 15.0, 100.0, 400.0, false);
	bornes("drone", 30.0, 60.0, 50.0, 150.0, true);
	bornes("bateau", 10.0, 30.0, 0.0, 0.0, false);
	bornes("aviation", 150.0, 250.0, 1000.0, 3000.0, false);
	bornes("geometre", 0.0, 6.0, -10.0, 3000.0, false);
	bornes("a_pied", 0.0, 6.0, -10.0, 3000.0, false);
	bornes("voiture", 20.0, 130.0, -10.0, 3000.0, false);
	int q[8] = {0};
	for (int i = 0; i < MH_DEMO_NB_ROVERS; i++) {
		CHECK(mh_demo_rover_id(MH_DEMO_ID0 + 1 + i) == i);
		CHECK(mh_demo_rovers[i].base >= 0 && mh_demo_rovers[i].base < MH_DEMO_NB_BASES);
		for (int j = 0; j < i; j++)
			CHECK(strcmp(mh_demo_rovers[j].nom, mh_demo_rovers[i].nom) != 0);
		mh_demo_etat a, b, c;
		mh_demo_rover_a(i, T0, &a);
		mh_demo_rover_a(i, T0, &b);
		/* Déterministe (champ par champ : le remplissage de la structure n'est pas comparé). */
		CHECK(a.lat == b.lat && a.lon == b.lon && a.alt == b.alt && a.agl == b.agl && a.v_kmh == b.v_kmh &&
		      a.cap == b.cap && a.dist_km == b.dist_km && a.a_cap == b.a_cap && a.qualite == b.qualite &&
		      a.nsats == b.nsats && a.hdop == b.hdop && a.age == b.age && a.debut == b.debut);
		mh_demo_rover_a(i, T0 + 60, &c);
		/* Mouvement doux : en une minute, au plus la distance parcourue à la vitesse nominale + 10 %. */
		double max = mh_demo_rovers[i].v_kmh / 3.6 * 60.0 * 1.1 + 1.0;
		CHECK(ecart_m(&a, &c) <= max);
		if (mh_demo_rovers[i].longueur != 0.0)
			CHECK(ecart_m(&a, &c) > 0.0);
		CHECK(a.debut < T0 && a.debut >= T0 - 900 - 18000);
		CHECK(a.dist_km >= 0.0 && a.dist_km < 120.0);
		if (a.qualite >= 0 && a.qualite < 8)
			q[a.qualite]++;
	}
	CHECK(mh_demo_rover_id(MH_DEMO_ID0) == -1);
	/* Numéros exacts en JavaScript (Vigie) : sous 2^53. */
	CHECK(MH_DEMO_ID0 + 1 + MH_DEMO_NB_ROVERS < ((int64_t)1 << 53));
	CHECK(mh_demo_rover_id(MH_DEMO_ID0 + 1 + MH_DEMO_NB_ROVERS) == -1);
	CHECK(mh_demo_rover_id(42) == -1);
	CHECK(q[4] > 0 && q[5] > 0 && q[2] > 0); /* fixé, flottant, DGNSS */
}

static bool tous_demo(const json_t *arr)
{
	size_t i;
	json_t *x;
	json_array_foreach(arr, i, x)
	{
		if (!json_is_true(json_object_get(x, "demo")))
			return false;
	}
	return true;
}

static void essai_json(void)
{
	/* Liste des rovers : 20 objets fictifs, positions à 0,001°. */
	json_t *arr = json_array();
	CHECK(arr && mh_demo_rovers_liste(arr, T0) == 0);
	CHECK(json_array_size(arr) == MH_DEMO_NB_ROVERS);
	CHECK(tous_demo(arr));
	size_t i;
	json_t *x;
	json_array_foreach(arr, i, x)
	{
		json_t *lat = json_object_get(x, "lat"), *lon = json_object_get(x, "lon");
		CHECK(json_is_number(lat) && arrondi3(json_number_value(lat)));
		CHECK(json_is_number(lon) && arrondi3(json_number_value(lon)));
		CHECK(json_integer_value(json_object_get(x, "session_id")) == MH_DEMO_ID0 + 1 + (json_int_t)i);
	}
	json_decref(arr);

	/* Liste des bases : filtres et pagination, total compté. */
	json_t *doc = json_pack("{s:[], s:i}", "items", "total", 0);
	mh_demo_filtre f = {.qc = -1, .limit = 2, .offset = 0};
	CHECK(doc && mh_demo_bases_liste(doc, T0, &f) == 0);
	CHECK(json_array_size(json_object_get(doc, "items")) == 2);
	CHECK(json_integer_value(json_object_get(doc, "total")) == MH_DEMO_NB_BASES);
	CHECK(tous_demo(json_object_get(doc, "items")));
	json_decref(doc);
	doc = json_pack("{s:[], s:i}", "items", "total", 0);
	f = (mh_demo_filtre){.qc = -1, .limit = 500, .bench = true};
	CHECK(doc && mh_demo_bases_liste(doc, T0, &f) == 0);
	CHECK(json_array_size(json_object_get(doc, "items")) == 0); /* aucune base fictive sur un banc */
	json_decref(doc);
	doc = json_pack("{s:[], s:i}", "items", "total", 0);
	f = (mh_demo_filtre){.qc = -1, .limit = 500, .q = "lyon", .q_len = 4};
	CHECK(doc && mh_demo_bases_liste(doc, T0, &f) == 0);
	CHECK(json_array_size(json_object_get(doc, "items")) == 1);
	json_decref(doc);
	/* Forme inattendue : refusée, rien d'ajouté. */
	doc = json_object();
	f = (mh_demo_filtre){.qc = -1, .limit = 500};
	CHECK(doc && mh_demo_bases_liste(doc, T0, &f) == -1);
	json_decref(doc);

	/* Carte : bases et rovers, tous fictifs. */
	doc = json_pack("{s:s, s:[]}", "type", "FeatureCollection", "features");
	CHECK(doc && mh_demo_carte(doc, T0, true) == 0);
	json_t *fc = json_object_get(doc, "features");
	CHECK(json_array_size(fc) == MH_DEMO_NB_BASES + MH_DEMO_NB_ROVERS);
	json_array_foreach(fc, i, x) CHECK(json_is_true(json_object_get(json_object_get(x, "properties"), "demo")));
	json_decref(doc);
	/* Bases seulement (rovers/map?kind=base) : aucun rover. */
	doc = json_pack("{s:s, s:[]}", "type", "FeatureCollection", "features");
	CHECK(doc && mh_demo_carte(doc, T0, false) == 0);
	CHECK(json_array_size(json_object_get(doc, "features")) == MH_DEMO_NB_BASES);
	json_array_foreach(json_object_get(doc, "features"), i, x)
		CHECK(!strcmp(json_string_value(json_object_get(json_object_get(x, "properties"), "kind")), "base"));
	json_decref(doc);
	/* Objets d'un rover : mêmes que ceux de la liste et du mouvement. */
	{
		json_t *ls = json_array(), *mv = json_pack("{s:[]}", "rovers");
		CHECK(ls && mv && mh_demo_rovers_liste(ls, T0) == 0 && mh_demo_rovers_mouvement(mv, T0) == 0);
		json_t *a = mh_demo_session_objet(7, T0), *b = mh_demo_mouv_objet(7, T0);
		CHECK(a && json_equal(a, json_array_get(ls, 7)));
		CHECK(b && json_equal(b, json_array_get(json_object_get(mv, "rovers"), 7)));
		/* Vue compacte : mêmes valeurs que les objets, pour chaque rover. */
		for (int k = 0; k < MH_DEMO_NB_ROVERS; k++) {
			json_t *ss = json_array_get(ls, (size_t)k), *mm = json_array_get(json_object_get(mv, "rovers"), (size_t)k);
			mh_demo_vue v;
			mh_demo_rover_vue(k, T0, &v);
			const json_t *cap = json_object_get(mm, "heading_deg");
			CHECK(v.lat == json_real_value(json_object_get(ss, "lat")) && v.lon == json_real_value(json_object_get(ss, "lon")));
			CHECK(v.vit == json_real_value(json_object_get(mm, "speed_kmh")) && v.alt == json_real_value(json_object_get(mm, "alt_m")));
			CHECK(v.agl == json_real_value(json_object_get(mm, "agl_m")));
			CHECK(json_is_null(cap) ? isnan(v.cap) : v.cap == json_real_value(cap));
			CHECK(v.q == json_integer_value(json_object_get(ss, "quality")) && v.ttff == (double)json_integer_value(json_object_get(ss, "ttff_s")));
			CHECK(v.dist == json_real_value(json_object_get(ss, "distance_km")) && v.duree == json_integer_value(json_object_get(ss, "duration_s")));
			CHECK(!strcmp(v.kind, json_string_value(json_object_get(mm, "kind"))) && !strcmp(v.milieu, json_string_value(json_object_get(mm, "medium"))));
			CHECK(!strcmp(v.nom, json_string_value(json_object_get(ss, "software"))) && !strcmp(v.served, json_string_value(json_object_get(ss, "served"))));
		}
		json_decref(a);
		json_decref(b);
		json_decref(ls);
		json_decref(mv);
	}

	/* Sessions d'une base : seulement ses rovers. */
	arr = json_array();
	CHECK(arr && mh_demo_sessions(arr, T0, "DEMO05", 6, 100) == 0);
	CHECK((int)json_array_size(arr) == mh_demo_clients(mh_demo_base_mp("DEMO05", 6)));
	CHECK(tous_demo(arr));
	json_decref(arr);

	/* Fiche d'une base et d'un rover. */
	json_t *o = nullptr;
	CHECK(mh_demo_base_une(&o, 2, T0) == 0 && o);
	CHECK(o && json_is_true(json_object_get(o, "demo")));
	CHECK(o && !strcmp(json_string_value(json_object_get(o, "mountpoint")), "DEMO03"));
	json_decref(o);
	o = nullptr;
	CHECK(mh_demo_rover_fiche(&o, 3, T0) == 0 && o);
	CHECK(o && json_is_true(json_object_get(o, "demo")));
	json_decref(o);

	/* Vue d'ensemble : compteurs ajoutés aux vrais. */
	doc = json_pack("{s:{}, s:{}, s:{}, s:n, s:i}", "bases", "bases_by_state", "sessions_open", "qc_score_avg", "bases_comptees", 0);
	CHECK(doc && mh_demo_overview(doc, T0) == 0);
	CHECK(json_integer_value(json_object_get(json_object_get(doc, "bases"), "local")) == MH_DEMO_NB_BASES);
	CHECK(json_integer_value(json_object_get(doc, "bases_comptees")) == MH_DEMO_NB_BASES);
	CHECK(json_integer_value(json_object_get(json_object_get(doc, "sessions_open"), "client")) == MH_DEMO_NB_ROVERS);
	CHECK(json_integer_value(json_object_get(json_object_get(doc, "bases_by_state"), "degraded")) == 1);
	CHECK(json_is_true(json_object_get(doc, "demo")));
	if (mh_demo_nb_bases() == MH_DEMO_NB_BASES) {
		/* Moyenne sans la base muette (DEMO08, 41) : (94+91+89+58+93+90+92+88+90+91+87) / 11 = 88. */
		CHECK(json_integer_value(json_object_get(doc, "qc_score_avg")) == 88);
	}
	json_decref(doc);

	/* Score d'une base muette (DEMO08, muette depuis 3 h) : « sans objet », comme une vraie. */
	o = nullptr;
	CHECK(mh_demo_base_une(&o, 7, T0) == 0 && o);
	CHECK(o && json_is_null(json_object_get(o, "health_score")));
	CHECK(o && !strcmp(json_string_value(json_object_get(o, "score_etat")), "muette"));
	CHECK(o && json_integer_value(json_object_get(o, "dernier_score")) == 41);
	CHECK(o && json_integer_value(json_object_get(o, "silence_s")) == 10800);
	CHECK(o && json_equal(json_object_get(o, "derniere_donnee"), json_object_get(o, "last_seen_at")));
	CHECK(o && json_equal(json_object_get(o, "dernier_score_at"), json_object_get(o, "last_qc_at")));
	json_decref(o);
	o = nullptr;
	CHECK(mh_demo_base_une(&o, 2, T0) == 0 && o);
	CHECK(o && json_integer_value(json_object_get(o, "health_score")) == 89);
	CHECK(o && !strcmp(json_string_value(json_object_get(o, "score_etat")), "actuel"));
	CHECK(o && !json_object_get(o, "dernier_score"));
	json_decref(o);
	doc = json_pack("{s:s, s:[]}", "type", "FeatureCollection", "features");
	CHECK(doc && mh_demo_carte(doc, T0, false) == 0);
	json_array_foreach(json_object_get(doc, "features"), i, x) {
		json_t *p = json_object_get(x, "properties");
		bool muette = !strcmp(json_string_value(json_object_get(p, "mountpoint")), "DEMO08");
		CHECK(!strcmp(json_string_value(json_object_get(p, "score_etat")), muette ? "muette" : "actuel"));
		CHECK(muette ? json_is_null(json_object_get(p, "score")) : json_is_integer(json_object_get(p, "score")));
	}
	json_decref(doc);
}

/* Jeu agrandi (banc de charge) : bornes de la taille, déterminisme, répartition, ajouts JSON. */
static double ms_depuis(const struct timespec *a)
{
	struct timespec b;
	clock_gettime(CLOCK_MONOTONIC, &b);
	return (double)(b.tv_sec - a->tv_sec) * 1e3 + (double)(b.tv_nsec - a->tv_nsec) / 1e6;
}

static void essai_taille(void)
{
	/* Textes mal formés : refusés, jeu inchangé. */
	CHECK(mh_demo_taille_texte(nullptr) == -1);
	CHECK(mh_demo_taille_texte("") == -1);
	CHECK(mh_demo_taille_texte("100") == -1);
	CHECK(mh_demo_taille_texte("100,") == -1);
	CHECK(mh_demo_taille_texte(",100") == -1);
	CHECK(mh_demo_taille_texte("100,2x") == -1);
	CHECK(mh_demo_taille_texte("-5,100") == -1);
	CHECK(mh_demo_nb_bases() == MH_DEMO_NB_BASES && mh_demo_nb_rovers() == MH_DEMO_NB_ROVERS);
	/* Sous la taille par défaut : relevé à 12 et 20 (les objets du jeu par défaut). */
	CHECK(mh_demo_taille_texte("3,4") == 0);
	CHECK(mh_demo_nb_bases() == MH_DEMO_NB_BASES && mh_demo_nb_rovers() == MH_DEMO_NB_ROVERS);
	CHECK(mh_demo_base_n(4) == &mh_demo_bases[4]);
	/* Au-delà de la plus grande : bornée. */
	struct timespec t0;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	CHECK(mh_demo_taille(1000000, 9000000) == 0);
	double ms = ms_depuis(&t0);
	CHECK(mh_demo_nb_bases() == MH_DEMO_MAX_BASES && mh_demo_nb_rovers() == MH_DEMO_MAX_ROVERS);
	printf("test_demo : jeu de %d bases et %d rovers tiré en %.0f ms\n", mh_demo_nb_bases(), mh_demo_nb_rovers(), ms);
	/* Les 12 et 20 du jeu par défaut restent les premiers. */
	CHECK(!strcmp(mh_demo_base_n(0)->mp, "DEMO01") && !strcmp(mh_demo_base_n(11)->mp, "DEMO12"));
	CHECK(!strcmp(mh_demo_rover_n(19)->nom, mh_demo_rovers[19].nom));
	/* Points de montage uniques, retrouvés par leur nom ; positions possibles ; répartition. */
	int fra = 0, europe = 0, ailleurs = 0, degradees = 0, muettes = 0;
	static const char *const EUROPE[] = {"BEL", "CHE", "ESP", "PRT", "DEU", "NLD", "GBR", "IRL", "ITA", "AUT", "LUX", "DNK"};
	for (int i = 0; i < mh_demo_nb_bases(); i++) {
		const mh_demo_base *b = mh_demo_base_n(i);
		CHECK(mh_demo_base_mp(b->mp, strlen(b->mp)) == i);
		CHECK(strstr(b->lieu, "fictive") != nullptr);
		CHECK(b->lat > -60.0 && b->lat < 70.0 && b->lon >= -180.0 && b->lon <= 180.0);
		CHECK(b->score >= 0 && b->score <= 100);
		bool eu = false;
		for (size_t k = 0; k < sizeof EUROPE / sizeof EUROPE[0]; k++)
			eu = eu || !strcmp(b->pays, EUROPE[k]);
		fra += !strcmp(b->pays, "FRA");
		europe += eu;
		ailleurs += strcmp(b->pays, "FRA") && !eu;
		degradees += !strcmp(b->etat, "degraded");
		muettes += b->silence_s > 0;
	}
	int nb = mh_demo_nb_bases();
	CHECK(fra > nb * 40 / 100 && fra < nb * 65 / 100);
	CHECK(europe > nb * 15 / 100 && europe < nb * 40 / 100);
	CHECK(ailleurs > nb * 8 / 100 && ailleurs < nb * 30 / 100);
	CHECK(degradees > 0 && muettes > 0 && degradees < nb / 10 && muettes < nb / 10);
	printf("test_demo : bases en France %d, Europe de l'Ouest %d, ailleurs %d\n", fra, europe, ailleurs);
	CHECK(mh_demo_base_mp("DEMO20001", 9) == -1);
	CHECK(mh_demo_base_mp("DEMO00012", 9) == -1);
	CHECK(mh_demo_base_mp("DEMO0001x", 9) == -1);
	int clients = 0;
	for (int i = 0; i < nb; i++)
		clients += mh_demo_clients(i);
	CHECK(clients == mh_demo_nb_rovers());
	/* Rovers : base valide, milieu de leur type ; bateaux au large (0 m) ; types tous présents. */
	int types[9] = {0};
	static const char *const KINDS[9] = {"agricole", "geometre", "a_pied", "drone", "bateau", "aviation", "voiture", "travaux_publics", "position_fixe"};
	for (int i = 0; i < mh_demo_nb_rovers(); i++) {
		const mh_demo_rover *r = mh_demo_rover_n(i);
		CHECK(r->base >= 0 && r->base < nb);
		for (int k = 0; k < 9; k++)
			types[k] += !strcmp(r->kind, KINDS[k]);
		if (!strcmp(r->kind, "bateau"))
			CHECK(r->mer && r->alt == 0.0 && !strcmp(r->milieu, "mer"));
		if (!strcmp(r->kind, "drone") || !strcmp(r->kind, "aviation"))
			CHECK(!strcmp(r->milieu, "air"));
	}
	for (int k = 0; k < 9; k++)
		CHECK(types[k] > mh_demo_nb_rovers() / 100);
	/* Bornes de vitesse et d'altitude de la demande, sur un rover sur 97 et une journée. */
	for (int i = MH_DEMO_NB_ROVERS; i < mh_demo_nb_rovers(); i += 97) {
		const mh_demo_rover *r = mh_demo_rover_n(i);
		for (int64_t t = T0; t < T0 + 86400; t += 3613) {
			mh_demo_etat e;
			mh_demo_rover_a(i, t, &e);
			/* À moins de 120 km de sa base (bateaux : 200 km, au large de leur port). */
			bool ok = e.v_kmh >= 0.0 && e.v_kmh <= 250.0 && e.dist_km < (r->mer ? 200.0 : 120.0);
			if (!strcmp(r->kind, "agricole"))
				ok = ok && e.v_kmh >= 5.0 && e.v_kmh <= 15.0;
			if (!strcmp(r->kind, "drone"))
				ok = ok && e.v_kmh >= 30.0 && e.v_kmh <= 60.0 && e.agl >= 30.0 && e.agl <= 150.0;
			if (!strcmp(r->kind, "bateau"))
				ok = ok && e.v_kmh >= 10.0 && e.v_kmh <= 30.0 && e.alt == 0.0;
			if (!strcmp(r->kind, "aviation"))
				ok = ok && e.v_kmh >= 150.0 && e.alt >= 1000.0 && e.alt <= 3000.0;
			if (!ok) {
				fprintf(stderr, "%s à %lld : %.1f km/h, %.1f m (%.1f m sol), %.1f km\n", r->nom, (long long)t, e.v_kmh,
					e.alt, e.agl, e.dist_km);
				CHECK(false);
				break;
			}
		}
	}
	CHECK(mh_demo_rover_id(MH_DEMO_ID0 + MH_DEMO_MAX_ROVERS) == MH_DEMO_MAX_ROVERS - 1);
	CHECK(MH_DEMO_ID0 + 1 + MH_DEMO_MAX_ROVERS < ((int64_t)1 << 53));
	/* Déterministe : même taille, mêmes objets ; les bases ne dépendent que de leur numéro. */
	mh_demo_base b77 = *mh_demo_base_n(7777);
	mh_demo_rover r77 = *mh_demo_rover_n(77777);
	char mp77[16], nom77[64];
	snprintf(mp77, sizeof mp77, "%s", b77.mp);
	snprintf(nom77, sizeof nom77, "%s", r77.nom);
	CHECK(mh_demo_taille(MH_DEMO_MAX_BASES, MH_DEMO_MAX_ROVERS) == 0);
	CHECK(!strcmp(mh_demo_base_n(7777)->mp, mp77) && mh_demo_base_n(7777)->lat == b77.lat && mh_demo_base_n(7777)->lon == b77.lon);
	CHECK(!strcmp(mh_demo_rover_n(77777)->nom, nom77) && mh_demo_rover_n(77777)->lat == r77.lat &&
	      mh_demo_rover_n(77777)->base == r77.base && mh_demo_rover_n(77777)->v_kmh == r77.v_kmh);
	CHECK(mh_demo_taille(10000, 100000) == 0);
	CHECK(!strcmp(mh_demo_base_n(7777)->mp, mp77) && mh_demo_base_n(7777)->lat == b77.lat);

	/* Ajouts JSON sur le grand jeu : comptes justes, listes bornées comme les vraies. */
	json_t *doc = json_pack("{s:[], s:i}", "items", "total", 0);
	mh_demo_filtre f = {.qc = -1, .limit = 200, .offset = 9990};
	CHECK(doc && mh_demo_bases_liste(doc, T0, &f) == 0);
	CHECK(json_array_size(json_object_get(doc, "items")) == 10);
	CHECK(json_integer_value(json_object_get(doc, "total")) == 10000);
	json_decref(doc);
	doc = json_object();
	clock_gettime(CLOCK_MONOTONIC, &t0);
	CHECK(doc && mh_demo_rovers_stats(doc, T0, 24.0) == 0);
	printf("test_demo : statistiques de 100 000 rovers en %.0f ms\n", ms_depuis(&t0));
	CHECK(json_array_size(json_object_get(doc, "by_base")) == 50);
	CHECK(json_integer_value(json_object_get(doc, "distinct_ips")) == 100000);
	{
		/* Densité : une ligne par maille. */
		json_t *hm = json_object_get(doc, "heatmap");
		size_t n = json_array_size(hm), dbl = 0;
		CHECK(n > 100);
		for (size_t i = 1; i < n && i < 400; i++)
			for (size_t j = 0; j < i; j++) {
				json_t *a = json_array_get(hm, i), *c = json_array_get(hm, j);
				dbl += json_real_value(json_object_get(a, "lat")) == json_real_value(json_object_get(c, "lat")) &&
				       json_real_value(json_object_get(a, "lon")) == json_real_value(json_object_get(c, "lon"));
			}
		CHECK(dbl == 0);
		json_int_t prec = -1;
		size_t k;
		json_t *x;
		bool decroit = true;
		json_array_foreach(json_object_get(doc, "by_base"), k, x)
		{
			json_int_t v = json_integer_value(json_object_get(x, "sessions"));
			decroit = decroit && (prec < 0 || v <= prec);
			prec = v;
		}
		CHECK(decroit);
	}
	json_decref(doc);
	doc = json_pack("{s:[], s:[], s:[]}", "traffic", "sessions", "top_mountpoints");
	CHECK(doc && mh_demo_reseau(doc, T0, 24) == 0);
	CHECK(json_array_size(json_object_get(doc, "top_mountpoints")) == 20);
	json_decref(doc);
	doc = json_pack("{s:{}, s:{}, s:{}, s:n}", "bases", "bases_by_state", "sessions_open", "qc_score_avg");
	CHECK(doc && mh_demo_overview(doc, T0) == 0);
	CHECK(json_integer_value(json_object_get(json_object_get(doc, "bases"), "local")) == 10000);
	CHECK(json_integer_value(json_object_get(json_object_get(doc, "sessions_open"), "client")) == 100000);
	json_decref(doc);
	json_t *o = nullptr;
	CHECK(mh_demo_base_une(&o, 9999, T0) == 0 && o && !strcmp(json_string_value(json_object_get(o, "mountpoint")), "DEMO10000"));
	json_decref(o);
	o = nullptr;
	CHECK(mh_demo_rover_fiche(&o, 99999, T0) == 0 && o);
	json_decref(o);

	/* Retour au jeu par défaut. */
	mh_demo_liberer();
	CHECK(mh_demo_nb_bases() == MH_DEMO_NB_BASES && mh_demo_nb_rovers() == MH_DEMO_NB_ROVERS);
	CHECK(mh_demo_base_n(3) == &mh_demo_bases[3]);
	CHECK(mh_demo_rover_id(MH_DEMO_ID0 + 1 + MH_DEMO_NB_ROVERS) == -1);
}

/* Pics par jour, rovers différents et heures servies : les mêmes chiffres que les autres statistiques
 * fictives (24 heures par minute, sessions des rovers sur 30 jours). */
static void test_stats_recoupees(void)
{
	json_t *pics = json_pack("{s:[]}", "peaks"), *m = json_pack("{s:[]}", "clients_by_minute");
	CHECK(mh_demo_pics(pics, T0, 30) == 0 && mh_demo_simultanes(m, T0, 24, 1) == 0);
	json_t *l = json_object_get(pics, "peaks"), *dernier = json_array_get(l, 29), *jour = json_object_get(m, "peak_today");
	CHECK(json_array_size(l) == 30 && json_is_true(json_object_get(pics, "demo")));
	CHECK(json_integer_value(json_object_get(dernier, "rovers_max")) == json_integer_value(json_object_get(jour, "clients")));
	CHECK(json_equal(json_object_get(dernier, "at"), json_object_get(jour, "at")));
	size_t i;
	json_t *x;
	json_array_foreach(l, i, x)
	{
		const char *d = json_string_value(json_object_get(x, "day")), *a = json_string_value(json_object_get(x, "at"));
		CHECK(d && a && strlen(d) == 10 && !strncmp(d, a, 10));
		CHECK(i == 0 || strcmp(json_string_value(json_object_get(json_array_get(l, i - 1), "day")), d) < 0);
	}
	CHECK(mh_demo_pics(pics, T0, 0) == -1);
	json_t *d = json_pack("{s:b, s:n, s:f, s:i}", "enabled", false, "distinct_rovers", "served_hours", 0.0, "sessions", 0);
	json_t *s = json_object();
	CHECK(mh_demo_distincts(d, T0, 30) == 0 && mh_demo_rovers_stats(s, T0, 720.0) == 0);
	CHECK(json_real_value(json_object_get(d, "served_hours")) > 0);
	CHECK(json_equal(json_object_get(d, "served_hours"), json_object_get(s, "hours")));
	CHECK(json_equal(json_object_get(d, "sessions"), json_object_get(s, "sessions")));
	CHECK(json_equal(json_object_get(d, "distinct_rovers"), json_object_get(s, "distinct_ips")));
	CHECK(json_is_true(json_object_get(d, "demo")));
	json_decref(pics);
	json_decref(m);
	json_decref(d);
	json_decref(s);
}

int main(void)
{
	test_stats_recoupees();
	json_t *trajet = json_loads("{\"at\":\"2026-01-01\",\"lines\":[{\"out\":{}},{\"out\":{}}],\"off\":[\"vbs\",\"ssr\"]}",0,nullptr);
	CHECK(trajet && !mh_demo_corrections(trajet));
	CHECK(json_array_size(json_object_get(trajet,"off")) == 0);
	json_t *services = json_object_get(trajet,"lines");
	CHECK(json_array_size(services) == 4);
	for (size_t i = 2; i < 4; ++i) {
		json_t *ligne = json_array_get(services,i);
		const char *nom = json_string_value(json_object_get(ligne,"kind"));
		CHECK(nom && !strcmp(nom,i == 2 ? "vbs" : "ssr"));
		CHECK(json_integer_value(json_object_get(json_object_get(ligne,"from"),"count")) > 0);
		CHECK(json_integer_value(json_object_get(json_object_get(ligne,"rovers"),"total")) == 0);
	}
	json_decref(trajet);
	essai_bases();
	essai_rovers();
	essai_json();
	essai_taille();
	/* Le jeu par défaut est intact après un agrandissement. */
	essai_bases();
	essai_rovers();
	essai_json();
	printf("test_demo : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
