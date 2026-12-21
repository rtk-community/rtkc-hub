/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS fictif du mode démonstration (src/demo_vbs.c, propre au hub C). Vérifie, sans base de données :
 *   - la grille hexagonale : le centre d'une tuile retombe dans la même tuile, tout point est à moins
 *     d'un rayon du centre de sa tuile ;
 *   - la décision : déterministe, la même pour tout point d'une tuile, cohérente avec les distances
 *     entre bases fictives (station virtuelle seulement dans un triangle de bases qui diffusent,
 *     base la plus proche près d'une base, hors couverture loin de toute base ; la base muette
 *     n'entre dans aucune grappe) ;
 *   - la vue complète : chaque objet porte « demo »: true, les trois classes de tuiles sont bien
 *     représentées, chaque tuile est la décision de son centre, sondes, bases et rovers servis ;
 *   - la décision pour une position, à la forme de celle de vbsd --decide, marquée fictive ;
 *   - le code du VBS fictif (src/demo_vbs.c, src/routes_demo_vbs.c ; dossier donné en argument)
 *     n'ouvre aucun fichier, n'écrit rien, n'appelle ni vbsd, ni le caster, ni la sourcetable.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "demo.h"
#include "demo_vbs.h"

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

static double dist_km(double la1, double lo1, double la2, double lo2)
{
	double r = 3.14159265358979323846 / 180.0, p1 = la1 * r, p2 = la2 * r, dp = p2 - p1, dl = (lo2 - lo1) * r;
	double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
	return 6371.0 * 2.0 * atan2(sqrt(a), sqrt(1.0 - a));
}

static int base_mp(const char *mp)
{
	return mp ? mh_demo_base_mp(mp, strlen(mp)) : -1;
}

static void essai_grille(void)
{
	int mauvais = 0;
	for (int r = -5; r < 90; r++)
		for (int c = -5; c < 70; c++) {
			double la, lo;
			int r2, c2;
			mh_demo_vbs_centre(r, c, &la, &lo);
			mh_demo_vbs_tuile(la, lo, &r2, &c2);
			mauvais += r2 != r || c2 != c;
		}
	CHECK(mauvais == 0);
	/* Points quelconques : à moins d'un rayon (plus la marge de la projection plate) du centre. */
	double pire = 0.0;
	for (int k = 0; k < 20000; k++) {
		double la = 41.0 + 10.0 * (double)(k % 200) / 200.0 + 0.0037 * (double)(k % 7);
		double lo = -3.0 + 11.0 * (double)(k / 200) / 100.0 + 0.0051 * (double)(k % 11);
		int r, c;
		double cla, clo;
		mh_demo_vbs_tuile(la, lo, &r, &c);
		mh_demo_vbs_centre(r, c, &cla, &clo);
		pire = fmax(pire, dist_km(la, lo, cla, clo));
	}
	CHECK(pire <= MH_DEMO_VBS_R_KM * 1.12);
	CHECK(pire >= MH_DEMO_VBS_R_KM * 0.8);
}

static void essai_decision(void)
{
	mh_demo_vbs_dec a, b;
	/* Déterminisme, et même décision pour tout point de la tuile. */
	mh_demo_vbs_decider(46.56, 5.48, &a);
	mh_demo_vbs_decider(46.56, 5.48, &b);
	CHECK(!strcmp(a.tile, b.tile) && a.served == b.served && !strcmp(a.rule, b.rule) && !strcmp(a.reason, b.reason) &&
	      a.nb == b.nb && a.staid == b.staid && a.h == b.h);
	mh_demo_vbs_decider(a.clat, a.clon, &b);
	CHECK(!strcmp(a.tile, b.tile) && a.served == b.served && !strcmp(a.rule, b.rule) && a.nb == b.nb);
	/* Entre Lyon, Dijon et Lausanne : station virtuelle, grappe de 3 à 5 bases, maître le plus proche. */
	CHECK(a.served && a.hull == 1 && a.nb >= 3 && a.nb <= MH_DEMO_VBS_GRAPPE_MAX);
	CHECK(a.family != nullptr && a.longest_km > 0 && a.longest_km <= MH_DEMO_VBS_GRAPPE_KM);
	CHECK(!strcmp(a.rule, "R2") || !strcmp(a.rule, "R3") || !strcmp(a.rule, "R4"));
	for (int k = 1; k < a.nb; k++)
		CHECK(dist_km(a.clat, a.clon, mh_demo_bases[a.bases[k]].lat, mh_demo_bases[a.bases[k]].lon) >=
		      dist_km(a.clat, a.clon, mh_demo_bases[a.bases[0]].lat, mh_demo_bases[a.bases[0]].lon));
	CHECK(a.staid >= 1 && a.staid <= 4095);
	CHECK(a.tile[0] == 'H' && strlen(a.tile) == 11);
	/* Sur chaque base qui diffuse : le RTK direct gagne (R1), la base elle-même ; la base muette (DEMO08)
	 * ne sert jamais. */
	int muettes = 0;
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		mh_demo_vbs_decider(mh_demo_bases[i].lat, mh_demo_bases[i].lon, &a);
		double d0 = dist_km(a.clat, a.clon, mh_demo_bases[i].lat, mh_demo_bases[i].lon);
		if (!mh_demo_diffuse(i)) {
			muettes++;
			CHECK(!(a.nb >= 1 && a.bases[0] == i));
			continue;
		}
		if (d0 < MH_DEMO_VBS_DIRECT_KM) {
			CHECK(!a.served && !strcmp(a.rule, "R1") && a.nb == 1 && a.bases[0] == i);
			CHECK(strstr(a.reason, "direct RTK") != nullptr);
		}
	}
	CHECK(muettes == 1);
	/* Loin de toute base (golfe de Guinée) : hors couverture. */
	mh_demo_vbs_decider(0.0, 0.0, &a);
	CHECK(!a.served && !strcmp(a.rule, "R0") && a.nearest_km == 0.0 && a.nb == 0 && strstr(a.reason, "no bases"));
	/* Nord-est : Lille et Namur, mais Reims muette : pas de triangle, la base la plus proche (R5 ou R0). */
	mh_demo_vbs_decider(50.05, 3.80, &a);
	CHECK(!a.served && (!strcmp(a.rule, "R5") || !strcmp(a.rule, "R0")) && a.nb == 1);
	CHECK(mh_demo_bases[a.bases[0]].silence_s == 0);
	/* Recettes : récepteurs et familles connus pour chaque base. */
	for (int i = 0; i < MH_DEMO_NB_BASES; i++) {
		const char *f = mh_demo_vbs_famille(i);
		CHECK(!strcmp(f, "mosaic") || !strcmp(f, "f9p") || !strcmp(f, "um980"));
		CHECK(strlen(mh_demo_vbs_recepteur(i)) > 5);
		CHECK(mh_demo_vbs_utilisable(i) == mh_demo_diffuse(i));
	}
}

static bool demo_vrai(const json_t *o)
{
	return json_is_true(json_object_get(o, "demo"));
}

static void essai_vue(void)
{
	json_t *v = nullptr;
	CHECK(mh_demo_vbs_vue(&v, T0, true) == 0 && v);
	if (!v)
		return;
	CHECK(json_is_true(json_object_get(v, "active")) && demo_vrai(v));
	json_t *st = json_object_get(v, "status");
	CHECK(json_is_true(json_object_get(st, "enabled")) && demo_vrai(st));
	CHECK(!strcmp(json_string_value(json_object_get(st, "mountpoint")), "VBS"));
	CHECK(!strcmp(json_string_value(json_object_get(st, "tiles")), "hex"));
	CHECK(json_is_true(json_object_get(st, "decide_available")));
	/* Aucun fichier de vbsd : le VBS fictif n'en écrit pas. */
	json_t *fi = json_object_get(st, "files");
	CHECK(json_is_null(json_object_get(fi, "dir")));
	CHECK(json_is_false(json_object_get(json_object_get(fi, "base_cache"), "present")));
	CHECK(json_is_false(json_object_get(json_object_get(fi, "coordinates"), "present")));
	json_t *sb = json_object_get(st, "bases");
	CHECK(json_integer_value(json_object_get(sb, "total")) == MH_DEMO_NB_BASES);
	CHECK(json_integer_value(json_object_get(sb, "live")) == MH_DEMO_NB_BASES - 1);
	CHECK(json_integer_value(json_object_get(json_object_get(st, "sessions"), "rovers_vbs")) == MH_DEMO_VBS_NB_ROVERS);

	json_t *cov = json_object_get(v, "coverage"), *tiles = json_object_get(cov, "tiles");
	CHECK(demo_vrai(cov) && json_is_string(json_object_get(cov, "computed_at")));
	size_t nt = json_array_size(tiles);
	CHECK(nt >= 500 && nt <= MH_DEMO_VBS_TUILES_MAX);
	int n[3] = {0, 0, 0}, regles[6] = {0}, incoherentes = 0, doubles = 0, sans_demo = 0;
	size_t i;
	json_t *x;
	json_array_foreach(tiles, i, x) {
		bool servie = json_is_true(json_object_get(x, "served"));
		double nk = json_real_value(json_object_get(x, "nearest_km"));
		const char *reason = json_string_value(json_object_get(x, "reason")), *rule = json_string_value(json_object_get(x, "rule"));
		sans_demo += !demo_vrai(x);
		int classe = servie ? 0 : (nk == 0.0 && reason && strstr(reason, "no bases")) ? 2 : 1;
		n[classe]++;
		if (rule && rule[0] == 'R' && rule[1] >= '0' && rule[1] <= '5')
			regles[rule[1] - '0']++;
		/* La tuile est la décision de son centre. */
		mh_demo_vbs_dec d;
		double la = json_real_value(json_object_get(x, "clat")), lo = json_real_value(json_object_get(x, "clon"));
		mh_demo_vbs_decider(la, lo, &d);
		incoherentes += strcmp(d.tile, json_string_value(json_object_get(x, "tile"))) || d.served != servie || strcmp(d.rule, rule);
		if (servie) {
			int m = base_mp(json_string_value(json_object_get(x, "master")));
			json_int_t naux = json_integer_value(json_object_get(x, "naux"));
			double l = json_real_value(json_object_get(x, "longest_km"));
			CHECK(m >= 0 && mh_demo_diffuse(m) && naux >= 2 && naux <= MH_DEMO_VBS_GRAPPE_MAX - 1);
			CHECK(nk >= MH_DEMO_VBS_DIRECT_KM && l > 0 && l <= MH_DEMO_VBS_GRAPPE_KM);
			CHECK(json_is_true(json_object_get(x, "inside_hull")));
		} else {
			CHECK(json_is_null(json_object_get(x, "master")) && json_is_null(json_object_get(x, "naux")));
		}
		if (classe == 2)
			CHECK(!strcmp(rule, "R0"));
		/* Doublons de tuile (contrôle sur les voisines dans la liste). */
		if (i > 0 && !strcmp(json_string_value(json_object_get(json_array_get(tiles, i - 1), "tile")),
				     json_string_value(json_object_get(x, "tile"))))
			doubles++;
	}
	CHECK(incoherentes == 0);
	CHECK(doubles == 0);
	CHECK(sans_demo == 0);
	/* Répartition crédible : chaque classe a sa part (au moins 8 % des tuiles). */
	CHECK(n[0] * 100 >= (int)nt * 8 && n[1] * 100 >= (int)nt * 8 && n[2] * 100 >= (int)nt * 8);
	CHECK(regles[1] > 0 && regles[5] > 0 && regles[0] > 0 && regles[2] + regles[3] + regles[4] == n[0]);
	printf("VBS fictif : %zu tuiles, %d station virtuelle, %d base la plus proche, %d hors couverture\n", nt, n[0], n[1], n[2]);

	json_t *sondes = json_object_get(v, "probes");
	CHECK(json_array_size(sondes) == MH_DEMO_VBS_NB_SONDES);
	int synth = 0, proche = 0;
	json_array_foreach(sondes, i, x) {
		CHECK(demo_vrai(x) && json_is_true(json_object_get(x, "enabled")) && json_is_string(json_object_get(x, "name")));
		const char *e = json_string_value(json_object_get(x, "state"));
		synth += e && !strcmp(e, "synthesised");
		proche += e && !strcmp(e, "nearest");
	}
	CHECK(synth >= 1 && proche >= 1);

	json_t *bases = json_object_get(v, "bases");
	CHECK(json_array_size(bases) == MH_DEMO_NB_BASES);
	json_array_foreach(bases, i, x) {
		CHECK(demo_vrai(x) && base_mp(json_string_value(json_object_get(x, "mp"))) == (int)i);
		CHECK(json_is_true(json_object_get(x, "live")) == mh_demo_diffuse((int)i));
	}

	json_t *rovers = json_object_get(v, "rovers");
	CHECK(json_array_size(rovers) == MH_DEMO_VBS_NB_ROVERS);
	json_array_foreach(rovers, i, x) {
		CHECK(demo_vrai(x) && json_is_true(json_object_get(x, "served")));
		CHECK(base_mp(json_string_value(json_object_get(x, "master"))) >= 0);
		CHECK(strncmp(json_string_value(json_object_get(x, "name")), "Démo VBS", strlen("Démo VBS")) == 0);
	}
	/* Une minute plus tard : même couverture, rovers qui bougent (sauf le géomètre, immobile). */
	json_t *w = nullptr;
	CHECK(mh_demo_vbs_vue(&w, T0 + 60, true) == 0 && w);
	if (w) {
		CHECK(json_equal(json_object_get(w, "coverage"), cov));
		int bougent = 0;
		for (size_t k = 0; k < MH_DEMO_VBS_NB_ROVERS; k++) {
			json_t *r0 = json_array_get(rovers, k), *r1 = json_array_get(json_object_get(w, "rovers"), k);
			bougent += !json_equal(json_object_get(r0, "lat"), json_object_get(r1, "lat")) ||
				   !json_equal(json_object_get(r0, "lon"), json_object_get(r1, "lon"));
		}
		CHECK(bougent >= MH_DEMO_VBS_NB_ROVERS - 1);
		json_decref(w);
	}
	/* Relecture légère : tout, sauf les tuiles (même heure de calcul). */
	json_t *l = nullptr;
	CHECK(mh_demo_vbs_vue(&l, T0, false) == 0 && l);
	if (l) {
		json_t *lc = json_object_get(l, "coverage");
		CHECK(json_is_null(json_object_get(lc, "tiles")) && demo_vrai(lc));
		CHECK(json_equal(json_object_get(lc, "computed_at"), json_object_get(cov, "computed_at")));
		CHECK(json_equal(json_object_get(l, "rovers"), rovers) && json_equal(json_object_get(l, "status"), st));
		json_decref(l);
	}
	json_decref(v);
}

static void essai_decision_json(void)
{
	json_t *j = nullptr;
	CHECK(mh_demo_vbs_decision(&j, 46.56, 5.48) == 0 && j);
	if (j) {
		CHECK(demo_vrai(j) && json_is_true(json_object_get(j, "served")));
		static const char *const CLES[] = {"tile", "staid", "centre_lat", "centre_lon", "h", "rule", "served", "reason",
						   "nearest_km", "bases", "master", "naux", "longest_km", "inside_hull", "recipe",
						   "extrapolation_km", "leverage", "master_km", "backup", "test", "raw"};
		for (size_t k = 0; k < sizeof CLES / sizeof CLES[0]; k++)
			CHECK(json_object_get(j, CLES[k]) != nullptr);
		json_t *b = json_object_get(j, "bases");
		CHECK(json_array_size(b) >= 3);
		CHECK(!strcmp(json_string_value(json_object_get(json_array_get(b, 0), "role")), "MASTER"));
		CHECK(!strcmp(json_string_value(json_object_get(json_array_get(b, 1), "role")), "AUX"));
		CHECK(!strcmp(json_string_value(json_object_get(json_array_get(b, 0), "mp")), json_string_value(json_object_get(j, "master"))));
		CHECK(demo_vrai(json_array_get(b, 0)));
		CHECK(strstr(json_string_value(json_object_get(j, "raw")), "FICTIF") != nullptr);
		CHECK(json_integer_value(json_object_get(j, "naux")) == (json_int_t)json_array_size(b) - 1);
		json_decref(j);
	}
	/* Hors couverture : aucune base, distance inconnue. */
	CHECK(mh_demo_vbs_decision(&j, 0.0, 0.0) == 0 && j);
	if (j) {
		CHECK(json_is_false(json_object_get(j, "served")) && json_array_size(json_object_get(j, "bases")) == 0);
		CHECK(json_is_null(json_object_get(j, "nearest_km")) && json_is_null(json_object_get(j, "master")));
		json_decref(j);
	}
	/* Sur une base : RTK direct, la base en « NEAR ». */
	CHECK(mh_demo_vbs_decision(&j, mh_demo_bases[4].lat, mh_demo_bases[4].lon) == 0 && j);
	if (j) {
		json_t *b0 = json_array_get(json_object_get(j, "bases"), 0);
		CHECK(!strcmp(json_string_value(json_object_get(j, "rule")), "R1"));
		CHECK(!strcmp(json_string_value(json_object_get(b0, "role")), "NEAR") &&
		      !strcmp(json_string_value(json_object_get(b0, "mp")), mh_demo_bases[4].mp));
		json_decref(j);
	}
}

/* Texte du fichier sans ses commentaires ni ses chaînes (ce qu'ils disent n'est pas du code). */
static char *code_seul(const char *chemin)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	char *t = calloc(1, 1 << 20);
	size_t n = t ? fread(t, 1, (1 << 20) - 1, f) : 0;
	fclose(f);
	if (!t)
		return nullptr;
	char *o = t;
	for (size_t i = 0; i < n;) {
		if (t[i] == '/' && t[i + 1] == '*') {
			char *e = strstr(t + i + 2, "*/");
			i = e ? (size_t)(e - t) + 2 : n;
		} else if (t[i] == '/' && t[i + 1] == '/') {
			while (i < n && t[i] != '\n')
				i++;
		} else if (t[i] == '"') {
			i++;
			while (i < n && t[i] != '"')
				i += t[i] == '\\' ? 2 : 1;
			i++;
			*o++ = '"';
			*o++ = '"';
		} else {
			*o++ = t[i++];
		}
	}
	*o = 0;
	return t;
}

static void essai_sans_effet(const char *dossier)
{
	static const char *const FICHIERS[] = {"demo_vbs.c", "routes_demo_vbs.c"};
	/* Aucun fichier ouvert, aucune écriture, aucun programme lancé ; ni vbsd (mh_vbs_*), ni caster, ni
	 * sourcetable, ni requête d'écriture en base. */
	static const char *const INTERDITS[] = {"fopen", "open(", "openat", "write", "rename", "unlink", "mkdir", "popen", "system(",
						"exec", "fork", "mh_vbs_", "vbsd", "caster", "sourcetable", "mh_q(", "mh_qt(",
						"PQexec", "mh_db_begin", "mh_info", "socket", "connect("};
	for (size_t k = 0; k < sizeof FICHIERS / sizeof FICHIERS[0]; k++) {
		char chemin[512];
		snprintf(chemin, sizeof chemin, "%s/%s", dossier, FICHIERS[k]);
		char *code = code_seul(chemin);
		CHECK(code != nullptr);
		if (!code)
			continue;
		for (size_t m = 0; m < sizeof INTERDITS / sizeof INTERDITS[0]; m++)
			if (strstr(code, INTERDITS[m])) {
				failures++;
				fprintf(stderr, "%s : « %s » interdit dans le VBS fictif\n", chemin, INTERDITS[m]);
			}
		checks++;
		free(code);
	}
}

int main(int argc, char **argv)
{
	essai_grille();
	essai_decision();
	essai_vue();
	essai_decision_json();
	essai_sans_effet(argc > 1 ? argv[1] : "src");
	printf("test_demo_vbs : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
