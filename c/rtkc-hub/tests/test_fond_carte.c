/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Fond de carte OpenFreeMap (src/fond_carte.c, propre au hub C) : liste blanche des chemins (tout
 * ce qui n'a pas la forme exacte d'une demande des styles est refusé, sans requête), un seul hôte
 * dans les adresses demandées, réécriture des adresses du style, cache sur disque (frais, périmé
 * mais rendu quand l'amont est muet, plafond de taille avec effacement des plus vieux), corps trop
 * gros refusé, réglage éteint par défaut. L'amont est remplacé par une fonction de l'essai : rien ne
 * sort de la machine. Le reste (droits, réglage dans la base, 404 sans requête quand c'est éteint)
 * est essayé de bout en bout par tools/essai_fond_carte.py.
 */
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "fond_carte.h"
#include "log.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static bool accepte(const char *p, mh_fond_genre attendu)
{
	char canon[MH_FOND_CHEMIN_MAX];
	mh_fond_genre g;
	return mh_fond_chemin(p, strlen(p), canon, &g) && g == attendu && !strcmp(canon, p);
}

static bool refuse(const char *p, size_t n)
{
	char canon[MH_FOND_CHEMIN_MAX];
	mh_fond_genre g;
	return !mh_fond_chemin(p, n, canon, &g);
}

/* ---- faux amont : compte les appels, garde la dernière adresse, rend ce que l'essai a choisi */
static int appels;
static char derniere[512];
static bool toutes_amont = true;
static int rendre_rc, rendre_statut = 200;
static size_t rendre_octets = 1000;
static const char *rendre_texte;

static int faux(const char *url, int delai_s, size_t max_body, int *status, mh_buf *resp)
{
	appels++;
	snprintf(derniere, sizeof derniere, "%s", url);
	if (strncmp(url, MH_FOND_AMONT, strlen(MH_FOND_AMONT)) != 0)
		toutes_amont = false;
	if (delai_s <= 0 || delai_s > 60 || max_body != MH_FOND_CORPS_MAX)
		toutes_amont = false;
	*status = 0;
	if (rendre_rc != 0)
		return rendre_rc;
	*status = rendre_statut;
	if (rendre_texte) {
		mh_buf_puts(resp, rendre_texte);
	} else {
		for (size_t i = 0; i < rendre_octets; i++)
			mh_buf_putc(resp, (char)('a' + (char)(i % 26)));
	}
	return 0;
}

static size_t fichiers(const char *dir)
{
	DIR *d = opendir(dir);
	size_t n = 0;
	struct dirent *e;
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			n++;
	if (d)
		closedir(d);
	return n;
}

static void vider(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char p[1024];
	while (d && (e = readdir(d))) {
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		(void)unlink(p);
	}
	if (d)
		closedir(d);
	mh_fond_cache_oublier();
}

/* Date de tous les fichiers du dossier mise à il y a `jours` jours. */
static void vieillir(const char *dir, int jours)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char p[1024];
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct timespec t[2];
		t[0].tv_sec = t[1].tv_sec = time(nullptr) - (time_t)jours * 86400;
		t[0].tv_nsec = t[1].tv_nsec = 0;
		(void)utimensat(AT_FDCWD, p, t, 0);
	}
	if (d)
		closedir(d);
}

/* Recule de `s` secondes la date de chaque fichier du dossier. */
static void reculer(const char *dir, time_t s)
{
	DIR *d = opendir(dir);
	struct dirent *e;
	char p[1024];
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.')
			continue;
		snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
		struct stat st;
		if (stat(p, &st) != 0)
			continue;
		struct timespec t[2];
		t[0].tv_sec = t[1].tv_sec = st.st_mtime - s;
		t[0].tv_nsec = t[1].tv_nsec = 0;
		(void)utimensat(AT_FDCWD, p, t, 0);
	}
	if (d)
		closedir(d);
}

static bool contient(const mh_buf *b, const char *x)
{
	size_t n = strlen(x);
	for (size_t i = 0; b->data && i + n <= b->len; i++)
		if (!memcmp(b->data + i, x, n))
			return true;
	return false;
}

static mh_fond_res servir(const mh_fond_cfg *cfg, const char *p, mh_buf *b, bool *du_cache)
{
	const char *mime = nullptr;
	mh_buf_reset(b);
	return mh_fond_servir(cfg, p, strlen(p), b, &mime, du_cache);
}

int main(void)
{
	mh_log_off();
	/* ---- configuration de service : l'adresse d'essai n'accepte que la boucle locale en http */
	setenv("MH_FOND_CARTE_AMONT_ESSAI", "http://tiles.example.org:80", 1);
	setenv("MH_FOND_CARTE_DIR", "relatif/refusé", 1);
	setenv("MH_FOND_CARTE_MO", "0", 1);
	const mh_fond_cfg *sv = mh_fond_cfg_service();
	CHECK(!strcmp(sv->amont, MH_FOND_AMONT));
	CHECK(sv->dir[0] == '\0');
	CHECK(sv->plafond == (uint64_t)512 * 1024 * 1024);
	CHECK(sv->duree_s == 30 * 86400);
	CHECK(sv->recuperer != nullptr);

	/* ---- liste blanche : acceptés */
	CHECK(accepte("styles/liberty", MH_FOND_STYLE));
	CHECK(accepte("styles/positron", MH_FOND_STYLE));
	CHECK(accepte("styles/dark", MH_FOND_STYLE));
	CHECK(accepte("planet", MH_FOND_TILEJSON));
	CHECK(accepte("planet/20261214_190122_pt/0/0/0.pbf", MH_FOND_TUILE));
	CHECK(accepte("planet/20261214_190122_pt/14/16383/16383.pbf", MH_FOND_TUILE));
	CHECK(accepte("planet/20261214_190122_pt/6/32/22.pbf", MH_FOND_TUILE));
	CHECK(accepte("natural_earth/ne2sr/0/0/0.png", MH_FOND_RELIEF));
	CHECK(accepte("natural_earth/ne2sr/6/63/63.png", MH_FOND_RELIEF));
	CHECK(accepte("fonts/Noto Sans Regular/0-255.pbf", MH_FOND_GLYPHES));
	CHECK(accepte("fonts/Noto Sans Bold/256-511.pbf", MH_FOND_GLYPHES));
	CHECK(accepte("fonts/Noto Sans Italic/65280-65535.pbf", MH_FOND_GLYPHES));
	CHECK(accepte("sprites/ofm_f384/ofm.json", MH_FOND_SPRITE_JSON));
	CHECK(accepte("sprites/ofm_f384/ofm@2x.json", MH_FOND_SPRITE_JSON));
	CHECK(accepte("sprites/ofm_f384/ofm.png", MH_FOND_SPRITE_PNG));
	CHECK(accepte("sprites/ofm_f384/ofm@2x.png", MH_FOND_SPRITE_PNG));

	/* ---- liste blanche : refusés (aucune autre forme, aucun autre hôte, aucune requête) */
	const char *mauvais[] = {"",
				 "/",
				 "/styles/liberty",
				 "styles/liberty/",
				 "styles//liberty",
				 "styles/liberty?x=1",
				 "styles/liberty#a",
				 "styles/Liberty",
				 "styles/bright",
				 "styles/../planet",
				 "styles/./liberty",
				 "styles",
				 "planet/",
				 "planet.json",
				 "planet/latest/0/0/0.pbf",
				 "planet/20261214_190122_pt/15/0/0.pbf",
				 "planet/20261214_190122_pt/1/2/0.pbf",
				 "planet/20261214_190122_pt/1/0/2.pbf",
				 "planet/20261214_190122_pt/01/0/0.pbf",
				 "planet/20261214_190122_pt/-1/0/0.pbf",
				 "planet/20261214_190122_pt/1/0/0.png",
				 "planet/20261214_190122_pt/1/0/0",
				 "planet/20261214_190122_pt/1/0/.pbf",
				 "planet/20261214_190122_pt/1/0/0.pbf/x",
				 "planet/2026121_190122_pt/0/0/0.pbf",
				 "planet/20261214_190122_xx/0/0/0.pbf",
				 "natural_earth/ne2sr/7/0/0.png",
				 "natural_earth/ne1/0/0/0.png",
				 "natural_earth/ne2sr/0/0/0.pbf",
				 "fonts/Noto Sans Regular/1-256.pbf",
				 "fonts/Noto Sans Regular/0-256.pbf",
				 "fonts/Noto Sans Regular/65536-65791.pbf",
				 "fonts/Noto Sans Regular/0-255.json",
				 "fonts/Noto Sans Regular/0255.pbf",
				 "fonts/Noto Sans Regular,Noto Sans Bold/0-255.pbf",
				 "fonts/Open Sans Regular/0-255.pbf",
				 "fonts/Noto%20Sans%20Regular/0-255.pbf",
				 "fonts/../../etc/passwd",
				 "sprites/ofm_f384/autre.json",
				 "sprites/OFM/ofm.json",
				 "sprites/ofm f384/ofm.json",
				 "sprites/ofm_f384/ofm.svg",
				 "sprites/ofm_f384/../ofm.json",
				 "https://tiles.openfreemap.org/styles/liberty",
				 "//exemple.org/styles/liberty",
				 "@exemple.org/styles/liberty",
				 "styles/liberty@exemple.org",
				 "exemple.org/styles/liberty",
				 "styles\\liberty",
				 "styles/liberty\r\nHost: exemple.org",
				 "styles/libérty"};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		bool r = refuse(mauvais[i], strlen(mauvais[i]));
		if (!r)
			fprintf(stderr, "accepté à tort : « %s »\n", mauvais[i]);
		CHECK(r);
	}
	CHECK(refuse("styles/liberty\0x", 16)); /* octet nul */
	CHECK(refuse(nullptr, 0));
	char long_[400];
	memset(long_, 'a', sizeof long_);
	CHECK(refuse(long_, sizeof long_));

	/* ---- adresse : toujours l'hôte unique, espaces écrites %20 */
	char url[512];
	CHECK(mh_fond_url(MH_FOND_AMONT, "fonts/Noto Sans Bold/0-255.pbf", url, sizeof url) == 0 &&
	      !strcmp(url, "https://tiles.openfreemap.org/fonts/Noto%20Sans%20Bold/0-255.pbf"));
	CHECK(mh_fond_url(MH_FOND_AMONT, "planet", url, sizeof url) == 0 && !strcmp(url, "https://tiles.openfreemap.org/planet"));
	CHECK(mh_fond_url(MH_FOND_AMONT, "planet", url, 20) == -1);
	CHECK(!strcmp(mh_fond_mime(MH_FOND_TUILE), "application/vnd.mapbox-vector-tile"));
	CHECK(!strcmp(mh_fond_mime(MH_FOND_RELIEF), "image/png"));
	CHECK(!strcmp(mh_fond_mime(MH_FOND_STYLE), "application/json"));

	/* ---- réécriture */
	mh_buf b;
	mh_buf_init(&b, 0);
	const char *style = "{\"sprite\":\"https://tiles.openfreemap.org/sprites/ofm_f384/ofm\",\"glyphs\":"
			    "\"https://tiles.openfreemap.org/fonts/{fontstack}/{range}.pbf\",\"a\":\"https://openfreemap.org/\","
			    "\"b\":\"https://tiles.openfreemap.org\"}";
	CHECK(mh_fond_reecrire(style, strlen(style), &b) == 0);
	mh_buf_putc(&b, 0);
	CHECK(!strcmp(b.data, "{\"sprite\":\"/carte-fond/sprites/ofm_f384/ofm\",\"glyphs\":\"/carte-fond/fonts/{fontstack}/{range}.pbf\","
			      "\"a\":\"https://openfreemap.org/\",\"b\":\"https://tiles.openfreemap.org\"}"));
	mh_buf_reset(&b);
	CHECK(mh_fond_reecrire("", 0, &b) == 0 && b.len == 0);

	/* ---- réglage : éteint sauf {"enabled": true} lisible */
	bool a = true;
	CHECK(mh_fond_reglage_lire("{\"enabled\":true}", 16, &a) && a);
	CHECK(mh_fond_reglage_lire("{\"enabled\": false}", 18, &a) && !a);
	CHECK(!mh_fond_reglage_lire("{\"enabled\":1}", 13, &a));
	CHECK(!mh_fond_reglage_lire("{}", 2, &a));
	CHECK(!mh_fond_reglage_lire("true", 4, &a));
	CHECK(!mh_fond_reglage_lire("{\"enabled\":true,\"enabled\":false}", 32, &a));

	/* ---- cache sur disque, faux amont */
	char dir[] = "/tmp/test-fond-carte-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	mh_fond_cfg cfg = {.plafond = 1024 * 1024, .duree_s = 30 * 86400, .recuperer = faux};
	snprintf(cfg.dir, sizeof cfg.dir, "%s", dir);
	snprintf(cfg.amont, sizeof cfg.amont, "%s", MH_FOND_AMONT);
	bool dc = true;

	/* chemin refusé : aucune requête */
	CHECK(servir(&cfg, "styles/evil", &b, &dc) == MH_FOND_REFUSE && appels == 0);
	CHECK(servir(&cfg, "../../etc/passwd", &b, &dc) == MH_FOND_REFUSE && appels == 0);

	/* style : demandé une fois, réécrit, puis servi du cache */
	rendre_texte = style;
	CHECK(servir(&cfg, "styles/liberty", &b, &dc) == MH_FOND_OK && !dc && appels == 1);
	CHECK(!strcmp(derniere, "https://tiles.openfreemap.org/styles/liberty"));
	CHECK(b.len > 0 && !contient(&b, "tiles.openfreemap.org/"));
	CHECK(servir(&cfg, "styles/liberty", &b, &dc) == MH_FOND_OK && dc && appels == 1);
	CHECK(b.len > 0 && contient(&b, "/carte-fond/sprites"));
	CHECK(fichiers(dir) == 1);
	rendre_texte = nullptr;

	/* tuile : 1 000 octets, rangée, comptée */
	rendre_octets = 1000;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/16/11.pbf", &b, &dc) == MH_FOND_OK && !dc && b.len == 1000);
	CHECK(appels == 2 && !strcmp(derniere, "https://tiles.openfreemap.org/planet/20261214_190122_pt/5/16/11.pbf"));
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/16/11.pbf", &b, &dc) == MH_FOND_OK && dc && b.len == 1000 && appels == 2);
	CHECK(fichiers(dir) == 2);

	/* police : espaces encodées à l'amont */
	CHECK(servir(&cfg, "fonts/Noto Sans Regular/0-255.pbf", &b, &dc) == MH_FOND_OK && appels == 3);
	CHECK(!strcmp(derniere, "https://tiles.openfreemap.org/fonts/Noto%20Sans%20Regular/0-255.pbf"));

	/* amont : 404 rendu tel quel, rien rangé ; injoignable ; trop gros (plafond de réponse) */
	rendre_statut = 404;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/0/0.pbf", &b, &dc) == MH_FOND_ABSENT && b.len == 0);
	rendre_statut = 500;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/0/1.pbf", &b, &dc) == MH_FOND_INJOIGNABLE);
	rendre_statut = 200;
	rendre_rc = -1;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/0/2.pbf", &b, &dc) == MH_FOND_INJOIGNABLE);
	rendre_rc = 0;
	rendre_octets = MH_FOND_CORPS_MAX + 1;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/0/3.pbf", &b, &dc) == MH_FOND_INJOIGNABLE && b.len == 0);
	rendre_octets = 0;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/0/4.pbf", &b, &dc) == MH_FOND_INJOIGNABLE);
	CHECK(fichiers(dir) == 3);
	int avant = appels;

	/* périmé (31 jours) : redemandé ; amont muet : la copie périmée est rendue (hors ligne) */
	vieillir(dir, 31);
	rendre_rc = -1;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/16/11.pbf", &b, &dc) == MH_FOND_OK && dc && b.len == 1000 &&
	      appels == avant + 1);
	rendre_rc = 0;
	rendre_octets = 700;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/16/11.pbf", &b, &dc) == MH_FOND_OK && !dc && b.len == 700 &&
	      appels == avant + 2);
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/16/11.pbf", &b, &dc) == MH_FOND_OK && dc && b.len == 700 &&
	      appels == avant + 2);

	/* sans dossier de cache : chaque demande va à l'amont, rien n'est écrit */
	mh_fond_cfg sans = cfg;
	sans.dir[0] = '\0';
	avant = appels;
	CHECK(servir(&sans, "planet/20261214_190122_pt/5/16/12.pbf", &b, &dc) == MH_FOND_OK && !dc);
	CHECK(servir(&sans, "planet/20261214_190122_pt/5/16/12.pbf", &b, &dc) == MH_FOND_OK && !dc && appels == avant + 2);
	CHECK(fichiers(dir) == 3);

	/* plafond du cache : 5 000 octets, tuiles de 1 000 octets ; les plus vieilles effacées */
	vider(dir);
	mh_fond_cfg petit = cfg;
	petit.plafond = 5000;
	rendre_octets = 1000;
	char p[128];
	for (int i = 0; i < 5; i++) {
		snprintf(p, sizeof p, "planet/20261214_190122_pt/5/1/%d.pbf", i);
		CHECK(servir(&petit, p, &b, &dc) == MH_FOND_OK);
		reculer(dir, 3600); /* les fichiers déjà là sont plus vieux que le suivant */
	}
	CHECK(fichiers(dir) == 5 && mh_fond_cache_octets(&petit) == 5000);
	CHECK(servir(&petit, "planet/20261214_190122_pt/5/1/5.pbf", &b, &dc) == MH_FOND_OK);
	CHECK(mh_fond_cache_octets(&petit) <= 4500 && fichiers(dir) <= 4);
	/* la plus récente est gardée */
	avant = appels;
	CHECK(servir(&petit, "planet/20261214_190122_pt/5/1/5.pbf", &b, &dc) == MH_FOND_OK && dc && appels == avant);
	/* le compte est relu du dossier après oubli */
	uint64_t compte = mh_fond_cache_octets(&petit);
	mh_fond_cache_oublier();
	CHECK(mh_fond_cache_octets(&petit) == compte);

	/* fichier du cache trafiqué (lien symbolique) : ignoré, redemandé à l'amont */
	vider(dir);
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/2/0.pbf", &b, &dc) == MH_FOND_OK);
	DIR *d = opendir(dir);
	struct dirent *e;
	char nom[1024] = "";
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			snprintf(nom, sizeof nom, "%s/%s", dir, e->d_name);
	if (d)
		closedir(d);
	CHECK(nom[0] && unlink(nom) == 0 && symlink("/etc/hostname", nom) == 0);
	avant = appels;
	CHECK(servir(&cfg, "planet/20261214_190122_pt/5/2/0.pbf", &b, &dc) == MH_FOND_OK && !dc && appels == avant + 1);

	/* dossier du cache absent : créé (0700) au premier morceau gardé */
	mh_fond_cache_oublier();
	mh_fond_cfg neuf = cfg;
	snprintf(neuf.dir, sizeof neuf.dir, "%s/neuf", dir);
	CHECK(servir(&neuf, "planet/20261214_190122_pt/5/3/0.pbf", &b, &dc) == MH_FOND_OK && !dc);
	struct stat sn;
	CHECK(lstat(neuf.dir, &sn) == 0 && S_ISDIR(sn.st_mode) && (sn.st_mode & 0777) == 0700 && fichiers(neuf.dir) == 1);
	avant = appels;
	CHECK(servir(&neuf, "planet/20261214_190122_pt/5/3/0.pbf", &b, &dc) == MH_FOND_OK && dc && appels == avant);
	vider(neuf.dir);
	CHECK(rmdir(neuf.dir) == 0);
	mh_fond_cache_oublier();

	CHECK(toutes_amont);
	vider(dir);
	(void)rmdir(dir);
	mh_buf_free(&b);
	printf("test_fond_carte : %d vérification(s), %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
