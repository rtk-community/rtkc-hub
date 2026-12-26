/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altimétrie (src/raster.c, src/geoide.c, src/relief.c, src/altimetrie.c ; propres au hub C).
 *
 *   - VRAIES DONNÉES : extraits de RAF20 (IGN, Etalab 2.0), EGM2008 et EGM96 (NGA, domaine public)
 *     autour de Paris, découpés dans les grilles de PROJ-data (tests/donnees/altimetrie, origine
 *     dans LISEZMOI.md), en GeoTIFF et en GTX ; valeurs attendues données par `cct` (PROJ 9.9,
 *     +proj=vgridshift) sur les grilles ENTIÈRES.
 *   - Lambert-93 : valeurs attendues données par `cs2cs EPSG:4171 EPSG:2154` (PROJ 9.9).
 *   - CAS SYNTHÉTIQUES (tools/alti_grilles.py synthetiques) : fonctions affines, que
 *     l'interpolation bilinéaire rend exactement ; toutes les sortes de GeoTIFF lues, GTX mondial
 *     (0 à 360°), ASCII Grid corner et center, dalles au nom des Copernicus de part et d'autre de
 *     50° N, dalles IGN en Lambert-93 (5 m et 25 m) ; valeurs dans attendus.json.
 *   - Réglages, choix automatique du géoïde, calcul de la hauteur au-dessus du sol.
 *
 *   build/test-altimetrie-san tests/donnees/altimetrie DOSSIER_SYNTHETIQUE
 *
 * Outil pour la comparaison avec PROJ (tools/compare_alti_proj.py) :
 *   build/test-altimetrie-san --grille FICHIER      lit « x y » par ligne, écrit la valeur interpolée
 *   build/test-altimetrie-san --noeuds FICHIER      lit « ligne colonne », écrit la valeur du nœud
 *   build/test-altimetrie-san --lambert93           lit « lat lon », écrit « x y »
 *   build/test-altimetrie-san --relief SOURCE DOSSIER  lit « lat lon », écrit l'altitude du sol
 */
#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "altimetrie.h"
#include "geoide.h"
#include "raster.h"
#include "relief.h"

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

static char chemin_buf[1024];

static const char *chemin(const char *d, const char *f)
{
	snprintf(chemin_buf, sizeof chemin_buf, "%s/%s", d, f);
	return chemin_buf;
}

/* ------------------------------------------------------------------ Lambert-93 */

static void lambert(void)
{
	/* (lat, lon) → (x, y) de cs2cs -f %.6f EPSG:4171 EPSG:2154 (PROJ 9.9). */
	static const double ref[][4] = {
	    {48.8566, 2.3522, 652469.022709, 6862035.259420},  {43.2965, 5.3698, 892390.221566, 6247035.256802},
	    {50.6292, 3.0573, 704061.145891, 7059136.589459},  {42.6976, 9.4509, 1228641.414880, 6199160.625455},
	    {46.5, 3.0, 700000.000000, 6600000.000000},
	};
	for (size_t i = 0; i < sizeof ref / sizeof ref[0]; i++) {
		double x, y;
		CHECK(mh_lambert93(ref[i][0], ref[i][1], &x, &y));
		CHECK(proche(x, ref[i][2], 1e-3) && proche(y, ref[i][3], 1e-3));
	}
	double x, y;
	CHECK(!mh_lambert93(NAN, 2.0, &x, &y));
	CHECK(!mh_lambert93(89.5, 2.0, &x, &y));
	CHECK(!mh_lambert93(45.0, 200.0, &x, &y));
}

/* ------------------------------------------------------------------ extraits réels */

typedef struct {
	double lon, lat, raf20, egm08, egm96;
} mh_pt;

/* cct -d 9 +proj=vgridshift +grids=<grille entière> +multiplier=1 (PROJ 9.9) ; NAN : hors de
 * l'extrait d'EGM2008. */
static const mh_pt PTS[] = {
    {2.3522, 48.8566, 43.791877488, 44.611694794, 44.563863568},
    {2.1204, 48.8049, 43.941784463, 44.777355616, 44.697623777},
    {2.3574, 48.9362, 43.725330649, 44.552206331, 44.533343247},
    {2.455, 48.79, 43.751960068, 44.590591205, 44.556037775},
    {2.3333333333333, 48.85, 43.801998138, 44.623284149, 44.571528117},
    {2.6, 48.6, 43.894001007, NAN, 44.742201385},
};

static void extrait(const char *d, const char *f, int quoi)
{
	mh_rst *r;
	mh_rst_etat e = mh_rst_ouvrir(chemin(d, f), &r);
	CHECK(e == MH_RST_OK);
	if (e != MH_RST_OK) {
		fprintf(stderr, "  %s : %s\n", f, mh_rst_etat_str(e));
		return;
	}
	for (size_t i = 0; i < sizeof PTS / sizeof PTS[0]; i++) {
		double att = quoi == 0 ? PTS[i].raf20 : quoi == 1 ? PTS[i].egm08 : PTS[i].egm96, v = 0.0;
		e = mh_rst_bilineaire(r, PTS[i].lon, PTS[i].lat, true, &v);
		if (isnan(att))
			CHECK(e == MH_RST_E_HORS);
		else {
			CHECK(e == MH_RST_OK && proche(v, att, 2e-6));
			if (!(e == MH_RST_OK && proche(v, att, 2e-6)))
				fprintf(stderr, "  %s point %zu : %.9f attendu %.9f (%s)\n", f, i, v, att, mh_rst_etat_str(e));
		}
	}
	mh_rst_fermer(r);
}

static void extraits(const char *d)
{
	static const char *const f[3] = {"fr_ign_RAF20_paris", "us_nga_egm08_25_paris", "us_nga_egm96_15_paris"};
	char n[96];
	for (int i = 0; i < 3; i++) {
		snprintf(n, sizeof n, "%s.tif", f[i]);
		extrait(d, n, i);
		snprintf(n, sizeof n, "%s.gtx", f[i]);
		extrait(d, n, i);
	}
	/* Le module du géoïde sur le dossier des extraits, renommés comme ceux de PROJ : la grille de
	 * l'administrateur (nom donné) et le mode automatique (Paris → RAF20). */
	char abs[PATH_MAX];
	CHECK(realpath(d, abs) != nullptr);
	mh_gd_cache c;
	mh_gd_init(&c, abs, "fr_ign_RAF20_paris.gtx");
	double n1 = 0.0;
	CHECK(mh_gd_ondulation(&c, MH_GD_PERSO, 48.8566, 2.3522, 0, &n1) == MH_GD_OK && proche(n1, 43.791877488, 2e-6));
	CHECK(mh_gd_ondulation(&c, MH_GD_RAF20, 48.8566, 2.3522, 0, &n1) == MH_GD_E_ABSENTE);
	mh_gd_id u;
	CHECK(mh_gd_auto(&c, 48.8566, 2.3522, nullptr, nullptr, 0, &n1, &u) == MH_GD_E_ABSENTE && u == MH_GD_RAF20);
	CHECK(mh_gd_ondulation(&c, MH_GD_PERSO, 47.0, 2.3522, 0, &n1) == MH_GD_E_HORS);
	CHECK(mh_gd_ondulation(&c, MH_GD_PERSO, NAN, 2.3522, 0, &n1) == MH_GD_E_POSITION);
	/* Grille absente recherchée de nouveau après MH_GD_ABSENT_S, pas avant. */
	uint64_t o = c.ouvertures;
	CHECK(mh_gd_ondulation(&c, MH_GD_RAF20, 48.8566, 2.3522, MH_GD_ABSENT_S - 1, &n1) == MH_GD_E_ABSENTE &&
	      c.ouvertures == o);
	CHECK(mh_gd_ondulation(&c, MH_GD_RAF20, 48.8566, 2.3522, MH_GD_ABSENT_S, &n1) == MH_GD_E_ABSENTE &&
	      c.ouvertures == o + 1);
	mh_gd_vider(&c);
	mh_gd_init(&c, nullptr, nullptr);
	CHECK(mh_gd_ondulation(&c, MH_GD_RAF20, 48.8566, 2.3522, 0, &n1) == MH_GD_E_DOSSIER);
	mh_gd_init(&c, "relatif", nullptr);
	CHECK(!c.a_dossier);
}

/* ------------------------------------------------------------------ synthétiques */

static json_t *ATT;

static const json_t *att(const char *k)
{
	const json_t *v = json_object_get(ATT, k);
	CHECK(json_is_array(v));
	return v;
}

static double nb(const json_t *a, size_t i)
{
	return json_number_value(json_array_get(a, i));
}

static void grilles(const char *d)
{
	static const char *const f[] = {"tuiles_deflate_p3_le.tif", "tuiles_deflate_p3_be.tif", "bandes_lzw_p1_le.tif",
					"bandes_lzw_p3_be.tif",     "bandes_brut_be.tif",       "bandes_deflate_f8.tif",
					"tuiles_32946_p3.tif",      "area.tif",                 "regional.gtx",
					"entiers_p2_echelle.tif"};
	for (size_t k = 0; k < sizeof f / sizeof f[0]; k++) {
		mh_rst *r;
		mh_rst_etat e = mh_rst_ouvrir(chemin(d, f[k]), &r);
		CHECK(e == MH_RST_OK);
		if (e != MH_RST_OK) {
			fprintf(stderr, "  %s : %s\n", f[k], mh_rst_etat_str(e));
			continue;
		}
		const mh_rst_geo *g = mh_rst_geo_de(r);
		CHECK(g->lignes == 29 && g->colonnes == 37 && proche(g->x0, 10.0, 1e-12) && proche(g->y0, 50.0, 1e-12));
		CHECK(g->point == (strcmp(f[k], "area.tif") != 0));
		bool entiers = !strcmp(f[k], "entiers_p2_echelle.tif");
		/* Entiers : valeurs × 10 arrondies, puis × 0,1 + 5 : la fonction plus 5, à 0,05 près. */
		const json_t *a = att(entiers ? "grille_entiers" : "grille");
		size_t i;
		const json_t *p;
		json_array_foreach(a, i, p)
		{
			double v = 0.0, w = nb(p, 2) + (entiers ? 5.0 : 0.0);
			e = mh_rst_bilineaire(r, nb(p, 0), nb(p, 1), false, &v);
			bool ok = e == MH_RST_OK && proche(v, w, entiers ? 0.051 : 1e-4);
			CHECK(ok);
			if (!ok)
				fprintf(stderr, "  %s (%g, %g) : %.6f attendu %.6f (%s)\n", f[k], nb(p, 0), nb(p, 1), v, w,
					mh_rst_etat_str(e));
		}
		json_array_foreach(att("grille_hors"), i, p)
		{
			double v;
			CHECK(mh_rst_bilineaire(r, nb(p, 0), nb(p, 1), false, &v) == MH_RST_E_HORS);
		}
		double v;
		CHECK(mh_rst_valeur(r, -1, 0, &v) == MH_RST_E_HORS && mh_rst_valeur(r, 0, 37, &v) == MH_RST_E_HORS);
		mh_rst_fermer(r);
	}
	/* Valeur absente : un voisin absent donne E_VIDE, même de poids nul. */
	mh_rst *r;
	CHECK(mh_rst_ouvrir(chemin(d, "vide.tif"), &r) == MH_RST_OK);
	if (r) {
		size_t i;
		const json_t *p;
		json_array_foreach(att("vide"), i, p)
		{
			double v;
			CHECK(mh_rst_bilineaire(r, nb(p, 0), nb(p, 1), false, &v) == MH_RST_E_VIDE);
		}
		double v;
		CHECK(mh_rst_bilineaire(r, 15.0, 45.0, false, &v) == MH_RST_OK);
		mh_rst_fermer(r);
	}
	/* GTX mondial de 0 à 360° sans colonne répétée : la dernière colonne touche la première. */
	CHECK(mh_rst_ouvrir(chemin(d, "monde.gtx"), &r) == MH_RST_OK);
	if (r) {
		CHECK(mh_rst_global(r));
		size_t i;
		const json_t *p;
		json_array_foreach(att("monde"), i, p)
		{
			double v = 0.0;
			mh_rst_etat e = mh_rst_bilineaire(r, nb(p, 1), nb(p, 0), true, &v);
			CHECK(e == MH_RST_OK && proche(v, nb(p, 2), 1e-9));
			if (!(e == MH_RST_OK && proche(v, nb(p, 2), 1e-9)))
				fprintf(stderr, "  monde (%g, %g) : %.6f attendu %.6f (%s)\n", nb(p, 0), nb(p, 1), v, nb(p, 2),
					mh_rst_etat_str(e));
		}
		double v;
		/* Sans « global », pas d'enroulement : 337,5° est au-delà de la dernière colonne (315°). */
		CHECK(mh_rst_bilineaire(r, 337.5, 0.0, false, &v) == MH_RST_E_HORS);
		mh_rst_fermer(r);
	}
	/* ASCII Grid : corner et center (mêmes centres), fins de ligne Unix et Windows. */
	static const char *const ascs[2] = {"corner.asc", "center.asc"};
	for (int k = 0; k < 2; k++) {
		CHECK(mh_rst_ouvrir(chemin(d, ascs[k]), &r) == MH_RST_OK);
		if (!r)
			continue;
		CHECK(proche(mh_rst_geo_de(r)->x0, 1000.0, 1e-9) && proche(mh_rst_geo_de(r)->y0, 2100.0, 1e-9));
		size_t i;
		const json_t *p;
		json_array_foreach(att("asc"), i, p)
		{
			double v = 0.0;
			CHECK(mh_rst_bilineaire(r, nb(p, 0), nb(p, 1), false, &v) == MH_RST_OK && proche(v, nb(p, 2), 0.006));
		}
		mh_rst_fermer(r);
	}
}

/* Fichiers abîmés : jamais de plantage, toujours une erreur. */
static void abimes(const char *d)
{
	mh_rst *r;
	const char *invalides[] = {"echelle_illisible.tif", "decalage_illisible.tif", "meta_illisible.tif"};
	for (size_t i = 0; i < 3; i++) {
		CHECK(mh_rst_ouvrir(chemin(d, invalides[i]), &r) == MH_RST_E_FORMAT && !r);
		if (r)
			mh_rst_fermer(r);
	}
	CHECK(mh_rst_ouvrir(chemin(d, "absent.tif"), &r) == MH_RST_E_ABSENT && !r);
	CHECK(mh_rst_ouvrir(d, &r) == MH_RST_E_ILLISIBLE); /* dossier */
	FILE *f = fopen(chemin(d, "tuiles_deflate_p3_le.tif"), "rb");
	CHECK(f != nullptr);
	if (!f)
		return;
	uint8_t b[65536];
	size_t n = fread(b, 1, sizeof b, f);
	fclose(f);
	/* Tronqué à chaque longueur : ouverture refusée, ou valeurs illisibles. */
	for (size_t k = 0; k < n; k += 7) {
		mh_rst_etat e = mh_rst_tampon(b, k, false, &r);
		if (e == MH_RST_OK) {
			double v;
			for (int64_t i = 0; i < 29; i += 7)
				(void)mh_rst_valeur(r, i, i, &v);
			mh_rst_fermer(r);
		}
	}
	CHECK(mh_rst_tampon(b, n, false, &r) == MH_RST_OK);
	mh_rst_fermer(r);
	/* Octets changés un à un dans l'en-tête et l'IFD. */
	for (size_t k = 0; k < n; k++) {
		uint8_t s = b[k];
		b[k] ^= 0x5A;
		if (mh_rst_tampon(b, n, false, &r) == MH_RST_OK) {
			double v;
			(void)mh_rst_bilineaire(r, 12.0, 47.0, false, &v);
			mh_rst_fermer(r);
		}
		b[k] = s;
	}
	static const char *const asc_faux[] = {"",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2 3\n",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2 3 4 5\n",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcenter 0\ncellsize 1\n1 2 3 4\n",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 0\n1 2 3 4\n",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 nan 3 4\n",
					       "ncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 0x10 3 4\n",
					       "ncols 2.5\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2 3 4\n",
					       "ncols 2\nncols 2\nnrows 2\nxllcorner 0\nyllcorner 0\ncellsize 1\n1 2 3 4\n",
					       "ncols 99999999\nnrows 99999999\nxllcorner 0\nyllcorner 0\ncellsize 1\n1\n"};
	for (size_t i = 0; i < sizeof asc_faux / sizeof asc_faux[0]; i++)
		CHECK(mh_rst_tampon((const uint8_t *)asc_faux[i], strlen(asc_faux[i]), true, &r) == MH_RST_E_FORMAT);
	const char *bon = "NCOLS 2\r\nNROWS 2\r\nXLLCORNER 0\r\nYLLCORNER 0\r\nCELLSIZE 1\r\n1 2\r\n3 4\r\n";
	CHECK(mh_rst_tampon((const uint8_t *)bon, strlen(bon), true, &r) == MH_RST_OK);
	if (r) {
		double v;
		CHECK(mh_rst_bilineaire(r, 1.0, 1.0, false, &v) == MH_RST_OK && proche(v, 2.5, 1e-12));
		mh_rst_fermer(r);
	}
	/* GTX : taille qui ne suit pas l'en-tête. */
	uint8_t g[44] = {0};
	CHECK(mh_rst_tampon(g, sizeof g, false, &r) == MH_RST_E_FORMAT);
	/* LZW : flux vide, code impossible, sortie trop courte. */
	uint8_t o[8];
	CHECK(!mh_rst_lzw((const uint8_t *)"", 0, o, 1));
	const uint8_t mauvais[] = {0x80, 0x7F, 0xFF, 0xFF};
	CHECK(!mh_rst_lzw(mauvais, sizeof mauvais, o, sizeof o));
}

/* ------------------------------------------------------------------ relief */

static void relief(const char *d)
{
	/* mh_rel_init n'accepte que des chemins absolus (comme MH_ALTI_DIR) : le dossier des grilles
	 * synthétiques est donné relatif par le Makefile. */
	char abs[PATH_MAX];
	CHECK(realpath(d, abs) != nullptr);
	char ign[PATH_MAX + 8], glo[PATH_MAX + 8];
	snprintf(ign, sizeof ign, "%s/ign", abs);
	snprintf(glo, sizeof glo, "%s/glo30", abs);
	const char *dossiers[MH_REL_N] = {[MH_REL_IGN] = ign, [MH_REL_GLO30] = glo};
	mh_rel_cache *c = malloc(sizeof *c);
	CHECK(c != nullptr);
	if (!c)
		return;
	mh_rel_init(c, dossiers);
	size_t i;
	const json_t *p;
	mh_rel_sol s;
	json_array_foreach(att("glo30"), i, p)
	{
		mh_rel_etat e = mh_rel_altitude(c, MH_REL_GLO30, nb(p, 1), nb(p, 0), false, 0, &s);
		bool ok = e == MH_REL_OK && proche(s.h, nb(p, 2), 1e-3) && s.datum == MH_ALT_EGM2008 &&
			  s.source == MH_REL_GLO30;
		CHECK(ok);
		if (!ok)
			fprintf(stderr, "  glo30 (%.6f, %.6f) : %.6f attendu %.6f (%s)\n", nb(p, 1), nb(p, 0), s.h, nb(p, 2),
				mh_rel_raison(e));
	}
	json_array_foreach(att("glo30_absent"), i, p)
	CHECK(mh_rel_altitude(c, MH_REL_GLO30, nb(p, 1), nb(p, 0), false, 0, &s) == MH_REL_E_ABSENTE);
	static const char *const cles[2] = {"ign5", "ign25"};
	for (int k = 0; k < 2; k++)
		json_array_foreach(att(cles[k]), i, p)
		{
			mh_rel_etat e = mh_rel_altitude(c, MH_REL_IGN, nb(p, 0), nb(p, 1), false, 0, &s);
			bool ok = e == MH_REL_OK && proche(s.h, nb(p, 2), 0.006) && s.datum == MH_ALT_NGF_IGN69 &&
				  proche(s.pas_m, k ? 25.0 : 5.0, 1e-9);
			CHECK(ok);
			if (!ok)
				fprintf(stderr, "  %s (%.3f, %.3f) : %.4f attendu %.4f (%s)\n", cles[k], nb(p, 3), nb(p, 4), s.h,
					nb(p, 2), mh_rel_raison(e));
		}
	/* La dalle « pas-une-dalle.asc » est écartée, les 5 bonnes sont indexées. */
	CHECK(c->nign == 5 && c->ign_ecartees == 1);
	CHECK(mh_rel_compter(c, MH_REL_IGN, 0) == 5 && mh_rel_compter(c, MH_REL_GLO30, 0) == 4 &&
	      mh_rel_compter(c, MH_REL_SRTM, 0) == -1);
	json_array_foreach(att("ign_absent"), i, p)
	CHECK(mh_rel_altitude(c, MH_REL_IGN, nb(p, 0), nb(p, 1), false, 0, &s) == MH_REL_E_ABSENTE);
	/* Automatique : IGN là où une dalle couvre le point, sinon GLO-30 ; ni l'un ni l'autre : la raison. */
	const json_t *q = json_array_get(att("ign5"), 0);
	CHECK(mh_rel_altitude(c, MH_REL_AUTO, nb(q, 0), nb(q, 1), false, 0, &s) == MH_REL_OK && s.source == MH_REL_IGN);
	CHECK(mh_rel_altitude(c, MH_REL_AUTO, 49.5, 2.5, false, 0, &s) == MH_REL_OK && s.source == MH_REL_GLO30);
	CHECK(mh_rel_altitude(c, MH_REL_AUTO, 10.0, 10.0, false, 0, &s) == MH_REL_E_ABSENTE);
	CHECK(mh_rel_altitude(c, MH_REL_SRTM, 49.5, 2.5, false, 0, &s) == MH_REL_E_DOSSIER);
	CHECK(mh_rel_altitude(c, MH_REL_AUTO, NAN, 2.5, false, 0, &s) == MH_REL_E_POSITION);
	/* Cache borné : MH_REL_CACHE dalles ouvertes au plus. */
	int pris = 0;
	for (int k = 0; k < MH_REL_CACHE; k++)
		pris += c->o[k].pris;
	CHECK(pris <= MH_REL_CACHE);
	char nom[64];
	CHECK(mh_rel_nom_glo(10, 45, 6, nom, sizeof nom) && !strcmp(nom, "Copernicus_DSM_COG_10_N45_00_E006_00_DEM.tif"));
	CHECK(mh_rel_nom_glo(30, -1, -1, nom, sizeof nom) && !strcmp(nom, "Copernicus_DSM_COG_30_S01_00_W001_00_DEM.tif"));
	CHECK(!mh_rel_nom_glo(10, 90, 0, nom, sizeof nom));
	mh_rel_vider(c);
	const char *aucun[MH_REL_N] = {0};
	mh_rel_init(c, aucun);
	CHECK(mh_rel_altitude(c, MH_REL_AUTO, 49.5, 2.5, false, 0, &s) == MH_REL_E_DOSSIER);
	mh_rel_vider(c);
	free(c);
}

/* ------------------------------------------------------------------ géoïde : choix automatique */

static const char *pays_essai(double lat, double lon, void *arg)
{
	(void)arg;
	if (lat > 45.8 && lat < 46.6 && lon > 5.95 && lon < 7.0 && !(lat < 46.2 && lon < 6.1))
		return "CHE";
	if (lat > 40.0 && lat < 41.3 && lon > 8.0 && lon < 10.0)
		return "ITA";
	return lat > 41.0 && lat < 51.5 && lon > -5.0 && lon < 9.6 ? "FRA" : nullptr;
}

static void choix(void)
{
	static const struct {
		double lat, lon;
		mh_gd_id attendu;
	} cas[] = {
	    {48.8566, 2.3522, MH_GD_RAF20},   {41.9192, 8.7386, MH_GD_RAC23},      {42.70, 9.45, MH_GD_RAC23},
	    {46.4, 6.6, MH_GD_EGM2008},       {41.25, 9.2, MH_GD_EGM2008},         {16.2411, -61.5331, MH_GD_RAGTBT2016},
	    {14.6, -61.07, MH_GD_RAMART2016}, {-20.8789, 55.4481, MH_GD_RAR07},    {4.9372, -52.326, MH_GD_GGGUY15},
	    {-12.78, 45.23, MH_GD_GGM23V2},   {46.78, -56.18, MH_GD_RASPM2018},    {40.71, -74.0, MH_GD_EGM2008},
	    {-89.0, 0.0, MH_GD_EGM2008},
	};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		int id = mh_gd_auto_choix(cas[i].lat, cas[i].lon, pays_essai, nullptr, 0);
		CHECK(id == (int)cas[i].attendu);
		if (id != (int)cas[i].attendu)
			fprintf(stderr, "  auto (%g, %g) : %d attendu %d\n", cas[i].lat, cas[i].lon, id, (int)cas[i].attendu);
	}
	/* Sans fonds de carte (pays inconnu), l'emprise seule : Genève prend RAF20. */
	CHECK(mh_gd_auto_choix(46.2, 6.14, nullptr, nullptr, 0) == MH_GD_RAF20);
	/* Le second choix en France est toujours EGM2008, puis plus rien. */
	CHECK(mh_gd_auto_choix(48.85, 2.35, pays_essai, nullptr, 1) == MH_GD_EGM2008);
	CHECK(mh_gd_auto_choix(48.85, 2.35, pays_essai, nullptr, 2) == -1);
	CHECK(mh_gd_auto_choix(NAN, 2.35, pays_essai, nullptr, 0) == -1);
	CHECK(mh_gd_id_lire("raf20", 5) == MH_GD_RAF20 && mh_gd_id_lire("auto", 4) == MH_GD_AUTO &&
	      mh_gd_id_lire("RAF20", 5) == -2 && mh_gd_id_lire("custom", 6) == MH_GD_PERSO);
	CHECK(mh_gd_nom_ok("ma_grille.gtx", 13) && mh_gd_nom_ok("G-1.tiff", 8) && !mh_gd_nom_ok("../x.tif", 8) &&
	      !mh_gd_nom_ok(".x.tif", 6) && !mh_gd_nom_ok("x.txt", 5) && !mh_gd_nom_ok("a/b.tif", 7));
}

/* Emprises de la table confrontées aux vraies grilles de PROJ-data (ALTI_VRAIES=dossier). */
static void emprises(const char *d)
{
	int vus = 0;
	for (int i = 0; i < MH_GD_N; i++) {
		const mh_gd_modele *m = &mh_gd_modeles[i];
		mh_rst *r;
		if (!m->fichier || m->lat_min > m->lat_max || mh_rst_ouvrir(chemin(d, m->fichier), &r) != MH_RST_OK)
			continue;
		vus++;
		const mh_rst_geo *g = mh_rst_geo_de(r);
		double lat_max = g->y0, lat_min = g->y0 - (double)(g->lignes - 1) * g->dy;
		double lon_min = g->x0, lon_max = g->x0 + (double)(g->colonnes - 1) * g->dx;
		bool ok = i == MH_GD_EGM2008 || (proche(lat_min, m->lat_min, 1e-3) && proche(lat_max, m->lat_max, 1e-3) &&
						 proche(lon_min, m->lon_min, 1e-3) && proche(lon_max, m->lon_max, 1e-3));
		CHECK(ok);
		if (!ok)
			fprintf(stderr, "  emprise %s : %.6f %.6f %.6f %.6f\n", m->id, lat_min, lat_max, lon_min, lon_max);
		mh_rst_fermer(r);
	}
	printf("emprises confrontées à %d vraies grilles\n", vus);
}

/* ------------------------------------------------------------------ réglages et calcul */

static void reglages(void)
{
	mh_alt_reglages r, d;
	mh_alt_defaut(&d);
	CHECK(!d.geoide_actif && d.geoide == MH_GD_AUTO && d.relief == MH_REL_AUTO && d.rover == MH_RG_RELIEF &&
	      !strcmp(d.dossiers[MH_ALT_D_GEOIDE], "geoide"));
	char err[200];
	static const char *const bons[] = {
	    "{}",
	    "{\"geoid_enabled\": true, \"geoid_model\": \"raf20\"}",
	    "{\"geoid_model\": \"custom\", \"geoid_custom_file\": \"ma-grille.gtx\"}",
	    "{\"relief_source\": \"glo30\", \"rover_geoid\": \"egm96\"}",
	    "{\"dirs\": {\"geoid\": \"grilles/geoide\", \"ign\": \"IGN_RGE-ALTI.5m\"}}",
	    "{\"geoid_custom_file\": null}",
	};
	for (size_t i = 0; i < sizeof bons / sizeof bons[0]; i++) {
		json_t *o = json_loads(bons[i], 0, nullptr);
		r = d;
		CHECK(o && mh_alt_appliquer(o, &r, err, sizeof err) == 0);
		json_t *j = mh_alt_json(&r);
		mh_alt_reglages r2;
		char *t = j ? json_dumps(j, JSON_COMPACT) : nullptr;
		CHECK(t && mh_alt_lire(t, strlen(t), &r2) == 0 && mh_alt_egal(&r, &r2));
		free(t);
		json_decref(j);
		json_decref(o);
	}
	static const char *const faux[] = {
	    "[]",
	    "{\"inconnu\": 1}",
	    "{\"geoid_enabled\": 1}",
	    "{\"geoid_model\": \"RAF20\"}",
	    "{\"geoid_model\": \"custom\"}",
	    "{\"geoid_custom_file\": \"../etc/passwd.tif\"}",
	    "{\"geoid_custom_file\": \"x.png\"}",
	    "{\"relief_source\": \"fabdem\"}",
	    "{\"rover_geoid\": \"egm84\"}",
	    "{\"dirs\": {\"geoid\": \"../..\"}}",
	    "{\"dirs\": {\"geoid\": \"/etc\"}}",
	    "{\"dirs\": {\"geoid\": \"a//b\"}}",
	    "{\"dirs\": {\"geoid\": \"a/./b\"}}",
	    "{\"dirs\": {\"geoid\": \"a/\"}}",
	    "{\"dirs\": {\"autre\": \"a\"}}",
	    "{\"dirs\": {\"geoid\": \"\"}}",
	    "{\"dirs\": \"geoide\"}",
	};
	for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++) {
		json_t *o = json_loads(faux[i], JSON_DECODE_ANY, nullptr);
		r = d;
		CHECK(o && mh_alt_appliquer(o, &r, err, sizeof err) == -1 && err[0] && mh_alt_egal(&r, &d));
		json_decref(o);
	}
	/* Valeur gardée illisible : réglages par défaut. */
	CHECK(mh_alt_lire("{\"geoid_enabled\": true, \"x\": 1}", 30, &r) == -1 && mh_alt_egal(&r, &d));
	CHECK(mh_alt_lire("pas du json", 11, &r) == -1);
	CHECK(mh_alt_lire("{\"geoid_enabled\": true, \"geoid_enabled\": false}", 46, &r) == -1);
	CHECK(mh_alt_dossier_ok("a.b/c_d-e", 9) && !mh_alt_dossier_ok("..", 2) && !mh_alt_dossier_ok("a/../b", 6) &&
	      !mh_alt_dossier_ok("a b", 3));
}

static void calcul(void)
{
	mh_alt_plan p;
	/* Séparation présente : h = 100 + 47,5 = 147,5 ; sol 80 + N 44,6 = 124,6 → 22,9. */
	mh_alt_planifier(MH_RG_RELIEF, true, 47.5, MH_ALT_EGM2008, &p);
	CHECK(p.sep && p.geoide_sol && p.modele_sol == MH_GD_EGM2008 && !p.geoide_rover && !p.note &&
	      !strcmp(p.base, "hauteur_ellipsoidale"));
	CHECK(proche(mh_alt_hauteur(&p, 100.0, 47.5, 80.0, 44.6, 0.0), 22.9, 1e-9));
	/* Séparation absente : comportement d'origine, même géoïde supposé. */
	mh_alt_planifier(MH_RG_RELIEF, false, 0.0, MH_ALT_EGM96, &p);
	CHECK(!p.sep && !p.geoide_sol && !p.geoide_rover && !strcmp(p.note, "separation_absente") &&
	      !strcmp(p.base, "altitude_meme_geoide"));
	CHECK(proche(mh_alt_hauteur(&p, 100.0, 0.0, 80.0, 99.0, 99.0), 20.0, 1e-12));
	/* Séparation nulle (champ 11 à 0) et récepteur réglé « ellipsoïde » : h = 147,5 ; sol RAF20. */
	mh_alt_planifier(MH_RG_ELLIPSOIDE, true, 0.0, MH_ALT_NGF_IGN69, &p);
	CHECK(!p.sep && p.geoide_sol && p.modele_sol == MH_GD_RAF20 && !strcmp(p.note, "separation_nulle"));
	CHECK(proche(mh_alt_hauteur(&p, 147.5, 0.0, 80.0, 43.8, 0.0), 23.7, 1e-9));
	/* Récepteur sur EGM96, relief GLO-30 (EGM2008) : h = 100 + N96 ; sol + N08. */
	mh_alt_planifier(MH_RG_EGM96, false, 0.0, MH_ALT_EGM2008, &p);
	CHECK(p.geoide_rover && p.modele_rover == MH_GD_EGM96 && p.geoide_sol && p.modele_sol == MH_GD_EGM2008);
	CHECK(proche(mh_alt_hauteur(&p, 100.0, 0.0, 80.0, 44.61, 44.56), 19.95, 1e-9));
	/* Récepteur sur EGM96, relief SRTM (EGM96) : rien à corriger. */
	mh_alt_planifier(MH_RG_EGM96, false, 0.0, MH_ALT_EGM96, &p);
	CHECK(!p.geoide_rover && !p.geoide_sol && !strcmp(p.base, "geoide_recepteur_egm96"));
	/* Corse : RAC23. */
	CHECK(mh_alt_geoide_du_relief(MH_ALT_NGF_IGN78) == MH_GD_RAC23);
	/* Séparation non finie : comptée absente. */
	mh_alt_planifier(MH_RG_RELIEF, true, NAN, MH_ALT_EGM96, &p);
	CHECK(!p.sep && !strcmp(p.note, "separation_absente"));
}

/* ------------------------------------------------------------------ outils pour PROJ */

static int outil(int argc, char **argv)
{
	if (argc >= 2 && !strcmp(argv[1], "--lambert93")) {
		double lat, lon, x, y;
		while (scanf("%lf %lf", &lat, &lon) == 2)
			if (mh_lambert93(lat, lon, &x, &y))
				printf("%.6f %.6f\n", x, y);
			else
				printf("erreur\n");
		return 0;
	}
	if (argc >= 4 && !strcmp(argv[1], "--relief")) {
		int src = mh_rel_lire(argv[2], strlen(argv[2]));
		if (src <= MH_REL_AUTO)
			return 2;
		const char *dossiers[MH_REL_N] = {0};
		dossiers[src] = argv[3];
		mh_rel_cache *c = malloc(sizeof *c);
		if (!c)
			return 1;
		mh_rel_init(c, dossiers);
		double lat, lon;
		mh_rel_sol s;
		while (scanf("%lf %lf", &lat, &lon) == 2) {
			mh_rel_etat e = mh_rel_altitude(c, (mh_rel_source)src, lat, lon, false, 0, &s);
			if (e == MH_REL_OK)
				printf("%.6f %s\n", s.h, mh_alt_datum_str(s.datum));
			else
				printf("%s\n", mh_rel_raison(e));
		}
		mh_rel_vider(c);
		free(c);
		return 0;
	}
	if (argc < 3)
		return 2;
	mh_rst *r;
	mh_rst_etat e = mh_rst_ouvrir(argv[2], &r);
	if (e != MH_RST_OK) {
		fprintf(stderr, "%s : %s\n", argv[2], mh_rst_etat_str(e));
		return 1;
	}
	bool noeuds = !strcmp(argv[1], "--noeuds");
	double a, b, v;
	while (scanf("%lf %lf", &a, &b) == 2) {
		e = noeuds ? mh_rst_valeur(r, (int64_t)a, (int64_t)b, &v) : mh_rst_bilineaire(r, a, b, mh_rst_global(r), &v);
		if (e == MH_RST_OK)
			printf("%.9f\n", v);
		else
			printf("%s\n", mh_rst_etat_str(e));
	}
	mh_rst_fermer(r);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 2 && argv[1][0] == '-' && argv[1][1] == '-')
		return outil(argc, argv);
	if (argc < 3) {
		fprintf(stderr, "usage : %s tests/donnees/altimetrie DOSSIER_SYNTHETIQUE\n", argv[0]);
		return 2;
	}
	json_error_t je;
	ATT = json_load_file(chemin(argv[2], "attendus.json"), 0, &je);
	if (!ATT) {
		fprintf(stderr, "attendus.json illisible : lancer tools/alti_grilles.py synthetiques %s\n", argv[2]);
		return 2;
	}
	lambert();
	extraits(argv[1]);
	grilles(argv[2]);
	abimes(argv[2]);
	relief(argv[2]);
	choix();
	reglages();
	calcul();
	const char *vraies = getenv("ALTI_VRAIES");
	if (vraies && vraies[0])
		emprises(vraies);
	json_decref(ATT);
	printf("altimétrie : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
