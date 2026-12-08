/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du bilan annuel des pages publiques (src/publiques_bilan.c) :
 *   - forme enregistrée (JSON) : lecture stricte, refus de ce qui est mal formé, aller-retour
 *     exact ;
 *   - cumul mensuel : forme enregistrée (lecture stricte, aller-retour sur tous les mois de 1970
 *     à 2400) ;
 *   - cumul et relevé dans une vraie base PostgreSQL (jetable, sur 127.0.0.1 :
 *     tools/base_jetable.sh), avec les migrations du hub et des données fabriquées : chiffres
 *     attendus calculés à la main, rien compté deux fois, bilan juste après la purge du trafic,
 *     reprise après un trou, verrou entre deux mises à jour, conservation, lecture seule du relevé
 *     prouvée par une transaction READ ONLY.
 * Sans MH_PUB_DB_URL, l'essai échoue : il ne se saute jamais.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "migrate.h"
#include "publiques_bilan.h"

static int checks, failures;

#define CHECK(c)                                                                         \
	do {                                                                             \
		checks++;                                                                \
		if (!(c)) {                                                              \
			failures++;                                                      \
			fprintf(stderr, "ÉCHEC %s:%d : %s\n", __FILE__, __LINE__, #c); \
		}                                                                        \
	} while (0)

#define S(x) (x), strlen(x)

static bool memes_textes(const char *a, const char *b)
{
	return (a == nullptr && b == nullptr) || (a != nullptr && b != nullptr && strcmp(a, b) == 0);
}

static bool memes(const mh_pub_bilan *a, const mh_pub_bilan *b)
{
	return a->annee == b->annee && a->stations.connu == b->stations.connu && a->stations.v == b->stations.v &&
	       a->comptes.connu == b->comptes.connu && a->comptes.v == b->comptes.v &&
	       a->volume_octets.connu == b->volume_octets.connu && a->volume_octets.v == b->volume_octets.v &&
	       a->disponibilite_pct.connu == b->disponibilite_pct.connu &&
	       (!a->disponibilite_pct.connu || a->disponibilite_pct.v == b->disponibilite_pct.v) &&
	       a->mesure_debut == b->mesure_debut && a->mesure_fin == b->mesure_fin && a->releve_le == b->releve_le &&
	       memes_textes(a->couts_fr, b->couts_fr) && memes_textes(a->couts_en, b->couts_en) &&
	       memes_textes(a->soutiens_fr, b->soutiens_fr) && memes_textes(a->soutiens_en, b->soutiens_en);
}

/* Écrit, relit, réécrit : même bilan, mêmes octets. */
static bool aller_retour(const mh_pub_bilan *b)
{
	mh_buf j1, j2;
	mh_buf_init(&j1, 0);
	mh_buf_init(&j2, 0);
	mh_pub_bilan_doc d;
	bool ok = mh_pub_bilan_ecrire_json(b, &j1) == 0 && mh_pub_bilan_lire_json(j1.data, j1.len, &d, nullptr, 0) == 0;
	if (ok) {
		ok = memes(b, &d.b) && mh_pub_bilan_ecrire_json(&d.b, &j2) == 0 && j1.len == j2.len &&
		     memcmp(j1.data, j2.data, j1.len) == 0;
		mh_pub_bilan_doc_free(&d);
	}
	mh_buf_free(&j1);
	mh_buf_free(&j2);
	return ok;
}

static void dates(void)
{
	int64_t d;
	int a;
	mh_pub_debut_annee(1796515200, &d, &a); /* 2026-12-06 */
	CHECK(a == 2026 && d == 1767225600); /* 2026-01-01 */
	mh_pub_debut_annee(1767225600, &d, &a);
	CHECK(a == 2026 && d == 1767225600);
	mh_pub_debut_annee(1767225599, &d, &a); /* 2025-12-31 23:59:59 */
	CHECK(a == 2025 && d == 1735689600);
	mh_pub_debut_annee(951782400, &d, &a); /* 2000-02-29 */
	CHECK(a == 2000 && d == 946684800);
	mh_pub_debut_annee(0, &d, &a);
	CHECK(a == 1970 && d == 0);
	mh_pub_debut_annee(-5, &d, &a);
	CHECK(a == 1970 && d == 0);
	mh_pub_debut_annee(INT64_MAX, &d, &a);
	CHECK(a == 9999 && d == 253370764800);
	/* tous les 1er janvier de 1970 à 2400 : la veille appartient à l'année d'avant */
	int64_t prec = 0;
	int justes = 0;
	for (int y = 1971; y <= 2400; y++) {
		int64_t jours = 0;
		for (int k = 1970; k < y; k++)
			jours += (k % 4 == 0 && (k % 100 != 0 || k % 400 == 0)) ? 366 : 365;
		mh_pub_debut_annee(jours * 86400, &d, &a);
		bool ok = a == y && d == jours * 86400;
		mh_pub_debut_annee(jours * 86400 - 1, &d, &a);
		ok = ok && a == y - 1 && d == prec;
		justes += ok;
		prec = jours * 86400;
	}
	CHECK(justes == 430);
}

static void json_lecture(void)
{
	mh_pub_bilan_doc d;
	char err[128];
	const char *complet =
		"{\"annee\":2026,\"stations\":42,\"comptes\":null,\"volume_octets\":1234567890123,"
		"\"disponibilite_pct\":99.5,\"mesure_debut\":1793491200,\"mesure_fin\":1796515200,\"releve_le\":1796515200,"
		"\"couts\":{\"fr\":\"Serveur : 600 \\u20ac\\nNom de domaine\",\"en\":null},\"soutiens\":null}";
	CHECK(mh_pub_bilan_lire_json(S(complet), &d, err, sizeof err) == 0);
	CHECK(d.b.annee == 2026 && d.b.stations.connu && d.b.stations.v == 42 && !d.b.comptes.connu);
	CHECK(d.b.volume_octets.connu && d.b.volume_octets.v == 1234567890123 && d.b.disponibilite_pct.v == 99.5);
	CHECK(d.b.mesure_debut == 1793491200 && d.b.mesure_fin == 1796515200 && d.b.releve_le == 1796515200);
	CHECK(d.b.couts_fr != nullptr && strcmp(d.b.couts_fr, "Serveur : 600 €\nNom de domaine") == 0);
	CHECK(d.b.couts_en == nullptr && d.b.soutiens_fr == nullptr && d.b.soutiens_en == nullptr);
	CHECK(aller_retour(&d.b));
	mh_pub_bilan_doc_free(&d);

	/* le minimum : l'année seule, tout le reste « non renseigné » */
	CHECK(mh_pub_bilan_lire_json(S("{\"annee\":2031}"), &d, err, sizeof err) == 0);
	CHECK(d.b.annee == 2031 && !d.b.stations.connu && !d.b.comptes.connu && !d.b.volume_octets.connu);
	CHECK(!d.b.disponibilite_pct.connu && d.b.mesure_debut == 0 && d.b.releve_le == 0 && d.b.couts_fr == nullptr);
	CHECK(aller_retour(&d.b));
	mh_pub_bilan_doc_free(&d);
	CHECK(mh_pub_bilan_lire_json(S("{\"disponibilite_pct\":100,\"annee\":2000}"), &d, err, sizeof err) == 0);
	CHECK(d.b.disponibilite_pct.connu && d.b.disponibilite_pct.v == 100.0);
	mh_pub_bilan_doc_free(&d);
	CHECK(mh_pub_bilan_lire_json(S("{\"annee\":2026,\"couts\":{},\"soutiens\":{\"en\":\"\"}}"), &d, err, sizeof err) == 0);
	CHECK(d.b.couts_fr == nullptr && d.b.soutiens_en != nullptr && d.b.soutiens_en[0] == 0);
	mh_pub_bilan_doc_free(&d);

	static const struct {
		const char *json, *raison;
	} REFUS[] = {
		{"", "illisible"},
		{"[]", "pas un objet"},
		{"{}", "annee manquante"},
		{"{\"annee\":1999}", "annee"},
		{"{\"annee\":10000}", "annee"},
		{"{\"annee\":\"2026\"}", "annee"},
		{"{\"annee\":2026.0}", "annee"},
		{"{\"annee\":2026,\"annee\":2027}", "illisible"},
		{"{\"annee\":2026,\"inconnue\":1}", "clé inconnue"},
		{"{\"annee\":2026,\"stations\":-1}", "entier positif"},
		{"{\"annee\":2026,\"stations\":1.5}", "entier positif"},
		{"{\"annee\":2026,\"stations\":true}", "entier positif"},
		{"{\"annee\":2026,\"comptes\":\"3\"}", "entier positif"},
		{"{\"annee\":2026,\"volume_octets\":-5}", "entier positif"},
		{"{\"annee\":2026,\"disponibilite_pct\":100.0001}", "entre 0 et 100"},
		{"{\"annee\":2026,\"disponibilite_pct\":-0.1}", "entre 0 et 100"},
		{"{\"annee\":2026,\"disponibilite_pct\":\"99\"}", "nombre ou null"},
		{"{\"annee\":2026,\"mesure_debut\":1793491200}", "période incomplète"},
		{"{\"annee\":2026,\"mesure_fin\":1793491200}", "période incomplète"},
		{"{\"annee\":2026,\"mesure_debut\":5,\"mesure_fin\":5}", "à l'envers"},
		{"{\"annee\":2026,\"mesure_debut\":6,\"mesure_fin\":5}", "à l'envers"},
		{"{\"annee\":2026,\"mesure_debut\":0,\"mesure_fin\":5}", "date"},
		{"{\"annee\":2026,\"releve_le\":253402300800}", "date"},
		{"{\"annee\":2026,\"releve_le\":-1}", "date"},
		{"{\"annee\":2026,\"couts\":\"texte\"}", "objet"},
		{"{\"annee\":2026,\"couts\":{\"de\":\"x\"}}", "langue inconnue"},
		{"{\"annee\":2026,\"couts\":{\"fr\":3}}", "texte ou null"},
		{"{\"annee\":2026,\"couts\":{\"fr\":\"a\\u0000b\"}}", "illisible"},
		{"{\"annee\":2026,\"soutiens\":{\"fr\":\"\\ud800\"}}", "illisible"},
		{"{\"annee\":2026} x", "illisible"},
		{"{\"annee\":2026,\"stations\":99999999999999999999}", "illisible"},
	};
	for (size_t i = 0; i < sizeof REFUS / sizeof REFUS[0]; i++) {
		err[0] = 0;
		int r = mh_pub_bilan_lire_json(S(REFUS[i].json), &d, err, sizeof err);
		if (r == 0 || strstr(err, REFUS[i].raison) == nullptr)
			fprintf(stderr, "  %s → %d « %s »\n", REFUS[i].json, r, err);
		CHECK(r == -1 && strstr(err, REFUS[i].raison) != nullptr);
		CHECK(d.b.couts_fr == nullptr && d.textes[0] == nullptr && d.b.annee == 0); /* rien de gardé */
	}
	/* texte de 8 000 octets : accepté ; 8 001 : refusé */
	size_t n = MH_PUB_BILAN_TEXTE_MAX + 64;
	char *grand = malloc(n);
	CHECK(grand != nullptr);
	if (grand != nullptr) {
		for (size_t extra = 0; extra < 2; extra++) {
			int k = snprintf(grand, n, "{\"annee\":2026,\"couts\":{\"fr\":\"");
			memset(grand + k, 'a', MH_PUB_BILAN_TEXTE_MAX + extra);
			snprintf(grand + (size_t)k + MH_PUB_BILAN_TEXTE_MAX + extra, 8, "\"}}");
			int r = mh_pub_bilan_lire_json(grand, strlen(grand), &d, err, sizeof err);
			CHECK(r == (extra == 0 ? 0 : -1));
			if (r == 0)
				mh_pub_bilan_doc_free(&d);
		}
		free(grand);
	}
	/* JSON de plus de 64 Kio : refusé sans être lu */
	char *enorme = calloc(MH_PUB_BILAN_JSON_MAX + 2, 1);
	CHECK(enorme != nullptr);
	if (enorme != nullptr) {
		memset(enorme, ' ', MH_PUB_BILAN_JSON_MAX + 1);
		memcpy(enorme, "{\"annee\":2026}", 14);
		CHECK(mh_pub_bilan_lire_json(enorme, MH_PUB_BILAN_JSON_MAX + 1, &d, err, sizeof err) == -1);
		CHECK(mh_pub_bilan_lire_json(enorme, MH_PUB_BILAN_JSON_MAX, &d, err, sizeof err) == 0);
		mh_pub_bilan_doc_free(&d);
		free(enorme);
	}
	CHECK(mh_pub_bilan_lire_json(nullptr, 0, &d, err, sizeof err) == -1);
	CHECK(mh_pub_bilan_lire_json(S("{\"annee\":20"), &d, nullptr, 0) == -1); /* sans tampon d'erreur */
}

static void json_ecriture(void)
{
	mh_pub_bilan b = {.annee = 2026,
			  .stations = {true, 0},
			  .disponibilite_pct = {true, 0.1 + 0.2}, /* 0.30000000000000004 : gardé au bit près */
			  .volume_octets = {true, INT64_MAX},
			  .couts_fr = "« Coûts » \"cités\" \\ et <balises>\n",
			  .soutiens_en = "Donations"};
	CHECK(aller_retour(&b));
	mh_buf j;
	mh_buf_init(&j, 0);
	CHECK(mh_pub_bilan_ecrire_json(&b, &j) == 0);
	CHECK(strcmp(j.data, "{\"annee\":2026,\"comptes\":null,\"couts\":{\"en\":null,\"fr\":\"« Coûts » \\\"cités\\\" \\\\ et "
			     "<balises>\\n\"},\"disponibilite_pct\":0.30000000000000004,\"mesure_debut\":null,\"mesure_fin\":null,"
			     "\"releve_le\":null,\"soutiens\":{\"en\":\"Donations\",\"fr\":null},\"stations\":0,"
			     "\"volume_octets\":9223372036854775807}") == 0);
	/* un bilan invalide n'est jamais écrit */
	static const mh_pub_bilan mauvais[] = {
		{.annee = 1999},
		{.annee = 2026, .stations = {true, -1}},
		{.annee = 2026, .disponibilite_pct = {true, NAN}},
		{.annee = 2026, .disponibilite_pct = {true, 100.5}},
		{.annee = 2026, .mesure_debut = 10},
		{.annee = 2026, .mesure_debut = 10, .mesure_fin = 9},
		{.annee = 2026, .releve_le = -3},
		{.annee = 2026, .couts_en = "\xff invalide"},
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		mh_buf_reset(&j);
		CHECK(mh_pub_bilan_ecrire_json(&mauvais[i], &j) == -1);
	}
	mh_buf_free(&j);
	/* aller-retour sur des valeurs tirées (suite fixe) */
	uint64_t x = 2026;
	int justes = 0;
	for (int i = 0; i < 20000; i++) {
		x = x * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
		mh_pub_bilan t = {.annee = 2000 + (int)(x % 8000)};
		if (x & 1)
			t.stations = (mh_pub_entier){true, (int64_t)(x >> 33)};
		if (x & 2)
			t.comptes = (mh_pub_entier){true, (int64_t)(x >> 40)};
		if (x & 4)
			t.volume_octets = (mh_pub_entier){true, (int64_t)(x >> 1)};
		if (x & 8)
			t.disponibilite_pct = (mh_pub_reel){true, (double)(x >> 11) / 9007199254740992.0 * 100.0};
		if (x & 16) {
			t.mesure_debut = 1 + (int64_t)(x >> 30) % 1000000000;
			t.mesure_fin = t.mesure_debut + 1 + (int64_t)(x >> 50);
		}
		if (x & 32)
			t.releve_le = 1 + (int64_t)(x >> 29);
		t.couts_fr = (x & 64) ? "Coûts" : nullptr;
		t.soutiens_en = (x & 128) ? "" : nullptr;
		justes += aller_retour(&t);
	}
	CHECK(justes == 20000);
}

/* ---- cumul mensuel : forme enregistrée ---- */

static bool cumul_aller_retour(const mh_pub_cumul *c)
{
	mh_buf j1, j2;
	mh_buf_init(&j1, 0);
	mh_buf_init(&j2, 0);
	mh_pub_cumul l;
	bool ok = mh_pub_cumul_ecrire_json(c, &j1) == 0 && mh_pub_cumul_lire_json(j1.data, j1.len, &l, nullptr, 0) == 0 &&
		  memcmp(c, &l, sizeof l) == 0 && mh_pub_cumul_ecrire_json(&l, &j2) == 0 && j1.len == j2.len &&
		  memcmp(j1.data, j2.data, j1.len) == 0;
	mh_buf_free(&j1);
	mh_buf_free(&j2);
	return ok;
}

static void cumul_json(void)
{
	mh_pub_cumul c = {2026, 12, 1796083200, 1796515200, 55, 3, 5};
	mh_buf j;
	mh_buf_init(&j, 0);
	CHECK(mh_pub_cumul_ecrire_json(&c, &j) == 0);
	CHECK(strcmp(j.data, "{\"annee\":2026,\"debut\":1796083200,\"fin\":1796515200,\"mois\":12,\"sondes\":5,"
			     "\"sondes_ok\":3,\"volume_octets\":55}") == 0);
	mh_pub_cumul l;
	char err[128];
	CHECK(mh_pub_cumul_lire_json(j.data, j.len, &l, err, sizeof err) == 0 && memcmp(&c, &l, sizeof l) == 0);
	CHECK(cumul_aller_retour(&c));
	/* mois entier, de février bissextile compris */
	CHECK(cumul_aller_retour(&(mh_pub_cumul){2028, 2, 1832976000, 1835481600, INT64_MAX, 0, 0}));
	/* refusés, avec leur raison */
	static const char *const mauvais[] = {
		"",
		"[]",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5,\"autre\":1}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"autre\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5,\"sondes\":5}",
		"{\"annee\":2026,\"mois\":13,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":0,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":1969,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		/* période qui déborde du mois, vide, à l'envers */
		"{\"annee\":2026,\"mois\":11,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083199,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1798761601,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796515200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796515200,\"fin\":1796083200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":-1,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":6,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":5.5,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":2026,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":null,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":\"2026\",\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,\"sondes_ok\":3,"
		"\"sondes\":5}",
		"{\"annee\":99999999999,\"mois\":12,\"debut\":1796083200,\"fin\":1796515200,\"volume_octets\":55,"
		"\"sondes_ok\":3,\"sondes\":5}",
	};
	for (size_t i = 0; i < sizeof mauvais / sizeof mauvais[0]; i++) {
		err[0] = 0;
		CHECK(mh_pub_cumul_lire_json(mauvais[i], strlen(mauvais[i]), &l, err, sizeof err) == -1);
		CHECK(err[0] != 0);
		CHECK(mh_pub_cumul_lire_json(mauvais[i], strlen(mauvais[i]), &l, nullptr, 0) == -1);
	}
	CHECK(mh_pub_cumul_lire_json(nullptr, 0, &l, err, sizeof err) == -1);
	char trop[MH_PUB_CUMUL_JSON_MAX + 2];
	memset(trop, ' ', sizeof trop);
	CHECK(mh_pub_cumul_lire_json(trop, sizeof trop, &l, err, sizeof err) == -1);
	/* jamais un cumul invalide écrit */
	static const mh_pub_cumul faux[] = {
		{2026, 13, 1796083200, 1796515200, 0, 0, 0},
		{2026, 11, 1796083200, 1796515200, 0, 0, 0},
		{2026, 12, 1796083200, 1796083200, 0, 0, 0},
		{2026, 12, 1796083200, 1796515200, -1, 0, 0},
		{2026, 12, 1796083200, 1796515200, 0, 2, 1},
	};
	for (size_t i = 0; i < sizeof faux / sizeof faux[0]; i++) {
		mh_buf_reset(&j);
		CHECK(mh_pub_cumul_ecrire_json(&faux[i], &j) == -1);
	}
	mh_buf_free(&j);
	/* tous les mois de 1970 à 2400 : le mois entier et ses deux moitiés font l'aller-retour */
	int justes = 0, total = 0;
	for (int a = 1970; a <= 2400; a++) {
		for (int m = 1; m <= 12; m++) {
			/* bornes du mois comptées ici jour par jour, sans le calcul du code essayé */
			static const int jours[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
			int64_t z = 0;
			for (int y = 1970; y < a; y++)
				z += 365 + ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0);
			for (int k = 1; k < m; k++)
				z += jours[k - 1] + (k == 2 && ((a % 4 == 0 && a % 100 != 0) || a % 400 == 0));
			int nj = jours[m - 1] + (m == 2 && ((a % 4 == 0 && a % 100 != 0) || a % 400 == 0));
			int64_t d = z * 86400, f = d + (int64_t)nj * 86400;
			mh_pub_cumul e = {a, m, d, f, a, m, m};
			mh_pub_cumul h1 = {a, m, d, d + 86400, 0, 0, 0}, h2 = {a, m, f - 60, f, 1, 1, 1};
			mh_pub_cumul hors1 = {a, m, d - 1, f, 0, 0, 0}, hors2 = {a, m, d, f + 1, 0, 0, 0};
			mh_buf_init(&j, 0);
			justes += cumul_aller_retour(&e) && cumul_aller_retour(&h1) && cumul_aller_retour(&h2) &&
				  mh_pub_cumul_ecrire_json(&hors1, &j) == -1 && mh_pub_cumul_ecrire_json(&hors2, &j) == -1;
			mh_buf_free(&j);
			total++;
		}
	}
	CHECK(justes == total && total == 431 * 12);
}

/* ---- cumul et relevé dans une vraie base ---- */

static bool executer(mh_db *db, PGresult *r)
{
	(void)db;
	bool ok = mh_db_ok(r);
	if (!ok)
		fprintf(stderr, "  SQL : %s", PQresultErrorMessage(r));
	PQclear(r);
	return ok;
}

#define SQL(db, texte) executer((db), mh_q((db), texte, 0, nullptr, nullptr))

#define CONSERVATION (30 * 86400) /* RETENTION_DAYS par défaut */

static bool cumuler(mh_db *db, int64_t maintenant)
{
	char err[256] = "";
	int r = mh_pub_cumul_mettre_a_jour(db, maintenant, CONSERVATION, err, sizeof err);
	if (r != 0)
		fprintf(stderr, "  cumul : %s\n", err);
	return r == 0;
}

/* Le cumul enregistré sous `mois` (« AAAA-MM ») ; faux s'il manque ou est illisible. */
static bool cumul_en_base(mh_db *db, const char *mois, mh_pub_cumul *c)
{
	char cle[64];
	snprintf(cle, sizeof cle, "pages_publiques.cumul.%s", mois);
	const char *v[1] = {cle};
	PGresult *r = mh_q(db, "SELECT value::text FROM settings WHERE key = $1", 1, v, nullptr);
	bool ok = mh_db_ok(r) && PQntuples(r) == 1 &&
		  mh_pub_cumul_lire_json(PQgetvalue(r, 0, 0), (size_t)PQgetlength(r, 0, 0), c, nullptr, 0) == 0;
	PQclear(r);
	return ok;
}

static int64_t nb_cumuls(mh_db *db)
{
	PGresult *r = mh_q(db, "SELECT count(*) FROM settings WHERE key LIKE 'pages\\_publiques.cumul.%'", 0, nullptr,
			   nullptr);
	int64_t n = mh_db_ok(r) && PQntuples(r) == 1 ? mh_db_i64(r, 0, 0) : -1;
	PQclear(r);
	return n;
}

static bool cumul_vaut(mh_db *db, const char *mois, int64_t debut, int64_t fin, int64_t vol, int64_t ok, int64_t tous)
{
	mh_pub_cumul c;
	if (!cumul_en_base(db, mois, &c)) {
		fprintf(stderr, "  cumul %s absent\n", mois);
		return false;
	}
	bool b = c.debut == debut && c.fin == fin && c.volume_octets == vol && c.sondes_ok == ok && c.sondes == tous;
	if (!b)
		fprintf(stderr, "  cumul %s : %lld %lld %lld %lld %lld\n", mois, (long long)c.debut, (long long)c.fin,
			(long long)c.volume_octets, (long long)c.sondes_ok, (long long)c.sondes);
	return b;
}

static void base(const char *url)
{
	char err[256] = "";
	/* HUB_MIGRATIONS : posé par publiques.mk (crates/hub/migrations, puis ./migrations après la
	 * sortie du Rust) ; à la main, l'ancien emplacement. */
	const char *mig = getenv("HUB_MIGRATIONS");
	int m = mh_migrate(url, mig && *mig ? mig : "../../crates/hub/migrations", true, err, sizeof err);
	if (m != 0)
		fprintf(stderr, "  migrations : %s\n", err);
	CHECK(m == 0);
	mh_db *db = mh_db_connect_single(url);
	CHECK(db != nullptr);
	if (m != 0 || db == nullptr) {
		mh_db_close_single(db);
		return;
	}
	const int64_t maintenant = 1796515200; /* 2026-12-06 00:00 UTC */

	/* base vide : des comptes à zéro, rien de mesuré, rien de cumulé */
	mh_pub_bilan b;
	CHECK(mh_pub_bilan_relever(db, 2026, maintenant, &b) == 0);
	CHECK(b.annee == 2026 && b.releve_le == maintenant);
	CHECK(b.stations.connu && b.stations.v == 0 && b.comptes.connu && b.comptes.v == 0);
	CHECK(!b.volume_octets.connu && !b.disponibilite_pct.connu && b.mesure_debut == 0 && b.mesure_fin == 0);

	/* données fabriquées */
	CHECK(SQL(db, "INSERT INTO users (username, password_hash, role, disabled, kind) VALUES"
		      " ('essai-admin', 'x', 'admin', false, 'human'), ('essai-proprio', 'x', 'owner', false, 'human'),"
		      " ('essai-lecteur', 'x', 'viewer', false, 'human'), ('essai-ferme', 'x', 'owner', true, 'human'),"
		      " ('essai-agent', 'x', 'viewer', false, 'agent')"));
	CHECK(SQL(db, "INSERT INTO bases (mountpoint, origin, state) VALUES"
		      " ('ESSAI1', 'local', 'active'), ('ESSAI2', 'local', 'degraded'), ('ESSAI3', 'local', 'validation'),"
		      " ('ESSAI4', 'local', 'quarantine'), ('ESSAI5', 'local', 'archived'), ('AMONT1', 'proxy', 'active'),"
		      " ('LOIN1', 'remote', 'active')"));
	/* trafic : un point l'année d'avant et un avant la limite de conservation (06/11 01:00 : jamais
	 * comptés), des points en novembre, un juste avant minuit le 05/12 et un à minuit le 06/12 (dans
	 * la marge de 5 minutes au premier cumul) */
	CHECK(SQL(db, "INSERT INTO traffic (minute, mountpoint, rx_bytes, tx_bytes) VALUES"
		      " ('2025-12-31 23:59+00', 'ESSAI1', 1, 1000000), ('2026-11-06 00:59+00', 'ESSAI1', 1, 4000000),"
		      " ('2026-11-10 00:00+00', 'ESSAI1', 1, 500), ('2026-11-19 23:59+00', 'ESSAI2', 1, 700),"
		      " ('2026-11-20 00:00+00', 'ESSAI1', 1, 11), ('2026-11-25 12:00+00', 'ESSAI2', 1, 22),"
		      " ('2026-12-05 23:59+00', 'ESSAI1', 1, 33), ('2026-12-06 00:00+00', 'ESSAI1', 1, 999999)"));
	CHECK(SQL(db, "INSERT INTO service_probes (name, mountpoint) VALUES ('sonde-essai', 'ESSAI1')"));
	CHECK(SQL(db, "INSERT INTO service_probe_results (probe_id, at, ok, state, public_path) SELECT id, t, s = 'ok', s, true"
		      " FROM service_probes, (VALUES ('2025-12-31 12:00+00'::timestamptz, 'down'),"
		      " ('2026-11-20 00:00:00.5+00', 'ok'), ('2026-11-21 00:00+00', 'ok'), ('2026-11-22 00:00+00', 'degraded'),"
		      " ('2026-11-23 00:00+00', 'ok'), ('2026-12-05 00:00+00', 'down'), ('2026-12-06 00:00+00', 'down')) AS v (t, s)"));

	/* sans cumul, le relevé ne mesure rien (il ne lit que les cumuls) */
	CHECK(mh_pub_bilan_relever(db, 2026, maintenant, &b) == 0);
	CHECK(b.stations.v == 2 && b.comptes.v == 3 && !b.volume_octets.connu && b.mesure_debut == 0);

	/* premier cumul : du plus ancien moment sûr (06/11 01:00 = maintenant − 30 j + 1 h) à 23:55 */
	CHECK(cumuler(db, maintenant));
	CHECK(nb_cumuls(db) == 2);
	CHECK(cumul_vaut(db, "2026-11", 1793926800, 1796083200, 500 + 700 + 11 + 22, 3, 4));
	CHECK(cumul_vaut(db, "2026-12", 1796083200, 1796514900, 0, 0, 1));
	/* rappel au même moment : rien de compté deux fois */
	CHECK(cumuler(db, maintenant) && cumuler(db, maintenant + 59));
	CHECK(cumul_vaut(db, "2026-11", 1793926800, 1796083200, 1233, 3, 4));
	CHECK(cumul_vaut(db, "2026-12", 1796083200, 1796514900, 0, 0, 1));

	/* relevé dans une transaction en lecture seule : une écriture y serait refusée */
	CHECK(mh_db_begin(db) == 0);
	CHECK(SQL(db, "SET TRANSACTION READ ONLY"));
	CHECK(mh_pub_bilan_relever(db, 2026, maintenant, &b) == 0);
	PGresult *ro = mh_q(db, "INSERT INTO settings (key, value) VALUES ('essai', '1')", 0, nullptr, nullptr);
	CHECK(!mh_db_ok(ro) && strcmp(mh_db_state(ro), "25006") == 0); /* la transaction est bien en lecture seule */
	PQclear(ro);
	mh_db_rollback(db);
	CHECK(b.annee == 2026 && b.releve_le == maintenant);
	CHECK(b.stations.connu && b.stations.v == 2); /* ESSAI1 (active) et ESSAI2 (degraded) */
	CHECK(b.comptes.connu && b.comptes.v == 3); /* personnes non désactivées ; l'agent ne compte pas */
	CHECK(b.mesure_debut == 1793926800 && b.mesure_fin == 1796514900);
	CHECK(b.volume_octets.connu && b.volume_octets.v == 1233);
	/* ok, ok, degraded, ok, down → 3 sur 5 */
	CHECK(b.disponibilite_pct.connu && b.disponibilite_pct.v == 60.0);
	CHECK(aller_retour(&b));

	/* dix minutes plus tard : les 5 minutes de marge sont comptées, une seule fois */
	const int64_t plus_tard = 1796515800; /* 2026-12-06 00:10 */
	CHECK(cumuler(db, plus_tard));
	CHECK(cumul_vaut(db, "2026-12", 1796083200, 1796515500, 33 + 999999, 0, 2));
	CHECK(cumul_vaut(db, "2026-11", 1793926800, 1796083200, 1233, 3, 4));

	/* le cœur de la décision : la purge (RETENTION_DAYS) efface le trafic et les sondes, le bilan
	 * de l'année reste juste */
	CHECK(SQL(db, "DELETE FROM traffic WHERE minute < '2026-12-06 00:00+00'"));
	CHECK(SQL(db, "DELETE FROM service_probe_results WHERE at < '2026-12-06 00:00+00'"));
	CHECK(mh_pub_bilan_relever(db, 2026, plus_tard, &b) == 0);
	CHECK(b.mesure_debut == 1793926800 && b.mesure_fin == 1796515500);
	CHECK(b.volume_octets.connu && b.volume_octets.v == 1233 + 33 + 999999);
	CHECK(b.disponibilite_pct.connu && b.disponibilite_pct.v == 50.0); /* 3 sur 6 */

	/* deux mises à jour en même temps : la seconde attend la première (verrou consultatif) */
	mh_db *autre = mh_db_connect_single(url);
	CHECK(autre != nullptr);
	if (autre != nullptr) {
		CHECK(mh_db_begin(autre) == 0);
		CHECK(SQL(autre, "SELECT pg_advisory_xact_lock(x'7270756275636d31'::bigint)"));
		CHECK(SQL(db, "SET statement_timeout = '500ms'"));
		CHECK(mh_pub_cumul_mettre_a_jour(db, plus_tard + 3600, CONSERVATION, err, sizeof err) == -1);
		CHECK(SQL(db, "SET statement_timeout = 0"));
		mh_db_rollback(autre);
		mh_db_close_single(autre);
		CHECK(cumul_vaut(db, "2026-12", 1796083200, 1796515500, 33 + 999999, 0, 2)); /* rien écrit */
	}

	/* hub arrêté du 06/12 au 20/02 : le cumul reprend au plus ancien moment sûr (21/01 01:00) ; le
	 * trafic du 20/12 (encore en base ici) n'est pas compté, celui du 01/02 l'est */
	CHECK(SQL(db, "INSERT INTO traffic (minute, mountpoint, tx_bytes) VALUES ('2026-12-20 00:00+00', 'ESSAI1', 1000),"
		      " ('2027-02-01 00:00+00', 'ESSAI1', 77)"));
	CHECK(SQL(db, "INSERT INTO settings (key, value) VALUES ('pages_publiques.cumul.2025-06',"
		      " '{\"annee\":2025,\"mois\":6,\"debut\":1748736000,\"fin\":1748822400,\"volume_octets\":1,"
		      "\"sondes_ok\":0,\"sondes\":0}')"));
	CHECK(SQL(db, "INSERT INTO settings (key, value) VALUES ('pages_publiques.cumulX', '1'), ('pages_publiques_cumul.1999-01', '1')"));
	const int64_t fevrier = 1803081600; /* 2027-02-20 00:00 */
	CHECK(cumuler(db, fevrier));
	CHECK(cumul_vaut(db, "2027-01", 1800493200, 1801440000, 0, 0, 0));
	CHECK(cumul_vaut(db, "2027-02", 1801440000, 1803081300, 77, 0, 0));
	/* conservation : 2026 (année précédente) gardée, 2025 effacée, les autres clés intactes */
	mh_pub_cumul c;
	CHECK(!cumul_en_base(db, "2025-06", &c));
	CHECK(cumul_vaut(db, "2026-11", 1793926800, 1796083200, 1233, 3, 4));
	CHECK(nb_cumuls(db) == 4);
	PGresult *k = mh_q(db, "SELECT count(*) FROM settings WHERE key IN ('pages_publiques.cumulX', 'pages_publiques_cumul.1999-01')", 0,
			   nullptr, nullptr);
	CHECK(mh_db_ok(k) && mh_db_i64(k, 0, 0) == 2);
	PQclear(k);
	/* bilan 2026 relevé en février 2027 : toujours là, inchangé */
	CHECK(mh_pub_bilan_relever(db, 2026, fevrier, &b) == 0);
	CHECK(b.annee == 2026 && b.mesure_debut == 1793926800 && b.mesure_fin == 1796515500);
	CHECK(b.volume_octets.v == 1001265 && b.disponibilite_pct.v == 50.0);
	/* bilan 2027 : la période dit d'où part la mesure */
	CHECK(mh_pub_bilan_relever(db, 2027, fevrier, &b) == 0);
	CHECK(b.mesure_debut == 1800493200 && b.mesure_fin == 1803081300 && b.volume_octets.v == 77);
	CHECK(!b.disponibilite_pct.connu); /* aucune sonde : non renseigné, pas 0 % */

	/* trou en cours de mois : le cumul de février repart du 23/02 13:00 ; le relevé ne garde que la
	 * dernière période d'un seul tenant (23/02 → 25/03) */
	CHECK(SQL(db, "INSERT INTO traffic (minute, mountpoint, tx_bytes) VALUES ('2027-02-21 00:00+00', 'ESSAI1', 1000),"
		      " ('2027-02-24 00:00+00', 'ESSAI1', 9)"));
	CHECK(cumuler(db, 1805976000)); /* 2027-03-25 12:00 */
	CHECK(cumul_vaut(db, "2027-02", 1803387600, 1801440000 + 28 * 86400, 9, 0, 0));
	CHECK(cumul_vaut(db, "2027-03", 1801440000 + 28 * 86400, 1805975700, 0, 0, 0));
	CHECK(mh_pub_bilan_relever(db, 2027, 1805976000, &b) == 0);
	CHECK(b.mesure_debut == 1803387600 && b.mesure_fin == 1805975700 && b.volume_octets.v == 9);

	/* nouveau trou, puis un mois d'un seul tenant avec une sonde */
	CHECK(SQL(db, "INSERT INTO traffic (minute, mountpoint, tx_bytes) VALUES ('2027-04-10 00:00+00', 'ESSAI1', 5)"));
	CHECK(SQL(db, "INSERT INTO service_probe_results (probe_id, at, ok, state, public_path) SELECT id,"
		      " '2027-04-10 00:00+00', true, 'ok', true FROM service_probes"));
	CHECK(cumuler(db, 1809129600)); /* 2027-05-01 00:00 */
	CHECK(cumul_vaut(db, "2027-04", 1806541200, 1809129300, 5, 1, 1));
	CHECK(mh_pub_bilan_relever(db, 2027, 1809129600, &b) == 0);
	CHECK(b.mesure_debut == 1806541200 && b.mesure_fin == 1809129300 && b.volume_octets.v == 5);
	CHECK(b.disponibilite_pct.connu && b.disponibilite_pct.v == 100.0);

	/* volume énorme : plafonné dans le cumul et dans la somme, sans erreur */
	CHECK(SQL(db, "INSERT INTO traffic (minute, mountpoint, tx_bytes) VALUES"
		      " ('2027-05-01 12:00+00', 'ESSAI1', 9223372036854775807), ('2027-05-01 12:00+00', 'ESSAI2', 9223372036854775807)"));
	CHECK(cumuler(db, 1809216000)); /* 2027-05-02 00:00 */
	CHECK(cumul_vaut(db, "2027-04", 1806541200, 1809129600, 5, 1, 1));
	CHECK(cumul_vaut(db, "2027-05", 1809129600, 1809215700, INT64_MAX, 0, 0));
	CHECK(mh_pub_bilan_relever(db, 2027, 1809216000, &b) == 0);
	CHECK(b.mesure_debut == 1806541200 && b.volume_octets.v == INT64_MAX);

	/* un cumul illisible en base : tout s'arrête, rien n'est écrit, le relevé refuse */
	CHECK(SQL(db, "INSERT INTO settings (key, value) VALUES ('pages_publiques.cumul.2027-06', '{\"annee\":2027}')"));
	CHECK(mh_pub_cumul_mettre_a_jour(db, 1812000000, CONSERVATION, err, sizeof err) == -1);
	CHECK(cumul_vaut(db, "2027-05", 1809129600, 1809215700, INT64_MAX, 0, 0));
	CHECK(mh_pub_bilan_relever(db, 2027, 1812000000, &b) == -1);
	CHECK(!b.volume_octets.connu && b.annee == 0);
	CHECK(SQL(db, "UPDATE settings SET value = '{\"annee\":2026,\"mois\":6,\"debut\":1780272000,\"fin\":1780358400,"
		      "\"volume_octets\":1,\"sondes_ok\":0,\"sondes\":0}' WHERE key = 'pages_publiques.cumul.2027-06'"));
	CHECK(mh_pub_bilan_relever(db, 2027, 1812000000, &b) == -1); /* cumul rangé sous une autre année */
	CHECK(mh_pub_cumul_mettre_a_jour(db, 1812000000, CONSERVATION, err, sizeof err) == -1);
	CHECK(strstr(err, "autre mois") != nullptr);
	CHECK(cumul_vaut(db, "2027-05", 1809129600, 1809215700, INT64_MAX, 0, 0));
	CHECK(SQL(db, "DELETE FROM settings WHERE key = 'pages_publiques.cumul.2027-06'"));
	CHECK(mh_pub_bilan_relever(db, 2027, 1812000000, &b) == 0);

	/* entrées hors bornes : refus, rien d'écrit */
	CHECK(mh_pub_cumul_mettre_a_jour(nullptr, maintenant, CONSERVATION, err, sizeof err) == -1);
	CHECK(mh_pub_cumul_mettre_a_jour(db, 0, CONSERVATION, err, sizeof err) == -1);
	CHECK(mh_pub_cumul_mettre_a_jour(db, INT64_MAX, CONSERVATION, nullptr, 0) == -1);
	CHECK(mh_pub_cumul_mettre_a_jour(db, maintenant, 3600, err, sizeof err) == -1);
	CHECK(mh_pub_cumul_mettre_a_jour(db, maintenant, -1, err, sizeof err) == -1);
	CHECK(mh_pub_cumul_mettre_a_jour(db, maintenant, INT64_MAX, err, sizeof err) == -1);
	CHECK(nb_cumuls(db) == 7);
	CHECK(mh_pub_bilan_relever(db, 2028, 1809216000, &b) == -1); /* année à venir */
	CHECK(mh_pub_bilan_relever(db, 1999, 1809216000, &b) == -1);
	CHECK(mh_pub_bilan_relever(db, 2027, 0, &b) == -1 && mh_pub_bilan_relever(db, 2027, -1, &b) == -1);
	CHECK(mh_pub_bilan_relever(db, 2027, INT64_MAX, &b) == -1);
	CHECK(mh_pub_bilan_relever(nullptr, 2026, maintenant, &b) == -1);
	mh_db_close_single(db);

	/* base injoignable : refus propre */
	mh_db *perdu = mh_db_connect_single("postgres://postgres@127.0.0.1:1/postgres?connect_timeout=2&gssencmode=disable");
	CHECK(perdu == nullptr);
}

int main(void)
{
	dates();
	json_lecture();
	json_ecriture();
	cumul_json();
	const char *url = getenv("MH_PUB_DB_URL");
	if (url == nullptr || url[0] == 0) {
		fprintf(stderr, "test_publiques_bilan : MH_PUB_DB_URL absent ; lancer par tools/base_jetable.sh\n");
		return 1;
	}
	base(url);
	printf("test_publiques_bilan : %d vérifications, %d échec(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
