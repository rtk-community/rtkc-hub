/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Export SINEX-TRO (src/tro.c, propre au hub C) : temps du format, ZHD de Saastamoinen (valeurs
 * calculées à la main d'après IERS 2010 ch. 9 avec l'atmosphère standard du PPP), code de site et
 * nom de fichier (notice § 4.1), en-tête et blocs conformes à la notice SINEX-TRO 2.00, valeurs
 * relues identiques (au dixième de millimètre écrit), cas limites (jour sans donnée, journée
 * incomplète, points hors du jour), lecture des exemples de la notice (annexe II) et refus des
 * fichiers mal formés ou tronqués. Les routes sont essayées par tools/essai_meteo_tro.py.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tro.h"

#include "gnss_engine/ge_models.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define PI 3.14159265358979323846
/* 2026-12-14 00:00 UTC, jour 348 */
#define J2026_348 1797206400LL

static void essai_temps(void)
{
	int32_t a, j, s;
	mh_tro_jour(0, &a, &j, &s);
	CHECK(a == 1970 && j == 1 && s == 0);
	mh_tro_jour(J2026_348 + 3661, &a, &j, &s);
	CHECK(a == 2026 && j == 348 && s == 3661);
	mh_tro_jour(J2026_348 - 1, &a, &j, &s);
	CHECK(a == 2026 && j == 347 && s == 86399);
	int64_t t;
	CHECK(mh_tro_unix(2013, 168, 64500, &t) && t == 1371491700LL);
	CHECK(mh_tro_unix(2024, 366, 0, &t));
	CHECK(!mh_tro_unix(2026, 366, 0, &t));
	CHECK(!mh_tro_unix(2026, 0, 0, &t));
	CHECK(!mh_tro_unix(2026, 1, 86401, &t));
	CHECK(mh_tro_unix(2026, 1, 86400, &t));
	/* aller-retour sur tous les jours de 1980 à 2099 */
	int ecarts = 0;
	for (int32_t an = 1980; an < 2100; an++)
		for (int32_t d = 1; d <= 366; d++) {
			int64_t u;
			if (!mh_tro_unix(an, d, 43210, &u))
				continue;
			mh_tro_jour(u, &a, &j, &s);
			ecarts += a != an || j != d || s != 43210;
		}
	CHECK(ecarts == 0);
	CHECK(mh_tro_date("2026-12-14", 10, &t) && t == J2026_348);
	CHECK(mh_tro_date("2024-02-29", 10, &t));
	CHECK(!mh_tro_date("2026-02-29", 10, &t));
	CHECK(!mh_tro_date("2026-13-01", 10, &t));
	CHECK(!mh_tro_date("2026-1-014", 10, &t));
	CHECK(!mh_tro_date("2026-12-14T", 11, &t));
	CHECK(!mh_tro_date("1979-12-31", 10, &t));
	CHECK(!mh_tro_date("2026-04-31", 10, &t));
}

static void essai_zhd(void)
{
	/* (latitude °, hauteur m) → ZHD calculé à la main : 0,0022768 P / (1 − 0,00266 cos 2φ − 0,28e-6 H),
	 * P = 1013,25 (1 − 2,2557e-5 H)^5,2568 (atmosphère standard). */
	static const double cas[][3] = {{45, 0, 2.3069675999999997},
					{48.8, 150, 2.265526939320136},
					{0, 3000, 1.6017529277872267},
					{-33.9, 1200, 1.999748511315403}};
	for (size_t i = 0; i < sizeof cas / sizeof cas[0]; i++) {
		ge_geodetic g = {cas[i][0] * PI / 180, 2.0 * PI / 180, cas[i][1]};
		double xyz[3], z;
		ge_geodetic_to_ecef(g, xyz);
		CHECK(mh_tro_zhd(xyz, &z));
		CHECK(fabs(z - cas[i][2]) < 1e-9);
	}
	double nan3[3] = {NAN, 0, 0}, z;
	CHECK(!mh_tro_zhd(nan3, &z));
}

static void essai_noms(void)
{
	char s[10];
	mh_tro_code_site("CT01", "FRA", s);
	CHECK(!strcmp(s, "CT0100FRA"));
	mh_tro_code_site("abcd00fra", "", s);
	CHECK(!strcmp(s, "ABCD00FRA"));
	mh_tro_code_site("x", "", s);
	CHECK(!strcmp(s, "X00000XXX"));
	mh_tro_code_site("Base-Lyon_2", "fr", s);
	CHECK(!strcmp(s, "BASE00XXX"));
	mh_tro_code_site("é-lb", "deu", s);
	CHECK(!strcmp(s, "LB0000DEU"));
	mh_tro_meta m = {.agence = "MLP", .site = "CT0100FRA", .jour = J2026_348, .echantillon_s = 60};
	char nom[80];
	mh_tro_nom_fichier(&m, nom);
	CHECK(!strcmp(nom, "MLP1DEMRTS_20263480000_01D_01M_CT0100FRA_TRO.TRO"));
	m.echantillon_s = 30;
	mh_tro_nom_fichier(&m, nom);
	CHECK(strstr(nom, "_01D_30S_") != nullptr);
	m.echantillon_s = 3600;
	mh_tro_nom_fichier(&m, nom);
	CHECK(strstr(nom, "_01D_01H_") != nullptr);
	m.echantillon_s = 150;
	mh_tro_nom_fichier(&m, nom);
	CHECK(strstr(nom, "_01D_00U_") != nullptr);
}

static mh_tro_meta meta(void)
{
	mh_tro_meta m = {.agence = "MLP",
			 .site = "CT0100FRA",
			 .description = "CT01 (essai)",
			 .jour = J2026_348,
			 .cree = J2026_348 + 90000,
			 .echantillon_s = 60,
			 .a_position = true,
			 .repere = "ITRF20",
			 .antenne = "TRM57971.00     NONE",
			 .recepteur = "",
			 .logiciel = "RTK Community hub C essai"};
	ge_geodetic g = {45.75 * PI / 180, 4.85 * PI / 180, 220.0};
	ge_geodetic_to_ecef(g, m.xyz);
	return m;
}

/* Ligne `k` (0 = première) du texte, sans le saut de ligne ; nullptr au-delà. */
static const char *ligne(const char *s, size_t k, size_t *n)
{
	for (size_t i = 0; i < k; i++) {
		s = strchr(s, '\n');
		if (!s)
			return nullptr;
		s++;
	}
	const char *f = strchr(s, '\n');
	*n = f ? (size_t)(f - s) : strlen(s);
	return *s ? s : nullptr;
}

static void essai_ecriture_relecture(void)
{
	mh_tro_meta m = meta();
	size_t n = 1440;
	mh_tro_point *p = calloc(n, sizeof *p);
	CHECK(p != nullptr);
	if (!p)
		return;
	uint32_t g = 12345;
	for (size_t i = 0; i < n; i++) {
		g = g * 1103515245u + 12345u;
		p[i].t = J2026_348 + (int64_t)i * 60;
		p[i].ztd = 2.0 + (double)(g >> 8) / (double)(1u << 24) * 0.6;
		p[i].nsat = (int32_t)(5 + i % 30);
	}
	p[7].nsat = -1;
	mh_buf b;
	mh_buf_init(&b, 1 << 24);
	CHECK(mh_tro_ecrire(&m, p, n, &b) == 0);
	mh_buf_putc(&b, 0);
	CHECK(!mh_buf_failed(&b));
	const char *s = b.data;
	/* en-tête (notice, annexe I § 1) : %=TRO 2.00 AAA création AAA début fin P contenu */
	static const char ent[] = "%=TRO 2.00 MLP 2026:349:03600 MLP 2026:348:00000 2026:349:00000 P CT01\n";
	CHECK(!strncmp(s, ent, sizeof ent - 1));
	/* pied */
	CHECK(b.len >= 9 && !strcmp(s + b.len - 1 - 9, "%=ENDTRO\n"));
	/* blocs dans l'ordre, chacun ouvert puis fermé */
	static const char *const blocs[] = {"FILE/REFERENCE", "TROP/DESCRIPTION", "SITE/ID", "SITE/COORDINATES",
					    "SITE/RECEIVER", "SITE/ANTENNA", "SITE/ECCENTRICITY", "TROP/SOLUTION"};
	const char *pos = s;
	for (size_t i = 0; i < sizeof blocs / sizeof blocs[0]; i++) {
		char o[40], f[40];
		snprintf(o, sizeof o, "\n+%s\n", blocs[i]);
		snprintf(f, sizeof f, "\n-%s\n", blocs[i]);
		const char *a = strstr(pos, o), *z = a ? strstr(a, f) : nullptr;
		CHECK(a != nullptr && z != nullptr);
		if (z)
			pos = z;
	}
	/* mots-clés obligatoires de TROP/DESCRIPTION */
	CHECK(strstr(s, "\n TROPO PARAMETER NAMES         TROTOT   NSAT\n") != nullptr);
	CHECK(strstr(s, "\n TROPO PARAMETER UNITS          1e+03      1\n") != nullptr);
	CHECK(strstr(s, "\n TROPO PARAMETER WIDTH              6      4\n") != nullptr);
	CHECK(strstr(s, "\n TIME SYSTEM                   UTC\n") != nullptr);
	CHECK(strstr(s, "\n TROPO SAMPLING INTERVAL       60\n") != nullptr);
	CHECK(strstr(s, "\n VERSION NUMBER     001\n") != nullptr);
	/* ni TRODRY ni TROWET ni gradients publiés (part hydrostatique modélisée, aucun gradient) */
	CHECK(!strstr(s, "TRODRY") && !strstr(s, "TROWET") && !strstr(s, "TGNTOT") && !strstr(s, "STDDEV"));
	/* lignes : premier caractère permis, commentaires de 80 caractères au plus, ASCII seul */
	size_t k = 0, len;
	const char *l;
	bool premiers = true, ascii = true, longueur = true;
	while ((l = ligne(s, k++, &len)) != nullptr) {
		premiers &= len > 0 && strchr("%*+- ", l[0]) != nullptr;
		if (l[0] == '*' || l[0] == '%' || l[0] == '+' || l[0] == '-')
			longueur &= len <= 80;
		for (size_t i = 0; i < len; i++)
			ascii &= (unsigned char)l[i] >= 0x20 && (unsigned char)l[i] < 0x7f;
	}
	CHECK(premiers && ascii && longueur);
	/* SITE/ID : site A9, point, DOMES « - », technique P, description A22, lon (0 à 360) lat h */
	CHECK(strstr(s, "\n CT0100FRA A -         P CT01 (essai)             4.850000  45.750000   220.000  -999.000\n") !=
	      nullptr);
	CHECK(strstr(s, "\n CT0100FRA A    1 P 2026:348:00000 2026:349:00000 TRM57971.00     NONE -----") != nullptr);
	CHECK(strstr(s, "\n CT0100FRA A    1 P 2026:348:00000 2026:349:00000 -                    -----") != nullptr);
	/* première ligne de solution, colonnes fixes : site (2-10), époque (12-25) */
	const char *sol = strstr(s, "\n CT0100FRA 2026:348:00000 ");
	CHECK(sol != nullptr);
	CHECK(strstr(s, "* 1440 epoch(s) of 1440 expected at 60 s\n") != nullptr);
	CHECK(strstr(s, "\n CT0100FRA 2026:348:00420 ") && strstr(s, " -999\n"));

	/* relecture : mêmes instants, mêmes ZTD au dixième de millimètre écrit */
	mh_tro_fichier f;
	char err[200] = "";
	CHECK(mh_tro_lire(b.data, b.len - 1, nullptr, &f, err, sizeof err) == 0);
	CHECK(f.nsites == 1 && f.nlignes == n && f.rejetees == 0 && !f.temps_gnss && f.echantillon_s == 60);
	CHECK(!strcmp(f.agence, "MLP") && !strcmp(f.version, "2.00"));
	if (f.nsites == 1) {
		CHECK(!strcmp(f.sites[0].code, "CT0100FRA") && f.sites[0].a_xyz);
		CHECK(fabs(f.sites[0].xyz[0] - m.xyz[0]) <= 0.0005 && fabs(f.sites[0].xyz[2] - m.xyz[2]) <= 0.0005);
	}
	size_t mauvais = 0;
	for (size_t i = 0; i < f.nlignes && i < n; i++) {
		double attendu = round(p[i].ztd * 1e4) / 1e4;
		mauvais += f.lignes[i].t != p[i].t || !f.lignes[i].a_ztd || fabs(f.lignes[i].ztd - attendu) > 1e-9 ||
			   fabs(f.lignes[i].ztd - p[i].ztd) > 0.00005 + 1e-12 || f.lignes[i].a_sigma || f.lignes[i].a_gn;
	}
	CHECK(mauvais == 0);
	mh_tro_liberer(&f);
	/* filtre de site : code complet, 4 caractères, autre site */
	CHECK(mh_tro_lire(b.data, b.len - 1, "CT01", &f, err, sizeof err) == 0 && f.nlignes == n);
	mh_tro_liberer(&f);
	CHECK(mh_tro_lire(b.data, b.len - 1, "GOPE00CZE", &f, err, sizeof err) == 0 && f.nlignes == 0);
	mh_tro_liberer(&f);

	/* fichier tronqué (téléchargement coupé) : refusé */
	CHECK(mh_tro_lire(b.data, b.len / 2, nullptr, &f, err, sizeof err) != 0 && strstr(err, "tronqué"));
	mh_tro_liberer(&f);
	mh_buf_free(&b);

	/* journée incomplète, points hors du jour et non finis ignorés */
	p[0].t = J2026_348 - 60;
	p[1].ztd = NAN;
	p[2].t = J2026_348 + 86400 + 60;
	mh_buf_init(&b, 1 << 24);
	CHECK(mh_tro_ecrire(&m, p, 100, &b) == 0);
	mh_buf_putc(&b, 0);
	CHECK(strstr(b.data, "* 97 epoch(s) of 1440 expected at 60 s (incomplete day)\n") != nullptr);
	CHECK(mh_tro_lire(b.data, b.len - 1, nullptr, &f, err, sizeof err) == 0 && f.nlignes == 97);
	mh_tro_liberer(&f);
	mh_buf_free(&b);

	/* jour sans donnée : fichier valide, bloc de solution vide */
	mh_buf_init(&b, 1 << 20);
	CHECK(mh_tro_ecrire(&m, p, 0, &b) == 0);
	mh_buf_putc(&b, 0);
	CHECK(strstr(b.data, "+TROP/SOLUTION\n*STATION__ ____EPOCH_____ TROTOT NSAT\n-TROP/SOLUTION\n%=ENDTRO\n"));
	CHECK(mh_tro_lire(b.data, b.len - 1, nullptr, &f, err, sizeof err) == 0 && f.nlignes == 0 && f.nsites == 1);
	mh_tro_liberer(&f);
	mh_buf_free(&b);

	/* méta invalide : refusée */
	mh_tro_meta m2 = m;
	snprintf(m2.agence, sizeof m2.agence, "ml");
	mh_buf_init(&b, 1 << 20);
	CHECK(mh_tro_ecrire(&m2, p, 1, &b) != 0);
	m2 = m;
	m2.jour += 1;
	CHECK(mh_tro_ecrire(&m2, p, 1, &b) != 0);
	m2 = m;
	m2.echantillon_s = 0;
	CHECK(mh_tro_ecrire(&m2, p, 1, &b) != 0);
	mh_buf_free(&b);
	free(p);
}

/* Exemple 1 de l'annexe II de la notice (lignes de solution abrégées). */
static const char EX1[] =
    "%=TRO 2.00 GOP 2017:157:61799 GOP 2013:168:64500 2013:168:86100 P MIX\n"
    "*-------------------------------------------------------------------------------\n"
    "+FILE/REFERENCE\n"
    "*INFO_TYPE_________ INFO________________________________________________________\n"
    " DESCRIPTION        GOP - Geodetic Observatory Pecny, RIGTC\n"
    " VERSION NUMBER     001\n"
    "-FILE/REFERENCE\n"
    "+TROP/DESCRIPTION\n"
    " TROPO SAMPLING INTERVAL       300\n"
    " TIME SYSTEM                   G\n"
    " TROPO PARAMETER NAMES         TROTOT STDDEV TRODRY TROWET TGNTOT STDDEV TGETOT STDDEV   NSAT   GDOP    IWV PRESS "
    "TEMDRY WMTEMP TEMLPS WMTLPS ZWDDEC\n"
    " TROPO PARAMETER UNITS          1e+03 1e+03 1e+03 1e+03 1e+03 1e+03 1e+03 1e+03             1      1      1      1 "
    "     1      1 1e+03 1e+03       1\n"
    " TROPO PARAMETER WIDTH              6      6      6      6      6      6      6      6      4      4      6      7 "
    "     6      6      6      6     6\n"
    "-TROP/DESCRIPTION\n"
    "+SITE/ID\n"
    "*STATION__ PT __DOMES__ T _STATION_DESCRIPTION__ _LONGITUDE _LATITUDE_ _HGT_ELI_ _HGT_MSL_\n"
    " GOPE00CZE A 11502M002 P                          14.785625 49.913706    592.716   630.502\n"
    " ZIMM00CHE A 14001M004 P                           7.465279 46.877099    956.324 1000.057\n"
    "-SITE/ID\n"
    "+SITE/COORDINATES\n"
    " GOPE00CZE A     1 P 2013:168:00000 2013:168:86100 3979315.993 1050312.623 4857067.191 IGS08       GOP\n"
    "-SITE/COORDINATES\n"
    "+TROP/SOLUTION\n"
    "*STATION__ ____EPOCH_____ TROTOT STDDEV TRODRY TROWET TGNTOT STDDEV TGETOT STDDEV NSAT GDOP    IWV   PRESS TEMDRY "
    "WMTEMP TEMLPS WMTLPS ZWDDEC\n"
    " GOPE00CZE 2013:168:64500 2334.3    5.3 2166.8 167.4    0.99   0.85   0.14   0.93    7 2.2 27.26 951.92 299.6 285.7 "
    "       7.20   7.21   3.32\n"
    " GOPE00CZE 2013:168:64800 2334.2    5.2 2166.8 167.4    1.00   0.84   0.17   0.92    6 1.9 27.25 951.90 299.6 285.7 "
    "       7.20   7.21   3.32\n"
    " ZIMM00CHE 2013:168:86100 2274.7    4.7 2081.5 193.2 -0.20     0.66   0.84   0.85    8 1.4 31.11 914.01 296.2 282.5 "
    "       7.20   6.74   2.94\n"
    " ZIMM00CHE 2013:168:86100 -999.0    4.7 2081.5 193.2 -0.20     0.66   0.84   0.85    8 1.4 31.11 914.01 296.2 282.5 "
    "       7.20   6.74   2.94\n"
    " ZIMM00CHE 2013:168:86100 2274.7    4.7 2081.5\n"
    "-TROP/SOLUTION\n"
    "%=ENDTRO\n";

/* Exemple 2 (produit combiné de l'EPN) : lignes sans espace en tête, deux espaces, « 1.0e+3 ». */
static const char EX2[] = "%=TRO 2.00 ASI 2015:352:42300 EUR 2015:298:01800 2015:304:84600 P MIX\n"
			  "+TROP/DESCRIPTION\n"
			  " TROPO SAMPLING INTERVAL                         3600\n"
			  "TIME SYSTEM                                         G\n"
			  " TROPO PARAMETER NAMES         TROTOT STDDEV #ACTAK #ACDEL\n"
			  " TROPO PARAMETER UNITS         1.0e+3 1.0e+3       1     1\n"
			  "-TROP/DESCRIPTION\n"
			  "+TROP/SOLUTION\n"
			  "*STATION__ ___EPOCH____ TROTOT _SIG #T #D\n"
			  "  ACOR00ESP 2015:298:01800 2461.6 5.6 4 0\n"
			  "  ACOR00ESP 2015:298:05400 2461.6 4.3 4 0\n"
			  "-TROP/SOLUTION\n"
			  "+CENTERS/INFO_SOLUTION\n"
			  "  ACOR00ESP BEK 7 1111111 1      1.4    1.0    0.9     1.3    1.1    1.0     1.2\n"
			  "-CENTERS/INFO_SOLUTION\n"
			  "%=ENDTRO\n";

static void essai_exemples(void)
{
	mh_tro_fichier f;
	char err[200] = "";
	CHECK(mh_tro_lire(EX1, sizeof EX1 - 1, nullptr, &f, err, sizeof err) == 0);
	CHECK(f.temps_gnss && f.echantillon_s == 300 && !strcmp(f.agence, "GOP"));
	CHECK(f.nsites == 2 && f.nlignes == 4 && f.rejetees == 1);
	if (f.nlignes == 4 && f.nsites == 2) {
		CHECK(!strcmp(f.sites[0].code, "GOPE00CZE") && f.sites[0].a_xyz && f.sites[0].xyz[0] == 3979315.993);
		CHECK(!strcmp(f.sites[1].code, "ZIMM00CHE") && !f.sites[1].a_xyz);
		const mh_tro_ligne *l = &f.lignes[0];
		CHECK(l->site == 0 && l->t == 1371491700LL - 18);
		CHECK(l->a_ztd && fabs(l->ztd - 2.3343) < 1e-12 && l->a_sigma && fabs(l->sigma - 0.0053) < 1e-12);
		CHECK(l->a_gn && fabs(l->gn - 0.00099) < 1e-12 && l->a_ge && fabs(l->ge - 0.00014) < 1e-12);
		CHECK(f.lignes[2].site == 1 && fabs(f.lignes[2].gn + 0.0002) < 1e-12);
		/* -999 : valeur indéfinie, sans facteur d'échelle */
		CHECK(!f.lignes[3].a_ztd && f.lignes[3].a_sigma);
	}
	mh_tro_liberer(&f);
	CHECK(mh_tro_lire(EX1, sizeof EX1 - 1, "ZIMM", &f, err, sizeof err) == 0 && f.nlignes == 2 && f.nsites == 1);
	mh_tro_liberer(&f);
	CHECK(mh_tro_lire(EX2, sizeof EX2 - 1, "ACOR00ESP", &f, err, sizeof err) == 0);
	CHECK(f.nlignes == 2 && f.echantillon_s == 3600 && f.temps_gnss);
	if (f.nlignes == 2) {
		CHECK(fabs(f.lignes[0].ztd - 2.4616) < 1e-12 && fabs(f.lignes[1].sigma - 0.0043) < 1e-12);
		CHECK(f.lignes[0].t == 1445731200LL + 1800 - 18 && !f.lignes[0].a_gn);
	}
	mh_tro_liberer(&f);
}

static void refus(const char *texte, const char *motif)
{
	mh_tro_fichier f;
	char err[200] = "";
	int r = mh_tro_lire(texte, strlen(texte), nullptr, &f, err, sizeof err);
	CHECK(r != 0);
	CHECK(strstr(err, motif) != nullptr);
	if (r == 0 || !strstr(err, motif))
		fprintf(stderr, "  motif attendu « %s », obtenu « %s »\n", motif, err);
	CHECK(f.nlignes == 0 && f.nsites == 0 && f.lignes == nullptr);
	mh_tro_liberer(&f);
}

#define DESCR                                                                                      \
	"+TROP/DESCRIPTION\n TROPO PARAMETER NAMES TROTOT STDDEV\n TROPO PARAMETER UNITS 1e+03 1e+03\n" \
	"-TROP/DESCRIPTION\n"

static void essai_refus(void)
{
	refus("", "vide");
	refus("bonjour\n", "en-tête");
	refus("%=TRO 1.00 EUR 15:298:01800\n%=ENDTRO\n", "2.00 seulement");
	refus("%=TRO 0.01 EUR 15:298:01800\n%=ENDTRO\n", "2.00 seulement");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR, "tronqué");
	refus("%=TRO 2.00 MLP 2026:348:00000\n%=ENDTRO\n", "NAMES absent");
	refus("%=TRO 2.00 MLP 2026:348:00000\n+TROP/SOLUTION\n-TROP/SOLUTION\n%=ENDTRO\n", "avant TROPO");
	refus("%=TRO 2.00 MLP 2026:348:00000\n+TROP/DESCRIPTION\n TROPO PARAMETER NAMES TROTOT STDDEV\n"
	      "-TROP/DESCRIPTION\n+TROP/SOLUTION\n-TROP/SOLUTION\n%=ENDTRO\n",
	      "UNITS absent");
	refus("%=TRO 2.00 MLP 2026:348:00000\n+TROP/DESCRIPTION\n TROPO PARAMETER NAMES TROTOT\n"
	      " TROPO PARAMETER UNITS 0\n-TROP/DESCRIPTION\n%=ENDTRO\n",
	      "unité 1");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR "+TROP/SOLUTION\n%=ENDTRO\n", "non fermé");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR "+SITE/ID\n+TROP/SOLUTION\n", "bloc ouvert");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR "-SITE/ID\n%=ENDTRO\n", "sans son début");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR " ABCD 2026:348:00000 1 2\n%=ENDTRO\n", "hors d'un bloc");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR "%=ENDTRO\nreste\n", "après");
	refus("%=TRO 2.00 MLP 2026:348:00000\n" DESCR "%=AUTRE\n%=ENDTRO\n", "inattendue");
	refus("%=TRO 2.00 MLP 2026:348:00000\n\x01\n%=ENDTRO\n", "contrôle");
	char *longue = malloc(MH_TRO_LIGNE_MAX + 100);
	CHECK(longue != nullptr);
	if (longue) {
		int k = snprintf(longue, 100, "%%=TRO 2.00 MLP 2026:348:00000\n*");
		memset(longue + k, 'x', MH_TRO_LIGNE_MAX);
		strcpy(longue + k + MH_TRO_LIGNE_MAX, "\n%=ENDTRO\n");
		refus(longue, "trop longue");
		free(longue);
	}
	/* lignes de solution illisibles : ignorées et comptées (époque, valeur, nombre de valeurs) */
	const char *t = "%=TRO 2.00 MLP 2026:348:00000\r\n" DESCR "+TROP/SOLUTION\r\n"
			" ABCD 2026:348:00000 2300.1 4.0\r\n"
			" ABCD 2026:366:00000 2300.1 4.0\n"
			" ABCD 2026:348:86401 2300.1 4.0\n"
			" ABCD 2026:34:000000 2300.1 4.0\n"
			" ABCD 2026:348:00030 2300.1 nan\n"
			" ABCD 2026:348:00030 2300.1 inf\n"
			" ABCD 2026:348:00030 0x10 4.0\n"
			" ABCD 2026:348:00030 2300.1\n"
			" ABCDEFGHIJ 2026:348:00030 2300.1 4.0\n"
			" ABCD 26:348:00060 2300.2 4.0\n"
			"-TROP/SOLUTION\n%=ENDTRO\n";
	mh_tro_fichier f;
	char err[200] = "";
	CHECK(mh_tro_lire(t, strlen(t), nullptr, &f, err, sizeof err) == 0);
	CHECK(f.nlignes == 2 && f.rejetees == 8);
	if (f.nlignes == 2)
		CHECK(f.lignes[1].t == J2026_348 + 60 && fabs(f.lignes[1].ztd - 2.3002) < 1e-12);
	mh_tro_liberer(&f);
	/* trop de sites : refusé */
	mh_buf b;
	mh_buf_init(&b, 1 << 24);
	mh_buf_puts(&b, "%=TRO 2.00 MLP 2026:348:00000\n" DESCR "+SITE/ID\n");
	for (int i = 0; i <= MH_TRO_SITES_MAX; i++)
		mh_buf_putf(&b, " S%07d A - P x 1 2 3 4\n", i);
	mh_buf_puts(&b, "-SITE/ID\n%=ENDTRO\n");
	CHECK(!mh_buf_failed(&b));
	CHECK(mh_tro_lire(b.data, b.len, nullptr, &f, err, sizeof err) != 0 && strstr(err, "trop de sites"));
	mh_tro_liberer(&f);
	mh_buf_free(&b);
}

int main(void)
{
	essai_temps();
	essai_zhd();
	essai_noms();
	essai_ecriture_relecture();
	essai_exemples();
	essai_refus();
	printf("test_tro : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
