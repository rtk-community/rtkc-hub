/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement, milieu et type deviné des rovers (src/rover_type.c, propre au hub C) : couches
 * GeoJSON (lecture, point dans le polygone, trous, distance au bord), milieu terre/mer/inconnu,
 * cap, règles du type (lecture stricte, écriture relue à l'identique, première règle qui convient)
 * et champ CSV protégé contre les formules. Avec un dossier en argument (geo/ du hub), essaie aussi
 * les vrais fonds de carte. Le côté base et routes est essayé par tools/essai_rovers_mouvement.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rover_type.h"
#include "rovers.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

static int couche(const char *s, mh_couche *c)
{
	return mh_couche_lire(s, strlen(s), c);
}

static void milieux(void)
{
	mh_milieu m;
	CHECK(!strcmp(mh_milieu_str(MH_MILIEU_TERRE), "terre"));
	CHECK(!strcmp(mh_milieu_str(MH_MILIEU_MER), "mer"));
	CHECK(!strcmp(mh_milieu_str(MH_MILIEU_AIR), "air"));
	CHECK(!strcmp(mh_milieu_str(MH_MILIEU_INCONNU), "inconnu"));
	CHECK(!strcmp(mh_milieu_str((mh_milieu)42), "inconnu"));
	CHECK(mh_milieu_lire("mer", 3, &m) && m == MH_MILIEU_MER);
	CHECK(!mh_milieu_lire("merx", 4, &m));
	CHECK(!mh_milieu_lire("me", 2, &m));
	/* Mêmes noms et même ordre que rovers.c (mh_rv_class_str). */
	static const char *const noms[] = {"inconnu", "statique", "pieton", "agricole",
					   "vehicule", "drone", "position_fixe", "mobile"};
	CHECK(sizeof noms / sizeof noms[0] == MH_RV_NCLASS);
	for (int i = 0; i < (int)(sizeof noms / sizeof noms[0]); i++)
		CHECK(mh_type_classe(noms[i]) == i);
	CHECK(mh_type_classe("drone") == MH_RV_DRONE && mh_type_classe("mobile") == MH_RV_MOBILE);
	CHECK(mh_type_classe("Drone") == -1 && mh_type_classe("") == -1 && mh_type_classe(nullptr) == -1);
}

/* Carré [0,1]×[0,1] (lon, lat) avec un trou [0.4,0.6]², id « AAA » ; île [3,4]×[0,1] dans un
 * MultiPolygon, id « BBB ». */
static const char CARRE[] =
    "{\"type\":\"FeatureCollection\",\"features\":["
    "{\"type\":\"Feature\",\"properties\":{\"id\":\"AAA\"},\"geometry\":{\"type\":\"Polygon\",\"coordinates\":"
    "[[[0,0],[1,0],[1,1],[0,1],[0,0]],[[0.4,0.4],[0.6,0.4],[0.6,0.6],[0.4,0.6],[0.4,0.4]]]}},"
    "{\"type\":\"Feature\",\"properties\":{\"id\":\"BBB\"},\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":"
    "[[[[3,0],[4,0],[4,1],[3,1],[3,0]]]]}}]}";

static void couches(void)
{
	mh_couche c;
	CHECK(couche(CARRE, &c) == 0 && c.n == 2);
	CHECK(!strcmp(c.z[0].id, "AAA") && c.z[0].na == 2 && !strcmp(c.z[1].id, "BBB") && c.z[1].na == 1);
	bool in;
	double d;
	const char *ids[4];
	size_t n;
	mh_couche_point(&c, 0.2, 0.2, 50, &in, &d, ids, 4, &n);
	CHECK(in && n == 1 && !strcmp(ids[0], "AAA"));
	CHECK(fabs(d - 0.2 * 111.19) < 0.5);
	mh_couche_point(&c, 0.5, 0.5, 50, &in, &d, ids, 4, &n); /* dans le trou */
	CHECK(!in && fabs(d - 0.1 * 111.19) < 0.5);
	mh_couche_point(&c, 0.5, 3.5, 50, &in, &d, ids, 4, &n);
	CHECK(in && n == 1 && !strcmp(ids[0], "BBB"));
	mh_couche_point(&c, 0.5, 2.0, 50, &in, &d, ids, 4, &n); /* entre les deux, à 1° de chacun */
	CHECK(!in && n == 0 && isinf(d));
	mh_couche_point(&c, 0.5, 2.0, 200, &in, &d, ids, 4, &n);
	CHECK(!in && n == 2 && fabs(d - 111.19) < 1.0);
	mh_couche_point(&c, NAN, 0.5, 50, &in, &d, ids, 4, &n);
	CHECK(!in && n == 0);
	mh_couche_free(&c);
	mh_couche_free(&c); /* deux fois : sans effet */

	const char *mauvais[] = {
	    "",
	    "[]",
	    "{\"type\":\"FeatureCollection\"}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Point\",\"coordinates\":[0,0]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0]]]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[181,1]]]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,0],[1,91]]]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[[[0,0],[1,\"a\"],[1,1]]]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"Polygon\",\"coordinates\":[]}}]}",
	    "{\"features\":[{\"geometry\":{\"type\":\"MultiPolygon\",\"coordinates\":[]}}]}",
	    "{\"features\":[{}]}",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		CHECK(couche(mauvais[i], &c) == -1 && c.n == 0 && c.z == nullptr);
	}
	CHECK(mh_couche_lire(nullptr, 0, &c) == -1);
	CHECK(couche("{\"features\":[]}", &c) == 0 && c.n == 0);
	mh_couche_free(&c);
}

/* Fonds de carte synthétiques : « monde » = le carré AAA sans trou ; pays AAA = même carré. */
static mh_couche g_pays;
static bool g_pays_ok;
static const mh_couche *pays(const char *id, void *arg)
{
	(void)arg;
	return g_pays_ok && !strcmp(id, "AAA") ? &g_pays : nullptr;
}

static void milieu_sol(void)
{
	static const char M[] = "{\"features\":[{\"properties\":{\"id\":\"AAA\"},\"geometry\":{\"type\":\"Polygon\","
				"\"coordinates\":[[[0,0],[1,0],[1,1],[0,1],[0,0]]]}}]}";
	mh_couche monde;
	CHECK(couche(M, &monde) == 0);
	CHECK(couche(M, &g_pays) == 0);
	g_pays_ok = true;
	double mg;
	const char *src;
	/* Loin de tout bord : le monde suffit. */
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 0.5, &mg, &src) == MH_MILIEU_TERRE && !strcmp(src, "monde"));
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 3.0, &mg, &src) == MH_MILIEU_MER && !strcmp(src, "monde"));
	/* Près du bord, dedans : terre d'après le pays. */
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 0.99, &mg, &src) == MH_MILIEU_TERRE && !strcmp(src, "pays"));
	/* Dehors à ~6,7 km du bord : mer ; à ~1,1 km : inconnu. */
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 1.06, &mg, &src) == MH_MILIEU_MER && !strcmp(src, "pays"));
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 1.01, &mg, &src) == MH_MILIEU_INCONNU);
	/* Pays absent : inconnu près du bord. */
	g_pays_ok = false;
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 0.5, 1.06, &mg, &src) == MH_MILIEU_INCONNU && !strcmp(src, "monde"));
	CHECK(mh_milieu_sol(&monde, nullptr, nullptr, 0.5, 0.99, &mg, &src) == MH_MILIEU_INCONNU);
	/* Sans monde, ou position impossible. */
	CHECK(mh_milieu_sol(nullptr, pays, nullptr, 0.5, 0.5, &mg, &src) == MH_MILIEU_INCONNU && !strcmp(src, "aucune"));
	CHECK(mh_milieu_sol(&monde, pays, nullptr, 91.0, 0.5, &mg, &src) == MH_MILIEU_INCONNU);
	CHECK(mh_milieu_sol(&monde, pays, nullptr, NAN, 0.5, &mg, &src) == MH_MILIEU_INCONNU);
	mh_couche_free(&monde);
	mh_couche_free(&g_pays);
}

/* Vrais fonds du hub (geo/monde.json, geo/pays/<id>.json). */
static char *lire_fichier(const char *dir, const char *nom, size_t *n)
{
	char p[1024];
	snprintf(p, sizeof p, "%s/%s", dir, nom);
	FILE *f = fopen(p, "rb");
	if (!f)
		return nullptr;
	char *buf = nullptr;
	if (fseek(f, 0, SEEK_END) == 0) {
		long l = ftell(f);
		if (l > 0 && fseek(f, 0, SEEK_SET) == 0 && (buf = malloc((size_t)l)) && fread(buf, 1, (size_t)l, f) != (size_t)l) {
			free(buf);
			buf = nullptr;
		}
		*n = l > 0 ? (size_t)l : 0;
	}
	fclose(f);
	return buf;
}

static const char *g_dir;
enum { NPAYS = 32 };
static struct {
	char id[16];
	mh_couche c;
	bool ok;
} g_cache[NPAYS];
static size_t g_ncache;

static const mh_couche *vrai_pays(const char *id, void *arg)
{
	(void)arg;
	for (size_t i = 0; i < g_ncache; i++)
		if (!strcmp(g_cache[i].id, id))
			return g_cache[i].ok ? &g_cache[i].c : nullptr;
	if (g_ncache == NPAYS || strlen(id) >= sizeof g_cache[0].id)
		return nullptr;
	char nom[64];
	snprintf(nom, sizeof nom, "pays/%s.json", id);
	size_t n = 0;
	char *s = lire_fichier(g_dir, nom, &n);
	size_t k = g_ncache++;
	snprintf(g_cache[k].id, sizeof g_cache[k].id, "%s", id);
	g_cache[k].ok = s && mh_couche_lire(s, n, &g_cache[k].c) == 0;
	free(s);
	return g_cache[k].ok ? &g_cache[k].c : nullptr;
}

static void vrais_fonds(const char *dir)
{
	g_dir = dir;
	size_t n = 0;
	char *s = lire_fichier(dir, "monde.json", &n);
	CHECK(s != nullptr);
	if (!s)
		return;
	mh_couche monde;
	CHECK(mh_couche_lire(s, n, &monde) == 0 && monde.n > 200);
	free(s);
	static const struct {
		double lat, lon;
		mh_milieu m;
		const char *nom;
	} pts[] = {
	    {48.8566, 2.3522, MH_MILIEU_TERRE, "Paris"},
	    {45.7640, 4.8357, MH_MILIEU_TERRE, "Lyon"},
	    {46.20, 6.15, MH_MILIEU_TERRE, "Genève (frontière)"},
	    {45.50, -3.00, MH_MILIEU_MER, "golfe de Gascogne"},
	    {42.50, 5.00, MH_MILIEU_MER, "golfe du Lion"},
	    {40.00, -40.00, MH_MILIEU_MER, "Atlantique"},
	    {50.20, 0.50, MH_MILIEU_MER, "Manche"},
	    {-33.87, 151.21, MH_MILIEU_TERRE, "Sydney"},
	};
	for (size_t i = 0; i < sizeof pts / sizeof pts[0]; i++) {
		double mg;
		const char *src;
		mh_milieu m = mh_milieu_sol(&monde, vrai_pays, nullptr, pts[i].lat, pts[i].lon, &mg, &src);
		if (m != pts[i].m)
			fprintf(stderr, "%s : %s (%s)\n", pts[i].nom, mh_milieu_str(m), src);
		CHECK(m == pts[i].m);
	}
	mh_couche_free(&monde);
	for (size_t i = 0; i < g_ncache; i++)
		mh_couche_free(&g_cache[i].c);
}

static void caps(void)
{
	CHECK(fabs(mh_cap_deg(45, 5, 45.01, 5)) < 1e-9);
	CHECK(fabs(mh_cap_deg(0, 5, 0, 5.01) - 90.0) < 1e-6);
	CHECK(fabs(mh_cap_deg(45, 5, 44.99, 5) - 180.0) < 1e-6);
	CHECK(fabs(mh_cap_deg(0, 5, 0, 4.99) - 270.0) < 1e-6);
	double c = mh_cap_deg(45, 5, 45.01, 4.9999999);
	CHECK(c >= 0.0 && c < 360.0);
}

static int regles(const char *s, mh_type_regles *r, char *err)
{
	return mh_type_regles_lire(s, strlen(s), r, err, 256);
}

static void regles_type(void)
{
	mh_type_regles r, r2;
	char err[256];
	CHECK(regles(MH_TYPE_REGLES_DEFAUT, &r, err) == 0 && r.n == 8);
	CHECK(!strcmp(r.r[0].kind, "bateau") && !strcmp(r.r[7].kind, "a_pied"));
	/* Écrites puis relues : les mêmes, et le texte est stable. */
	mh_buf a, b;
	mh_buf_init(&a, 0);
	mh_buf_init(&b, 0);
	CHECK(mh_type_regles_json(&r, &a) == 0);
	CHECK(mh_type_regles_lire(a.data, a.len, &r2, err, sizeof err) == 0 && r2.n == r.n);
	CHECK(memcmp(&r, &r2, sizeof r) == 0);
	CHECK(mh_type_regles_json(&r2, &b) == 0 && a.len == b.len && !memcmp(a.data, b.data, a.len));
	mh_buf_free(&a);
	mh_buf_free(&b);

	CHECK(regles("{\"rules\":[{\"kind\":\"x\",\"label\":\"X\"}]}", &r, err) == 0 && r.n == 1);
	CHECK(regles("{\"rules\":[{\"kind\":\"rapide\",\"label\":\"Rapide\",\"when\":{\"speed_min_kmh\":50,"
		     "\"speed_max_kmh\":200.5}}]}",
		     &r, err) == 0 &&
	      r.r[0].has_vmin && r.r[0].has_vmax && r.r[0].vmax_kmh == 200.5);
	const char *mauvais[] = {
	    "",
	    "[]",
	    "{\"rules\":[]}",
	    "{\"rules\":[], \"autre\":1}",
	    "{\"rules\":{}}",
	    "{\"rules\":[1]}",
	    "{\"rules\":[{\"kind\":\"x\"}]}",
	    "{\"rules\":[{\"label\":\"X\"}]}",
	    "{\"rules\":[{\"kind\":\"X\",\"label\":\"X\"}]}",
	    "{\"rules\":[{\"kind\":\"inconnu\",\"label\":\"X\"}]}",
	    "{\"rules\":[{\"kind\":\"aaaaaaaaaaaaaaaaaaaaaaaa\",\"label\":\"X\"}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"\"}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"a\\nb\"}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"a\\u0085b\"}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"autre\":1}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\"},{\"kind\":\"x\",\"label\":\"Y\"}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":[]}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"class\":[\"avion\"]}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"class\":[]}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"medium\":[\"espace\"]}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"quality\":[10]}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"quality\":[1.5]}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"speed_min_kmh\":-1}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"speed_max_kmh\":2001}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"speed_min_kmh\":10,\"speed_max_kmh\":5}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\",\"when\":{\"altitude\":1}}]}",
	    "{\"rules\":[{\"kind\":\"x\",\"label\":\"X\"}],\"rules\":[]}",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		err[0] = '\0';
		int rc = regles(mauvais[i], &r, err);
		if (rc != -1)
			fprintf(stderr, "accepté : %s\n", mauvais[i]);
		CHECK(rc == -1 && r.n == 0 && err[0] != '\0');
	}
	/* Label en UTF-8 invalide. */
	CHECK(mh_type_regles_lire("{\"rules\":[{\"kind\":\"x\",\"label\":\"\xff\"}]}", 36, &r, err, sizeof err) == -1);
	/* 17 règles : refusé ; 16 : accepté. */
	mh_buf g;
	mh_buf_init(&g, 0);
	mh_buf_puts(&g, "{\"rules\":[");
	for (int i = 0; i < 17; i++)
		mh_buf_putf(&g, "%s{\"kind\":\"k%d\",\"label\":\"K\"}", i ? "," : "", i);
	mh_buf_puts(&g, "]}");
	CHECK(mh_type_regles_lire(g.data, g.len, &r, err, sizeof err) == -1);
	mh_buf_reset(&g);
	mh_buf_puts(&g, "{\"rules\":[");
	for (int i = 0; i < 16; i++)
		mh_buf_putf(&g, "%s{\"kind\":\"k%d\",\"label\":\"K\"}", i ? "," : "", i);
	mh_buf_puts(&g, "]}");
	CHECK(mh_type_regles_lire(g.data, g.len, &r, err, sizeof err) == 0 && r.n == 16);
	mh_buf_free(&g);
}

static const char *devine(const mh_type_regles *r, int classe, int dom, int q, double v, mh_milieu m)
{
	mh_type_entree e = {.classe = classe, .dominante = dom, .has_q = q >= 0, .qualite = q, .has_v = v >= 0,
			    .v_kmh = v, .milieu = m};
	int i = mh_type_deviner(r, &e);
	return i < 0 ? "inconnu" : r->r[i].kind;
}

static void deviner(void)
{
	mh_type_regles r;
	char err[256];
	CHECK(regles(MH_TYPE_REGLES_DEFAUT, &r, err) == 0);
	const mh_milieu T = MH_MILIEU_TERRE, M = MH_MILIEU_MER, A = MH_MILIEU_AIR, I = MH_MILIEU_INCONNU;
	CHECK(!strcmp(devine(&r, MH_RV_DRONE, -1, 4, 30, A), "drone"));
	CHECK(!strcmp(devine(&r, MH_RV_VEHICULE, -1, 4, 30, M), "bateau"));
	CHECK(!strcmp(devine(&r, MH_RV_STATIQUE, -1, 4, 0, M), "bateau"));
	CHECK(!strcmp(devine(&r, MH_RV_POSITION_FIXE, -1, 4, 0, T), "position_fixe"));
	CHECK(!strcmp(devine(&r, MH_RV_STATIQUE, -1, 4, 0, T), "geometre"));
	CHECK(!strcmp(devine(&r, MH_RV_STATIQUE, -1, 5, 0, I), "geometre"));
	CHECK(!strcmp(devine(&r, MH_RV_STATIQUE, -1, 1, 0, T), "inconnu"));
	CHECK(!strcmp(devine(&r, MH_RV_STATIQUE, -1, -1, 0, T), "inconnu")); /* qualité inconnue */
	CHECK(!strcmp(devine(&r, MH_RV_MOBILE, MH_RV_AGRICOLE, 4, 8, T), "agricole"));
	CHECK(!strcmp(devine(&r, MH_RV_MOBILE, -1, 4, 10, T), "travaux_publics"));
	CHECK(!strcmp(devine(&r, MH_RV_MOBILE, -1, 4, 40, T), "inconnu"));
	CHECK(!strcmp(devine(&r, MH_RV_MOBILE, -1, 4, -1, T), "inconnu")); /* vitesse inconnue */
	CHECK(!strcmp(devine(&r, MH_RV_VEHICULE, -1, 4, 80, T), "voiture"));
	CHECK(!strcmp(devine(&r, MH_RV_VEHICULE, -1, 4, 80, I), "voiture"));
	CHECK(!strcmp(devine(&r, MH_RV_PIETON, -1, 4, 4, T), "a_pied"));
	CHECK(!strcmp(devine(&r, -1, -1, -1, -1, I), "inconnu"));
	CHECK(!strcmp(devine(&r, 99, 99, 42, NAN, (mh_milieu)9), "inconnu"));
	/* Règle sans condition : convient toujours. */
	CHECK(regles("{\"rules\":[{\"kind\":\"tout\",\"label\":\"Tout\"}]}", &r, err) == 0);
	CHECK(!strcmp(devine(&r, -1, -1, -1, -1, I), "tout"));
}

static void csv(void)
{
	static const struct {
		const char *in, *out;
	} cas[] = {
	    {"NANTES", "NANTES"},
	    {"", ""},
	    {"a,b", "\"a,b\""},
	    {"a;b", "\"a;b\""},
	    {"a\"b", "\"a\"\"b\""},
	    {"a\nb", "\"a\nb\""},
	    {"=1+1", "\"'=1+1\""},
	    {"+33", "\"'+33\""},
	    {"-2", "\"'-2\""},
	    {"@SUM(A1)", "\"'@SUM(A1)\""},
	    {"\tx", "\"'\tx\""},
	    {"=\"a\"", "\"'=\"\"a\"\"\""},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		mh_buf b;
		mh_buf_init(&b, 0);
		mh_csv_champ(cas[i].in, strlen(cas[i].in), &b);
		size_t n = strlen(cas[i].out);
		CHECK(b.len == n && (n == 0 || !memcmp(b.data, cas[i].out, n)));
		mh_buf_free(&b);
	}
}

int main(int argc, char **argv)
{
	milieux();
	couches();
	milieu_sol();
	caps();
	regles_type();
	deviner();
	csv();
	if (argc > 1)
		vrais_fonds(argv[1]);
	printf("test_rover_type : %d vérifications, %d échec(s)%s\n", checks, failures,
	       argc > 1 ? "" : " (sans les vrais fonds de carte)");
	return failures ? 1 : 0;
}
