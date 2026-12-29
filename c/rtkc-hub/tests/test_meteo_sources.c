/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Socle des sources météo (meteo_sources.c) et module Open-Meteo (meteo_openmeteo.c) : grille (1 000
 * positions tirées au hasard : toujours un multiple exact du pas), gabarit d'adresse, fichier de clé,
 * encodage de la clé en paramètre, dates, saut de pression, registre des modules, réglages (éteints
 * par défaut, lecture stricte), limites et compteur du jour sur une horloge SIMULÉE (débit, quota,
 * alerte à 80 %, arrêt au premier refus, Retry-After, attente croissante, remise à zéro du jour
 * suivant), état gardé, et l'analyseur Open-Meteo sur 100 réponses INVENTÉES valides et 100 invalides.
 * Aucun réseau. Format Open-Meteo vérifié en partie le 16/12/2026 (tests/donnees/openmeteo_reel_*.json).
 *
 * Compilé deux fois : avec le module d'essai (défaut) et sans (-DTEST_SANS_ESSAI : un module absent
 * du binaire n'apparaît pas dans la liste).
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "meteo_http.h"
#include "meteo_sources.h"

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

#define T0 1797206400 /* 14/12/2026 00:00 UTC */

static uint64_t graine = 0x2026121600ULL;
static uint64_t alea(void)
{
	graine = graine * 6364136223846793005ULL + 1442695040888963407ULL;
	return graine >> 11;
}
static double uniforme(double a, double b)
{
	return a + (b - a) * ((double)(alea() & 0xFFFFFF) / (double)0x1000000);
}

static int cd_de_texte(const char *s)
{
	/* « -1.50 » → -150 */
	bool neg = s[0] == '-';
	if (neg)
		s++;
	int e = 0, d = 0;
	if (sscanf(s, "%d.%d", &e, &d) != 2)
		return 1 << 30;
	return (neg ? -1 : 1) * (e * 100 + d);
}

static void grille(void)
{
	mh_meteo_cellule c;
	CHECK(mh_meteo_cellule_de(48.8566, 2.3522, 10, &c) && c.lat_cd == 4890 && c.lon_cd == 240 && c.pas_cd == 10);
	char t[16];
	mh_meteo_cd_texte(c.lat_cd, t);
	CHECK(!strcmp(t, "48.90"));
	mh_meteo_cd_texte(c.lon_cd, t);
	CHECK(!strcmp(t, "2.40"));
	CHECK(mh_meteo_cellule_de(-33.9249, -18.4241, 10, &c) && c.lat_cd == -3390 && c.lon_cd == -1840);
	mh_meteo_cd_texte(c.lat_cd, t);
	CHECK(!strcmp(t, "-33.90"));
	mh_meteo_cd_texte(-5, t);
	CHECK(!strcmp(t, "-0.05"));
	mh_meteo_cd_texte(0, t);
	CHECK(!strcmp(t, "0.00"));
	CHECK(mh_meteo_cellule_de(48.8566, 2.3522, 1, &c) && c.lat_cd == 4886 && c.lon_cd == 235);
	CHECK(mh_meteo_cellule_de(48.8566, 2.3522, 100, &c) && c.lat_cd == 4900 && c.lon_cd == 200);
	/* bords : jamais au-delà de 90° ni de 180° */
	CHECK(mh_meteo_cellule_de(90.0, 180.0, 7, &c) && c.lat_cd <= 9000 && c.lon_cd <= 18000 && c.lat_cd % 7 == 0 &&
	      c.lon_cd % 7 == 0);
	CHECK(mh_meteo_cellule_de(-90.0, -180.0, 7, &c) && c.lat_cd >= -9000 && c.lon_cd >= -18000);
	CHECK(mh_meteo_cellule_de(10.0, 190.0, 10, &c) && c.lon_cd == -17000); /* 190° = -170° */
	CHECK(!mh_meteo_cellule_de(91, 0, 10, &c) && !mh_meteo_cellule_de(0, 361, 10, &c) &&
	      !mh_meteo_cellule_de(NAN, 0, 10, &c) && !mh_meteo_cellule_de(0, INFINITY, 10, &c) &&
	      !mh_meteo_cellule_de(0, 0, 0, &c) && !mh_meteo_cellule_de(0, 0, 101, &c) && !mh_meteo_cellule_de(0, 0, -3, &c));
	/* 1 000 positions au hasard, pas de 0,01° à 1° : ce qui sort est un multiple EXACT du pas, à moins
	 * d'un demi-pas de la position (la hauteur n'existe pas dans l'interface) */
	int pas_essais[] = {1, 5, 7, 10, 25, 33, 50, 100};
	int bons = 0;
	for (int k = 0; k < 1000; k++) {
		int pas = pas_essais[k % 8];
		double lat = uniforme(-90, 90), lon = uniforme(-180, 180);
		mh_meteo_cellule x;
		if (!mh_meteo_cellule_de(lat, lon, pas, &x))
			continue;
		char a[16], b[16];
		mh_meteo_cd_texte(x.lat_cd, a);
		mh_meteo_cd_texte(x.lon_cd, b);
		int la = cd_de_texte(a), lo = cd_de_texte(b);
		bool ok = la == x.lat_cd && lo == x.lon_cd && la % pas == 0 && lo % pas == 0 &&
			  fabs((double)la / 100.0 - lat) <= (double)pas / 200.0 + 1e-9 + (fabs(lat) > 89 ? (double)pas / 100.0 : 0) &&
			  fabs((double)lo / 100.0 - lon) <= (double)pas / 200.0 + 1e-9 + (fabs(lon) > 179 ? (double)pas / 100.0 : 0);
		bons += ok;
	}
	CHECK(bons == 1000);
	mh_meteo_cellule u, v;
	CHECK(mh_meteo_cellule_de(48.81, 2.31, 10, &u) && mh_meteo_cellule_de(48.84, 2.34, 10, &v) &&
	      mh_meteo_cellule_egale(&u, &v)); /* deux bases, une cellule */
	CHECK(mh_meteo_cellule_de(48.94, 2.31, 10, &v) && !mh_meteo_cellule_egale(&u, &v));
}

static void gabarit(void)
{
	char err[200];
	CHECK(mh_meteo_gabarit_ok("https://exemple.invalid/v1/p?latitude={lat}&longitude={lon}&current=a,b", err, sizeof err));
	CHECK(mh_meteo_gabarit_ok("http://127.0.0.1:8080/x/{lat}/{lon}", err, sizeof err));
	const char *refus[] = {"", "https://exemple.invalid/{lat}", "https://exemple.invalid/{lon}",
			       "https://exemple.invalid/{lat}/{lon}/{debut}", "https://exemple.invalid/{lat}/{lon}}",
			       "https://exemple.invalid/{{lat}/{lon}", "https://exemple.invalid/{LAT}/{lon}",
			       "ftp://exemple.invalid/{lat}/{lon}", "https://u:p@exemple.invalid/{lat}/{lon}",
			       "https://exemple.invalid/{lat}/{lon}#f", "https:///{lat}/{lon}", "pas une adresse {lat}{lon}",
			       "https://exemple.invalid/p?latitude={lat}&longitude={lon}&apikey=abcdefgh",
			       "https://exemple.invalid/p?latitude={lat}&longitude={lon}&Token=x",
			       "https://exemple.invalid/p?a=1&latitude={lat}&longitude={lon}&client_secret=x",
			       "https://exemple.invalid/p?latitude={lat}&longitude={lon}&password=x",
			       "https://exemple.invalid/{lat}/{lon}/a b"};
	for (size_t i = 0; i < sizeof refus / sizeof *refus; i++) {
		err[0] = 0;
		CHECK(!mh_meteo_gabarit_ok(refus[i], err, sizeof err) && err[0]);
	}
	CHECK(!mh_meteo_gabarit_ok(nullptr, err, sizeof err));
	char longue[1100];
	memset(longue, 'a', sizeof longue);
	memcpy(longue, "https://e.invalid/{lat}/{lon}/", 30);
	longue[1025] = 0;
	CHECK(!mh_meteo_gabarit_ok(longue, err, sizeof err));
	mh_meteo_cellule c = {.lat_cd = 4890, .lon_cd = -240, .pas_cd = 10};
	char u[300];
	CHECK(mh_meteo_gabarit_remplir("https://e.invalid/p?latitude={lat}&longitude={lon}", &c, u, sizeof u) == 0 &&
	      !strcmp(u, "https://e.invalid/p?latitude=48.90&longitude=-2.40"));
	CHECK(mh_meteo_gabarit_remplir("https://e.invalid/p?latitude={lat}&longitude={lon}", &c, u, 20) == -1);
}

static void ecrire(const char *chemin, const char *txt)
{
	FILE *f = fopen(chemin, "wb");
	if (f) {
		fputs(txt, f);
		fclose(f);
	}
}

static void cle(void)
{
	char dir[] = "/tmp/test-meteo-sources.XXXXXX";
	if (!mkdtemp(dir)) {
		failures++;
		return;
	}
	char f[300], k[MH_CLE_LONG_MAX + 1];
	/* fausse clé d'essai, jamais une vraie */
	const char *FAUSSE = "essai-cle-meteo-0123456789";
	snprintf(f, sizeof f, "%s/une", dir);
	ecrire(f, "essai-cle-meteo-0123456789\n");
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == 0 && !strcmp(k, FAUSSE));
	ecrire(f, "# commentaire\n\nOTHER=abcdefghij\nOM_KEY=essai-cle-meteo-0123456789\r\n");
	CHECK(mh_meteo_cle_lire(f, "OM_KEY", k, sizeof k) == 0 && !strcmp(k, FAUSSE));
	CHECK(mh_meteo_cle_lire(f, "OTHER", k, sizeof k) == 0 && !strcmp(k, "abcdefghij"));
	CHECK(mh_meteo_cle_lire(f, "ABSENTE", k, sizeof k) == -1 && k[0] == 0);
	CHECK(mh_meteo_cle_lire(f, "OM", k, sizeof k) == -1); /* préfixe de nom : pas une correspondance */
	ecrire(f, "OM_KEY=\"essai-cle-meteo-0123456789\"\n");
	CHECK(mh_meteo_cle_lire(f, "OM_KEY", k, sizeof k) == 0 && !strcmp(k, FAUSSE));
	ecrire(f, "OM_KEY='essai-cle-meteo-0123456789'\n");
	CHECK(mh_meteo_cle_lire(f, "OM_KEY", k, sizeof k) == 0 && !strcmp(k, FAUSSE));
	ecrire(f, "court\n");
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1);
	ecrire(f, "essai cle avec espaces\n");
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1);
	ecrire(f, "essai-cle-\x01-meteo-01234\n");
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1);
	ecrire(f, "");
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1);
	char gros[5200];
	memset(gros, 'a', sizeof gros - 1);
	gros[sizeof gros - 1] = 0;
	ecrire(f, gros);
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1);
	memset(gros, 'a', 300);
	gros[300] = 0;
	ecrire(f, gros);
	CHECK(mh_meteo_cle_lire(f, "", k, sizeof k) == -1); /* plus de 256 */
	CHECK(mh_meteo_cle_lire(dir, "", k, sizeof k) == -1); /* un dossier */
	char l[300];
	snprintf(l, sizeof l, "%s/absent", dir);
	CHECK(mh_meteo_cle_lire(l, "", k, sizeof k) == -1);
	ecrire(f, "essai-cle-meteo-0123456789\n");
	snprintf(l, sizeof l, "%s/lien", dir);
	CHECK(symlink(f, l) == 0 && mh_meteo_cle_lire(l, "", k, sizeof k) == 0); /* secrets Docker : liens permis */
	CHECK(mh_meteo_cle_lire("relatif", "", k, sizeof k) == -1 && mh_meteo_cle_lire(nullptr, "", k, sizeof k) == -1);
	char petit[10];
	CHECK(mh_meteo_cle_lire(f, "", petit, sizeof petit) == -1);
	unlink(l);
	snprintf(l, sizeof l, "%s/une", dir);
	unlink(l);
	rmdir(dir);
	CHECK(mh_meteo_chemin_ok("/run/secrets/meteo") && !mh_meteo_chemin_ok("") && !mh_meteo_chemin_ok("secrets") &&
	      !mh_meteo_chemin_ok("/a/../b") && !mh_meteo_chemin_ok("/a b") && !mh_meteo_chemin_ok("/a/..") &&
	      mh_meteo_chemin_ok("/a/b..c/d"));
	/* clé en paramètre : encodée */
	char u[300];
	CHECK(mh_meteo_url_avec_cle("https://e.invalid/p?a=1", "apikey", "ab+c/d=e", u, sizeof u) == 0 &&
	      !strcmp(u, "https://e.invalid/p?a=1&apikey=ab%2Bc%2Fd%3De"));
	CHECK(mh_meteo_url_avec_cle("https://e.invalid/p", "k", "abc.def_g-h~i", u, sizeof u) == 0 &&
	      !strcmp(u, "https://e.invalid/p?k=abc.def_g-h~i"));
	CHECK(mh_meteo_url_avec_cle("https://e.invalid/p", "k=x&", "abc", u, sizeof u) == -1 &&
	      mh_meteo_url_avec_cle("https://e.invalid/p", "", "abc", u, sizeof u) == -1 &&
	      mh_meteo_url_avec_cle("https://e.invalid/p", "k", "abcdefghij", u, 25) == -1);
}

static void temps(void)
{
	int64_t t;
	CHECK(mh_meteo_temps_iso("2026-12-14T00:00", 16, &t) && t == T0);
	CHECK(mh_meteo_temps_iso("2026-12-16T10:00", 16, &t) && t == T0 + 2 * 86400 + 10 * 3600);
	CHECK(mh_meteo_temps_iso("2026-12-16T10:00:30Z", 20, &t) && t == T0 + 2 * 86400 + 10 * 3600 + 30);
	CHECK(mh_meteo_temps_iso("2028-02-29T23:59", 16, &t) && t == 1835481540); /* année bissextile */
	CHECK(mh_meteo_temps_iso("2026-12-16T10:00Z", 17, &t) && t == T0 + 2 * 86400 + 10 * 3600);
	const char *mauvais[] = {"2026-12-16 10:00", "2026-13-16T10:00", "2026-12-32T10:00", "2027-02-29T10:00",
				 "2026-12-16T24:00", "2026-12-16T10:60", "2026-12-16T10:00:61", "1999-12-16T10:00",
				 "2026-12-16T10:0", "2026-12-16T10:00+01:00", "xxxx-xx-xxTxx:xx", "2026-12-16T10:00Zx", ""};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++)
		CHECK(!mh_meteo_temps_iso(mauvais[i], strlen(mauvais[i]), &t));
	CHECK(!mh_meteo_temps_iso(nullptr, 0, &t));
	/* saut de pression : 15 hPa par heure */
	CHECK(!mh_meteo_saut(1013, T0, 1020, T0 + 3600) && mh_meteo_saut(1013, T0, 1030, T0 + 3600) &&
	      !mh_meteo_saut(1013, T0, 1040, T0 + 2 * 3600) && mh_meteo_saut(1013, T0, 1050, T0 + 2 * 3600) &&
	      mh_meteo_saut(1013, T0, 1030, T0 + 600) /* moins d'une heure : compté comme une heure */ &&
	      !mh_meteo_saut(1013, T0, 1100, T0 + 5 * 3600) && !mh_meteo_saut(1013, T0 + 3600, 1100, T0));
}

static void registre(void)
{
	size_t n;
	const mh_meteo_module *const *r = mh_meteo_registre(&n);
#ifdef TEST_SANS_ESSAI
	CHECK(n == 2 && !strcmp(r[0]->id, "open-meteo") && !strcmp(r[1]->id, "meteo-france"));
	CHECK(mh_meteo_module_trouver("essai") == nullptr && mh_meteo_module_rang("essai") == -1);
#else
	CHECK(n == 3 && !strcmp(r[0]->id, "open-meteo") && !strcmp(r[1]->id, "meteo-france") && !strcmp(r[2]->id, "essai"));
	CHECK(mh_meteo_module_trouver("essai") == r[2] && mh_meteo_module_rang("essai") == 2);
#endif
	CHECK(mh_meteo_module_trouver("open-meteo") == r[0] && mh_meteo_module_rang("open-meteo") == 0);
	CHECK(mh_meteo_module_trouver("ign") == nullptr && mh_meteo_module_trouver("igen") == nullptr &&
	      mh_meteo_module_trouver("") == nullptr && mh_meteo_module_trouver(nullptr) == nullptr);
	for (size_t i = 0; i < n; i++) {
		CHECK(r[i]->id && r[i]->nom && r[i]->licence && r[i]->kind && r[i]->analyser && r[i]->max_reponse > 0);
		CHECK(!strcmp(r[i]->kind, "obs") || !strcmp(r[i]->kind, "analyse") || !strcmp(r[i]->kind, "prevision"));
		CHECK(strlen(r[i]->id) <= MH_METEO_ID_MAX);
	}
	/* seule adresse d'origine : le serveur inclus dans le hub ; jamais le service en ligne */
	mh_meteo_reglage g;
	mh_meteo_reglage_defaut(&g);
	CHECK(!strcmp(g.m[0].url, MH_METEO_LOCAL_URL) && !strstr(g.m[0].url, "open-meteo.com"));
	CHECK(g.m[1].url[0] == 0);
}

static void reglage(void)
{
	mh_meteo_reglage g;
	char err[200];
	mh_meteo_reglage_defaut(&g);
	g.refresh_s = 86400;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err));
	g.age_max_s = 86400;
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err));
	mh_meteo_reglage_defaut(&g);
	/* tout éteint par défaut, valeurs les plus basses ; seule l'adresse du serveur inclus est déjà remplie */
	CHECK(!g.actif && g.module[0] == 0 && mh_meteo_module_local(&g, 0) && !mh_meteo_source_locale(&g) && g.grille_cd == 10 && g.refresh_s == 3600 && g.age_max_s == 10800 &&
	      g.conservation_j == 31 && g.delai_s == 20 && g.alerte_pct == 80);
	for (size_t i = 0; i < MH_METEO_MODULES_MAX; i++)
		CHECK((i == 0 || g.m[i].url[0] == 0) && g.m[i].cle_fichier[0] == 0 && g.m[i].cle_mode == MH_CLE_AUCUNE &&
		      g.m[i].par_min == 1 && g.m[i].quota_jour == 24);
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err));
	mh_meteo_reglage lu;
	CHECK(mh_meteo_reglage_de_json(nullptr, &lu) && !lu.actif && lu.module[0] == 0);
	/* aller-retour */
	g.actif = true;
	snprintf(g.module, sizeof g.module, "open-meteo");
	g.grille_cd = 25;
	snprintf(g.m[0].url, sizeof g.m[0].url, "https://exemple.invalid/p?latitude={lat}&longitude={lon}");
	snprintf(g.m[0].cle_fichier, sizeof g.m[0].cle_fichier, "/run/secrets/meteo");
	snprintf(g.m[0].cle_nom, sizeof g.m[0].cle_nom, "OM_KEY");
	g.m[0].cle_mode = MH_CLE_ENTETE;
	snprintf(g.m[0].cle_champ, sizeof g.m[0].cle_champ, "Authorization");
	snprintf(g.m[0].cle_prefixe, sizeof g.m[0].cle_prefixe, "Bearer ");
	g.m[0].par_min = 5;
	g.m[0].quota_jour = 500;
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err));
	json_t *j = mh_meteo_reglage_vers_json(&g, nullptr);
	CHECK(j != nullptr);
	char *txt = j ? json_dumps(j, JSON_COMPACT | JSON_SORT_KEYS) : nullptr;
	CHECK(txt && !strstr(txt, "essai-cle"));
	CHECK(mh_meteo_reglage_de_json(j, &lu) && lu.actif && !strcmp(lu.module, "open-meteo") && lu.grille_cd == 25 &&
	      !strcmp(lu.m[0].url, g.m[0].url) && lu.m[0].cle_mode == MH_CLE_ENTETE && !strcmp(lu.m[0].cle_prefixe, "Bearer ") &&
	      lu.m[0].par_min == 5 && lu.m[0].quota_jour == 500);
	/* Une mise à jour conserve les réglages admis par la version précédente. */
	json_t *ancien = json_deep_copy(j);
	CHECK(ancien && !json_object_set_new(ancien, "refresh_s", json_integer(86400)) &&
	      !json_object_set_new(ancien, "max_age_s", json_integer(10800)));
	CHECK(mh_meteo_reglage_de_json(ancien, &lu) && lu.actif && lu.age_max_s == 86400 &&
	      lu.refresh_s == 86400 && !strcmp(lu.m[0].url, g.m[0].url));
	json_decref(ancien);
	CHECK(mh_meteo_reglage_de_json(j, &lu));
	/* modules inconnus de ce binaire : repris tels quels à la réécriture, ignorés à la lecture */
	json_t *mods = json_object_get(j, "modules");
	json_t *autre = json_pack("{s:s}", "x", "y");
	CHECK(mods && autre && json_object_set_new(mods, "ign", autre) == 0);
	CHECK(mh_meteo_reglage_de_json(j, &lu)); /* ignoré, même mal formé */
	json_t *j2 = mh_meteo_reglage_vers_json(&lu, j);
	CHECK(j2 && json_object_get(json_object_get(j2, "modules"), "ign") != nullptr);
	json_decref(j2);
	/* lecture stricte : un champ de trop, de travers ou hors bornes rend TOUT illisible (et éteint) */
	const char *tordus[] = {
		"{\"enabled\":true}", "[]", "\"x\"",
		"{\"enabled\":true,\"active_modules\":[],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{},\"en_trop\":1}",
		"{\"enabled\":true,\"active_modules\":[\"a\",\"b\"],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":true,\"active_modules\":[\"inconnu\"],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":false,\"active_modules\":[],\"grid_deg\":0.001,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":false,\"active_modules\":[],\"grid_deg\":1.5,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":false,\"active_modules\":[],\"grid_deg\":0.1,\"refresh_s\":10,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":false,\"active_modules\":[],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":400,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
		"{\"enabled\":true,\"active_modules\":[\"open-meteo\"],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
		"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}" /* allumé sans adresse */,
	};
	for (size_t i = 0; i < sizeof tordus / sizeof *tordus; i++) {
		json_t *t = json_loads(tordus[i], JSON_DECODE_ANY, nullptr);
		mh_meteo_reglage_defaut(&lu);
		lu.actif = true;
		CHECK(t && !mh_meteo_reglage_de_json(t, &lu) && !lu.actif && lu.module[0] == 0);
		json_decref(t);
	}
	/* contrôles de validité des réglages */
	mh_meteo_reglage_module m;
	mh_meteo_reglage_module_defaut(&m);
	CHECK(mh_meteo_reglage_module_ok(&m, err, sizeof err));
	m.cle_mode = MH_CLE_ENTETE;
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err)); /* mode sans fichier */
	snprintf(m.cle_fichier, sizeof m.cle_fichier, "/run/secrets/k");
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err)); /* mode sans nom d'en-tête */
	snprintf(m.cle_champ, sizeof m.cle_champ, "X-Api-Key");
	CHECK(mh_meteo_reglage_module_ok(&m, err, sizeof err));
	snprintf(m.cle_champ, sizeof m.cle_champ, "X Api");
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	snprintf(m.cle_champ, sizeof m.cle_champ, "apikey");
	m.cle_mode = MH_CLE_PARAMETRE;
	CHECK(mh_meteo_reglage_module_ok(&m, err, sizeof err));
	snprintf(m.cle_prefixe, sizeof m.cle_prefixe, "Bearer ");
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err)); /* préfixe seulement en en-tête */
	m.cle_prefixe[0] = 0;
	m.par_min = 0;
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	m.par_min = 601;
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	m.par_min = 1;
	m.quota_jour = 0;
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	m.quota_jour = 1000001;
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	m.quota_jour = 24;
	snprintf(m.cle_fichier, sizeof m.cle_fichier, "relatif/k");
	CHECK(!mh_meteo_reglage_module_ok(&m, err, sizeof err));
	json_decref(j);
	free(txt);
	mh_meteo_reglage_defaut(&g);
	g.actif = true;
	snprintf(g.module, sizeof g.module, "open-meteo");
	g.m[0].url[0] = 0;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err) && strstr(err, "adresse")); /* allumage refusé sans adresse */
	mh_meteo_reglage_completer(&g);
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err) && mh_meteo_source_locale(&g)); /* complétée : le serveur inclus */
	snprintf(g.module, sizeof g.module, "meteo-france");
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err) && strstr(err, "adresse")); /* allumage refusé sans adresse */
	snprintf(g.module, sizeof g.module, "inconnu");
	g.actif = false;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err));
}

/* Horloge simulée : jour J à 00:00 UTC + secondes. */
/* En-têtes de quota de la source (X-RateLimit-*) : coût, restant, fin de fenêtre ; sans en-tête, rien ne change. */
static void quota_source(void)
{
	mh_meteo_etat e = {0};
	int64_t now = T0 + 3600;
	mh_meteo_note_appel(&e, now);
	mh_meteo_note_quota(&e, now, &(mh_meteo_quota){0}); /* la source ne dit rien */
	CHECK(e.appels_jour == 1 && e.rl_vu == 0 && e.attente_jusqu == 0);
	/* appel qui coûte 2,5 : le compteur passe de 1 à 3 (arrondi vers le haut), jamais en dessous */
	mh_meteo_quota q = {.a_cout = true, .cout = 2.5, .a_limite = true, .limite = 600, .a_restant = true, .restant = 595.0,
			    .a_reset = true, .reset = now + 40, .a_fenetre = true, .fenetre_s = 60};
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.appels_jour == 3 && e.rl_vu == now && e.rl_limite == 600 && e.rl_restant == 595 && e.rl_reset == now + 40 &&
	      e.attente_jusqu == 0);
	/* coût 1 : rien de plus ; coût illisible ou nul : rien de plus */
	q.cout = 1.0;
	mh_meteo_note_quota(&e, now, &q);
	q.cout = 0.0;
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.appels_jour == 3);
	/* plus rien de restant : pause jusqu'à la fin de la fenêtre, une heure au plus */
	q.restant = 0.0;
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.attente_jusqu == now + 40 && e.rl_restant == 0);
	e.attente_jusqu = 0;
	q.reset = now + 90000;
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.attente_jusqu == now + 3600);
	/* une pause plus longue déjà en cours n'est pas raccourcie */
	e.attente_jusqu = now + 7000;
	q.reset = now + 10;
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.attente_jusqu == now + 7000);
	/* le compteur ne déborde pas */
	e.appels_jour = UINT32_MAX - 1;
	q.restant = 5.0;
	q.cout = 1.0e6;
	mh_meteo_note_quota(&e, now, &q);
	CHECK(e.appels_jour == UINT32_MAX);
	/* garde en base et relecture ; l'état d'avant (sans ces champs) reste lisible */
	mh_meteo_etat lu;
	json_t *js = mh_meteo_etat_vers_json(&e);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.rl_vu == now && lu.rl_limite == 600 && lu.rl_restant == 5 && lu.rl_reset == now + 10);
	static const char *const cles[] = {"rl_vu", "rl_limite", "rl_restant", "rl_reset"};
	for (size_t i = 0; i < 4; i++)
		CHECK(js && json_object_del(js, cles[i]) == 0);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.rl_vu == 0 && lu.rl_restant == -1);
	CHECK(js && json_object_set_new(js, "rl_vu", json_integer(5)) == 0 && !mh_meteo_etat_de_json(js, &lu)); /* à moitié : refusé */
	json_decref(js);
	/* un 429 sans Retry-After ni en-tête de quota : attente doublée (inchangé) */
	mh_meteo_etat f = {0};
	mh_meteo_note_appel(&f, now);
	mh_meteo_note_issue(&f, now, MH_METEO_ISSUE_HTTP, 429, -1);
	CHECK(f.attente_jusqu == now + 60);
}

static void limites(void)
{
	mh_meteo_etat e = {0};
	mh_meteo_limites l = {.par_min = 1, .quota_jour = 5, .alerte_pct = 80};
	int64_t d;
	int64_t t = T0 + 8 * 3600;
	/* premier appel permis ; débit : pas de second avant 60 s */
	CHECK(mh_meteo_peut_appeler(&e, &l, t, &d) == MH_METEO_PEUT);
	mh_meteo_note_appel(&e, t);
	mh_meteo_note_issue(&e, t, MH_METEO_ISSUE_OK, 200, -1);
	CHECK(e.appels_jour == 1 && e.derniere_ok == t && e.echecs == 0);
	CHECK(mh_meteo_peut_appeler(&e, &l, t + 30, &d) == MH_METEO_ATTENTE_DEBIT && d == 30);
	CHECK(mh_meteo_peut_appeler(&e, &l, t + 60, &d) == MH_METEO_PEUT);
	CHECK(mh_meteo_peut_appeler(&e, &l, t - 5, &d) == MH_METEO_ATTENTE_DEBIT); /* horloge reculée : pas de rafale */
	mh_meteo_limites l10 = {.par_min = 10, .quota_jour = 5, .alerte_pct = 80};
	CHECK(mh_meteo_peut_appeler(&e, &l10, t + 5, &d) == MH_METEO_ATTENTE_DEBIT && d == 1);
	CHECK(mh_meteo_peut_appeler(&e, &l10, t + 6, &d) == MH_METEO_PEUT);
	/* quota de 5 : alerte à 80 % (4e appel), arrêt au 5e, jamais de 6e */
	int64_t envoyees = 1;
	CHECK(!mh_meteo_alerte_quota(&e, &l));
	for (int k = 2; k <= 5; k++) {
		t += 60;
		CHECK(mh_meteo_peut_appeler(&e, &l, t, &d) == MH_METEO_PEUT);
		mh_meteo_note_appel(&e, t);
		envoyees++;
		mh_meteo_note_issue(&e, t, MH_METEO_ISSUE_OK, 200, -1);
		CHECK(mh_meteo_alerte_quota(&e, &l) == (k >= 4));
	}
	CHECK(envoyees == 5 && e.appels_jour == 5);
	t += 3600;
	CHECK(mh_meteo_peut_appeler(&e, &l, t, &d) == MH_METEO_QUOTA && d == mh_meteo_remise_a_zero_s(t));
	CHECK(mh_meteo_remise_a_zero_s(T0) == 86400 && mh_meteo_remise_a_zero_s(T0 + 86399) == 1);
	CHECK(mh_meteo_peut_appeler(&e, &l, T0 + 86399, &d) == MH_METEO_QUOTA && d == 1); /* 1 s avant minuit */
	CHECK(e.appels_jour == 5); /* aucune requête de plus : le compteur est celui des requêtes envoyées */
	/* le jour suivant : remise à zéro */
	CHECK(mh_meteo_peut_appeler(&e, &l, T0 + 86400, &d) == MH_METEO_PEUT && e.appels_jour == 0 && !mh_meteo_alerte_quota(&e, &l));
	mh_meteo_note_appel(&e, T0 + 86400);
	CHECK(e.appels_jour == 1 && e.jour == (T0 + 86400) / 86400);

	/* premier refus : suspendue jusqu'à l'administrateur, quel que soit le temps */
	mh_meteo_etat s = {0};
	mh_meteo_note_appel(&s, T0);
	mh_meteo_note_issue(&s, T0, MH_METEO_ISSUE_HTTP, 401, -1);
	CHECK(s.suspendue && s.refus_jour == 1 && s.dernier_statut == 401 && strstr(s.motif, "401"));
	CHECK(mh_meteo_peut_appeler(&s, &l, T0 + 3 * 86400, &d) == MH_METEO_SUSPENDUE && d == 0);
	mh_meteo_etat f = {0};
	mh_meteo_note_issue(&f, T0, MH_METEO_ISSUE_HTTP, 403, -1);
	CHECK(f.suspendue && mh_meteo_peut_appeler(&f, &l, T0 + 1, &d) == MH_METEO_SUSPENDUE);
	/* 429 avec Retry-After */
	mh_meteo_etat r = {0};
	mh_meteo_note_appel(&r, T0);
	mh_meteo_note_issue(&r, T0, MH_METEO_ISSUE_HTTP, 429, 300);
	CHECK(!r.suspendue && r.refus_jour == 1 && r.echecs == 1);
	CHECK(mh_meteo_peut_appeler(&r, &l, T0 + 299, &d) == MH_METEO_LIMITE && d == 1);
	CHECK(mh_meteo_peut_appeler(&r, &l, T0 + 300, &d) == MH_METEO_PEUT);
	/* 429 sans Retry-After puis 5xx, délais : attente 60, 120, 240… plafonnée à 3 600 */
	mh_meteo_etat a = {0};
	int64_t attendu[] = {60, 120, 240, 480, 960, 1920, 3600, 3600};
	for (int k = 0; k < 8; k++) {
		int64_t n0 = T0 + k * 10000;
		mh_meteo_note_appel(&a, n0);
		mh_meteo_note_issue(&a, n0, k % 3 == 0 ? MH_METEO_ISSUE_RESEAU : MH_METEO_ISSUE_HTTP, k % 2 ? 503 : 429, -1);
		CHECK(a.attente_jusqu - n0 == attendu[k] && a.echecs == (uint32_t)k + 1);
	}
	mh_meteo_note_issue(&a, T0 + 100000, MH_METEO_ISSUE_OK, 200, -1);
	CHECK(a.echecs == 0 && a.attente_jusqu == 0 && a.attente_s == 0);
	/* Deux réponses rejetées doublent le délai. Une cellule hors zone ne bloque pas la suivante. */
	mh_meteo_etat b = {0};
	mh_meteo_note_issue(&b, T0, MH_METEO_ISSUE_REJETEE, 200, -1);
	mh_meteo_note_issue(&b, T0 + 100, MH_METEO_ISSUE_REJETEE, 200, -1);
	CHECK(b.rejets == 2 && b.echecs == 2 && b.derniere_ok == 0 && b.attente_jusqu == T0 + 100 + 120);
	mh_meteo_note_issue(&b, T0 + 230, MH_METEO_ISSUE_SANS_DONNEE, 200, -1);
	CHECK(b.sans_donnee == 1 && !b.echecs && !b.derniere_ok && !b.attente_jusqu && !b.attente_s);
	CHECK(mh_meteo_peut_appeler(&b, &l, T0 + 231, &d) == MH_METEO_PEUT);
	mh_meteo_etat suivante = b;
	mh_meteo_note_issue(&suivante, T0 + 231, MH_METEO_ISSUE_OK, 200, -1);
	CHECK(suivante.derniere_ok == T0 + 231);
	CHECK(!strstr(b.motif, "http") && b.motif[0]);
	/* Retry-After de plus d'une heure (quota de la source épuisé) : on attend, plafonné à 24 h */
	mh_meteo_etat q = {0};
	mh_meteo_note_issue(&q, T0, MH_METEO_ISSUE_HTTP, 429, 20000);
	CHECK(mh_meteo_peut_appeler(&q, &l, T0 + 19999, &d) == MH_METEO_LIMITE && d == 1);
	/* l'horloge a reculé de plus d'un jour : attente bornée à 24 h */
	CHECK(mh_meteo_peut_appeler(&q, &l, T0 - 10 * 86400, &d) == MH_METEO_LIMITE && d == 86400);
	/* … et cette borne est RÉELLE : l'échéance est ramenée à 24 h, la pause finit donc d'elle-même */
	CHECK(q.limite_jusqu == T0 - 9 * 86400 && q.attente_jusqu == T0 - 9 * 86400);
	CHECK(mh_meteo_peut_appeler(&q, &l, T0 - 9 * 86400 - 1, &d) == MH_METEO_LIMITE && d == 1);
	CHECK(mh_meteo_peut_appeler(&q, &l, T0 - 9 * 86400, &d) == MH_METEO_PEUT && q.limite_jusqu == 0);
	/* alerte : seuil exact */
	mh_meteo_etat z = {.appels_jour = 79};
	mh_meteo_limites l100 = {.par_min = 1, .quota_jour = 100, .alerte_pct = 80};
	CHECK(!mh_meteo_alerte_quota(&z, &l100));
	z.appels_jour = 80;
	CHECK(mh_meteo_alerte_quota(&z, &l100));
	/* état gardé : aller-retour, lecture stricte */
	mh_meteo_note_issue(&b, T0 + 300, MH_METEO_ISSUE_RESEAU, 0, -1);
	mh_meteo_note_issue(&b, T0 + 400, MH_METEO_ISSUE_RESEAU, 0, -1);
	CHECK(b.attente_jusqu == T0 + 520);
	json_t *js = mh_meteo_etat_vers_json(&b);
	mh_meteo_etat lu;
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.rejets == 2 && lu.sans_donnee == 1 && lu.echecs == 2 &&
	      lu.attente_jusqu == b.attente_jusqu && !strcmp(lu.motif, b.motif) && !lu.suspendue);
	CHECK(js && json_object_set_new(js, "en_trop", json_integer(1)) == 0 && !mh_meteo_etat_de_json(js, &lu) &&
	      lu.appels_jour == 0 && lu.motif[0] == 0);
	json_decref(js);
	js = mh_meteo_etat_vers_json(&s);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.suspendue && lu.refus_jour == 0 && lu.dernier_statut == 401);
	json_decref(js);
	CHECK(mh_meteo_etat_de_json(nullptr, &lu) && lu.appels_jour == 0);
	json_t *mauvais = json_pack("{s:i}", "jour", -1);
	CHECK(!mh_meteo_etat_de_json(mauvais, &lu));
	json_decref(mauvais);
	quota_source();
}

/* Décision du 18/12/2026 : une réponse 400 dit que la SOURCE refuse la demande (modèle ou variable
 * inconnus, position hors grille) ; ce n'est pas une panne : comptée à part, motif sans le texte de la
 * source, et AUCUNE attente qui double (nouvelle tentative au débit normal). Les autres codes : inchangés. */
/* Pause demandée par la source (429) : elle survit à l'extinction, au changement de réglage et à la
 * reprise ; elle ne vaut que pour l'hôte qui l'a demandée ; le compteur du jour n'est jamais perdu. */
static void pause_source(void)
{
	const char *A = "api.exemple.test", *B = "127.0.0.1:8080";
	mh_meteo_limites l = {.par_min = 600, .quota_jour = 10000, .alerte_pct = 80, .hote = A};
	const int64_t N = T0 + 3600; /* 01:00 UTC : tout l'essai tient dans le même jour */
	int64_t d = -1;
	mh_meteo_etat e = {0};
	for (int k = 0; k < 7; k++)
		mh_meteo_note_appel(&e, N - 70 + k * 10);
	mh_meteo_note_appel(&e, N);
	mh_meteo_note_issue_h(&e, N, MH_METEO_ISSUE_HTTP, 429, 25988, A);
	CHECK(e.appels_jour == 8 && e.refus_jour == 1 && e.limite_jusqu == N + 25988 && !strcmp(e.limite_hote, A));
	/* aucun appel permis avant 25 988 s */
	CHECK(mh_meteo_peut_appeler(&e, &l, N + 1, &d) == MH_METEO_LIMITE && d == 25987);
	CHECK(mh_meteo_peut_appeler(&e, &l, N + 25987, &d) == MH_METEO_LIMITE && d == 1);
	CHECK(mh_meteo_limite_active(&e, A, N + 25987) && !mh_meteo_limite_active(&e, A, N + 25988));
	mh_meteo_etat fini = e;
	CHECK(mh_meteo_peut_appeler(&fini, &l, N + 25988, &d) == MH_METEO_PEUT);
	/* pause finie : retirée de l'état, qui reprend la forme gardée d'avant (aucun champ nouveau) */
	CHECK(fini.limite_jusqu == 0 && fini.limite_hote[0] == 0);
	json_t *jf = mh_meteo_etat_vers_json(&fini);
	CHECK(jf && !json_object_get(jf, "limite_jusqu") && !json_object_get(jf, "limite_hote"));
	json_decref(jf);
	fini = e;
	CHECK(!mh_meteo_limite_borner(&fini, N + 25987) && fini.limite_jusqu == N + 25988);
	CHECK(mh_meteo_limite_borner(&fini, N + 25988) && fini.limite_jusqu == 0 && fini.limite_hote[0] == 0);
	CHECK(!mh_meteo_limite_borner(&fini, N + 25988));

	/* échéance fausse : 429 de 3 600 s reçu avec une horloge en avance de 400 jours, puis horloge remise.
	 * « Reprendre » et l'extinction ne lèvent pas une pause (voulu) : elle doit donc finir d'elle-même, au
	 * plus tard 24 h après */
	mh_meteo_etat av = {0};
	mh_meteo_note_appel(&av, N + 400 * 86400);
	mh_meteo_note_issue_h(&av, N + 400 * 86400, MH_METEO_ISSUE_HTTP, 429, 3600, A);
	mh_meteo_etat_reprendre(&av);
	mh_meteo_etat_garder_compteurs(&av);
	CHECK(av.limite_jusqu == N + 400 * 86400 + 3600);
	CHECK(mh_meteo_limite_borner(&av, N) && av.limite_jusqu == N + 86400 && !strcmp(av.limite_hote, A));
	CHECK(!mh_meteo_limite_borner(&av, N));
	CHECK(mh_meteo_peut_appeler(&av, &l, N + 86399, &d) == MH_METEO_LIMITE && d == 1);
	CHECK(mh_meteo_peut_appeler(&av, &l, N + 86400, &d) == MH_METEO_PEUT);
	/* même chose sans passer par la fonction de rangement : la décision borne elle-même */
	mh_meteo_etat av2 = {0};
	mh_meteo_note_issue_h(&av2, N + 400 * 86400, MH_METEO_ISSUE_HTTP, 429, 3600, A);
	CHECK(mh_meteo_peut_appeler(&av2, &l, N, &d) == MH_METEO_LIMITE && d == 86400 && av2.limite_jusqu == N + 86400 &&
	      av2.attente_jusqu == N + 86400);
	CHECK(mh_meteo_peut_appeler(&av2, &l, N + 30 * 86400, &d) == MH_METEO_PEUT);
	/* état gardé avec une échéance absurde : lu (le refuser arrêterait tout jusqu'à une reprise), puis borné */
	mh_meteo_etat ab;
	json_t *ja = mh_meteo_etat_vers_json(&e);
	CHECK(ja && json_object_set_new(ja, "limite_jusqu", json_integer(4000000000000000000)) == 0 &&
	      mh_meteo_etat_de_json(ja, &ab) && ab.limite_jusqu == 4000000000000000000);
	json_decref(ja);
	CHECK(mh_meteo_peut_appeler(&ab, &l, N + 1, &d) == MH_METEO_LIMITE && d == 86400 && ab.limite_jusqu == N + 1 + 86400);
	CHECK(mh_meteo_peut_appeler(&ab, &l, N + 1 + 86400, &d) == MH_METEO_PEUT && ab.appels_jour == 0);
	/* une panne à l'échéance fausse est bornée de même (elle, « Reprendre » la lève aussi) */
	mh_meteo_etat pf = {0};
	mh_meteo_note_issue_h(&pf, N + 400 * 86400, MH_METEO_ISSUE_HTTP, 503, -1, A);
	CHECK(mh_meteo_peut_appeler(&pf, &l, N, &d) == MH_METEO_ATTENTE_ECHEC && d == 86400 && pf.attente_jusqu == N + 86400);

	/* extinction (ou changement de module, de grille) : compteur du jour, refus, pause et suspension gardés ;
	 * tout le reste à zéro */
	mh_meteo_etat x = e;
	x.suspendue = true;
	x.derniere_ok = N - 500;
	x.rejets = 3;
	x.sans_donnee = 2;
	x.rejets_source = 4;
	x.rl_vu = N;
	x.rl_limite = 600;
	x.rl_restant = 0;
	x.rl_reset = N + 50;
	x.exec_lu = N;
	x.exec_vu = N;
	x.exec_statut = 200;
	x.exec = (mh_meteo_execution){.init = N - 7200, .dispo = N - 3600, .intervalle = 3600};
	mh_meteo_etat_garder_compteurs(&x);
	CHECK(x.jour == e.jour && x.appels_jour == 8 && x.refus_jour == 1 && x.limite_jusqu == N + 25988 &&
	      !strcmp(x.limite_hote, A) && x.suspendue);
	CHECK(x.dernier_appel == 0 && x.attente_jusqu == 0 && x.attente_s == 0 && x.echecs == 0 && x.derniere_ok == 0 &&
	      x.derniere_reponse == 0 && x.dernier_statut == 0 && x.rejets == 0 && x.sans_donnee == 0 &&
	      x.rejets_source == 0 && x.motif[0] == 0 && x.rl_vu == 0 && x.rl_limite == 0 && x.rl_restant == -1 &&
	      x.rl_reset == 0 && x.exec_lu == 0 && x.exec_vu == 0 && x.exec_statut == 0 && x.exec.init == 0);
	/* éteint puis rallumé : toujours aucun appel, et le compteur n'a pas bougé */
	x.suspendue = false;
	CHECK(mh_meteo_peut_appeler(&x, &l, N + 100, &d) == MH_METEO_LIMITE && d == 25888 && x.appels_jour == 8);
	/* le quota du jour passe avant : un compteur gardé arrête encore les appels */
	mh_meteo_limites l8 = {.par_min = 600, .quota_jour = 8, .alerte_pct = 80, .hote = B};
	CHECK(mh_meteo_peut_appeler(&x, &l8, N + 100, &d) == MH_METEO_QUOTA);

	/* reprise (ou changement d'un réglage) : suspension et attente de panne levées, pause 429 gardée */
	mh_meteo_etat r = e;
	r.suspendue = true;
	mh_meteo_etat_reprendre(&r);
	CHECK(!r.suspendue && r.echecs == 0 && r.attente_jusqu == 0 && r.attente_s == 0 && r.limite_jusqu == N + 25988 &&
	      r.appels_jour == 8 && r.refus_jour == 1);
	CHECK(mh_meteo_peut_appeler(&r, &l, N + 5000, &d) == MH_METEO_LIMITE && d == 20988);

	/* la pause appartient à l'hôte qui l'a demandée : un autre hôte n'est pas retenu, le compteur reste ;
	 * revenir au premier hôte retrouve la pause (pas de levée par un aller-retour) */
	mh_meteo_limites lb = l;
	lb.hote = B;
	mh_meteo_etat h = r;
	CHECK(mh_meteo_peut_appeler(&h, &lb, N + 5000, &d) == MH_METEO_PEUT && h.appels_jour == 8);
	mh_meteo_note_appel(&h, N + 5000);
	mh_meteo_note_issue_h(&h, N + 5000, MH_METEO_ISSUE_OK, 200, -1, B);
	CHECK(h.appels_jour == 9 && h.limite_jusqu == N + 25988 && !strcmp(h.limite_hote, A));
	CHECK(mh_meteo_peut_appeler(&h, &l, N + 5100, &d) == MH_METEO_LIMITE && d == 20888);
	/* hôte inconnu (nul ou vide) : la pause s'applique */
	lb.hote = nullptr;
	CHECK(mh_meteo_peut_appeler(&h, &lb, N + 5100, &d) == MH_METEO_LIMITE);
	lb.hote = "";
	CHECK(mh_meteo_peut_appeler(&h, &lb, N + 5100, &d) == MH_METEO_LIMITE);
	/* le même hôte répond de nouveau (après la pause) : elle est finie */
	mh_meteo_note_issue_h(&h, N + 26000, MH_METEO_ISSUE_OK, 200, -1, A);
	CHECK(h.limite_jusqu == 0 && h.limite_hote[0] == 0);

	/* une seule place : le 429 d'un AUTRE hôte pendant la pause du premier ne l'efface pas. La plus longue
	 * des deux est gardée, pour tout hôte */
	mh_meteo_limites la = l;
	lb.hote = B;
	mh_meteo_etat u = e; /* pause de A jusqu'à N + 25 988 */
	mh_meteo_etat_reprendre(&u); /* le changement d'adresse lève l'attente de panne, pas la pause */
	CHECK(mh_meteo_peut_appeler(&u, &lb, N + 100, &d) == MH_METEO_PEUT);
	mh_meteo_note_appel(&u, N + 100);
	mh_meteo_note_issue_h(&u, N + 100, MH_METEO_ISSUE_HTTP, 429, 60, B);
	CHECK(u.limite_jusqu == N + 25988 && u.limite_hote[0] == 0 && u.refus_jour == 2);
	CHECK(mh_meteo_peut_appeler(&u, &la, N + 700, &d) == MH_METEO_LIMITE && d == 25288);
	CHECK(mh_meteo_peut_appeler(&u, &lb, N + 700, &d) == MH_METEO_LIMITE && d == 25288);
	/* dans l'autre sens (la seconde pause est la plus longue) : elle l'emporte, pour tout hôte */
	mh_meteo_etat u2 = {0};
	mh_meteo_note_issue_h(&u2, N, MH_METEO_ISSUE_HTTP, 429, 60, A);
	mh_meteo_note_issue_h(&u2, N + 10, MH_METEO_ISSUE_HTTP, 429, 3600, B);
	CHECK(u2.limite_jusqu == N + 3610 && u2.limite_hote[0] == 0);
	CHECK(mh_meteo_peut_appeler(&u2, &la, N + 3609, &d) == MH_METEO_LIMITE && d == 1);
	/* première pause FINIE : la nouvelle la remplace et n'appartient qu'à son hôte */
	mh_meteo_etat u3 = {0};
	mh_meteo_note_issue_h(&u3, N, MH_METEO_ISSUE_HTTP, 429, 60, A);
	mh_meteo_note_issue_h(&u3, N + 60, MH_METEO_ISSUE_HTTP, 429, 3600, B);
	CHECK(u3.limite_jusqu == N + 3660 && !strcmp(u3.limite_hote, B));
	CHECK(mh_meteo_limite_active(&u3, B, N + 100) && !mh_meteo_limite_active(&u3, A, N + 100));
	/* même hôte : la dernière demande de la source remplace la précédente */
	mh_meteo_note_issue_h(&u3, N + 70, MH_METEO_ISSUE_HTTP, 429, 120, B);
	CHECK(u3.limite_jusqu == N + 190 && !strcmp(u3.limite_hote, B));

	/* Retry-After au-dessus de 24 h : compté comme 24 h ; 429 sans Retry-After : l'attente croissante (60 s)
	 * devient la pause, gardée elle aussi */
	mh_meteo_etat g = {0};
	mh_meteo_note_issue_h(&g, N, MH_METEO_ISSUE_HTTP, 429, 90000, A);
	CHECK(g.limite_jusqu == N + 86400 && g.attente_jusqu == N + 86400);
	mh_meteo_etat s = {0};
	mh_meteo_note_issue_h(&s, N, MH_METEO_ISSUE_HTTP, 429, -1, A);
	CHECK(s.limite_jusqu == N + 60 && !strcmp(s.limite_hote, A));
	mh_meteo_etat_garder_compteurs(&s);
	CHECK(mh_meteo_peut_appeler(&s, &l, N + 59, &d) == MH_METEO_LIMITE && d == 1);
	/* une panne (503) ne pose aucune pause de la source : elle tombe à l'extinction comme avant */
	mh_meteo_etat p = {0};
	mh_meteo_note_issue_h(&p, N, MH_METEO_ISSUE_HTTP, 503, -1, A);
	CHECK(p.limite_jusqu == 0 && p.attente_jusqu == N + 60 && mh_meteo_peut_appeler(&p, &l, N + 1, &d) == MH_METEO_ATTENTE_ECHEC);
	/* sans hôte donné (ancien appel) : la pause vaut pour tout hôte */
	mh_meteo_etat n = {0};
	mh_meteo_note_issue(&n, N, MH_METEO_ISSUE_HTTP, 429, 500);
	CHECK(n.limite_jusqu == N + 500 && n.limite_hote[0] == 0 && mh_meteo_peut_appeler(&n, &l, N + 1, &d) == MH_METEO_LIMITE);

	/* état gardé : aller-retour avec la pause */
	mh_meteo_etat lu;
	json_t *js = mh_meteo_etat_vers_json(&e);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.limite_jusqu == N + 25988 && !strcmp(lu.limite_hote, A) &&
	      lu.appels_jour == 8 && lu.refus_jour == 1);
	/* à moitié ou de travers : refusé (lecture stricte) */
	CHECK(js && json_object_del(js, "limite_hote") == 0 && !mh_meteo_etat_de_json(js, &lu) && lu.appels_jour == 0);
	CHECK(js && json_object_set_new(js, "limite_hote", json_integer(3)) == 0 && !mh_meteo_etat_de_json(js, &lu));
	CHECK(js && json_object_set_new(js, "limite_hote", json_string(A)) == 0 &&
	      json_object_set_new(js, "limite_jusqu", json_integer(-5)) == 0 && !mh_meteo_etat_de_json(js, &lu));
	json_decref(js);
	/* sans pause : la forme gardée est celle d'avant (aucun champ nouveau) */
	mh_meteo_etat z = {0};
	mh_meteo_note_appel(&z, N);
	js = mh_meteo_etat_vers_json(&z);
	CHECK(js && !json_object_get(js, "limite_jusqu") && !json_object_get(js, "limite_hote"));
	json_decref(js);
	/* état écrit par la version d'avant (sans le champ nouveau) : relu sans erreur, compteur compris */
	const char *ancien = "{\"jour\": 20800, \"appels_jour\": 17, \"refus_jour\": 2, \"dernier_appel\": 1797206400,"
			     " \"attente_jusqu\": 1797210000, \"attente_s\": 60, \"echecs\": 1, \"suspendue\": false,"
			     " \"derniere_ok\": 1797200000, \"derniere_reponse\": 1797206400, \"dernier_statut\": 429,"
			     " \"rejets\": 0, \"sans_donnee\": 0, \"motif\": \"limite de la source atteinte (429)\","
			     " \"rl_vu\": 0, \"rl_limite\": 0, \"rl_restant\": -1, \"rl_reset\": 0, \"rejets_source\": 0}";
	js = json_loads(ancien, 0, nullptr);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.appels_jour == 17 && lu.refus_jour == 2 && lu.limite_jusqu == 0 &&
	      lu.limite_hote[0] == 0 && lu.attente_jusqu == 1797210000);
	json_decref(js);

	/* état illisible (abîmé, ou écrit par une autre version) : avant une reprise, on sauve le compteur du jour
	 * et la pause quand ils sont lisibles ; le reste revient à zéro */
	js = mh_meteo_etat_vers_json(&e);
	CHECK(js && json_object_set_new(js, "champ_d_une_autre_version", json_true()) == 0 &&
	      json_object_set_new(js, "echecs", json_string("abîmé")) == 0 && !mh_meteo_etat_de_json(js, &lu) &&
	      lu.appels_jour == 0);
	CHECK(js && mh_meteo_etat_sauver_compteurs(js, &lu) && lu.jour == e.jour && lu.appels_jour == 8 && lu.refus_jour == 1 &&
	      lu.limite_jusqu == N + 25988 && !strcmp(lu.limite_hote, A) && lu.echecs == 0 && lu.attente_jusqu == 0 &&
	      !lu.suspendue && lu.rl_restant == -1);
	/* pause lisible mais hôte abîmé : gardée pour tout hôte ; refus illisibles : zéro */
	CHECK(js && json_object_set_new(js, "limite_hote", json_integer(3)) == 0 &&
	      json_object_set_new(js, "refus_jour", json_string("x")) == 0 && mh_meteo_etat_sauver_compteurs(js, &lu) &&
	      lu.appels_jour == 8 && lu.refus_jour == 0 && lu.limite_jusqu == N + 25988 && lu.limite_hote[0] == 0);
	/* compteur du jour lui-même illisible : rien à sauver, tout à zéro */
	CHECK(js && json_object_set_new(js, "appels_jour", json_integer(-1)) == 0 && !mh_meteo_etat_sauver_compteurs(js, &lu) &&
	      lu.jour == 0 && lu.appels_jour == 0 && lu.limite_jusqu == 0);
	json_decref(js);
	js = json_loads("[1, 2]", 0, nullptr);
	CHECK(js && !mh_meteo_etat_sauver_compteurs(js, &lu) && !mh_meteo_etat_sauver_compteurs(nullptr, &lu));
	json_decref(js);

	/* hôte d'une adresse ou d'un gabarit : « hôte:port » sous une forme unique (minuscules, point final retiré,
	 * port toujours écrit) : écrire autrement l'adresse du même serveur ne fait pas tomber la pause */
	char hh[MH_METEO_HOTE_MAX + 1], h2[MH_METEO_HOTE_MAX + 1];
	CHECK(mh_meteo_url_hote("https://API.Exemple.test/v1/forecast?latitude={lat}&longitude={lon}", hh, sizeof hh) &&
	      !strcmp(hh, "api.exemple.test:443"));
	CHECK(mh_meteo_url_hote("http://127.0.0.1:8080/v1/forecast?latitude={lat}", hh, sizeof hh) && !strcmp(hh, "127.0.0.1:8080"));
	CHECK(mh_meteo_url_hote("http://hote.test?x=1", hh, sizeof hh) && !strcmp(hh, "hote.test:80"));
	CHECK(mh_meteo_url_hote("http://hote.test", hh, sizeof hh) && !strcmp(hh, "hote.test:80"));
	static const char *const memes[] = {"https://api.exemple.test:443/v1", "https://api.exemple.test./v1",
					    "https://api.exemple.test.:443/v1", "HTTPS://Api.Exemple.Test:0443/v1",
					    "https://api.exemple.test:/v1", "https://api.exemple.test#x"};
	CHECK(mh_meteo_url_hote("https://api.exemple.test/v1", hh, sizeof hh));
	for (size_t i = 0; i < sizeof memes / sizeof *memes; i++)
		CHECK(mh_meteo_url_hote(memes[i], h2, sizeof h2) && !strcmp(h2, hh));
	/* … et la pause posée sous une écriture vaut sous l'autre */
	mh_meteo_etat ec = {0};
	mh_meteo_limites lc = l;
	mh_meteo_note_issue_h(&ec, N, MH_METEO_ISSUE_HTTP, 429, 25988, hh);
	CHECK(mh_meteo_url_hote("https://api.exemple.test.:443/v1", h2, sizeof h2));
	lc.hote = h2;
	CHECK(mh_meteo_peut_appeler(&ec, &lc, N + 3600, &d) == MH_METEO_LIMITE && d == 22388);
	/* un autre port, ou http au lieu de https, est un autre serveur */
	CHECK(mh_meteo_url_hote("https://api.exemple.test:8443/v1", h2, sizeof h2) && !strcmp(h2, "api.exemple.test:8443"));
	CHECK(mh_meteo_url_hote("http://api.exemple.test/v1", h2, sizeof h2) && !strcmp(h2, "api.exemple.test:80"));
	CHECK(mh_meteo_url_hote("http://127.0.0.1:80/", h2, sizeof h2) && !strcmp(h2, "127.0.0.1:80"));
	CHECK(mh_meteo_url_hote("http://[::1]/x", h2, sizeof h2) && !strcmp(h2, "[::1]:80"));
	CHECK(mh_meteo_url_hote("https://[2001:DB8::1]:8443/x", h2, sizeof h2) && !strcmp(h2, "[2001:db8::1]:8443"));
	/* port ou nom de travers : aucun hôte rendu (la pause vaut alors pour tout hôte) */
	static const char *const faux[] = {"ftp://hote.test/",     "http://hote.test:abc/", "http://hote.test:0/",
					   "http://hote.test:65536/", "http://a:1:2/",       "http://[::1/",
					   "http://[::1]x/",       "http://./",             "http://:80/",
					   "http://hote.test:99999999999999999999/"};
	for (size_t i = 0; i < sizeof faux / sizeof *faux; i++)
		CHECK(!mh_meteo_url_hote(faux[i], h2, sizeof h2) && h2[0] == 0);
	CHECK(mh_meteo_url_hote("http://hote.test:65535/", h2, sizeof h2) && !strcmp(h2, "hote.test:65535"));
	CHECK(!mh_meteo_url_hote("", hh, sizeof hh) && hh[0] == 0 && !mh_meteo_url_hote(nullptr, hh, sizeof hh));
	CHECK(!mh_meteo_url_hote("hote.test/chemin", hh, sizeof hh) && !mh_meteo_url_hote("http:///chemin", hh, sizeof hh));
	CHECK(!mh_meteo_url_hote("http://moi:secret@hote.test/", hh, sizeof hh) && hh[0] == 0);
	CHECK(!mh_meteo_url_hote("http://{lat}.test/", hh, sizeof hh));
	char court[8];
	CHECK(!mh_meteo_url_hote("http://un-hote-trop-long.test/", court, sizeof court) && court[0] == 0);
}

static void rejet_source(void)
{
	mh_meteo_limites l = {.par_min = 1, .quota_jour = 100, .alerte_pct = 80};
	int64_t d;
	mh_meteo_etat e = {0};
	for (int k = 0; k < 5; k++) {
		int64_t t = T0 + k * 60;
		CHECK(mh_meteo_peut_appeler(&e, &l, t, &d) == MH_METEO_PEUT); /* jamais d'attente d'échec */
		mh_meteo_note_appel(&e, t);
		mh_meteo_note_issue(&e, t, MH_METEO_ISSUE_HTTP, 400, -1);
		CHECK(e.rejets_source == (uint32_t)k + 1 && e.echecs == 0 && e.attente_jusqu == 0 && e.attente_s == 0);
		CHECK(e.dernier_statut == 400 && !e.suspendue && e.refus_jour == 0 && e.rejets == 0);
		CHECK(strstr(e.motif, "rejetée par la source") && strstr(e.motif, "400"));
		/* le débit réglé reste la seule limite : pas de second appel avant 60 s */
		CHECK(mh_meteo_peut_appeler(&e, &l, t + 30, &d) == MH_METEO_ATTENTE_DEBIT && d == 30);
	}
	/* un 400 après des pannes : la source répond, l'attente de panne est levée */
	mh_meteo_etat p = {0};
	mh_meteo_note_issue(&p, T0, MH_METEO_ISSUE_HTTP, 503, -1);
	mh_meteo_note_issue(&p, T0 + 60, MH_METEO_ISSUE_HTTP, 400, -1);
	CHECK(p.echecs == 0 && p.attente_jusqu == 0 && p.rejets_source == 1);
	/* les autres codes restent comme avant : 404, 500, 503 doublent l'attente */
	int codes[] = {404, 500, 503, 422};
	for (size_t k = 0; k < sizeof codes / sizeof *codes; k++) {
		mh_meteo_etat a = {0};
		mh_meteo_note_issue(&a, T0, MH_METEO_ISSUE_HTTP, codes[k], -1);
		mh_meteo_note_issue(&a, T0 + 60, MH_METEO_ISSUE_HTTP, codes[k], -1);
		CHECK(a.echecs == 2 && a.attente_s == 120 && a.rejets_source == 0);
	}
	/* retour à la normale */
	mh_meteo_note_issue(&e, T0 + 600, MH_METEO_ISSUE_OK, 200, -1);
	CHECK(e.dernier_statut == 200 && e.motif[0] == 0 && e.rejets_source == 5);
	/* état gardé : aller-retour ; un état d'avant (sans le champ) se lit encore, à zéro */
	mh_meteo_etat lu;
	json_t *js = mh_meteo_etat_vers_json(&e);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.rejets_source == 5);
	CHECK(js && json_object_del(js, "rejets_source") == 0 && mh_meteo_etat_de_json(js, &lu) && lu.rejets_source == 0 &&
	      lu.appels_jour == e.appels_jour);
	CHECK(js && json_object_set_new(js, "rejets_source", json_integer(-1)) == 0 && !mh_meteo_etat_de_json(js, &lu));
	CHECK(js && json_object_set_new(js, "rejets_source", json_string("2")) == 0 && !mh_meteo_etat_de_json(js, &lu));
	json_decref(js);
}

/* ---- Analyseur Open-Meteo ------------------------------------------------------------------------ */

/* Trouvé par le fuzz : un gabarit de 1 023 caractères était accepté avec la cellule 0/0, mais refusé une
 * fois rempli avec une vraie position (« -48.90 »). Il est maintenant refusé dès l'enregistrement. */
static void gabarit_limite(void)
{
	char g[1100] = "https://exemple.invalid/";
	size_t n = strlen(g);
	while (n < 1007)
		g[n++] = 'a';
	g[n] = 0;
	snprintf(g + n, sizeof g - n, "?a={lat}&b={lon}");
	char err[200];
	CHECK(strlen(g) <= 1024);
	mh_meteo_cellule c = {.lat_cd = -8900, .lon_cd = -17900, .pas_cd = 10};
	char u[1200];
	bool ok = mh_meteo_gabarit_ok(g, err, sizeof err);
	CHECK(!ok || (mh_meteo_gabarit_remplir(g, &c, u, sizeof u) == 0 && mh_meteo_url_ok(u)));
}

/* Accolade {date6} (Météo-France) : adresse sans position, instant « maintenant moins 720 s » arrondi à 6 minutes. */
static void gabarit_date6(void)
{
	char err[200], u[300];
	mh_meteo_cellule c = {.lat_cd = 4890, .lon_cd = 240, .pas_cd = 10};
	CHECK(mh_meteo_gabarit_ok("https://exemple.invalid/p?date={date6}&format=json", err, sizeof err));
	CHECK(mh_meteo_gabarit_partage("https://exemple.invalid/p?date={date6}&format=json"));
	CHECK(mh_meteo_gabarit_ok("https://exemple.invalid/p?lat={lat}&lon={lon}&date={date6}", err, sizeof err));
	CHECK(!mh_meteo_gabarit_partage("https://exemple.invalid/p?lat={lat}&lon={lon}&date={date6}"));
	CHECK(!mh_meteo_gabarit_partage("https://exemple.invalid/p?lat={lat}&lon={lon}"));
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?lat={lat}&date={date6}", err, sizeof err)); /* {lat} sans {lon} */
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?lon={lon}&date={date6}", err, sizeof err));
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?format=json", err, sizeof err));
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?d={date6}&e={date6}", err, sizeof err));
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?d={date7}", err, sizeof err));
	CHECK(!mh_meteo_gabarit_ok("https://exemple.invalid/p?d={date6", err, sizeof err));
	/* 2026-12-16T10:30:25Z = 1797 ... : on prend T0 (minuit) + 10 h 30 min 25 s */
	int64_t maintenant = T0 + 2 * 86400 + 10 * 3600 + 30 * 60 + 25; /* 2026-12-16T10:30:25Z */
	CHECK(mh_meteo_gabarit_remplir_t("https://exemple.invalid/p?date={date6}&format=json", &c, maintenant, u, sizeof u) == 0 &&
	      !strcmp(u, "https://exemple.invalid/p?date=2026-12-16T10:18:00Z&format=json")); /* 10:18:25 → 10:18 */
	CHECK(mh_meteo_gabarit_remplir_t("https://exemple.invalid/p?date={date6}", &c, T0 + 2 * 86400 + 10 * 3600 + 29 * 60, u, sizeof u) == 0 &&
	      !strcmp(u, "https://exemple.invalid/p?date=2026-12-16T10:12:00Z")); /* 10:17 → 10:12 */
	CHECK(mh_meteo_gabarit_remplir_t("https://exemple.invalid/p?date={date6}", &c, T0 + 720, u, sizeof u) == 0 &&
	      !strcmp(u, "https://exemple.invalid/p?date=2026-12-14T00:00:00Z"));
	/* sans instant, un gabarit à {date6} n'est pas rempli ; sans {date6} l'ancien remplissage est inchangé */
	CHECK(mh_meteo_gabarit_remplir("https://exemple.invalid/p?date={date6}", &c, u, sizeof u) != 0);
	CHECK(mh_meteo_gabarit_remplir("https://exemple.invalid/p?a={lat}&b={lon}", &c, u, sizeof u) == 0 &&
	      !strcmp(u, "https://exemple.invalid/p?a=48.90&b=2.40"));
	CHECK(mh_meteo_gabarit_remplir_t("https://exemple.invalid/p?a={lat}&b={lon}", &c, maintenant, u, sizeof u) == 0 &&
	      !strcmp(u, "https://exemple.invalid/p?a=48.90&b=2.40"));
	/* trop long : refusé, jamais tronqué */
	CHECK(mh_meteo_gabarit_remplir_t("https://exemple.invalid/p?date={date6}", &c, maintenant, u, 30) != 0);
}

static void om_valides(void)
{
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	CHECK(om != nullptr);
	if (!om)
		return;
	int64_t now = T0 + 5 * 86400;
	int exacts = 0;
	for (int k = 0; k < 100; k++) {
		double p = 300.0 + (double)(alea() % 80000) / 100.0, t = -90.0 + (double)(alea() % 15000) / 100.0,
		       h = (double)(alea() % 10001) / 100.0;
		int sans = k % 4; /* 0 : toutes ; 1 : sans pression ; 2 : sans humidité ; 3 : sans température */
		int off = (k % 5 == 0) ? 3600 : (k % 5 == 1 ? -7200 : 0);
		int64_t tv = T0 + 86400 * (int64_t)(k % 4) + 3600 * (int64_t)(k % 24);
		char heure[24];
		/* l'heure locale = UTC + décalage */
		int64_t loc = tv + off;
		int64_t jours = loc / 86400, sec = loc % 86400;
		/* jours depuis 1970 vers la date : on part de T0 (14/12/2026) et on retranche */
		int64_t dj = jours - T0 / 86400;
		snprintf(heure, sizeof heure, "2026-12-%02lld", (long long)(14 + dj));
		char tx[48];
		snprintf(tx, sizeof tx, "%sT%02lld:%02lld", heure, (long long)(sec / 3600), (long long)((sec % 3600) / 60));
		char corps[900], champs[300] = "";
		size_t w = 0;
		if (sans != 1)
			w += (size_t)snprintf(champs + w, sizeof champs - w, ",\"surface_pressure\":%.2f", p);
		if (sans != 3)
			w += (size_t)snprintf(champs + w, sizeof champs - w, ",\"temperature_2m\":%.2f", t);
		if (sans != 2)
			w += (size_t)snprintf(champs + w, sizeof champs - w, ",\"relative_humidity_2m\":%.2f", h);
		bool unix_t = k % 7 == 0;
		char tm[64];
		if (unix_t)
			snprintf(tm, sizeof tm, "%lld", (long long)tv);
		else
			snprintf(tm, sizeof tm, "\"%s\"", tx);
		snprintf(corps, sizeof corps,
			 "{\"latitude\":48.9,\"longitude\":2.4,\"utc_offset_seconds\":%d,\"timezone\":\"GMT\",\"elevation\":%d.0,"
			 "\"current_units\":{\"time\":\"iso8601\"},\"current\":{\"time\":%s,\"interval\":900%s}}",
			 unix_t ? 0 : off, 20 + k, tm, champs);
		mh_meteo_obs o;
		char err[100];
		mh_meteo_an r = om->analyser(corps, strlen(corps), now, &o, err, sizeof err);
		bool ok = r == MH_METEO_AN_OK && o.t_valid == tv && o.a_p == (sans != 1) && o.a_t == (sans != 3) &&
			  o.a_rh == (sans != 2) && o.a_h && fabs(o.h_ref_m - (20.0 + k)) < 1e-9;
		if (ok && o.a_p)
			ok = fabs(o.p_hpa - atof(strstr(corps, "\"surface_pressure\":") + 19)) < 1e-9;
		if (ok && o.a_t)
			ok = fabs(o.t_c - atof(strstr(corps, "\"temperature_2m\":") + 17)) < 1e-9;
		if (ok && o.a_rh)
			ok = fabs(o.rh_pct - atof(strstr(corps, "\"relative_humidity_2m\":") + 23)) < 1e-9;
		exacts += ok;
		if (!ok)
			fprintf(stderr, "valide %d : %d %s\n", k, (int)r, corps);
	}
	CHECK(exacts == 100);
	/* valeurs précises et nulles */
	mh_meteo_obs o;
	char err[100];
	const char *c1 = "{\"elevation\":38.0,\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1013.2,"
			 "\"temperature_2m\":null,\"relative_humidity_2m\":81}}";
	CHECK(om->analyser(c1, strlen(c1), now, &o, err, sizeof err) == MH_METEO_AN_OK && o.a_p && o.p_hpa == 1013.2 &&
	      !o.a_t && o.a_rh && o.rh_pct == 81 && o.t_valid == T0 + 2 * 86400 + 10 * 3600 && o.a_h && o.h_ref_m == 38.0);
	/* altitude absurde : ignorée, la réponse reste valable */
	const char *c2 = "{\"elevation\":99999,\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1000}}";
	CHECK(om->analyser(c2, strlen(c2), now, &o, err, sizeof err) == MH_METEO_AN_OK && !o.a_h);
	/* bornes exactes permises */
	const char *c3 = "{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":300,\"temperature_2m\":-90,"
			 "\"relative_humidity_2m\":0}}";
	CHECK(om->analyser(c3, strlen(c3), now, &o, err, sizeof err) == MH_METEO_AN_OK && o.p_hpa == 300 && o.t_c == -90);
	const char *c4 = "{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1100,\"temperature_2m\":60,"
			 "\"relative_humidity_2m\":100}}";
	CHECK(om->analyser(c4, strlen(c4), now, &o, err, sizeof err) == MH_METEO_AN_OK && o.p_hpa == 1100 && o.rh_pct == 100);
	/* forme « hourly » (celle de l'exemple de la doc) : dernière heure passée portant une grandeur */
	const char *h1 = "{\"utc_offset_seconds\":0,\"elevation\":44.8,\"hourly\":{\"time\":[\"2026-12-16T08:00\","
			 "\"2026-12-16T09:00\",\"2026-12-16T10:00\",\"2026-12-16T11:00\"],\"surface_pressure\":"
			 "[1001.5,1002.5,null,1003.5],\"temperature_2m\":[5,6,7,8]}}";
	CHECK(om->analyser(h1, strlen(h1), T0 + 2 * 86400 + 10 * 3600 + 1800, &o, err, sizeof err) == MH_METEO_AN_OK &&
	      o.t_valid == T0 + 2 * 86400 + 10 * 3600 && !o.a_p && o.a_t && o.t_c == 7 && o.a_h && o.h_ref_m == 44.8);
	/* heure à venir ignorée : on retombe sur la dernière heure passée */
	CHECK(om->analyser(h1, strlen(h1), T0 + 2 * 86400 + 9 * 3600 + 1800, &o, err, sizeof err) == MH_METEO_AN_OK &&
	      o.t_valid == T0 + 2 * 86400 + 9 * 3600 && o.a_p && o.p_hpa == 1002.5 && o.t_c == 6);
	/* erreur 400 de la doc : rejetée, la raison n'est pas reprise */
	const char *e1 = "{\"error\": true, \"reason\": \"Cannot initialize WeatherVariable from invalid String value\"}";
	CHECK(om->analyser(e1, strlen(e1), now, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !strstr(err, "Cannot"));
}

/* Réponses RÉELLES d'Open-Meteo (Open-Meteo.com, CC BY 4.0), reçues le 16/12/2026 pour un point générique
 * 48,9 N / 2,3 E : tests/donnees/openmeteo_reel_1.json (200) et openmeteo_reel_400.json (400). */
static char *lire_fichier(const char *chemin, size_t *n)
{
	FILE *f = fopen(chemin, "rb");
	if (!f)
		return nullptr;
	char *b = malloc(65536);
	if (!b) {
		fclose(f);
		return nullptr;
	}
	*n = fread(b, 1, 65535, f);
	b[*n] = 0;
	fclose(f);
	return b;
}

static void om_reel(void)
{
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	size_t n1 = 0, n4 = 0;
	char *r1 = lire_fichier("tests/donnees/openmeteo_reel_1.json", &n1);
	char *r4 = lire_fichier("tests/donnees/openmeteo_reel_400.json", &n4);
	CHECK(om && r1 && n1 > 500 && r4 && n4 > 50);
	if (!om || !r1 || !r4) {
		free(r1);
		free(r4);
		return;
	}
	mh_meteo_obs o;
	char err[96];
	const int64_t jour = 1797379200; /* 2026-12-16T00:00 UTC */
	/* 13:57:48 UTC : la dernière heure passée est 13:00 (surface_pressure 1015,2 ; T 10,7 ; HR 75 ; altitude du modèle 36) */
	CHECK(om->analyser(r1, n1, 1797429468, &o, err, sizeof err) == MH_METEO_AN_OK && o.t_valid == jour + 13 * 3600);
	CHECK(o.a_p && o.p_hpa == 1015.2 && o.a_t && o.t_c == 10.7 && o.a_rh && o.rh_pct == 75 && o.a_h && o.h_ref_m == 36.0);
	CHECK(o.p_derivee && !o.choix.present);
	/* 00:30 : première heure du jour */
	CHECK(om->analyser(r1, n1, jour + 1800, &o, err, sizeof err) == MH_METEO_AN_OK && o.t_valid == jour && o.a_p && o.a_t);
	/* avant la première heure : rien d'inventé */
	CHECK(om->analyser(r1, n1, jour - 3600, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE);
	/* l'erreur 400 réelle : rejetée, la raison (qui cite la variable) n'est pas reprise */
	o = (mh_meteo_obs){.a_p = true, .p_hpa = 999};
	CHECK(om->analyser(r4, n4, 1797429468, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !o.a_p && o.p_hpa == 0);
	CHECK(!strstr(err, "tempeture") && !strstr(err, "Cannot") && !strstr(err, "Surface"));
	/* réponse réelle tronquée à chaque longueur : jamais de valeur, jamais de plantage */
	size_t acceptes = 0;
	for (size_t k = 0; k < n1; k++) {
		mh_meteo_an a = om->analyser(r1, k, 1797429468, &o, err, sizeof err);
		acceptes += a == MH_METEO_AN_OK;
		CHECK(a != MH_METEO_AN_OK || o.t_valid > 0);
	}
	CHECK(acceptes == 0);
	free(r1);
	free(r4);
}

/* Réponses RÉELLES d'un serveur Open-Meteo 1.9.0 installé à côté du hub (option « serveur météo local »,
 * docs/exploitation/meteo-serveur-local.md), enregistrées le 18/12/2026 à 21:26:28 UTC, modèle ecmwf_ifs025
 * (données Open-Meteo.com, CC BY 4.0), cellule 48,90 N / 2,40 E : forme « hourly », bloc « current »,
 * valeurs nulles hors de la zone synchronisée, erreurs 400 (modèle inconnu, position hors de la grille). */
static void om_local(void)
{
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	const char *noms[] = {"tests/donnees/openmeteo_local_hourly.json", "tests/donnees/openmeteo_local_current.json",
			      "tests/donnees/openmeteo_local_hors_zone.json", "tests/donnees/openmeteo_local_400_modele.json",
			      "tests/donnees/openmeteo_local_400_hors_grille.json"};
	char *r[5] = {nullptr};
	size_t n[5] = {0};
	bool lus = om != nullptr;
	for (size_t k = 0; k < 5; k++) {
		r[k] = lire_fichier(noms[k], &n[k]);
		lus = lus && r[k] && n[k] > 20;
	}
	CHECK(lus);
	if (lus) {
		mh_meteo_obs o;
		char err[96];
		const int64_t enr = 1797629188;    /* 2026-12-18T21:26:28 UTC */
		const int64_t h21 = 1797627600;    /* 2026-12-18T21:00 UTC */
		/* dernière heure passée : 21:00 (991,0 hPa ; 7,3 °C ; 94 % ; altitude du MNT du serveur 56 m) */
		CHECK(om->analyser(r[0], n[0], enr, &o, err, sizeof err) == MH_METEO_AN_OK && o.t_valid == h21);
		CHECK(o.a_p && o.p_hpa == 991.0 && o.a_t && o.t_c == 7.3 && o.a_rh && o.rh_pct == 94 && o.a_h &&
		      o.h_ref_m == 56.0 && o.p_derivee);
		/* 20:59 : l'heure 21:00 est encore à venir, on prend 20:00 */
		CHECK(om->analyser(r[0], n[0], h21 - 60, &o, err, sizeof err) == MH_METEO_AN_OK && o.t_valid == h21 - 3600 &&
		      o.p_hpa == 991.3 && o.t_c == 7.8 && o.rh_pct == 93);
		/* avant la première heure (18:00) : rien d'inventé */
		CHECK(om->analyser(r[0], n[0], h21 - 3 * 3600 - 1, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE);
		/* bloc « current » au quart d'heure (21:15) */
		CHECK(om->analyser(r[1], n[1], enr, &o, err, sizeof err) == MH_METEO_AN_OK && o.t_valid == h21 + 900 &&
		      o.p_hpa == 990.9 && o.t_c == 7.3 && o.rh_pct == 94 && o.h_ref_m == 56.0);
		/* hors de la zone synchronisée : toutes les valeurs nulles, pas de donnée */
		CHECK(om->analyser(r[2], n[2], enr, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE && !o.a_p);
		/* erreurs 400 : rejetées, la raison n'est pas reprise */
		CHECK(om->analyser(r[3], n[3], enr, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !strstr(err, "inconnu_xyz"));
		CHECK(om->analyser(r[4], n[4], enr, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !strstr(err, "location"));
		/* réponse tronquée à chaque longueur : jamais de valeur */
		size_t acceptes = 0;
		for (size_t k = 0; k < n[0]; k++)
			acceptes += om->analyser(r[0], k, enr, &o, err, sizeof err) == MH_METEO_AN_OK;
		CHECK(acceptes == 0);
	}
	for (size_t k = 0; k < 5; k++)
		free(r[k]);
}

/* Réglage gardé, tel que l'écrit la version d'avant le serveur inclus : interrupteur, module, adresse. */
static bool lire_garde(bool actif, const char *module, const char *url, mh_meteo_reglage *g)
{
	mh_meteo_reglage x;
	mh_meteo_reglage_defaut(&x);
	x.actif = actif;
	snprintf(x.module, sizeof x.module, "%s", module);
	snprintf(x.m[0].url, sizeof x.m[0].url, "%s", url);
	json_t *j = mh_meteo_reglage_vers_json(&x, nullptr);
	bool ok = j && mh_meteo_reglage_de_json(j, g);
	json_decref(j);
	return ok;
}

/* Serveur Open-Meteo inclus dans le hub : éteint d'origine ; un réglage gardé éteint le reste à la mise à jour ;
 * et la seule condition qui dispense de l'accord des propriétaires. */
static void serveur_inclus(void)
{
	static const char en_ligne[] = "https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}"
				       "&hourly=surface_pressure&models=ecmwf_ifs025";
	mh_meteo_reglage g;
	char err[200];
	CHECK(mh_meteo_gabarit_ok(MH_METEO_LOCAL_URL, err, sizeof err) && strstr(MH_METEO_LOCAL_URL, "&elevation=nan"));
	/* éteint, sans adresse : reste éteint ; seule l'adresse est complétée, prête pour un geste de l'administrateur */
	CHECK(lire_garde(false, "", "", &g) && !g.actif && g.module[0] == 0 && !strcmp(g.m[0].url, MH_METEO_LOCAL_URL));
	CHECK(lire_garde(false, "open-meteo", "", &g) && !g.actif && mh_meteo_source_locale(&g));
	/* le réglage que la version d'avant écrivait, mot pour mot */
	json_t *av = json_loads("{\"enabled\":false,\"active_modules\":[],\"grid_deg\":0.1,\"refresh_s\":3600,\"max_age_s\":10800,"
				"\"retention_days\":31,\"timeout_s\":20,\"quota_alert_pct\":80,\"modules\":{}}",
				0, nullptr);
	CHECK(av && mh_meteo_reglage_de_json(av, &g) && !g.actif && g.module[0] == 0);
	json_decref(av);
	/* allumé sans adresse : jamais écrit par le hub, illisible, tout reste éteint */
	CHECK(!lire_garde(true, "open-meteo", "", &g) && !g.actif && g.module[0] == 0);
	/* éteint avec une adresse : arrêt voulu, respecté ; l'ancienne adresse du guide est remplacée */
	CHECK(lire_garde(false, "open-meteo", en_ligne, &g) && !g.actif && !strcmp(g.m[0].url, en_ligne));
	CHECK(lire_garde(false, "open-meteo", MH_METEO_LOCAL_URL_AVANT, &g) && !g.actif &&
	      !strcmp(g.m[0].url, MH_METEO_LOCAL_URL));
	/* allumé : l'offre en ligne garde son adresse et l'accord reste exigé ; l'ancien serveur local est repris */
	CHECK(lire_garde(true, "open-meteo", en_ligne, &g) && g.actif && !strcmp(g.m[0].url, en_ligne) &&
	      !mh_meteo_source_locale(&g));
	CHECK(lire_garde(true, "open-meteo", MH_METEO_LOCAL_URL_AVANT, &g) && g.actif && mh_meteo_source_locale(&g) &&
	      !strcmp(g.m[0].url, MH_METEO_LOCAL_URL));
	/* éteint par l'administrateur depuis le serveur inclus : l'adresse est écrite, l'arrêt tient */
	mh_meteo_reglage_defaut(&g);
	snprintf(g.module, sizeof g.module, "open-meteo");
	json_t *j = mh_meteo_reglage_vers_json(&g, nullptr);
	mh_meteo_reglage lu;
	CHECK(j && mh_meteo_reglage_de_json(j, &lu) && !lu.actif && mh_meteo_source_locale(&lu));
	json_decref(j);
	/* illisible : éteint */
	j = json_pack("{s:b}", "enabled", 1);
	CHECK(j && !mh_meteo_reglage_de_json(j, &lu) && !lu.actif);
	json_decref(j);

	/* adresse d'origine exacte, et rien d'autre : une ressemblance laisse l'accord exigé. Même hôte sans
	 * « elevation=nan », ou avec un autre modèle : le serveur lit d'autres fichiers, plus précis sur le lieu. */
	static const char *const autres[] = {
		"http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&hourly=surface_pressure,temperature_2m"
		"&past_hours=6&forecast_hours=1&models=dwd_icon_d2",
		MH_METEO_LOCAL_URL "&models=dwd_icon_d2",
		MH_METEO_LOCAL_URL_AVANT "&elevation=100",
		"http://open-meteo.exemple:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"http://open-meteo:8080@exemple.invalid/v1/forecast?latitude={lat}&longitude={lon}",
		"http://open-meteo:8080.exemple.invalid/v1?latitude={lat}&longitude={lon}",
		"http://open-meteo:80801/v1/forecast?latitude={lat}&longitude={lon}",
		"http://open-meteo:8081/v1/forecast?latitude={lat}&longitude={lon}",
		"http://open-meteo/v1/forecast?latitude={lat}&longitude={lon}",
		"https://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"http://exemple.invalid/http://open-meteo:8080/?latitude={lat}&longitude={lon}",
		"http://localhost:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"http://127.0.0.1:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"http://192.168.1.8:8080/v1/forecast?latitude={lat}&longitude={lon}",
		"https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}",
		"https://customer-api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}", ""};
	mh_meteo_reglage_defaut(&g);
	snprintf(g.module, sizeof g.module, "open-meteo");
	CHECK(mh_meteo_source_locale(&g));
	for (size_t i = 0; i < sizeof autres / sizeof *autres; i++) {
		snprintf(g.m[0].url, sizeof g.m[0].url, "%s", autres[i]);
		CHECK(!mh_meteo_source_locale(&g) && mh_meteo_quota_jour(&g, 0) == MH_METEO_QUOTA_DEFAUT &&
		      mh_meteo_par_min(&g, 0) == MH_METEO_DEBIT_DEFAUT && mh_meteo_delai(&g, 0) == 20);
	}
	/* l'adresse du serveur inclus dans un AUTRE module, ou sans module choisi : pas la source incluse */
	mh_meteo_reglage_defaut(&g);
	snprintf(g.m[1].url, sizeof g.m[1].url, "%s", MH_METEO_LOCAL_URL);
	snprintf(g.module, sizeof g.module, "meteo-france");
	CHECK(!mh_meteo_source_locale(&g));
	g.module[0] = 0;
	CHECK(!mh_meteo_source_locale(&g));

	/* limites propres au serveur inclus, sans changer le réglage gardé */
	mh_meteo_reglage_defaut(&g);
	CHECK(mh_meteo_delai(&g, 0) == 40 && mh_meteo_par_min(&g, 0) == 60 && mh_meteo_quota_jour(&g, 0) == 5000 &&
	      g.delai_s == 20 && g.m[0].par_min == 1 && g.m[0].quota_jour == 24 && mh_meteo_quota_jour(&g, 1) == 24);

	/* unités : hPa, °C et %, ou aucune annonce ; tout autre est rejeté, jamais rangé */
	static const struct {
		const char *u;
		bool ok;
	} unites[] = {{"", true},
		      {"\"hourly_units\":{\"time\":\"iso8601\",\"surface_pressure\":\"hPa\",\"temperature_2m\":\"°C\"},", true},
		      {"\"hourly_units\":{\"temperature_2m\":\"°F\"},", false},
		      {"\"hourly_units\":{\"surface_pressure\":\"inHg\"},", false},
		      {"\"hourly_units\":{\"temperature_2m\":1},", false},
		      {"\"hourly_units\":\"°C\",", false}};
	for (size_t i = 0; i < sizeof unites / sizeof *unites; i++) {
		char rep[400];
		mh_meteo_obs ou;
		snprintf(rep, sizeof rep, "{%s\"utc_offset_seconds\":0,\"hourly\":{\"time\":[\"2026-12-14T00:00\"],\"surface_pressure\":[990],"
					  "\"temperature_2m\":[50]}}", unites[i].u);
		mh_meteo_an an = mh_meteo_module_trouver("open-meteo")->analyser(rep, strlen(rep), T0 + 3600, &ou, err, sizeof err);
		CHECK(unites[i].ok ? an == MH_METEO_AN_OK && ou.a_t : an == MH_METEO_AN_REJETEE && !ou.a_t && strstr(err, "unités"));
	}

	/* internet coupé : le serveur 1.9.0 répond 200 avec ce texte, ou un JSON sans valeur ; jamais une valeur */
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	mh_meteo_obs o;
	static const char flux[] = "Unexpected error while streaming data";
	static const char vide[] = "{\"utc_offset_seconds\":0,\"hourly\":{\"time\":[\"2026-12-14T00:00\"],"
				   "\"surface_pressure\":[null],\"temperature_2m\":[null],\"relative_humidity_2m\":[null]}}";
	CHECK(om && om->analyser(flux, sizeof flux - 1, T0 + 3600, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !o.a_p);
	CHECK(om && om->analyser(vide, sizeof vide - 1, T0 + 3600, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE && !o.a_p);
	/* panne du serveur inclus : reprise en dix minutes au plus ; même suite de pannes en ligne : une heure */
	static const mh_meteo_issue pannes[] = {MH_METEO_ISSUE_RESEAU, MH_METEO_ISSUE_REJETEE, MH_METEO_ISSUE_SANS_DONNEE};
	for (size_t k = 0; k < 3; k++) {
		mh_meteo_etat a = {0}, b = {0};
		int64_t t = T0;
		for (int i = 0; i < 12; i++, t += 7200) {
			mh_meteo_note_issue_h(&a, t, pannes[k], 200, -1, MH_METEO_LOCAL_HOTE);
			mh_meteo_note_issue_h(&b, t, pannes[k], 200, -1, "api.open-meteo.com:443");
			CHECK(a.echecs == (uint32_t)i + 1 && a.attente_jusqu > t && a.attente_jusqu <= t + 600);
		}
		CHECK(a.attente_s == 600);
		CHECK(pannes[k] == MH_METEO_ISSUE_SANS_DONNEE ? b.echecs == 0 : b.attente_s == 3600);
		mh_meteo_note_issue_h(&a, t, MH_METEO_ISSUE_OK, 200, -1, MH_METEO_LOCAL_HOTE);
		CHECK(a.echecs == 0 && a.attente_jusqu == 0 && a.derniere_ok == t);
	}
}

static char *tas[120];
static size_t nt;
__attribute__((format(printf, 1, 2))) static char *F(const char *fmt, ...)
{
	va_list ap;
	char *s = malloc(512);
	if (!s)
		abort();
	va_start(ap, fmt);
	vsnprintf(s, 512, fmt, ap);
	va_end(ap);
	tas[nt++] = s;
	return s;
}

/* Décision du 18/12/2026 : sur un serveur LOCAL, le hub lit lui-même l'heure de la dernière exécution
 * du modèle (fichier meta.json publié par le serveur, même hôte que le gabarit) et alerte quand elle est
 * trop vieille. Éteint par défaut ; jamais le service public. */
static void execution(void)
{
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	const mh_meteo_module *mf = mh_meteo_module_trouver("meteo-france");
	CHECK(om && om->exec_adresse && om->exec_analyser && om->exec_max_reponse > 0);
	CHECK(mf && !mf->exec_adresse && !mf->exec_analyser);
	if (!om || !om->exec_adresse || !om->exec_analyser)
		return;
	char u[1200], mo[80], err[120];
	/* adresse : même schéma, même hôte et port, modèle tiré de « models= » */
	CHECK(om->exec_adresse("http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}"
			       "&models=meteofrance_arome_france0025&hourly=pressure_msl",
			       u, sizeof u, mo, sizeof mo, err, sizeof err) &&
	      !strcmp(u, "http://127.0.0.1:18080/data/meteofrance_arome_france0025/static/meta.json") &&
	      !strcmp(mo, "meteofrance_arome_france0025") && mh_meteo_url_ok(u));
	CHECK(om->exec_adresse("http://open-meteo:8080/v1/forecast?models=ecmwf_ifs025&latitude={lat}&longitude={lon}", u,
			       sizeof u, mo, sizeof mo, err, sizeof err) &&
	      !strcmp(u, "http://open-meteo:8080/data/ecmwf_ifs025/static/meta.json") && !strcmp(mo, "ecmwf_ifs025"));
	CHECK(om->exec_adresse("https://[::1]:8443/v1/forecast?latitude={lat}&longitude={lon}&models=icon_d2", u, sizeof u, mo,
			       sizeof mo, err, sizeof err) &&
	      !strcmp(u, "https://[::1]:8443/data/icon_d2/static/meta.json"));
	CHECK(om->exec_adresse("http://notopen-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&models=gfs025", u,
			       sizeof u, mo, sizeof mo, err, sizeof err)); /* autre domaine */
	const char *refus[] = {
		"http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}",                      /* aucun modèle */
		"http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}&models=",              /* vide */
		"http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}&models=a,b",           /* deux */
		"http://127.0.0.1:18080/v1/forecast?models=a&latitude={lat}&longitude={lon}&models=b",    /* deux fois */
		"http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}&models=Arome",         /* majuscule */
		"http://127.0.0.1:18080/v1/forecast?latitude={lat}&longitude={lon}&models=../x",          /* chemin */
		"https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&models=ecmwf_ifs025", /* public */
		"https://customer-api.open-meteo.com:443/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"https://API.Open-Meteo.COM/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"https://open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"ftp://127.0.0.1/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"http:///v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"http://\x03O...-open-meteo:80/v1/forecast?latitude={lat}&longitude={lon}&models=x", /* trouvé par le fuzz */
		"http://a..b:8080/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"http://user@hote/v1/forecast?latitude={lat}&longitude={lon}&models=x",
		"http://ho te/v1/forecast?latitude={lat}&longitude={lon}&models=x",
	};
	for (size_t i = 0; i < sizeof refus / sizeof *refus; i++) {
		err[0] = 0;
		CHECK(!om->exec_adresse(refus[i], u, sizeof u, mo, sizeof mo, err, sizeof err) && err[0]);
	}
	CHECK(!om->exec_adresse("http://127.0.0.1:18080/v1/forecast?models=ecmwf_ifs025&latitude={lat}", u, 20, mo, sizeof mo,
				err, sizeof err)); /* trop long pour le tampon */

	/* fichiers réels du serveur 1.9.0 (18/12/2026, données Open-Meteo.com, CC BY 4.0) */
	const int64_t vu = 1797630000; /* 18/12/2026 21:40 UTC */
	mh_meteo_execution x;
	size_t n;
	char *b = lire_fichier("tests/donnees/openmeteo_local_meta_arome.json", &n);
	CHECK(b && om->exec_analyser(b, n, vu, &x, err, sizeof err) && x.init == 1797606000 && x.dispo == 1797628461 &&
	      x.intervalle == 10800);
	free(b);
	b = lire_fichier("tests/donnees/openmeteo_local_meta_ecmwf.json", &n);
	CHECK(b && om->exec_analyser(b, n, vu, &x, err, sizeof err) && x.init == 1797595200 && x.dispo == 1797628472 &&
	      x.intervalle == 21600);
	free(b);
	const char *sans_int = "{\"last_run_initialisation_time\":1797606000,\"last_run_availability_time\":1797628461}";
	CHECK(om->exec_analyser(sans_int, strlen(sans_int), vu, &x, err, sizeof err) &&
	      x.intervalle == 0); /* intervalle absent : seuil automatique inconnu */
#define DOUBLON                                                                                                        \
	"{\"last_run_initialisation_time\":1797606000,\"last_run_initialisation_time\":1797606000,"                    \
	"\"last_run_availability_time\":1797628461}"
	const char *mauvais[] = {
		"", "[]", "nul", "{}",
		"{\"last_run_initialisation_time\":1797606000}",
		"{\"last_run_initialisation_time\":\"1797606000\",\"last_run_availability_time\":1797628461}",
		"{\"last_run_initialisation_time\":1797606000.5,\"last_run_availability_time\":1797628461}",
		"{\"last_run_initialisation_time\":1797606000,\"last_run_availability_time\":1797600000}", /* avant init */
		"{\"last_run_initialisation_time\":1797806000,\"last_run_availability_time\":1797806001}", /* futur */
		"{\"last_run_initialisation_time\":1797606000,\"last_run_availability_time\":1797640000}", /* futur > 1 h */
		"{\"last_run_initialisation_time\":-5,\"last_run_availability_time\":1797628461}",
		"{\"last_run_initialisation_time\":1797606000,\"last_run_availability_time\":1797628461,\"update_interval_seconds\":0}",
		"{\"last_run_initialisation_time\":1797606000,\"last_run_availability_time\":1797628461,\"update_interval_seconds\":\"x\"}",
		DOUBLON,
		"{\"error\":true,\"reason\":\"Not Found\"}",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof *mauvais; i++) {
		x = (mh_meteo_execution){.init = 9};
		err[0] = 0;
		CHECK(!om->exec_analyser(mauvais[i], strlen(mauvais[i]), vu, &x, err, sizeof err) && x.init == 0 && err[0] &&
		      !strstr(err, "Found"));
	}
#undef DOUBLON

	/* quand relire, seuil, alerte */
	mh_meteo_etat e = {0};
	mh_meteo_reglage_module m;
	mh_meteo_reglage_module_defaut(&m);
	CHECK(!m.exec_lire && m.exec_age_max_s == 0); /* éteint par défaut, seuil automatique */
	CHECK(mh_meteo_exec_due(&e, vu, 3600));
	m.exec_lire = true;
	CHECK(!mh_meteo_exec_alerte(&m, &e, vu)); /* jamais tentée : rien à dire encore */
	mh_meteo_execution arome = {.init = 1797606000, .dispo = 1797628461, .intervalle = 10800};
	mh_meteo_note_exec(&e, vu, 200, &arome);
	CHECK(e.exec_lu == vu && e.exec_vu == vu && e.exec_statut == 200 && e.exec.init == arome.init);
	CHECK(!mh_meteo_exec_due(&e, vu + 3599, 3600) && mh_meteo_exec_due(&e, vu + 3600, 3600) &&
	      mh_meteo_exec_due(&e, vu - 1, 3600));
	CHECK(mh_meteo_exec_seuil(&m, &e) == 21600); /* 2 × 3 h */
	CHECK(!mh_meteo_exec_alerte(&m, &e, arome.dispo + 21600) && mh_meteo_exec_alerte(&m, &e, arome.dispo + 21601));
	m.exec_age_max_s = 7200;
	CHECK(mh_meteo_exec_seuil(&m, &e) == 7200 && mh_meteo_exec_alerte(&m, &e, arome.dispo + 7201));
	m.exec_age_max_s = 0;
	/* échec de lecture : la dernière exécution lue reste, l'alerte se lève, aucune attente de panne */
	mh_meteo_note_exec(&e, vu + 3600, 404, nullptr);
	CHECK(e.exec_statut == 404 && e.exec_vu == vu && e.exec.init == arome.init && mh_meteo_exec_alerte(&m, &e, vu + 3600) &&
	      e.echecs == 0 && e.attente_jusqu == 0);
	mh_meteo_note_exec(&e, vu + 7200, 0, nullptr);
	CHECK(e.exec_statut == 0 && mh_meteo_exec_alerte(&m, &e, vu + 7200));
	mh_meteo_note_exec(&e, vu + 7300, 200, nullptr); /* 200 sans exécution lue = illisible */
	CHECK(e.exec_statut == -1);
	mh_meteo_note_exec(&e, vu + 7400, 200, &arome);
	CHECK(!mh_meteo_exec_alerte(&m, &e, vu + 7400));
	m.exec_lire = false;
	CHECK(!mh_meteo_exec_alerte(&m, &e, vu + 10 * 86400)); /* éteint : jamais d'alerte */
	m.exec_lire = true;
	mh_meteo_etat sans = {.exec_lu = vu, .exec_vu = vu, .exec_statut = 200, .exec = {.init = 1, .dispo = 2}};
	CHECK(mh_meteo_exec_seuil(&m, &sans) == 0 && !mh_meteo_exec_alerte(&m, &sans, vu + 86400 * 30));

	/* état gardé : aller-retour ; un état d'avant (sans « execution ») se lit encore ; lecture stricte */
	mh_meteo_etat lu;
	json_t *js = mh_meteo_etat_vers_json(&e);
	CHECK(js && mh_meteo_etat_de_json(js, &lu) && lu.exec_lu == e.exec_lu && lu.exec_vu == e.exec_vu &&
	      lu.exec_statut == 200 && lu.exec.init == arome.init && lu.exec.dispo == arome.dispo && lu.exec.intervalle == 10800);
	json_t *x0 = json_object_get(js, "execution");
	CHECK(x0 && json_object_set_new(x0, "statut", json_integer(-2)) == 0 && !mh_meteo_etat_de_json(js, &lu));
	CHECK(x0 && json_object_set_new(x0, "statut", json_integer(200)) == 0 && json_object_set_new(x0, "en_trop", json_true()) == 0 &&
	      !mh_meteo_etat_de_json(js, &lu));
	CHECK(json_object_del(js, "execution") == 0 && mh_meteo_etat_de_json(js, &lu) && lu.exec_lu == 0 && lu.exec_vu == 0);
	json_decref(js);
	mh_meteo_etat neuf = {0};
	js = mh_meteo_etat_vers_json(&neuf);
	CHECK(js && !json_object_get(js, "execution")); /* jamais tentée : forme d'avant inchangée */
	json_decref(js);

	/* réglage : éteint par défaut, champs facultatifs dans un réglage d'avant, lecture stricte, refus */
	mh_meteo_reglage g;
	mh_meteo_reglage_defaut(&g);
	int r_om = mh_meteo_module_rang("open-meteo"), r_mf = mh_meteo_module_rang("meteo-france");
	CHECK(r_om >= 0 && r_mf >= 0);
	if (r_om < 0 || r_mf < 0)
		return;
	g.actif = true;
	snprintf(g.module, sizeof g.module, "open-meteo");
	snprintf(g.m[r_om].url, sizeof g.m[r_om].url,
		 "http://open-meteo:8080/v1/forecast?latitude={lat}&longitude={lon}&models=ecmwf_ifs025&hourly=pressure_msl");
	g.m[r_om].exec_lire = true;
	g.m[r_om].exec_age_max_s = 0;
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err));
	js = mh_meteo_reglage_vers_json(&g, nullptr);
	mh_meteo_reglage gl;
	CHECK(js && mh_meteo_reglage_de_json(js, &gl) && gl.m[r_om].exec_lire && gl.m[r_om].exec_age_max_s == 0);
	json_t *jm = json_object_get(json_object_get(js, "modules"), "open-meteo");
	CHECK(jm && json_object_set_new(jm, "max_run_age_s", json_integer(43200)) == 0 && mh_meteo_reglage_de_json(js, &gl) &&
	      gl.m[r_om].exec_age_max_s == 43200);
	CHECK(jm && json_object_set_new(jm, "max_run_age_s", json_integer(600)) == 0 && !mh_meteo_reglage_de_json(js, &gl));
	CHECK(jm && json_object_set_new(jm, "max_run_age_s", json_integer(0)) == 0 &&
	      json_object_set_new(jm, "local_run_check", json_integer(1)) == 0 && !mh_meteo_reglage_de_json(js, &gl));
	CHECK(jm && json_object_del(jm, "local_run_check") == 0 && !mh_meteo_reglage_de_json(js, &gl)); /* l'un sans l'autre */
	CHECK(jm && json_object_del(jm, "max_run_age_s") == 0 && mh_meteo_reglage_de_json(js, &gl) && !gl.m[r_om].exec_lire &&
	      gl.m[r_om].exec_age_max_s == 0); /* réglage d'avant : éteint */
	json_decref(js);
	g.m[r_om].exec_age_max_s = 100;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err) && strstr(err, "exécution"));
	g.m[r_om].exec_age_max_s = MH_METEO_EXEC_AGE_MAX + 1;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err));
	g.m[r_om].exec_age_max_s = 0;
	snprintf(g.m[r_om].url, sizeof g.m[r_om].url,
		 "https://api.open-meteo.com/v1/forecast?latitude={lat}&longitude={lon}&models=ecmwf_ifs025");
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err) && strstr(err, "serveur local"));
	g.m[r_om].exec_lire = false;
	CHECK(mh_meteo_reglage_ok(&g, err, sizeof err)); /* éteint : le service public reste permis comme avant */
	g.m[r_mf].exec_lire = true;
	CHECK(!mh_meteo_reglage_ok(&g, err, sizeof err) && strstr(err, "ne la propose pas"));
}

static void om_invalides(void)
{
	const mh_meteo_module *om = mh_meteo_module_trouver("open-meteo");
	if (!om)
		return;
	int64_t now = T0 + 5 * 86400;
	const char *ok_t = "\"time\":\"2026-12-16T10:00\"";
	struct {
		const char *corps;
		mh_meteo_an attendu;
	} c[100];
	size_t n = 0;
#define AJ(corps_, att)                                                                            \
	do {                                                                                       \
		c[n].corps = (corps_);                                                             \
		c[n++].attendu = (att);                                                            \
	} while (0)
	AJ("", MH_METEO_AN_REJETEE);
	AJ("   ", MH_METEO_AN_REJETEE);
	AJ("[]", MH_METEO_AN_REJETEE);
	AJ("null", MH_METEO_AN_REJETEE);
	AJ("42", MH_METEO_AN_REJETEE);
	AJ("\"x\"", MH_METEO_AN_REJETEE);
	AJ("{", MH_METEO_AN_REJETEE);
	AJ("{\"current\":", MH_METEO_AN_REJETEE);
	AJ("<html>erreur</html>", MH_METEO_AN_REJETEE);
	AJ("{\"error\":true,\"reason\":\"quota\"}", MH_METEO_AN_REJETEE);
	AJ("{\"error\":\"oui\",\"current\":{}}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1000,\"surface_pressure\":1001}}", MH_METEO_AN_REJETEE);
	/* sans donnée : jamais inventée */
	AJ("{}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"latitude\":1}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"current\":null}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"current\":{}}", MH_METEO_AN_SANS_DONNEE);
	AJ(F("{\"current\":{%s}}", ok_t), MH_METEO_AN_SANS_DONNEE);
	AJ(F("{\"current\":{%s,\"surface_pressure\":null,\"temperature_2m\":null}}", ok_t), MH_METEO_AN_SANS_DONNEE);
	AJ("{\"current\":{\"autre\":5}}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"hourly\":{\"time\":[\"2026-12-16T10:00\"],\"surface_pressure\":[null]}}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"hourly\":{\"time\":[\"2030-12-16T10:00\"],\"surface_pressure\":[1000]}}", MH_METEO_AN_SANS_DONNEE);
	AJ("{\"hourly\":{\"time\":[\"2026-12-16T10:00\"],\"surface_pressure\":[1000,1001]}}", MH_METEO_AN_REJETEE);
	AJ("{\"hourly\":{\"time\":[\"2026-12-16T10:00\"],\"surface_pressure\":[\"1000\"]}}", MH_METEO_AN_REJETEE);
	AJ("{\"hourly\":{\"time\":[\"hier\"],\"surface_pressure\":[1000]}}", MH_METEO_AN_REJETEE);
	AJ("{\"hourly\":{\"time\":[],\"surface_pressure\":[]}}", MH_METEO_AN_REJETEE);
	AJ("{\"hourly\":{\"time\":[\"2026-12-16T10:00\"],\"surface_pressure\":[2000]}}", MH_METEO_AN_REJETEE);
	/* bloc current mal formé */
	AJ("{\"current\":[]}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":\"x\"}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":5}", MH_METEO_AN_REJETEE);
	/* type de grandeur */
	AJ(F("{\"current\":{%s,\"surface_pressure\":\"1000\"}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"current\":{%s,\"surface_pressure\":true}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"current\":{%s,\"temperature_2m\":[5]}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"current\":{%s,\"relative_humidity_2m\":{\"v\":5}}}", ok_t), MH_METEO_AN_REJETEE);
	/* valeurs aberrantes : bornes */
	const double mauvaises_p[] = {299.99, 1100.01, 0, -5, 9999, 1e308};
	for (size_t i = 0; i < 6; i++)
		AJ(F("{\"current\":{%s,\"surface_pressure\":%.2f}}", ok_t, mauvaises_p[i]), MH_METEO_AN_REJETEE);
	const double mauvaises_t[] = {-90.01, 60.01, 200, -300, 1e9};
	for (size_t i = 0; i < 5; i++)
		AJ(F("{\"current\":{%s,\"temperature_2m\":%.2f}}", ok_t, mauvaises_t[i]), MH_METEO_AN_REJETEE);
	const double mauvaises_h[] = {-0.01, 100.01, 150, -5, 1e6};
	for (size_t i = 0; i < 5; i++)
		AJ(F("{\"current\":{%s,\"relative_humidity_2m\":%.2f}}", ok_t, mauvaises_h[i]), MH_METEO_AN_REJETEE);
	/* une grandeur bonne et une mauvaise : TOUT est rejeté, rien n'est gardé */
	AJ(F("{\"current\":{%s,\"surface_pressure\":1000,\"temperature_2m\":99}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"current\":{%s,\"surface_pressure\":2000,\"temperature_2m\":10}}", ok_t), MH_METEO_AN_REJETEE);
	/* dates */
	const char *dates[] = {"\"2026-12-16 10:00\"", "\"hier\"", "\"2026-13-01T00:00\"", "\"2026-12-16T25:00\"", "\"\"",
			       "\"2026-12-16T10:00+01:00\"", "\"2026-12-16\"", "null", "true", "[1]", "1.5e9", "100", "99999999999",
			       "\"2030-01-01T00:00\"" /* dans le futur */, "9999999999"};
	for (size_t i = 0; i < sizeof dates / sizeof *dates; i++)
		AJ(F("{\"current\":{\"time\":%s,\"surface_pressure\":1000}}", dates[i]), MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"surface_pressure\":1000}}", MH_METEO_AN_REJETEE); /* sans date : on ne date pas à la place */
	/* décalage horaire */
	AJ(F("{\"utc_offset_seconds\":\"3600\",\"current\":{%s,\"surface_pressure\":1000}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"utc_offset_seconds\":100000,\"current\":{%s,\"surface_pressure\":1000}}", ok_t), MH_METEO_AN_REJETEE);
	AJ(F("{\"utc_offset_seconds\":3600.5,\"current\":{%s,\"surface_pressure\":1000}}", ok_t), MH_METEO_AN_REJETEE);
	/* imbrications et excès */
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":NaN}}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":Infinity}}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1e999}}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1000,}}", MH_METEO_AN_REJETEE);
	AJ("{'current':{}}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1000}} {}", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1000}}\x01", MH_METEO_AN_REJETEE);
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":0x3F8}}", MH_METEO_AN_REJETEE);
	AJ("\xef\xbb\xbf{\"current\":{}}", MH_METEO_AN_REJETEE); /* BOM : pas du JSON */
	AJ("{\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":--5}}", MH_METEO_AN_REJETEE);
	/* complète à 100 par des suites de mutations d'une réponse valide : tout tronquement est rejeté */
	const char *base = "{\"elevation\":38.0,\"current\":{\"time\":\"2026-12-16T10:00\",\"surface_pressure\":1013.2,"
			   "\"temperature_2m\":7.4,\"relative_humidity_2m\":81}}";
	size_t bl = strlen(base);
	for (size_t i = 0; n < 100 && i < bl; i += 2) {
		char *s = F("%.*s", (int)i, base);
		AJ(s, MH_METEO_AN_REJETEE);
	}
	CHECK(n == 100);
	int bons = 0;
	for (size_t i = 0; i < n; i++) {
		mh_meteo_obs o = {.a_p = true, .p_hpa = 5};
		char err[100];
		mh_meteo_an r = om->analyser(c[i].corps, strlen(c[i].corps), now, &o, err, sizeof err);
		/* rejetée ou sans donnée : aucune grandeur ni date gardée */
		bool ok = r == c[i].attendu && !o.a_p && !o.a_t && !o.a_rh && !o.a_h && o.t_valid == 0;
		bons += ok;
		if (!ok)
			fprintf(stderr, "invalide %zu : rendu %d attendu %d : %s\n", i, (int)r, (int)c[i].attendu, c[i].corps);
	}
	CHECK(bons == 100);
	for (size_t i = 0; i < nt; i++)
		free(tas[i]);
	/* réponse trop grosse */
	size_t gros = 300 * 1024;
	char *g = malloc(gros);
	if (g) {
		memset(g, ' ', gros);
		mh_meteo_obs o;
		char err[100];
		CHECK(om->analyser(g, gros, now, &o, err, sizeof err) == MH_METEO_AN_REJETEE);
		free(g);
	}
	/* motifs : aucun morceau de la réponse n'y est recopié */
	mh_meteo_obs o;
	char err[100];
	const char *piege = "{\"error\":true,\"reason\":\"SECRET-DANS-LA-REPONSE\"}";
	CHECK(om->analyser(piege, strlen(piege), now, &o, err, sizeof err) == MH_METEO_AN_REJETEE && !strstr(err, "SECRET"));
}

#ifndef TEST_SANS_ESSAI
static void module_essai(void)
{
	const mh_meteo_module *m = mh_meteo_module_trouver("essai");
	mh_meteo_obs o;
	char err[100];
	const char *ok = "{\"unix\":1797400000,\"p\":1013.2}";
	CHECK(m && m->analyser(ok, strlen(ok), T0, &o, err, sizeof err) == MH_METEO_AN_OK && o.p_hpa == 1013.2 &&
	      o.t_valid == 1797400000 && !o.a_t);
	const char *hors = "{\"unix\":1797400000,\"p\":5000}";
	CHECK(m && m->analyser(hors, strlen(hors), T0, &o, err, sizeof err) == MH_METEO_AN_REJETEE);
	CHECK(m && m->analyser("{}", 2, T0, &o, err, sizeof err) == MH_METEO_AN_SANS_DONNEE);
	CHECK(m && m->analyser("x", 1, T0, &o, err, sizeof err) == MH_METEO_AN_REJETEE);
}
#endif

int main(void)
{
	grille();
	gabarit();
	cle();
	temps();
	registre();
	reglage();
	limites();
	pause_source();
	rejet_source();
	om_valides();
	gabarit_limite();
	gabarit_date6();
	om_invalides();
	om_reel();
	om_local();
	serveur_inclus();
	execution();
#ifndef TEST_SANS_ESSAI
	module_essai();
#endif
	printf("test_meteo_sources : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
