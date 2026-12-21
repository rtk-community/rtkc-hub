/*
 * Carte de couverture VBS (src/statics_carte.c, hub C seulement) : liste fermée des fichiers
 * d'ECharts et des fonds de carte, contrôle de taille et d'empreinte au chargement, recherche
 * exacte du nom (« .. », chemin absolu, nom encodé, inconnu, octet nul : refusés), groupes absents
 * (hub qui démarre sans la carte) et fichiers altérés (hub qui refuse de démarrer).
 *
 *   build/test-carte-san [dossier statique]   (défaut : ../../crates/hub/static)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <openssl/evp.h>

#include "b64.h"
#include "statics_carte.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static const mh_carte_file *trouve(mh_carte_groupe g, const char *s)
{
	return mh_carte_find(g, s, strlen(s));
}

/* Contenu du fichier sur disque identique à celui servi. */
static bool meme_que_disque(const char *dir, const char *rel, const mh_carte_file *f)
{
	char p[4096];
	snprintf(p, sizeof p, "%s/%s", dir, rel);
	FILE *fp = fopen(p, "rb");
	if (!fp || !f)
		return fp ? (fclose(fp), false) : false;
	bool ok = true;
	size_t off = 0, n;
	char b[65536];
	while ((n = fread(b, 1, sizeof b, fp)) > 0) {
		if (off + n > f->len || memcmp(f->data + off, b, n) != 0)
			ok = false;
		off += n;
	}
	fclose(fp);
	return ok && off == f->len;
}

static void noms(void)
{
	const char *bons[] = {"monde.json", "pays/FRA.json", "fr/53.json", "a-b_c/d.e.json"};
	const char *mauvais[] = {"index.json", "../index.json", "pays/../monde.json", "/etc/passwd.json",
				 "pays//FRA.json", "pays/FRA.js", "pays/FRA.json ", "pays\\FRA.json",
				 "pays/%2e%2e.json", ".json", "pays/.json", "é.json", ""};
	for (size_t i = 0; i < sizeof bons / sizeof bons[0]; i++)
		CHECK(mh_carte_geo_name_ok(bons[i]));
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++)
		CHECK(!mh_carte_geo_name_ok(mauvais[i]));
}

static void vrai_dossier(const char *dir)
{
	char err[512] = "";
	int r = mh_carte_load(dir, err, sizeof err);
	if (r != 0)
		fprintf(stderr, "chargement : %s\n", err);
	CHECK(r == 0);
	CHECK(mh_carte_count(MH_CARTE_ECHARTS) == 5);
	CHECK(mh_carte_count(MH_CARTE_GEO) > 200);
	const mh_carte_file *e = trouve(MH_CARTE_ECHARTS, "echarts.min.js");
	CHECK(e && !strcmp(e->mime, "text/javascript; charset=utf-8"));
	CHECK(meme_que_disque(dir, "vendor/echarts/echarts.min.js", e));
	/* Empreinte du fichier servi = celle que la page exige (SRI d'index.html). */
	unsigned char h[32];
	unsigned int hl = 0;
	char b64[64] = "";
	if (e && EVP_Digest(e->data, e->len, h, &hl, EVP_sha256(), nullptr) == 1) {
		size_t bl = mh_b64_encode(MH_B64_STD, h, 32, b64);
		while (bl % 4)
			b64[bl++] = '=';
		b64[bl] = '\0';
	}
	CHECK(!strcmp(b64, "tmslrrTfhOMxmdwhaUAU0zbSIsvZ3rDlp8FL1qoND9A="));
	CHECK(trouve(MH_CARTE_ECHARTS, "LICENSE") && !strcmp(trouve(MH_CARTE_ECHARTS, "LICENSE")->mime, "text/plain; charset=utf-8"));
	CHECK(trouve(MH_CARTE_ECHARTS, "LICENSE-zrender") && trouve(MH_CARTE_ECHARTS, "LICENSE-d3") && trouve(MH_CARTE_ECHARTS, "NOTICE"));
	const mh_carte_file *g = trouve(MH_CARTE_GEO, "pays/FRA.json");
	CHECK(g && !strcmp(g->mime, "application/json; charset=utf-8") && meme_que_disque(dir, "geo/pays/FRA.json", g));
	CHECK(meme_que_disque(dir, "geo/index.json", trouve(MH_CARTE_GEO, "index.json")));
	CHECK(trouve(MH_CARTE_GEO, "monde.json") && trouve(MH_CARTE_GEO, "fr/53.json"));
	/* Refusés : hors de la liste, autre groupe, sortie du dossier, encodé, casse, octet nul. */
	const char *refus_geo[] = {"../index.html", "../vendor/echarts/echarts.min.js", "/etc/passwd", "SOURCES.md",
				   "pays/fra.json", "pays%2FFRA.json", "pays/FRA.json/", "./monde.json", "pays",
				   "echarts.min.js", ""};
	for (size_t i = 0; i < sizeof refus_geo / sizeof refus_geo[0]; i++)
		CHECK(!trouve(MH_CARTE_GEO, refus_geo[i]));
	const char *refus_ec[] = {"README.md", "../leaflet/leaflet.js", "echarts.js", "ECHARTS.MIN.JS", "monde.json",
				  "echarts.min.js?v=6.1.0"};
	for (size_t i = 0; i < sizeof refus_ec / sizeof refus_ec[0]; i++)
		CHECK(!trouve(MH_CARTE_ECHARTS, refus_ec[i]));
	CHECK(!mh_carte_find(MH_CARTE_ECHARTS, "echarts.min.js\0x", 16));
	CHECK(!mh_carte_find(MH_CARTE_ECHARTS, "echarts.min.j", 13));
	CHECK(!mh_carte_find((mh_carte_groupe)7, "monde.json", 10));
	/* MapLibre GL JS 6.23.0 (fond de carte de Vigie) : quatre fichiers, le module tel que publié. */
	CHECK(mh_carte_count(MH_CARTE_MAPLIBRE) == 4);
	const mh_carte_file *ml = trouve(MH_CARTE_MAPLIBRE, "maplibre-gl.mjs");
	CHECK(ml && !strcmp(ml->mime, "text/javascript; charset=utf-8") && meme_que_disque(dir, "vendor/maplibre/maplibre-gl.mjs", ml));
	char hex[65] = "";
	if (ml && EVP_Digest(ml->data, ml->len, h, &hl, EVP_sha256(), nullptr) == 1)
		for (size_t i = 0; i < 32; i++)
			snprintf(hex + 2 * i, 3, "%02x", h[i]);
	CHECK(!strcmp(hex, "1ce86186e195e19e7c85ca7245183b3d939bd41d393b2345ba77361ddee72361"));
	CHECK(trouve(MH_CARTE_MAPLIBRE, "maplibre-gl-worker.mjs") && trouve(MH_CARTE_MAPLIBRE, "LICENSE.txt"));
	CHECK(trouve(MH_CARTE_MAPLIBRE, "maplibre-gl.css") && !strcmp(trouve(MH_CARTE_MAPLIBRE, "maplibre-gl.css")->mime, "text/css; charset=utf-8"));
	const char *refus_ml[] = {"README.md", "maplibre-gl.mjs.map", "../echarts/echarts.min.js", "maplibre-gl.js", "maplibre-gl-dev.mjs",
				  "maplibre-gl.mjs?v=6.23.0", ""};
	for (size_t i = 0; i < sizeof refus_ml / sizeof refus_ml[0]; i++)
		CHECK(!trouve(MH_CARTE_MAPLIBRE, refus_ml[i]));
	mh_carte_free();
	CHECK(mh_carte_count(MH_CARTE_GEO) == 0 && !trouve(MH_CARTE_GEO, "monde.json"));
}

static void ecrire(const char *path, const char *s)
{
	FILE *f = fopen(path, "wb");
	CHECK(f != nullptr);
	if (f) {
		fputs(s, f);
		fclose(f);
	}
}

/* Petit dossier fabriqué : absent, complet, altéré, nom refusé, fichier d'ECharts manquant. */
static void dossier_fabrique(void)
{
	char dir[] = "/tmp/test-carte-XXXXXX";
	CHECK(mkdtemp(dir) != nullptr);
	char p[512], err[512];
	/* Rien : le hub démarre, les deux groupes coupés. */
	CHECK(mh_carte_load(dir, err, sizeof err) == 0);
	CHECK(mh_carte_count(MH_CARTE_ECHARTS) == 0 && mh_carte_count(MH_CARTE_GEO) == 0 && mh_carte_count(MH_CARTE_MAPLIBRE) == 0);
	mh_carte_free();
	/* geo/ complet : « {} » (2 octets), empreinte RBNvo1WzZ4oRRq0W9+hknpT7T8If536DEMBg9hyq/4o=. */
	snprintf(p, sizeof p, "%s/geo", dir);
	CHECK(mkdir(p, 0700) == 0);
	snprintf(p, sizeof p, "%s/geo/a.json", dir);
	ecrire(p, "{}");
	snprintf(p, sizeof p, "%s/geo/index.json", dir);
	ecrire(p, "{\"files\": {\"a.json\": {\"bytes\": 2, \"sha256\": \"RBNvo1WzZ4oRRq0W9+hknpT7T8If536DEMBg9hyq/4o=\"}}}");
	CHECK(mh_carte_load(dir, err, sizeof err) == 0);
	CHECK(mh_carte_count(MH_CARTE_GEO) == 2 && trouve(MH_CARTE_GEO, "a.json") && trouve(MH_CARTE_GEO, "index.json"));
	mh_carte_free();
	/* Fichier altéré (même taille) : refus de démarrer. */
	snprintf(p, sizeof p, "%s/geo/a.json", dir);
	ecrire(p, "[]");
	err[0] = '\0';
	CHECK(mh_carte_load(dir, err, sizeof err) == -1 && strstr(err, "empreinte"));
	CHECK(mh_carte_count(MH_CARTE_GEO) == 0);
	/* Nom qui sort du dossier : refusé avant toute lecture. */
	snprintf(p, sizeof p, "%s/geo/index.json", dir);
	ecrire(p, "{\"files\": {\"../x.json\": {\"bytes\": 2, \"sha256\": \"x\"}}}");
	CHECK(mh_carte_load(dir, err, sizeof err) == -1 && strstr(err, "refusée"));
	ecrire(p, "{\"files\": {}}");
	CHECK(mh_carte_load(dir, err, sizeof err) == -1);
	ecrire(p, "pas du json");
	CHECK(mh_carte_load(dir, err, sizeof err) == -1);
	snprintf(p, sizeof p, "%s/geo/index.json", dir);
	unlink(p);
	snprintf(p, sizeof p, "%s/geo/a.json", dir);
	unlink(p);
	snprintf(p, sizeof p, "%s/geo", dir);
	rmdir(p);
	/* ECharts présent mais une licence manquante : refus. */
	snprintf(p, sizeof p, "%s/vendor", dir);
	CHECK(mkdir(p, 0700) == 0);
	snprintf(p, sizeof p, "%s/vendor/echarts", dir);
	CHECK(mkdir(p, 0700) == 0);
	const char *ef[] = {"echarts.min.js", "LICENSE", "NOTICE", "LICENSE-d3"};
	for (size_t i = 0; i < 4; i++) {
		snprintf(p, sizeof p, "%s/vendor/echarts/%s", dir, ef[i]);
		ecrire(p, "x");
	}
	CHECK(mh_carte_load(dir, err, sizeof err) == -1 && strstr(err, "LICENSE-zrender"));
	snprintf(p, sizeof p, "%s/vendor/echarts/LICENSE-zrender", dir);
	ecrire(p, "x");
	CHECK(mh_carte_load(dir, err, sizeof err) == 0 && mh_carte_count(MH_CARTE_ECHARTS) == 5);
	mh_carte_free();
	const char *tous[] = {"echarts.min.js", "LICENSE", "NOTICE", "LICENSE-d3", "LICENSE-zrender"};
	for (size_t i = 0; i < 5; i++) {
		snprintf(p, sizeof p, "%s/vendor/echarts/%s", dir, tous[i]);
		unlink(p);
	}
	snprintf(p, sizeof p, "%s/vendor/echarts", dir);
	rmdir(p);
	snprintf(p, sizeof p, "%s/vendor", dir);
	rmdir(p);
	CHECK(rmdir(dir) == 0);
}

int main(int argc, char **argv)
{
	const char *dir = argc > 1 ? argv[1] : "../../crates/hub/static";
	noms();
	vrai_dossier(dir);
	dossier_fabrique();
	if (failures) {
		fprintf(stderr, "test-carte : %d échec(s) sur %d vérifications\n", failures, checks);
		return 1;
	}
	printf("test-carte : %d vérifications réussies (ECharts et fonds de carte, hub C seulement)\n", checks);
	return 0;
}
