/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais du cœur des pages publiques (src/publiques.c) : tout éteint par défaut (404), aucune
 * donnée personnelle dans les pages, arrondi des positions, accord du propriétaire respecté,
 * « non renseigné » au lieu d'une valeur inventée, cache, limite par adresse, pages légères.
 * Toutes les données sont fabriquées ; les adresses sont celles réservées à la documentation.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <jansson.h>

#include "publiques.h"
#include "publiques_rover.h"
#include "publiques_vigie.h"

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

/* Indicateur de la page /bilan, tel que l'écrit mh_pubv_kpi (libellé, valeur, unité, sous-titre). */
#define KPI_FMT                                                                                                  \
	"<span style=\"font-size:12.5px;color:var(--mut)\">%s</span><div style=\"display:flex;align-items:baseline;"     \
	"gap:6px;flex-wrap:wrap\"><span class=\"kpi\" style=\"font-family:'IBM Plex Mono',ui-monospace,monospace;"       \
	"font-weight:500;letter-spacing:-.02em;line-height:1\">%s</span><span style=\"font-size:13px;color:var(--ink2)\">" \
	"%s</span></div><span style=\"font-size:12px;color:var(--mut)\">%s</span>"
static char kpi_tampon[8][768];
static unsigned kpi_n;
static const char *KPI(const char *libelle, const char *valeur, const char *unite, const char *sous)
{
	char *t = kpi_tampon[kpi_n++ % 8];
	snprintf(t, sizeof kpi_tampon[0], KPI_FMT, libelle, valeur, unite, sous);
	return t;
}

static bool contient(const char *corps, size_t n, const char *mot)
{
	size_t m = strlen(mot);
	for (size_t i = 0; m <= n && i + m <= n; i++) {
		if (memcmp(corps + i, mot, m) == 0)
			return true;
	}
	return false;
}

static bool utf8_valide(const char *s, size_t n)
{
	const unsigned char *u = (const unsigned char *)s;
	size_t i = 0;
	while (i < n) {
		unsigned char c = u[i];
		size_t k = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
		if (k == 0 || i + k > n)
			return false;
		for (size_t j = 1; j < k; j++) {
			if ((u[i + j] & 0xC0) != 0x80)
				return false;
		}
		if ((c == 0xE0 && u[i + 1] < 0xA0) || (c == 0xED && u[i + 1] >= 0xA0) || (c == 0xF0 && u[i + 1] < 0x90) ||
		    (c == 0xF4 && u[i + 1] >= 0x90))
			return false;
		i += k;
	}
	return true;
}

/* ---- données fabriquées ---- */

#define NOM_SECRET "FERME-SANS-ACCORD"
#define NOM_SECRET2 "HANGAR-SANS-ACCORD"

static mh_pub_station STATIONS[] = {
	{.nom = "DEMO1", .accord_public = true, .position_connue = true, .lat = 45.123456, .lon = 5.654321, .en_ligne = true},
	{.nom = NOM_SECRET, .accord_public = false, .position_connue = true, .lat = 47.987654, .lon = -1.234567, .en_ligne = true},
	{.nom = "DEMO2", .accord_public = true, .position_connue = false, .en_ligne = false, .vu_unix = 1796515200 - 2 * 86400},
	{.nom = NOM_SECRET2, .accord_public = false, .position_connue = true, .lat = 43.555555, .lon = 3.888888,
	 .vu_unix = 1796515200 - 3600},
	{.nom = "<script>alert(1)</script>&\"'", .accord_public = true, .position_connue = true, .lat = -33.9, .lon = 151.2},
	{.nom = "mal\xC3(\xFF form\xE9", .accord_public = true, .position_connue = true, .lat = 91.0, .lon = 0.0},
};
static const mh_pub_service SERVICES[] = {
	{.nom_fr = "Caster NTRIP", .nom_en = "NTRIP caster", .etat = MH_PUB_S_OK, .corrections = true},
	{.nom_fr = "Site des comptes", .etat = MH_PUB_S_DEGRADE, .note_fr = "lent <b>", .depuis_unix = 1796515200 - 2 * 3600},
	{.nom_en = "Archive", .etat = MH_PUB_S_PANNE, .depuis_unix = 1796515200},
	{.nom_fr = "Sonde", .nom_en = "Probe", .etat = (mh_pub_etat_service)77, .note_en = "no data"},
};
static const mh_pub_recepteur RECEPTEURS[] = {
	{"Marque-Essai", "Modèle A", MH_PUB_C_COMPATIBLE, "Essayé en 2026.", "Tested in 2026."},
	{"Marque-Essai", "Modèle <B>", MH_PUB_C_PARTIEL, "Sans Galileo.", nullptr},
	{"Autre", "C", MH_PUB_C_NON, nullptr, nullptr},
};
static const int ANNEES[] = {1999, 2025, 2026};
static const mh_pub_histo HISTO[] = {
	{1793491200, "Ajout du Modèle A", "Model A added"},
	{-5, "Date inconnue", nullptr},
};
static mh_pub_bilan BILAN = {
	.annee = 2026,
	.stations = {true, 42},
	.comptes = {false, 0},
	.volume_octets = {true, INT64_C(1234567890123)},
	.disponibilite_pct = {true, 99.996},
	.couts_fr = "Serveur : 600 €\nNom de domaine : 15 €",
	.couts_en = nullptr,
	.soutiens_fr = "  \n",
	.soutiens_en = nullptr,
};

typedef struct {
	int appels, resultat;
	bool sans_bilan, sans_recepteurs, sans_histo;
	const char *exploitant;
	mh_pub *vider; /* non nul : la source vide le cache de ce mh_pub (donnée changée pendant le calcul) */
	const mh_pub_aide *aide;
	const mh_pub_vie_privee *vie_privee;
	const mh_pub_station *stations;
	size_t n_stations;
} source_ctx;

static int source(void *ctx, const mh_pub_requete *q, mh_pub_donnees *d)
{
	source_ctx *c = ctx;
	(void)q;
	c->appels++;
	if (c->resultat != 0)
		return c->resultat;
	d->nom_reseau = "Réseau d'essai";
	d->maintenant_unix = 1796515200; /* 2026-12-06 */
	d->services = SERVICES;
	d->n_services = sizeof SERVICES / sizeof SERVICES[0];
	d->stations = c->stations != nullptr ? c->stations : STATIONS;
	d->n_stations = c->stations != nullptr ? c->n_stations : sizeof STATIONS / sizeof STATIONS[0];
	d->recepteurs = c->sans_recepteurs ? nullptr : RECEPTEURS;
	d->n_recepteurs = c->sans_recepteurs ? 0 : sizeof RECEPTEURS / sizeof RECEPTEURS[0];
	d->histo = c->sans_histo ? nullptr : HISTO;
	d->n_histo = c->sans_histo ? 0 : sizeof HISTO / sizeof HISTO[0];
	d->bilan = c->sans_bilan ? nullptr : &BILAN;
	d->annees = c->sans_bilan ? nullptr : ANNEES;
	d->n_annees = c->sans_bilan ? 0 : sizeof ANNEES / sizeof ANNEES[0];
	d->aide = c->aide;
	d->vie_privee = c->vie_privee;
	d->exploitant = c->exploitant;
	if (c->vider != nullptr)
		mh_pub_vider_cache(c->vider);
	return 0;
}

static const unsigned char IP1[4] = {203, 0, 113, 77}; /* TEST-NET-3 */
static const unsigned char IP2[4] = {198, 51, 100, 9}; /* TEST-NET-2 */
static const char *const CHEMINS[] = {"/etat", "/couverture", "/couverture.geojson", "/recepteurs", "/bilan", "/aide", "/vie-privee", "/rover"};
#define NCHEMINS (sizeof CHEMINS / sizeof CHEMINS[0])

static mh_pub *tout_allume(void)
{
	mh_pub *p = mh_pub_creer();
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	for (int i = 0; i < MH_PUB_NPAGES; i++)
		r.v[i] = 1;
	r.v[MH_PUB_R_VISITES_MIN] = 6000;
	if (p != nullptr)
		mh_pub_regler(p, &r);
	return p;
}

static mh_pub_reponse voir(mh_pub *p, const char *chemin, const char *requete, const unsigned char *ip, int64_t ms,
			   source_ctx *c)
{
	mh_pub_reponse r;
	mh_pub_servir(p, S(chemin), requete, requete != nullptr ? strlen(requete) : 0, nullptr, 0, ip, 4, ms, source, c, &r);
	return r;
}

/* ---- réglages ---- */

static void reglages(void)
{
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	for (int i = 0; i < MH_PUB_NPAGES; i++)
		CHECK(r.v[i] == 0); /* tout est éteint par défaut */
	CHECK(r.v[MH_PUB_R_ARRONDI_M] == 1000 && r.v[MH_PUB_R_CACHE_S] == 60 && r.v[MH_PUB_R_VISITES_MIN] == 60);
	size_t n;
	const mh_pub_reglage_desc *d = mh_pub_reglages_desc(&n);
	CHECK(n == MH_PUB_NREGLAGES);
	for (size_t i = 0; i < n; i++) {
		/* chaque réglage a son option recommandée et sa raison, dans les deux langues */
		CHECK(strncmp(d[i].cle, "pages_publiques.", 16) == 0);
		CHECK(strstr(d[i].raison_fr, "Recommandé") != nullptr && strstr(d[i].raison_en, "Recommended") != nullptr);
		CHECK(strlen(d[i].titre_fr) > 5 && strlen(d[i].titre_en) > 5);
		CHECK(d[i].recommande >= d[i].min && d[i].recommande <= d[i].max);
		CHECK(d[i].defaut >= d[i].min && d[i].defaut <= d[i].max);
		if (d[i].interrupteur)
			CHECK(d[i].defaut == 0);
	}
	CHECK(mh_pub_reglage_poser(&r, "pages_publiques.etat", "on") && r.v[MH_PUB_R_ETAT] == 1);
	CHECK(mh_pub_reglage_poser(&r, "pages_publiques.etat", "off") && r.v[MH_PUB_R_ETAT] == 0);
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.etat", "1") && r.v[MH_PUB_R_ETAT] == 0);
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.etat", "ON"));
	CHECK(mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "5000") && r.v[MH_PUB_R_ARRONDI_M] == 5000);
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "99")); /* jamais plus fin que 100 m */
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "0"));
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "50001"));
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "1e3"));
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "-100"));
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", ""));
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.arrondi_m", "99999999999999999999"));
	CHECK(r.v[MH_PUB_R_ARRONDI_M] == 5000);
	CHECK(!mh_pub_reglage_poser(&r, "pages_publiques.inconnu", "on"));
	CHECK(!mh_pub_reglage_poser(&r, nullptr, "on") && !mh_pub_reglage_poser(&r, "pages_publiques.etat", nullptr));
	CHECK(mh_pub_reglage_poser(&r, "pages_publiques.visites_par_minute", "6000"));
	CHECK(mh_pub_reglage_poser(&r, "pages_publiques.cache_s", "5"));
}

/* ---- lecture de la demande ---- */

static void demandes(void)
{
	mh_pub_requete q;
	CHECK(mh_pub_route(S("/etat"), nullptr, 0, nullptr, 0, &q));
	CHECK(q.page == MH_PUB_ETAT && q.format == MH_PUB_HTML && q.langue == MH_PUB_FR && q.annee == 0);
	CHECK(mh_pub_route(S("/couverture.geojson"), nullptr, 0, nullptr, 0, &q));
	CHECK(q.page == MH_PUB_COUVERTURE && q.format == MH_PUB_GEOJSON);
	CHECK(mh_pub_route(S("/recepteurs"), nullptr, 0, nullptr, 0, &q) && q.page == MH_PUB_RECEPTEURS);
	const char *refus[] = {"", "/", "/etat/", "/Etat", "/etat.json", "/etats", "/eta", "/bilan.geojson", "/api/etat", "etat"};
	for (size_t i = 0; i < sizeof refus / sizeof refus[0]; i++)
		CHECK(!mh_pub_route(S(refus[i]), nullptr, 0, nullptr, 0, &q));
	CHECK(!mh_pub_route(nullptr, 0, nullptr, 0, nullptr, 0, &q));
	CHECK(!mh_pub_route("/etat\0x", 7, nullptr, 0, nullptr, 0, &q));

	CHECK(mh_pub_route(S("/etat"), S("lang=en"), nullptr, 0, &q) && q.langue == MH_PUB_EN);
	CHECK(mh_pub_route(S("/etat"), S("x=1&lang=en&lang=fr"), nullptr, 0, &q) && q.langue == MH_PUB_EN);
	CHECK(mh_pub_route(S("/etat"), S("lang=de"), S("en"), &q) && q.langue == MH_PUB_EN);
	CHECK(mh_pub_route(S("/etat"), S("lang=%65n&LANG=en&lang=en2"), nullptr, 0, &q) && q.langue == MH_PUB_FR);
	CHECK(mh_pub_route(S("/etat"), S("lang=fr"), S("en-US,en;q=0.9"), &q) && q.langue == MH_PUB_FR);
	/* l'année ne se lit que pour /bilan */
	CHECK(mh_pub_route(S("/etat"), S("annee=2026"), nullptr, 0, &q) && q.annee == 0);
	CHECK(mh_pub_route(S("/bilan"), S("annee=2026&lang=en"), nullptr, 0, &q) && q.annee == 2026 && q.langue == MH_PUB_EN);
	const char *annees[] = {"annee=1999", "annee=20261", "annee=202", "annee=-026", "annee=2o26", "annee=", "ANNEE=2026"};
	for (size_t i = 0; i < sizeof annees / sizeof annees[0]; i++)
		CHECK(mh_pub_route(S("/bilan"), S(annees[i]), nullptr, 0, &q) && q.annee == 0);

	static const struct {
		const char *entete;
		mh_pub_langue attendu;
	} L[] = {
		{"", MH_PUB_FR},
		{"en", MH_PUB_EN},
		{"EN-gb", MH_PUB_EN},
		{"fr-FR,fr;q=0.9,en;q=0.8", MH_PUB_FR},
		{"en;q=0.5, fr;q=0.6", MH_PUB_FR},
		{"fr;q=0.5, en;q=0.6", MH_PUB_EN},
		{"de, en;q=0.3", MH_PUB_EN},
		{"de, es", MH_PUB_FR},
		{"en;q=0", MH_PUB_FR},
		{"en;q=abc, fr;q=0.1", MH_PUB_FR},
		{"en;q=1.5", MH_PUB_FR},
		{"eng", MH_PUB_FR},
		{" en ; q=0.700 ", MH_PUB_EN},
		{",,,;;;,en", MH_PUB_EN},
		{"*", MH_PUB_FR},
	};
	for (size_t i = 0; i < sizeof L / sizeof L[0]; i++) {
		CHECK(mh_pub_route(S("/etat"), nullptr, 0, S(L[i].entete), &q));
		if (q.langue != L[i].attendu)
			fprintf(stderr, "  Accept-Language « %s »\n", L[i].entete);
		CHECK(q.langue == L[i].attendu);
	}
	/* au-delà de 2048 octets, la chaîne de requête n'est plus lue */
	char longue[4000];
	memset(longue, 'a', sizeof longue);
	memcpy(longue + 3000, "&lang=en", 8);
	CHECK(mh_pub_route(S("/etat"), longue, sizeof longue, nullptr, 0, &q) && q.langue == MH_PUB_FR);
	memcpy(longue + 100, "&lang=en&", 9);
	CHECK(mh_pub_route(S("/etat"), longue, sizeof longue, nullptr, 0, &q) && q.langue == MH_PUB_EN);
	/* le chapitre ne se lit que pour /aide, et seulement s'il existe */
	CHECK(mh_pub_route(S("/aide"), nullptr, 0, nullptr, 0, &q) && q.page == MH_PUB_AIDE && q.chapitre == 0);
	CHECK(mh_pub_route(S("/aide"), S("chapitre=relier-un-rover&lang=en"), nullptr, 0, &q) && q.chapitre == 1 &&
	      q.langue == MH_PUB_EN);
	CHECK(mh_pub_route(S("/aide"), S("chapitre=questions&chapitre=premiers-pas"), nullptr, 0, &q) && q.chapitre == 3);
	CHECK(mh_pub_route(S("/aide"), S("chapitre=installer-une-base"), nullptr, 0, &q) && q.chapitre == 2);
	const char *chap[] = {"chapitre=", "chapitre=Questions", "chapitre=questions2", "chapitre=../etat", "CHAPITRE=questions"};
	for (size_t i = 0; i < sizeof chap / sizeof chap[0]; i++)
		CHECK(mh_pub_route(S("/aide"), S(chap[i]), nullptr, 0, &q) && q.chapitre == 0);
	CHECK(mh_pub_route(S("/etat"), S("chapitre=questions"), nullptr, 0, &q) && q.chapitre == 0);
	CHECK(!mh_pub_route(S("/aide/"), nullptr, 0, nullptr, 0, &q) && !mh_pub_route(S("/aide.geojson"), nullptr, 0, nullptr, 0, &q));
}

/* ---- arrondi des positions ---- */

static double distance_m(double la1, double lo1, double la2, double lo2)
{
	const double k = 3.14159265358979323846 / 180.0;
	double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
	if (dlo > 3.14159265358979323846)
		dlo -= 2 * 3.14159265358979323846;
	if (dlo < -3.14159265358979323846)
		dlo += 2 * 3.14159265358979323846;
	double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
	return 2 * 6371008.8 * asin(sqrt(a));
}

static uint64_t alea_etat = 20261206;
static double alea(void) /* 0 ≤ x < 1, suite fixe */
{
	alea_etat = alea_etat * UINT64_C(6364136223846793005) + UINT64_C(1442695040888963407);
	return (double)(alea_etat >> 11) / 9007199254740992.0;
}

static void arrondi(void)
{
	double la, lo;
	CHECK(mh_pub_arrondir(45.123456, 5.654321, 1000, &la, &lo));
	char t[64];
	snprintf(t, sizeof t, "%.4f %.4f", la, lo);
	CHECK(strcmp(t, "45.1222 5.6527") == 0);
	CHECK(distance_m(45.123456, 5.654321, la, lo) < 750 && distance_m(45.123456, 5.654321, la, lo) > 50);
	CHECK(!mh_pub_arrondir(NAN, 0, 1000, &la, &lo) && !mh_pub_arrondir(0, INFINITY, 1000, &la, &lo));
	CHECK(!mh_pub_arrondir(90.001, 0, 1000, &la, &lo) && !mh_pub_arrondir(0, -180.001, 1000, &la, &lo));
	CHECK(mh_pub_arrondir(-0.000001, -0.000001, 1000, &la, &lo));
	snprintf(t, sizeof t, "%.4f %.4f", la, lo);
	CHECK(strcmp(t, "0.0000 0.0000") == 0); /* jamais « -0.0000 » */
	CHECK(mh_pub_arrondir(90, 180, 1000, &la, &lo) && la <= 90 && lo >= -180 && lo <= 180);
	CHECK(mh_pub_arrondir(-90, -180, 50000, &la, &lo) && la >= -90 && lo >= -180 && lo <= 180);

	static const unsigned pas[] = {100, 1000, 5000, 50000};
	for (size_t k = 0; k < sizeof pas / sizeof pas[0]; k++) {
		double pire = 0;
		int memes = 0, noeuds = 0;
		for (int i = 0; i < 50000; i++) {
			double lat = alea() * 170.0 - 85.0, lon = alea() * 360.0 - 180.0;
			if (!mh_pub_arrondir(lat, lon, pas[k], &la, &lo)) {
				CHECK(false);
				continue;
			}
			double d = distance_m(lat, lon, la, lo);
			if (d > pire)
				pire = d;
			/* le point publié est un nœud : l'arrondir de nouveau ne le déplace pas */
			double la2, lo2;
			CHECK(mh_pub_arrondir(la, lo, pas[k], &la2, &lo2));
			if (fabs(la2 - la) < 1e-9 && fabs(lo2 - lo) < 1e-9)
				noeuds++;
			/* un point voisin de la même case (à 1 % du pas du nœud) donne le même texte */
			double la3, lo3;
			double dl = (double)pas[k] / 111320.0 * 0.01;
			CHECK(mh_pub_arrondir(la + dl, lo < 0 ? lo + dl : lo - dl, pas[k], &la3, &lo3)); /* vers le méridien 0 : reste sur la Terre */
			char a[64], b[64];
			snprintf(a, sizeof a, "%.4f %.4f", la, lo);
			snprintf(b, sizeof b, "%.4f %.4f", la3, lo3);
			memes += strcmp(a, b) == 0;
		}
		/* écart maximal : la demi-diagonale de la case (0,71 pas), avec une marge */
		CHECK(pire <= 0.75 * pas[k]);
		CHECK(pire >= 0.5 * pas[k]); /* et l'arrondi déplace vraiment les points */
		CHECK(noeuds == 50000);
		CHECK(memes == 50000);
		printf("arrondi %5u m : écart maximal mesuré %.0f m sur 50 000 points\n", pas[k], pire);
	}
	/* un pas hors bornes est ramené dans les bornes (jamais plus fin que 100 m) */
	double la1 = 0, lo1 = 0;
	CHECK(mh_pub_arrondir(45.123456, 5.654321, 1, &la, &lo) && mh_pub_arrondir(45.123456, 5.654321, 100, &la1, &lo1));
	CHECK(la == la1 && lo == lo1);
}

/* ---- interrupteur éteint : 404 ---- */

static void eteint(void)
{
	mh_pub *p = mh_pub_creer();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	for (size_t i = 0; i < NCHEMINS; i++) {
		mh_pub_reponse r = voir(p, CHEMINS[i], "lang=en", IP1, 1000, &c);
		/* page éteinte : 404, et l'appelant sert la page « fonction éteinte » de cette page */
		CHECK(r.statut == 404 && r.corps == nullptr && r.n == 0 && r.eteinte && r.langue == MH_PUB_EN);
	}
	CHECK(!voir(p, "/inconnu", nullptr, IP1, 1000, &c).eteinte); /* adresse inconnue : 404 simple */
	CHECK(voir(p, "/bilan", nullptr, IP1, 1000, &c).page == MH_PUB_BILAN);
	CHECK(c.appels == 0); /* rien n'est lu ni calculé */
	/* une seule page allumée : les autres restent en 404 */
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	r.v[MH_PUB_R_RECEPTEURS] = 1;
	mh_pub_regler(p, &r);
	for (size_t i = 0; i < NCHEMINS; i++) {
		mh_pub_reponse x = voir(p, CHEMINS[i], nullptr, IP1, 1000, &c);
		CHECK(x.statut == (strcmp(CHEMINS[i], "/recepteurs") == 0 ? 200 : 404));
	}
	/* le menu d'une page ne montre que les pages allumées */
	mh_pub_reponse x = voir(p, "/recepteurs", nullptr, IP1, 1000, &c);
	CHECK(contient(x.corps, x.n, "href=\"/recepteurs?lang=fr\""));
	CHECK(!contient(x.corps, x.n, "/etat") && !contient(x.corps, x.n, "/couverture") && !contient(x.corps, x.n, "/bilan"));
	/* éteinte de nouveau : 404 tout de suite, même si la page était en cache */
	mh_pub_reglages_defaut(&r);
	mh_pub_regler(p, &r);
	CHECK(voir(p, "/recepteurs", nullptr, IP1, 1001, &c).statut == 404);
	CHECK(voir(p, "/inconnu", nullptr, IP1, 1001, &c).statut == 404);
	mh_pub_reponse nul;
	mh_pub_servir(nullptr, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 0, source, &c, &nul);
	CHECK(nul.statut == 404);
	mh_pub_liberer(p);
	mh_pub_liberer(nullptr);
}

/* ---- aucune donnée personnelle, accord respecté ---- */

static void sans_donnee_personnelle(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	static const char *const interdits[] = {
		NOM_SECRET, NOM_SECRET2, /* stations sans accord */
		"47.98", "-1.23", "43.55", "3.88", /* leurs positions, même arrondies */
		"45.1234", "5.6543", "45.123456", "5.654321", /* position exacte d'une station AVEC accord */
		"203.0.113", "198.51.100", /* adresse du visiteur */
		"<script", "@", "javascript:",
	};
	static const char *const langues[] = {"lang=fr", "lang=en"};
	for (size_t i = 0; i < NCHEMINS; i++) {
		for (int l = 0; l < 2; l++) {
			mh_pub_reponse r = voir(p, CHEMINS[i], langues[l], IP1, 5000, &c);
			CHECK(r.statut == 200 && r.n > 0);
			CHECK(utf8_valide(r.corps, r.n));
			for (size_t k = 0; k < sizeof interdits / sizeof interdits[0]; k++) {
				/* /rover est l'application : ses deux scripts, servis sous /vigie/, comptés dans rover_vigie() */
				if (strcmp(CHEMINS[i], "/rover") == 0 && strcmp(interdits[k], "<script") == 0)
					continue;
				if (contient(r.corps, r.n, interdits[k]))
					fprintf(stderr, "  %s %s : « %s »\n", CHEMINS[i], langues[l], interdits[k]);
				CHECK(!contient(r.corps, r.n, interdits[k]));
			}
		}
	}
	/* la station qui a donné son accord paraît, avec sa position arrondie et rien d'autre */
	mh_pub_reponse r = voir(p, "/couverture", "lang=fr", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, "<td class=\"m\">DEMO1</td><td class=\"m\">45.12</td><td class=\"m\">5.65</td><td><span"));
	CHECK(contient(r.corps, r.n, "background:var(--ok)\"></span>en ligne</span></td></tr><tr><td class=\"m\">DEMO2</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"m\">DEMO2</td><td colspan=\"2\">position non connue</td><td><span"));
	CHECK(contient(r.corps, r.n, ">6 dans le réseau, dont 4 affichées ici</span>"));
	CHECK(contient(r.corps, r.n, "(environ 1 000 m).</p>"));
	CHECK(contient(r.corps, r.n, "<a class=\"lang\" href=\"/couverture.geojson\">Télécharger en GeoJSON</a>"));
	CHECK(contient(r.corps, r.n, "id=\"distance-0\" checked"));
	CHECK(contient(r.corps, r.n, "id=\"distance-20\"") && contient(r.corps, r.n, "id=\"distance-50\""));
	CHECK(contient(r.corps, r.n, "Aucune précision garantie"));
	CHECK(contient(r.corps, r.n, "<ellipse ") && !contient(r.corps, r.n, "<script"));
	/* plan : un point par station montrée qui a une position (DEMO1 en ligne : rond ; la station au
	 * nom piégé, hors ligne : carré), son nom échappé à côté ; ni DEMO2 (sans position) ni les autres */
	CHECK(contient(r.corps, r.n, "r=\"6\" style=\"fill:var(--ok)\"/><text") && contient(r.corps, r.n, "\">DEMO1</text>"));
	CHECK(contient(r.corps, r.n, "rx=\"2\" style=\"fill:var(--err)\"/><text"));
	CHECK(contient(r.corps, r.n, "\">&lt;script&gt;alert(1)&lt;/script&gt;&amp;&quot;&#39;</text>"));
	CHECK(!contient(r.corps, r.n, ">DEMO2</text>"));
	CHECK(contient(r.corps, r.n, "&lt;script&gt;alert(1)&lt;/script&gt;&amp;&quot;&#39;"));
	CHECK(contient(r.corps, r.n, "mal\xEF\xBF\xBD(\xEF\xBF\xBD form\xEF\xBF\xBD")); /* octets hors UTF-8 remplacés */
	r = voir(p, "/couverture", "lang=en", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, ">6 in the network, 4 shown here</span>") && contient(r.corps, r.n, "(about 1,000 m).</p>"));
	CHECK(contient(r.corps, r.n, "<html lang=\"en\">") && contient(r.corps, r.n, "></span>online</span></td>"));
	/* /etat ne donne que des nombres : aucun nom de station, même avec accord */
	r = voir(p, "/etat", "lang=fr", IP1, 5000, &c);
	CHECK(!contient(r.corps, r.n, "DEMO") && !contient(r.corps, r.n, "SANS-ACCORD") && !contient(r.corps, r.n, "alert(1)"));
	CHECK(contient(r.corps, r.n, "2 stations sur 6 sont en ligne. Site des comptes : dégradé. Archive : en panne.</p>"));
	CHECK(contient(r.corps, r.n, "var(--err) 40%,transparent)")); /* une panne : bandeau rouge */
	CHECK(contient(r.corps, r.n, "1 service en panne</span>") && contient(r.corps, r.n, "relevé à 00:00</span>"));
	CHECK(contient(r.corps, r.n, ">Le réseau diffuse ses corrections.</h1>"));
	CHECK(contient(r.corps, r.n, "<td>Caster NTRIP</td><td><span"));
	CHECK(contient(r.corps, r.n, "background:var(--ok)\"></span>en service</span></td><td></td></tr><tr><td>Site des comptes</td>"));
	CHECK(contient(r.corps, r.n, "background:var(--warn)\"></span>dégradé</span></td><td>lent &lt;b&gt; depuis le 5 déc.</td>"));
	CHECK(contient(r.corps, r.n, "<td>Archive</td><td><span")); /* nom anglais à défaut */
	CHECK(contient(r.corps, r.n, "background:var(--err)\"></span>en panne</span></td><td>depuis 00:00</td>"));
	CHECK(contient(r.corps, r.n, "<td>Sonde</td><td>inconnu</td><td>no data</td>")); /* état illisible : inconnu */
	CHECK(contient(r.corps, r.n, ">4</span>") && contient(r.corps, r.n, ">sur 6</span>"));
	CHECK(contient(r.corps, r.n, ">dont 1 depuis plus d’un jour</span>")); /* vue il y a 2 jours ; l'autre il y a 1 h */
	CHECK(contient(r.corps, r.n, "aria-label=\"État de chaque service\""));
	CHECK(contient(r.corps, r.n, "Relevé du 6 déc. 2026 à 00:00.")); /* heure locale (TZ=UTC posé par main) */
	r = voir(p, "/etat", "lang=en", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, "Reading of 6 Dec 2026 at 00:00."));
	CHECK(contient(r.corps, r.n, "2 of 6 stations are online. Site des comptes: degraded. Archive: down.</p>"));
	CHECK(contient(r.corps, r.n, "1 service down</span>") && contient(r.corps, r.n, "reading at 00:00</span>"));
	CHECK(contient(r.corps, r.n, "lent &lt;b&gt; since 5 Dec</td>") && contient(r.corps, r.n, ">1 of them for over a day</span>"));
	CHECK(contient(r.corps, r.n, "<td>Probe</td><td>unknown</td><td>no data</td>"));
	CHECK(!contient(r.corps, r.n, "DEMO") && !contient(r.corps, r.n, "SANS-ACCORD"));

	/* GeoJSON : du JSON valide, les seules stations avec accord ET position */
	r = voir(p, "/couverture.geojson", nullptr, IP1, 5000, &c);
	CHECK(r.statut == 200 && strcmp(r.type, "application/geo+json") == 0);
	json_error_t err;
	json_t *j = json_loadb(r.corps, r.n, 0, &err);
	CHECK(j != nullptr);
	json_t *f = json_object_get(j, "features");
	CHECK(json_array_size(f) == 2);
	json_t *g = json_object_get(json_object_get(json_array_get(f, 0), "geometry"), "coordinates");
	CHECK(fabs(json_real_value(json_array_get(g, 0)) - 5.6527) < 1e-9);
	CHECK(fabs(json_real_value(json_array_get(g, 1)) - 45.1222) < 1e-9);
	json_t *pr = json_object_get(json_array_get(f, 0), "properties");
	CHECK(json_object_size(pr) == 2 && strcmp(json_string_value(json_object_get(pr, "name")), "DEMO1") == 0);
	CHECK(json_is_true(json_object_get(pr, "online")));
	pr = json_object_get(json_array_get(f, 1), "properties");
	CHECK(strcmp(json_string_value(json_object_get(pr, "name")), "<script>alert(1)</script>&\"'") == 0);
	json_decref(j);

	/* accord retiré : la station disparaît dès que le cache est vidé… */
	STATIONS[0].accord_public = false;
	r = voir(p, "/couverture", "lang=fr", IP1, 5001, &c);
	CHECK(r.du_cache && contient(r.corps, r.n, "DEMO1"));
	mh_pub_vider_cache(p);
	r = voir(p, "/couverture", "lang=fr", IP1, 5002, &c);
	CHECK(!r.du_cache && !contient(r.corps, r.n, "DEMO1") && !contient(r.corps, r.n, "45.12"));
	r = voir(p, "/couverture.geojson", nullptr, IP1, 5002, &c);
	CHECK(!contient(r.corps, r.n, "DEMO1") && !contient(r.corps, r.n, "45.12"));
	/* … et au plus tard à la fin de la durée du cache (60 s) sans cela */
	STATIONS[0].accord_public = true;
	mh_pub_vider_cache(p);
	r = voir(p, "/couverture", "lang=fr", IP1, 10000, &c);
	CHECK(contient(r.corps, r.n, "DEMO1"));
	STATIONS[0].accord_public = false;
	r = voir(p, "/couverture", "lang=fr", IP1, 69999, &c);
	CHECK(r.du_cache && contient(r.corps, r.n, "DEMO1"));
	r = voir(p, "/couverture", "lang=fr", IP1, 70000, &c);
	CHECK(!r.du_cache && !contient(r.corps, r.n, "DEMO1"));
	STATIONS[0].accord_public = true;

	/* aucune station avec accord : la page le dit, sans tableau */
	static const mh_pub_station seule[] = {{.nom = NOM_SECRET, .position_connue = true, .lat = 47.987654, .lon = -1.234567}};
	source_ctx c2 = {.stations = seule, .n_stations = 1};
	mh_pub_vider_cache(p);
	r = voir(p, "/couverture", "lang=fr", IP1, 80000, &c2);
	CHECK(contient(r.corps, r.n, "Aucune station n’est affichée pour le moment.") && !contient(r.corps, r.n, "<table"));
	CHECK(!contient(r.corps, r.n, NOM_SECRET) && !contient(r.corps, r.n, "<svg role=\"img\" aria-label=\"Plan"));
	CHECK(!contient(r.corps, r.n, "couverture.geojson")); /* rien à télécharger */
	r = voir(p, "/couverture.geojson", nullptr, IP1, 80000, &c2);
	CHECK(r.n == strlen("{\"type\":\"FeatureCollection\",\"features\":[]}\n"));
	mh_pub_liberer(p);
}

/* ---- récepteurs et bilan : rien d'inventé ---- */

static void recepteurs_et_bilan(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	mh_pub_reponse r = voir(p, "/recepteurs", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<td>Marque-Essai</td><td class=\"m\">Modèle A</td>"));
	CHECK(contient(r.corps, r.n, "background:var(--ok)\"></span>compatible</span></td><td>Essayé en 2026.</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"m\">Modèle &lt;B&gt;</td>"));
	CHECK(contient(r.corps, r.n, "background:var(--warn)\"></span>compatible en partie</span></td><td>Sans Galileo.</td>"));
	CHECK(contient(r.corps, r.n, "background:var(--err)\"></span>non compatible</span></td><td></td>"));
	CHECK(contient(r.corps, r.n, "<section class=\"p c8\">") && contient(r.corps, r.n, "<section class=\"p c4\">"));
	CHECK(contient(r.corps, r.n, "Historique de la liste") &&
	      contient(r.corps, r.n, "<td class=\"m\">1 nov. 2026</td><td>Ajout du Modèle A</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"m\">non renseigné</td><td>Date inconnue</td>"));
	CHECK(!contient(r.corps, r.n, "gabarit") && !contient(r.corps, r.n, "Septentrio")); /* rien de la maquette */
	r = voir(p, "/recepteurs", "lang=en", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<td>Tested in 2026.</td>") && contient(r.corps, r.n, "<td>Sans Galileo.</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"m\">1 Nov 2026</td><td>Model A added</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"m\">not given</td><td>Date inconnue</td>"));
	CHECK(contient(r.corps, r.n, "List history") && contient(r.corps, r.n, ">partly compatible</span>"));
	/* liste vide : l'état vide seul, sans tableau ; historique vide : une phrase */
	source_ctx vide_ctx = {.sans_recepteurs = true};
	mh_pub_vider_cache(p);
	r = voir(p, "/recepteurs", "lang=fr", IP1, 0, &vide_ctx);
	CHECK(contient(r.corps, r.n, "La liste n’est pas encore renseignée.") && !contient(r.corps, r.n, "<table"));
	CHECK(contient(r.corps, r.n, "<section class=\"p c12\">") && !contient(r.corps, r.n, "<section class=\"p c8\">"));
	source_ctx sans_histo = {.sans_histo = true};
	mh_pub_vider_cache(p);
	r = voir(p, "/recepteurs", "lang=en", IP1, 0, &sans_histo);
	CHECK(contient(r.corps, r.n, "No change recorded yet.") && contient(r.corps, r.n, "<section class=\"p c8\">"));
	mh_pub_vider_cache(p);

	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<h1>Bilan de l’année 2026</h1>") && contient(r.corps, r.n, "<title>Bilan 2026 — "));
	CHECK(contient(r.corps, r.n, KPI("Stations", "42", "", "")));
	CHECK(contient(r.corps, r.n, KPI("Comptes", "non renseigné", "", "")));
	CHECK(contient(r.corps, r.n, KPI("Disponibilité", "99,99", "%", ""))); /* 99,996 ne devient pas 100,00 */
	CHECK(contient(r.corps, r.n, KPI("Volume servi", "1,2", "To", "")));
	CHECK(contient(r.corps, r.n, ">Serveur : 600 €<br>Nom de domaine : 15 €</p>"));
	CHECK(contient(r.corps, r.n, ">Soutiens</h2></div><p style=\"margin:0 0 12px;font-size:14.5px;line-height:1.6;"
				     "color:var(--ink2);max-width:70ch\">non renseigné</p>")); /* des blancs seuls : non renseigné */
	CHECK(contient(r.corps, r.n, "Volume et disponibilité non renseignés : rien n’a été mesuré pour cette année."));
	CHECK(!contient(r.corps, r.n, "relevé du") && !contient(r.corps, r.n, "sur la période mesurée")); /* non précisées : rien */
	CHECK(contient(r.corps, r.n, "<section class=\"p c12\">") && contient(r.corps, r.n, "<section class=\"p c6\">"));
	CHECK(contient(r.corps, r.n, "<nav aria-label=\"Année du bilan\""));
	CHECK(!contient(r.corps, r.n, "<table") && !contient(r.corps, r.n, "gabarit"));
	BILAN.mesure_debut = 1793491200; /* 2026-11-01 */
	BILAN.mesure_fin = 1796515200; /* 2026-12-06 00:00, exclue */
	BILAN.releve_le = 1796515200;
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "Volume et disponibilité mesurés du 1 nov. au 5 déc. 2026 ; la disponibilité est la part"));
	CHECK(contient(r.corps, r.n, KPI("Stations", "42", "", "relevé du 6 déc. 2026")));
	CHECK(contient(r.corps, r.n, KPI("Comptes", "non renseigné", "", ""))); /* pas de date pour une valeur effacée */
	CHECK(contient(r.corps, r.n, KPI("Volume servi", "1,2", "To", "sur la période mesurée")));
	r = voir(p, "/bilan", "lang=en", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "Volume and availability measured from 1 Nov to 5 Dec 2026; availability is"));
	CHECK(contient(r.corps, r.n, KPI("Stations", "42", "", "reading of 6 Dec 2026")));
	CHECK(contient(r.corps, r.n, "<h1>Report for the year 2026</h1>") && contient(r.corps, r.n, "<title>2026 report — "));
	BILAN.mesure_debut = 1767225600 - 86400; /* 31/12/2025 : l'année est écrite deux fois */
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "mesurés du 31 déc. 2025 au 5 déc. 2026 ;"));
	BILAN.mesure_debut = 1793491200;
	BILAN.mesure_fin = BILAN.mesure_debut; /* période vide ou à l'envers : rien n'est écrit */
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "Volume et disponibilité non renseignés") && !contient(r.corps, r.n, "mesurés du"));
	BILAN.mesure_debut = BILAN.mesure_fin = BILAN.releve_le = 0;
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=en&annee=2026", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, KPI("Availability", "99.99", "%", "")) && contient(r.corps, r.n, KPI("Volume served", "1.2", "TB", "")));
	CHECK(contient(r.corps, r.n, KPI("Accounts", "not given", "", "")));
	CHECK(contient(r.corps, r.n, ">Serveur : 600 €<br>")); /* texte français à défaut d'anglais */
	CHECK(contient(r.corps, r.n, "href=\"/bilan?lang=fr&amp;annee=2026\""));
	/* choix de l'année : les années publiées, la courante marquée */
	CHECK(contient(r.corps, r.n, "<a class=\"lang\" href=\"/bilan?annee=2025&amp;lang=en\">2025</a>"));
	CHECK(contient(r.corps, r.n, "<a class=\"lang\" href=\"/bilan?annee=2026&amp;lang=en\" aria-current=\"page\" "
				     "style=\"background:var(--ink);color:var(--bg);border-color:var(--ink)\">2026</a>"));
	CHECK(!contient(r.corps, r.n, "annee=1999")); /* année impossible : pas de lien */
	/* nombres : séparateur des milliers de la langue */
	mh_pub_bilan garde = BILAN;
	BILAN.comptes = (mh_pub_entier){true, 1204};
	BILAN.stations = (mh_pub_entier){true, 1234567};
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, KPI("Comptes", "1 204", "", "")) && contient(r.corps, r.n, KPI("Stations", "1 234 567", "", "")));
	r = voir(p, "/bilan", "lang=en", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, KPI("Accounts", "1,204", "", "")) && contient(r.corps, r.n, KPI("Stations", "1,234,567", "", "")));
	BILAN = garde;

	/* valeurs impossibles : non renseigné, jamais un nombre faux */
	BILAN.stations = (mh_pub_entier){true, -1};
	BILAN.disponibilite_pct = (mh_pub_reel){true, 100.5};
	BILAN.volume_octets = (mh_pub_entier){false, 999};
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, KPI("Stations", "non renseigné", "", "")));
	CHECK(contient(r.corps, r.n, KPI("Disponibilité", "non renseigné", "", "")));
	CHECK(contient(r.corps, r.n, KPI("Volume servi", "non renseigné", "", "")) && !contient(r.corps, r.n, "999"));
	static const struct {
		double v;
		const char *val, *unite;
	} D[] = {{0.0, "0,00", "%"}, {100.0, "100,00", "%"}, {7.5, "7,50", "%"}, {NAN, "non renseigné", ""},
		 /* valeurs exactes à deux décimales que le binaire représente juste en dessous (0,29 × 100 = 28,999…) */
		 {0.29, "0,29", "%"}, {99.99, "99,99", "%"}, {0.57, "0,57", "%"}, {1.13, "1,13", "%"},
		 {99.999, "99,99", "%"}, {99.9999999, "99,99", "%"}};
	for (size_t i = 0; i < sizeof D / sizeof D[0]; i++) {
		BILAN.disponibilite_pct = (mh_pub_reel){true, D[i].v};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
		char att[512];
		snprintf(att, sizeof att, KPI_FMT, "Disponibilité", D[i].val, D[i].unite, "");
		CHECK(contient(r.corps, r.n, att));
	}
	static const struct {
		int64_t v;
		const char *val, *unite;
	} V[] = {{0, "0", "o"}, {999, "999", "o"}, {1000, "1,0", "ko"}, {1999999, "1,9", "Mo"},
		 {INT64_C(5000000000), "5,0", "Go"}, {INT64_MAX, "9223372,0", "To"}};
	for (size_t i = 0; i < sizeof V / sizeof V[0]; i++) {
		BILAN.volume_octets = (mh_pub_entier){true, V[i].v};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
		char att[512];
		snprintf(att, sizeof att, KPI_FMT, "Volume servi", V[i].val, V[i].unite, "");
		CHECK(contient(r.corps, r.n, att));
	}
	/* toute valeur à deux décimales, de 0,00 à 100,00, s'écrit telle quelle */
	int justes = 0;
	for (int i = 0; i <= 10000; i++) {
		char val[16], attendu[512];
		snprintf(val, sizeof val, "%d,%02d", i / 100, i % 100);
		snprintf(attendu, sizeof attendu, KPI_FMT, "Disponibilité", val, "%", "");
		BILAN.disponibilite_pct = (mh_pub_reel){true, (double)i / 100.0};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, (int64_t)i * 1000, &c); /* une visite par seconde : sous la limite */
		justes += r.statut == 200 && contient(r.corps, r.n, attendu);
	}
	CHECK(justes == 10001);
	BILAN = garde;
	/* aucun bilan : la page le dit, seule (ni chiffres, ni choix de l'année) */
	source_ctx c2 = {.sans_bilan = true};
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c2);
	CHECK(r.statut == 200 && contient(r.corps, r.n, "Aucun bilan n’est publié pour le moment.") && !contient(r.corps, r.n, "class=\"kp\""));
	CHECK(contient(r.corps, r.n, "<h1>Bilan annuel</h1>") && !contient(r.corps, r.n, "<nav aria-label=\"Année du bilan\""));
	CHECK(contient(r.corps, r.n, "<section class=\"p c12\">") && !contient(r.corps, r.n, "<section class=\"p c6\">"));
	r = voir(p, "/bilan", "lang=en", IP1, 0, &c2);
	CHECK(contient(r.corps, r.n, "No report is published for now.") && contient(r.corps, r.n, "<h1>Yearly report</h1>"));
	/* la source dit « rien à montrer » (année sans bilan) : 404 ; panne : 503 ; rien n'est gardé */
	source_ctx c3 = {.resultat = 1};
	CHECK(voir(p, "/bilan", "annee=2031", IP1, 0, &c3).statut == 404);
	c3.resultat = -1;
	CHECK(voir(p, "/bilan", "annee=2031", IP1, 0, &c3).statut == 503);
	CHECK(voir(p, "/bilan", "annee=2031", IP1, 0, &c3).statut == 503 && c3.appels == 3);
	mh_pub_reponse x;
	mh_pub_servir(p, S("/bilan"), S("annee=2032"), nullptr, 0, IP1, 4, 0, nullptr, nullptr, &x);
	CHECK(x.statut == 503);
	mh_pub_liberer(p);
}

/* ---- cache ---- */

static void cache(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	mh_pub_reponse r = voir(p, "/etat", nullptr, IP1, 1000, &c);
	CHECK(r.statut == 200 && !r.du_cache && r.max_age_s == 60 && strcmp(r.type, "text/html; charset=utf-8") == 0);
	size_t n = r.n;
	for (int i = 0; i < 1000; i++) {
		r = voir(p, "/etat", i % 2 != 0 ? "utm_source=x&a=b" : "lang=fr&zzz", i % 3 != 0 ? IP1 : IP2, 1000 + i * 59, &c);
		CHECK(r.statut == 200 && r.du_cache && r.n == n);
	}
	CHECK(c.appels == 1); /* 1 001 visites, une seule lecture ; les paramètres inconnus ne comptent pas */
	r = voir(p, "/etat", nullptr, IP1, 61000, &c);
	CHECK(!r.du_cache && c.appels == 2); /* 60 s plus tard : recalculée */
	r = voir(p, "/etat", "lang=en", IP1, 61000, &c);
	CHECK(!r.du_cache && c.appels == 3 && r.langue == MH_PUB_EN); /* une entrée par langue */
	CHECK(voir(p, "/etat", "lang=en", IP1, 61001, &c).du_cache);
	/* horloge qui recule : la page est recalculée, pas servie périmée */
	r = voir(p, "/etat", "lang=en", IP1, 500, &c);
	CHECK(!r.du_cache && c.appels == 4);
	/* plus de demandes différentes que de cases : toujours juste, la plus ancienne cède sa place */
	int avant = c.appels;
	char q[32];
	for (int a = 2000; a < 2100; a++) {
		snprintf(q, sizeof q, "annee=%d", a);
		r = voir(p, "/bilan", q, IP1, 100000 + a, &c);
		CHECK(r.statut == 200 && !r.du_cache);
	}
	CHECK(c.appels == avant + 100);
	CHECK(voir(p, "/bilan", "annee=2099", IP1, 102100, &c).du_cache);
	CHECK(!voir(p, "/bilan", "annee=2000", IP1, 102100, &c).du_cache);
	/* nouveaux réglages : cache vidé, effet immédiat (arrondi à 10 km) */
	r = voir(p, "/couverture", nullptr, IP1, 200000, &c);
	CHECK(contient(r.corps, r.n, "<td class=\"m\">45.12</td>"));
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	rg.v[MH_PUB_R_COUVERTURE] = 1;
	rg.v[MH_PUB_R_ARRONDI_M] = 10000;
	rg.v[MH_PUB_R_CACHE_S] = 5;
	mh_pub_regler(p, &rg);
	r = voir(p, "/couverture", nullptr, IP1, 200001, &c);
	CHECK(!r.du_cache && r.max_age_s == 5 && !contient(r.corps, r.n, "45.12<") && contient(r.corps, r.n, "(environ 10 000 m)"));
	double la, lo;
	char t[96];
	CHECK(mh_pub_arrondir(45.123456, 5.654321, 10000, &la, &lo));
	snprintf(t, sizeof t, "<td class=\"m\">%.1f</td><td class=\"m\">%.1f</td>", la, lo); /* 10 km : une décimale */
	CHECK(contient(r.corps, r.n, t));
	CHECK(voir(p, "/couverture", nullptr, IP1, 205000, &c).du_cache);
	CHECK(!voir(p, "/couverture", nullptr, IP1, 205001, &c).du_cache);
	/* réglages hors bornes posés à la main : ramenés dans les bornes */
	rg.v[MH_PUB_R_ARRONDI_M] = 0;
	rg.v[MH_PUB_R_CACHE_S] = 0;
	mh_pub_regler(p, &rg);
	r = voir(p, "/couverture", nullptr, IP1, 300000, &c);
	CHECK(r.max_age_s == 5 && contient(r.corps, r.n, "(environ 100 m)"));
	mh_pub_liberer(p);
}

/* ---- limite par adresse ---- */

static mh_pub_reponse voir_ip(mh_pub *p, const unsigned char *ip, size_t nip, int64_t ms, source_ctx *c)
{
	mh_pub_reponse r;
	mh_pub_servir(p, S("/etat"), nullptr, 0, nullptr, 0, ip, nip, ms, source, c, &r);
	return r;
}

static void limite(void)
{
	mh_pub *p = mh_pub_creer();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	rg.v[MH_PUB_R_ETAT] = 1;
	mh_pub_regler(p, &rg); /* 60 visites par minute (valeur par défaut) */
	source_ctx c = {0};
	for (int i = 0; i < 60; i++)
		CHECK(voir_ip(p, IP1, 4, 1000 + i, &c).statut == 200);
	mh_pub_reponse r = voir_ip(p, IP1, 4, 30000, &c);
	CHECK(r.statut == 429 && r.reessayer_s == 30 && contient(r.corps, r.n, "Trop de visites"));
	CHECK(!contient(r.corps, r.n, "203.0.113"));
	mh_pub_servir(p, S("/etat"), S("lang=en"), nullptr, 0, IP1, 4, 59999, source, &c, &r);
	CHECK(r.statut == 429 && r.reessayer_s == 1 && contient(r.corps, r.n, "Too many visits"));
	CHECK(voir_ip(p, IP2, 4, 30000, &c).statut == 200); /* une autre adresse n'est pas touchée */
	/* la même adresse IPv4 vue en IPv6 (::ffff:a.b.c.d) partage le compteur */
	static const unsigned char projetee[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 203, 0, 113, 77};
	CHECK(voir_ip(p, projetee, 16, 30000, &c).statut == 429);
	/* 20 000 autres adresses passent : le visiteur bloqué reste bloqué, la table ne grandit pas */
	for (unsigned i = 0; i < 20000; i++) {
		unsigned char ip[4] = {10, (unsigned char)(i >> 16), (unsigned char)(i >> 8), (unsigned char)i};
		CHECK(voir_ip(p, ip, 4, 31000, &c).statut == 200);
	}
	CHECK(voir_ip(p, IP1, 4, 32000, &c).statut == 429);
	CHECK(voir_ip(p, IP1, 4, 60000, &c).statut == 200); /* minute suivante */
	/* IPv6 : le compteur est celui du préfixe /64 */
	unsigned char v6[16] = {0x20, 0x01, 0x0d, 0xb8, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 1};
	for (int i = 0; i < 60; i++) {
		v6[15] = (unsigned char)i;
		v6[9] = (unsigned char)(i * 7);
		CHECK(voir_ip(p, v6, 16, 120000, &c).statut == 200);
	}
	v6[8] = 0xAA;
	CHECK(voir_ip(p, v6, 16, 120000, &c).statut == 429);
	v6[7] = 3; /* un autre /64 */
	CHECK(voir_ip(p, v6, 16, 120000, &c).statut == 200);
	/* adresse absente ou de longueur inconnue : un compteur commun, pas de plantage */
	for (int i = 0; i < 60; i++)
		CHECK(voir_ip(p, i % 2 != 0 ? nullptr : IP1, i % 2 != 0 ? 0 : 7, 180000, &c).statut == 200);
	CHECK(voir_ip(p, nullptr, 4, 180000, &c).statut == 429);
	/* horloges absurdes : pas de débordement */
	CHECK(voir_ip(p, IP2, 4, -5, &c).statut == 200);
	CHECK(voir_ip(p, IP2, 4, INT64_MAX, &c).statut == 200);
	CHECK(voir_ip(p, IP2, 4, INT64_MIN, &c).statut == 200);
	/* une visite refusée ne lit jamais la base */
	int avant = c.appels;
	mh_pub_vider_cache(p);
	for (int i = 0; i < 100; i++)
		(void)voir_ip(p, IP1, 4, 240000, &c);
	CHECK(c.appels == avant + 1);
	mh_pub_liberer(p);
}

/* ---- pages légères, bornes ---- */

static void etat_vigie(void)
{
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	mh_pub_requete q = {.page = MH_PUB_ETAT};
	/* caster en panne, aucune station */
	mh_pub_service s1[] = {{.nom_fr = "Corrections", .etat = MH_PUB_S_PANNE, .corrections = true}};
	mh_pub_donnees d = {.maintenant_unix = 1796515200, .services = s1, .n_services = 1};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, ">Le réseau ne diffuse pas ses corrections pour le moment.</h1>"));
	CHECK(contient(b.data, b.len, "Aucune station n’est inscrite pour le moment.") && !contient(b.data, b.len, "class=\"kp\""));
	/* tout fonctionne : bandeau vert */
	s1[0].etat = MH_PUB_S_OK;
	mh_pub_station st[] = {{.en_ligne = true}, {.en_ligne = false}};
	d.stations = st;
	d.n_stations = 2;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "var(--ok) 40%,transparent)") && contient(b.data, b.len, "Tous les services fonctionnent</span>"));
	CHECK(contient(b.data, b.len, "1 station sur 2 est en ligne.</p>") && contient(b.data, b.len, ">Le réseau diffuse ses corrections.</h1>"));
	/* aucune station en ligne ; état des corrections inconnu : pastille grise */
	st[0].en_ligne = false;
	s1[0].etat = MH_PUB_S_INCONNU;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, ">Aucune station ne diffuse pour le moment.</h1>") && contient(b.data, b.len, "var(--mut) 40%"));
	CHECK(contient(b.data, b.len, "État en partie inconnu</span>"));
	st[0].en_ligne = true;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, ">Les stations envoient leurs corrections.</h1>"));
	/* aucun service : la phrase de la maquette, dans le panneau Services */
	d.n_services = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "Aucun service n’est suivi pour le moment."));
	/* deux services dégradés : pluriel ; anglais */
	mh_pub_service s2[] = {{.nom_fr = "A", .etat = MH_PUB_S_DEGRADE}, {.nom_fr = "B", .etat = MH_PUB_S_DEGRADE}};
	d.services = s2;
	d.n_services = 2;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "2 services dégradés</span>"));
	q.langue = MH_PUB_EN;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "2 services degraded</span>"));
	CHECK(contient(b.data, b.len, "1 of 2 stations are online. A: degraded. B: degraded.</p>"));
	mh_buf_free(&b);
}

static void legeres(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	static const char *const lourds[] = {"<script", "<img", "<iframe", "http://", "https://", "url(", "@import", "onclick",
					     "onload", "<style", "RTK Community"};
	static const char feuille[] = "<link rel=\"stylesheet\" href=\"/vigie/publiques.css\">";
	for (size_t i = 0; i < NCHEMINS; i++) {
		/* /rover n'est pas une page légère : c'est l'application (scripts, manifeste), essayée à part
		 * dans rover_vigie() */
		if (strcmp(CHEMINS[i], "/rover") == 0)
			continue;
		/* /aide : le chapitre de la maquette (relier un rover), pour comparer ce qui est comparable */
		mh_pub_reponse r = voir(p, CHEMINS[i], strcmp(CHEMINS[i], "/aide") == 0 ? "chapitre=relier-un-rover" : nullptr, IP1, 0, &c);
		/* une page d'essai entière ne pèse pas plus que sa maquette (docs/maquettes/publiques, page
		 * française, même nombre de lignes à peu près) ; le GeoJSON tient en 4 ko. /aide : 150 octets
		 * de plus que sa maquette (vraies adresses du sommaire au lieu de « # », lien des mentions
		 * légales au pied) ; /vie-privee : 300 de plus (ses mentions légales, ajoutées après le pied). */
		static const size_t PLAFOND[NCHEMINS] = {8698, 12537, 4096, 7742, 8241, 3447 + 150, 4114 + 300, 0};
		CHECK(r.statut == 200 && r.n <= PLAFOND[i]);
		printf("%-20s %zu octets\n", CHEMINS[i], r.n);
		for (size_t k = 0; k < sizeof lourds / sizeof lourds[0]; k++)
			CHECK(!contient(r.corps, r.n, lourds[k])); /* ni script ni ressource extérieure */
		/* « // » seulement dans la feuille du hub, servie sous /vigie/ (même origine) : un seul <link>,
		 * celui-là, et aucune autre adresse qui commence par « // » */
		size_t nlien = 0, nfeuille = 0;
		for (size_t o = 0; o + 5 <= r.n; o++) {
			nlien += memcmp(r.corps + o, "<link", 5) == 0;
			nfeuille += o + sizeof feuille - 1 <= r.n && memcmp(r.corps + o, feuille, sizeof feuille - 1) == 0;
			CHECK(memcmp(r.corps + o, "\"//", 3) != 0 && memcmp(r.corps + o, "(//", 3) != 0);
		}
		if (strcmp(CHEMINS[i], "/couverture.geojson") != 0) {
			CHECK(nlien == 1 && nfeuille == 1);
			static const char debut[] = "<!doctype html>\n<!-- SPDX-License-Identifier: AGPL-3.0-or-later -->\n<html lang=\"fr\">";
			CHECK(memcmp(r.corps, debut, sizeof debut - 1) == 0);
			CHECK(contient(r.corps, r.n, "<meta charset=\"utf-8\">") && contient(r.corps, r.n, "</html>\n"));
			CHECK(contient(r.corps, r.n, "hreflang=\"en\" lang=\"en\">English</a>"));
			CHECK(contient(r.corps, r.n, "<div class=\"nm\"") && contient(r.corps, r.n, "Réseau d&#39;essai</div>"));
			CHECK(contient(r.corps, r.n, "aria-label=\"Réseau d&#39;essai\""));
		} else {
			CHECK(nlien == 0);
		}
	}
	/* 20 000 stations aux noms de 3 000 octets : chaque nom est coupé à 2 000 octets, et la page,
	 * qui dépasserait 4 Mio, est refusée (503) au lieu de grandir sans borne */
	size_t n = 20000;
	mh_pub_station *s = calloc(n, sizeof *s);
	char *nom = malloc(3001);
	CHECK(s != nullptr && nom != nullptr);
	if (s != nullptr && nom != nullptr) {
		memset(nom, 'N', 3000);
		nom[3000] = 0;
		for (size_t i = 0; i < n; i++)
			s[i] = (mh_pub_station){.nom = nom, .accord_public = true};
		source_ctx c2 = {.stations = s, .n_stations = 100};
		mh_pub_vider_cache(p);
		mh_pub_reponse r = voir(p, "/couverture", nullptr, IP1, 0, &c2);
		/* chaque nom coupé à 2 000 octets : 2 000 « N » d'affilée, jamais 2 001 ; la ligne du tableau
		 * (nom, position, point d'état) reste sous 2 600 octets */
		CHECK(r.statut == 200 && r.n > 100 * 2000 && r.n < 100 * 2600);
		CHECK(contient(r.corps, r.n, nom + 1000) && !contient(r.corps, r.n, nom + 999));
		c2.n_stations = n;
		mh_pub_vider_cache(p);
		r = voir(p, "/couverture", nullptr, IP1, 0, &c2);
		CHECK(r.statut == 503);
		r = voir(p, "/etat", nullptr, IP1, 0, &c2); /* le hub répond toujours après ce refus */
		CHECK(r.statut == 200);
	}
	free(nom);
	free(s);
	/* mh_pub_rendre : demande incohérente refusée */
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	mh_pub_donnees d = {0};
	mh_pub_requete q = {.page = MH_PUB_BILAN, .format = MH_PUB_GEOJSON};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == -1);
	q = (mh_pub_requete){.page = (mh_pub_page)9};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == -1);
	/* données toutes absentes : chaque page s'écrit, avec ses phrases « rien pour le moment » */
	for (int pg = 0; pg < MH_PUB_NPAGES; pg++) {
		mh_buf_reset(&b);
		q = (mh_pub_requete){.page = (mh_pub_page)pg};
		CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && b.len > 200);
		/* nom absent : « RTKC Hub » (D2) ; heure absente : pas de relevé plutôt qu'une date fausse */
		CHECK(contient(b.data, b.len, ">RTKC Hub</div>") && !contient(b.data, b.len, "Relevé du"));
		CHECK(!contient(b.data, b.len, "RTK Community"));
		/* pied : « Vie privée » et « Mentions légales » seulement avec la page Vie privée Vigie
		 * allumée (ici, seulement sur elle-même) ; éteinte, elle répond 404 : aucun lien vers elle,
		 * jamais vers l'ancienne page ; « Espace des opérateurs » toujours */
		CHECK(contient(b.data, b.len, "<span><a href=\"/vigie/connexion.html\">Espace des opérateurs</a></span></footer>") ==
		      (pg != MH_PUB_VIE_PRIVEE));
		CHECK(contient(b.data, b.len, "#mentions") == (pg == MH_PUB_VIE_PRIVEE)); /* la page elle-même est toujours au menu */
		/* licence et code source de la version servie, sur chaque page */
		CHECK(contient(b.data, b.len, "<span>Logiciel libre, licence AGPL-3.0 · <a href=\"/source\">Code source</a></span>"));
		CHECK(contient(b.data, b.len, "/vie-privee") == (pg == MH_PUB_VIE_PRIVEE));
		/* tout est éteint : le menu ne porte que la page elle-même, aucun lien vers une page en 404 */
		static const char *const autres[] = {"href=\"/etat?", "href=\"/couverture?", "href=\"/recepteurs?", "href=\"/bilan?",
						     "href=\"/aide?", "href=\"/rover?"};
		size_t nliens = pg == MH_PUB_VIE_PRIVEE && contient(b.data, b.len, "<nav class=\"pnav\" aria-label=\"Pages publiques\"><a href=\"/vie-privee?lang=fr\" aria-current=\"page\">Vie privée</a></nav>");
		for (size_t k = 0; k < sizeof autres / sizeof autres[0]; k++)
			nliens += contient(b.data, b.len, autres[k]);
		CHECK(nliens == 1 && contient(b.data, b.len, "aria-current=\"page\""));
	}
	/* page Vie privée Vigie allumée : le lien des mentions légales mène à son ancre */
	mh_buf_reset(&b);
	mh_pubv_cadre cv = {.page = MH_PUBV_ETAT, .langue = MH_PUB_EN, .allumees = 1u << MH_PUBV_VIE_PRIVEE};
	mh_pubv_pied(&b, &cv);
	CHECK(contient(b.data, b.len, "<a href=\"/vie-privee?lang=en\">Privacy</a> · <a href=\"/vie-privee?lang=en#mentions\">Legal notice</a>"));
	CHECK(contient(b.data, b.len, "<span>Free software, AGPL-3.0 licence · <a href=\"/source\">Source code</a></span>"));
	mh_buf_free(&b);
	mh_pub_liberer(p);
}

/* ---- page « fonction éteinte », exploitant, service en trois temps ---- */

static void fonction_eteinte(void)
{
	mh_pub_reglages r;
	mh_pub_reglages_defaut(&r);
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	/* tout est éteint : chaque page a sa page « fonction éteinte », sans lien vers une page éteinte
	 * ni vers l'ancienne interface, sans donnée */
	static const char *const titres[MH_PUB_NPAGES] = {"<h1>État</h1>", "<h1>Couverture</h1>", "<h1>Récepteurs compatibles</h1>",
							   "<h1>Bilan</h1>", "<h1>Aide</h1>", "<h1>Vie privée</h1>",
							   "<h1>Application Rover</h1>"};
	for (int pg = 0; pg < MH_PUB_NPAGES; pg++) {
		mh_buf_reset(&b);
		CHECK(mh_pub_rendre_eteinte((mh_pub_page)pg, MH_PUB_FR, &r, nullptr, &b) == 0);
		CHECK(contient(b.data, b.len, titres[pg]));
		CHECK(contient(b.data, b.len, "licence AGPL-3.0 · <a href=\"/source\">Code source</a>"));
		if (pg == MH_PUB_ROVER) {
			/* /rover : l'état « fonction éteinte » de sa propre maquette (publiques_rover.c) */
			CHECK(contient(b.data, b.len, "Cette fonction est éteinte sur ce hub.") &&
			      contient(b.data, b.len, "éteinte par l’administrateur"));
		} else {
			CHECK(contient(b.data, b.len, "Cette page est éteinte sur ce hub.") &&
			      contient(b.data, b.len, "Éteinte par l’administrateur"));
			CHECK(contient(b.data, b.len, "<title>Page éteinte — RTKC Hub</title>"));
			CHECK(contient(b.data, b.len, "border-style:dashed;border-color:var(--ink2)")); /* offcard de la maquette */
		}
		CHECK(!contient(b.data, b.len, "class=\"rbtn\"")); /* aucune page allumée : pas de bouton */
		CHECK(!contient(b.data, b.len, "/vie-privee") || pg == MH_PUB_VIE_PRIVEE); /* le menu porte la page elle-même */
		CHECK(!contient(b.data, b.len, "#mentions") && !contient(b.data, b.len, "href=\"/\"") &&
		      !contient(b.data, b.len, "href=\"/#") && !contient(b.data, b.len, "/help") &&
		      !contient(b.data, b.len, "/points-de-montage") && !contient(b.data, b.len, "RTK Community"));
		CHECK(!contient(b.data, b.len, "<script") && utf8_valide(b.data, b.len));
	}
	/* anglais, nom du hub, une page allumée : le bouton y mène, le pied cite la Vie privée allumée */
	r.v[MH_PUB_R_RECEPTEURS] = 1;
	r.v[MH_PUB_R_VIE_PRIVEE] = 1;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre_eteinte(MH_PUB_BILAN, MH_PUB_EN, &r, "Réseau <d'essai>", &b) == 0);
	CHECK(contient(b.data, b.len, "This page is off on this hub.") && contient(b.data, b.len, "<html lang=\"en\">"));
	CHECK(contient(b.data, b.len, "Réseau &lt;d&#39;essai&gt;") || contient(b.data, b.len, "Réseau &lt;d'essai&gt;"));
	CHECK(contient(b.data, b.len, "<a class=\"rbtn\" href=\"/recepteurs?lang=en\">"));
	CHECK(contient(b.data, b.len, "<a href=\"/vie-privee?lang=en\">Privacy</a>"));
	CHECK(!contient(b.data, b.len, "/etat") && !contient(b.data, b.len, "/couverture"));
	CHECK(mh_pub_rendre_eteinte((mh_pub_page)9, MH_PUB_FR, &r, nullptr, &b) == -1);
	mh_buf_free(&b);
}

static void exploitant(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	/* non réglé : « écrit par l'administrateur » */
	mh_pub_reponse r = voir(p, "/bilan", nullptr, IP1, 1000, &c);
	CHECK(r.statut == 200 && contient(r.corps, r.n, ">écrit par l’administrateur</span>"));
	r = voir(p, "/bilan", "lang=en", IP1, 1000, &c);
	CHECK(r.statut == 200 && contient(r.corps, r.n, ">written by the administrator</span>"));
	/* réglé : son nom, jamais traduit, échappé */
	c.exploitant = "Association <Réseau> & co";
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", nullptr, IP1, 1001, &c);
	CHECK(r.statut == 200 && contient(r.corps, r.n, ">écrit par Association &lt;Réseau&gt; &amp; co</span>"));
	r = voir(p, "/bilan", "lang=en", IP1, 1001, &c);
	CHECK(r.statut == 200 && contient(r.corps, r.n, ">written by Association &lt;Réseau&gt; &amp; co</span>"));
	/* des blancs seuls : le défaut */
	c.exploitant = "   ";
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", nullptr, IP1, 1002, &c);
	CHECK(r.statut == 200 && contient(r.corps, r.n, ">écrit par l’administrateur</span>"));
	mh_pub_liberer(p);
}

static void trois_temps(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	mh_pub_reponse r;
	mh_pub_calcul k;
	/* 1. à calculer (rien au cache) ; 2. calculée sans le mh_pub ; 3. gardée */
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 5000, &r, &k);
	CHECK(k.calculer && r.statut == 503 && c.appels == 0);
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	CHECK(mh_pub_calculer(&k, source, &c, &b) == 0 && c.appels == 1 && b.len > 200);
	mh_pub_garder(p, &k, b.data, b.len);
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 5001, &r, &k);
	CHECK(!k.calculer && r.statut == 200 && r.du_cache && r.n == b.len && memcmp(r.corps, b.data, b.len) == 0);
	/* donnée changée PENDANT le calcul (cache vidé entre 1 et 3) : la page servie n'est pas gardée */
	mh_pub_vider_cache(p);
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 6000, &r, &k);
	CHECK(k.calculer);
	c.vider = p;
	mh_buf_reset(&b);
	CHECK(mh_pub_calculer(&k, source, &c, &b) == 0);
	c.vider = nullptr;
	mh_pub_garder(p, &k, b.data, b.len);
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 6001, &r, &k);
	CHECK(k.calculer); /* toujours à recalculer */
	/* réglage changé pendant le calcul : de même */
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	rg.v[MH_PUB_R_ETAT] = 1;
	mh_pub_regler(p, &rg);
	mh_pub_garder(p, &k, b.data, b.len);
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 6002, &r, &k);
	CHECK(k.calculer);
	/* page éteinte, adresse inconnue, source en panne ou sans données */
	mh_pub_preparer(p, S("/bilan"), nullptr, 0, nullptr, 0, IP1, 4, 6003, &r, &k);
	CHECK(!k.calculer && r.statut == 404 && r.eteinte);
	mh_pub_preparer(p, S("/etat/"), nullptr, 0, nullptr, 0, IP1, 4, 6003, &r, &k);
	CHECK(!k.calculer && r.statut == 404 && !r.eteinte);
	mh_pub_preparer(p, S("/etat"), nullptr, 0, nullptr, 0, IP1, 4, 6004, &r, &k);
	c.resultat = -1;
	CHECK(mh_pub_calculer(&k, source, &c, &b) == -1);
	c.resultat = 1;
	CHECK(mh_pub_calculer(&k, source, &c, &b) == 1);
	CHECK(mh_pub_calculer(&k, nullptr, &c, &b) == -1 && mh_pub_calculer(nullptr, source, &c, &b) == -1);
	mh_pub_garder(nullptr, &k, b.data, b.len);
	mh_pub_garder(p, nullptr, b.data, b.len);
	mh_buf_free(&b);
	mh_pub_liberer(p);
}

/* ---- /aide ---- */

static void aide_vigie(void)
{
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	mh_pub_requete q = {.page = MH_PUB_AIDE, .chapitre = 1};
	/* rien de réglé : chaque valeur absente est dite, aucune n'est inventée */
	mh_pub_donnees d = {.maintenant_unix = 1796515200};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<title>Aide — RTKC Hub</title>") || contient(b.data, b.len, "<title>Aide"));
	CHECK(contient(b.data, b.len, "<h1>Relier un rover</h1><p>Trois réglages suffisent dans votre logiciel de terrain.</p>"));
	CHECK(contient(b.data, b.len, "Adresse du caster : non disponible (l’opérateur n’a pas encore réglé l’adresse publique du caster)."));
	CHECK(contient(b.data, b.len, "Point de montage : le nom d’une base.</li>"));
	CHECK(!contient(b.data, b.len, "2101") && !contient(b.data, b.len, "example") && !contient(b.data, b.len, "RTK Community"));
	/* pages éteintes : jamais citées, le conseil de repli à la place */
	CHECK(!contient(b.data, b.len, "page État") && contient(b.data, b.len, "écrivez à l’opérateur."));
	/* le chapitre demandé est marqué dans le sommaire, qui garde la langue */
	CHECK(contient(b.data, b.len, "<a href=\"/aide?chapitre=relier-un-rover&amp;lang=fr\" aria-current=\"page\""));
	CHECK(contient(b.data, b.len, "<a href=\"/aide?chapitre=premiers-pas&amp;lang=fr\" style="));
	/* tout réglé, pages allumées : les valeurs de la configuration, échappées */
	mh_pub_aide a = {.caster_hote = "caster.<essai>.test", .caster_port = 2102, .point_proche = "NEAR", .contact = "Bureau & co"};
	d.aide = &a;
	rg.v[MH_PUB_R_ETAT] = rg.v[MH_PUB_R_COUVERTURE] = rg.v[MH_PUB_R_RECEPTEURS] = 1;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<li>Adresse du caster : caster.&lt;essai&gt;.test, port 2102.</li>"));
	CHECK(contient(b.data, b.len, "<li>Point de montage : NEAR pour la base la plus proche, ou le nom d’une base.</li>"));
	CHECK(contient(b.data, b.len, "Regardez la page État : si un service est dégradé, il est nommé là-bas."));
	/* port absent : dit */
	a.caster_port = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "caster.&lt;essai&gt;.test ; port : non disponible (l’opérateur n’a pas réglé le port public)."));
	/* premiers pas (chapitre par défaut) : le contact de l'opérateur, échappé */
	q.chapitre = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "demandez-le à l’opérateur (contact : Bureau &amp; co).</li>"));
	CHECK(contient(b.data, b.len, "la page « Récepteurs compatibles » dit ceux qui ont été essayés"));
	a.contact = "  ";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "(contact non renseigné par l’opérateur)"));
	/* installer une base, en anglais : l'arrondi réglé, séparateur anglais */
	q = (mh_pub_requete){.page = MH_PUB_AIDE, .chapitre = 2, .langue = MH_PUB_EN};
	rg.v[MH_PUB_R_ARRONDI_M] = 2500;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "position (about 2,500 m).") && contient(b.data, b.len, "<html lang=\"en\">"));
	CHECK(contient(b.data, b.len, "(contact not given by the operator)"));
	rg.v[MH_PUB_R_COUVERTURE] = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "This network does not publish the position of its bases."));
	/* questions fréquentes : état éteint → écrire à l'opérateur */
	q.chapitre = 3;
	rg.v[MH_PUB_R_ETAT] = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "Write to the operator (contact not given by the operator)."));
	/* chapitre hors bornes (demande forgée) : le premier */
	q.chapitre = 77;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "<h1>Getting started</h1>"));
	mh_buf_free(&b);
}

/* ---- /vie-privee ---- */

static void vie_privee_vigie(void)
{
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	mh_pub_requete q = {.page = MH_PUB_VIE_PRIVEE};
	/* rien de lu : chaque valeur manquante est dite, aucune n'est inventée */
	mh_pub_donnees d = {.maintenant_unix = 1796515200};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<title>Vie privée — RTKC Hub</title>"));
	CHECK(contient(b.data, b.len, "<p><strong>Responsable du traitement :</strong> non disponible (l’administrateur n’a pas encore rempli les mentions légales).</p>"));
	CHECK(contient(b.data, b.len, "<td>Trace des positions d’une session</td><td>non disponible (durée non lue)</td>"));
	CHECK(contient(b.data, b.len, "son adresse n’est pas encore publiée."));
	/* mentions légales : après le pied, dans la partie ajoutée, ancre #mentions */
	CHECK(contient(b.data, b.len, "</footer>\n<!-- vigie:ajouts -->\n<article class=\"txt\" id=\"mentions\"><h2>Mentions légales</h2>"
				      "<p>Non disponibles : l’administrateur ne les a pas encore publiées.</p></article>\n</main>"));
	CHECK(contient(b.data, b.len, "<a href=\"/vie-privee?lang=fr#mentions\">Mentions légales</a>"));
	CHECK(!contient(b.data, b.len, "90 jours") && !contient(b.data, b.len, "example") && !contient(b.data, b.len, "RTK Community"));
	/* tout lu : valeurs échappées, durées en vigueur */
	mh_pub_vie_privee v = {.organisation = "Association <Essai>", .contact = "bureau@essai.test", .dpo = nullptr,
			       .mentions_html = "<h2>Mentions légales</h2>\n<p>Édité par l’association.</p>\n", .trace_h = 24,
			       .journal_j = 30};
	d.vie_privee = &v;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<p><strong>Responsable du traitement :</strong> Association &lt;Essai&gt;, bureau@essai.test.</p>"));
	CHECK(contient(b.data, b.len, "<tr><td>Trace des positions d’une session</td><td>24 h, puis effacée</td></tr>"));
	CHECK(contient(b.data, b.len, "<tr><td>Journal des connexions</td><td>30 jours</td></tr>"));
	CHECK(contient(b.data, b.len, "<tr><td>Compte et adresse de courriel</td><td>tant que le compte existe</td></tr>"));
	CHECK(contient(b.data, b.len, "en écrivant à l’adresse ci-dessus."));
	CHECK(contient(b.data, b.len, "id=\"mentions\"><h2>Mentions légales</h2>\n<p>Édité par l’association.</p>\n</article>"));
	/* anglais : délégué désigné, séparateur des milliers anglais, un seul jour */
	v.dpo = "M. Dupont";
	v.trace_h = 8784;
	v.journal_j = 1;
	v.contact = nullptr;
	q.langue = MH_PUB_EN;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<title>Privacy — RTKC Hub</title>") && contient(b.data, b.len, "<h1>Privacy of rover users</h1>"));
	CHECK(contient(b.data, b.len, "Association &lt;Essai&gt;, contact not available (not yet written in the legal notice). Data protection officer: M. Dupont.</p>"));
	CHECK(contient(b.data, b.len, "<td>8,784 h, then erased</td>") && contient(b.data, b.len, "<td>1 day</td>"));
	CHECK(contient(b.data, b.len, "their address is not published yet."));
	/* aucune trace gardée (réglage par défaut des traces des rovers) : dit, en anglais puis en français */
	v.trace_aucune = true;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<td>no trace kept: the position is used live, then the session keeps only a value rounded to 0.1°</td>"));
	CHECK(!contient(b.data, b.len, "8,784 h"));
	q.langue = MH_PUB_FR;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<tr><td>Trace des positions d’une session</td><td>aucune trace gardée : la position sert en direct, puis la session n’en garde qu’un arrondi à 0,1°</td></tr>"));
	v.trace_aucune = false;
	q.langue = MH_PUB_EN;
	/* journal détaillé du caster : dit pendant qu'il est allumé, dans les deux langues */
	CHECK(!contient(b.data, b.len, "Journal de dépannage"));
	v.detail = "2026-12-17T10:05:00.000Z";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<tr><td>Troubleshooting log: full IP address and exact position</td><td>24 h at most, erased on 2026-12-17 10:05 UTC</td></tr>"));
	q.langue = MH_PUB_FR;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<tr><td>Journal de dépannage : adresse IP entière et position exacte</td><td>24 h au plus, effacé le 2026-12-17 10:05 UTC</td></tr>"));
	/* gardé en permanence : durée d'une ligne, aucune date de fin */
	v.detail = "always";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<tr><td>Journal du caster : adresse IP entière et position exacte</td><td>30 jours au plus, puis effacées</td></tr>"));
	CHECK(!contient(b.data, b.len, "Journal de dépannage"));
	q.langue = MH_PUB_EN;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<tr><td>Caster log: full IP address and exact position</td><td>30 days at most, then erased</td></tr>"));
	v.detail = "7d"; /* valeur inconnue : rien d'annoncé */
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && !contient(b.data, b.len, "exact position"));
	v.detail = nullptr;
	/* durée des séries non purgée (RETENTION_DAYS < 1) : dite */
	v.journal_j = 0;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "not available (retention period not set: RETENTION_DAYS)"));
	/* les autres pages n'ont pas de partie ajoutée */
	q = (mh_pub_requete){.page = MH_PUB_AIDE};
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && !contient(b.data, b.len, "vigie:ajouts") && !contient(b.data, b.len, "id=\"mentions\""));
	mh_buf_free(&b);
}

/* ---- /rover ---- */

static void rover_vigie(void)
{
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	CHECK(rg.v[MH_PUB_R_ROVER] == 0); /* éteinte par défaut */
	mh_buf b;
	mh_buf_init(&b, MH_PUB_PAGE_MAX);
	mh_pub_requete q = {.page = MH_PUB_ROVER};
	/* nom absent : « RTKC Rover » ; aucune position écrite par le serveur, durée de trace non lue : dite */
	mh_pub_donnees d = {.maintenant_unix = 1796515200};
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<h1>RTKC Rover</h1>") && !contient(b.data, b.len, "RTK Community"));
	CHECK(contient(b.data, b.len, "<link rel=\"manifest\" href=\"/rover-vigie.webmanifest\">"));
	CHECK(contient(b.data, b.len, "<script src=\"/vigie/rover-liaisons.js\" defer></script>\n<script src=\"/vigie/rover.js\" defer></script>\n</head>"));
	CHECK(contient(b.data, b.len, "Durée de conservation de la trace : non disponible (non lue)."));
	CHECK(contient(b.data, b.len, "<span id=\"rv-lat\" ") && contient(b.data, b.len, ">non renseigné</span>"));
	/* fonctions de l'ancien écran : après le pied, dans la partie ajoutée */
	const char *aj = nullptr;
	for (size_t i = 0; i + 18 <= b.len; i++)
		if (memcmp(b.data + i, "<!-- vigie:ajouts -->", 18) == 0) {
			aj = b.data + i;
			break;
		}
	CHECK(aj != nullptr && contient(b.data, b.len, "</footer>\n<!-- vigie:ajouts -->\n<div class=\"g\">"));
	static const char *const IDS[] = {"id=\"rv-type\"", "id=\"rv-debit\"", "id=\"rv-base\"", "id=\"rv-hi\"", "id=\"rv-points\"",
					  "id=\"rv-geojson\"", "id=\"rv-kml\"", "id=\"rv-dxf\"", "id=\"rv-moi-nom\"", "id=\"rv-journal\"",
					  "id=\"rv-jeton\"", "id=\"rv-tout-relier\"", "id=\"rv-calc-csv\""};
	for (size_t i = 0; i < sizeof IDS / sizeof IDS[0]; i++)
		CHECK(aj != nullptr && contient(aj, b.len - (size_t)(aj - b.data), IDS[i]));
	/* la classe des champs des maquettes privées (.fd) n'est pas employée */
	CHECK(!contient(b.data, b.len, "class=\"fd"));
	/* nom réglé, échappé ; durée de la trace lue ; anglais */
	d.nom_reseau = "Réseau <Bocage>";
	d.rover_trace_h = 24;
	q.langue = MH_PUB_EN;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "<h1>Réseau &lt;Bocage&gt; Rover</h1>") && contient(b.data, b.len, "<html lang=\"en\">"));
	CHECK(contient(b.data, b.len, "The position trace of a session is kept for 24 h, then erased."));
	CHECK(contient(b.data, b.len, "Get corrections") && !contient(b.data, b.len, "RTK Community"));
	/* aucune trace gardée (défaut des traces des rovers) : dit, en anglais puis en français */
	d.rover_trace_aucune = true;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "The hub keeps no position trace: positions are used live, then the session keeps only a value rounded to 0.1°."));
	CHECK(!contient(b.data, b.len, "kept for 24 h"));
	q.langue = MH_PUB_FR;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "Le hub ne garde aucune trace des positions : elles servent en direct, puis la session n’en garde qu’un arrondi à 0,1°."));
	/* journal détaillé du caster : dit pendant qu'il est allumé */
	CHECK(!contient(b.data, b.len, "Dépannage en cours"));
	d.rover_detail = "2026-12-17T10:05:00.000Z";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "Dépannage en cours : le caster garde les positions exactes jusqu’au 2026-12-17 10:05 UTC, puis les efface."));
	d.rover_trace_aucune = false;
	q.langue = MH_PUB_EN;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "Troubleshooting under way: the caster keeps exact positions until 2026-12-17 10:05 UTC, then erases them."));
	d.rover_detail = "always";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "The caster log, however, keeps exact positions for 30 days at most, then erases them."));
	CHECK(!contient(b.data, b.len, "Troubleshooting under way"));
	q.langue = MH_PUB_FR;
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0);
	CHECK(contient(b.data, b.len, "Le journal du caster, lui, garde les positions exactes 30 jours au plus, puis les efface."));
	q.langue = MH_PUB_EN;
	d.rover_detail = nullptr;
	/* nom par défaut du hub : « RTKC Rover », jamais « RTKC Hub Rover » */
	d.nom_reseau = "RTKC Hub";
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre(&q, &rg, &d, &b) == 0 && contient(b.data, b.len, "<h1>RTKC Rover</h1>"));
	/* page éteinte : la page Vigie « fonction éteinte », sans script ni manifeste */
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre_rover_eteinte(MH_PUB_FR, &rg, nullptr, &b) == 0);
	CHECK(contient(b.data, b.len, "Cette fonction est éteinte sur ce hub.") && contient(b.data, b.len, "éteinte par l’administrateur"));
	CHECK(!contient(b.data, b.len, "<script") && !contient(b.data, b.len, "manifest") && !contient(b.data, b.len, "RTK Community"));
	mh_buf_reset(&b);
	CHECK(mh_pub_rendre_rover_eteinte(MH_PUB_EN, &rg, "Réseau <Bocage>", &b) == 0);
	CHECK(contient(b.data, b.len, "This feature is off on this hub.") && contient(b.data, b.len, "Réseau &lt;Bocage&gt;"));
	/* manifeste : nom échappé pour JSON, portée /rover, langue */
	mh_buf_reset(&b);
	mh_pub_rover_manifeste(&b, MH_PUB_EN, "Réseau \"B\"\\");
	CHECK(contient(b.data, b.len, "{\"name\":\"Réseau \\\"B\\\"\\\\ Rover\",\"short_name\":\"Rover\""));
	CHECK(contient(b.data, b.len, "\"start_url\":\"/rover?lang=en\",\"scope\":\"/rover\"") && contient(b.data, b.len, "\"lang\":\"en\""));
	mh_buf_reset(&b);
	mh_pub_rover_manifeste(&b, MH_PUB_FR, nullptr);
	CHECK(contient(b.data, b.len, "{\"name\":\"RTKC Rover\"") && contient(b.data, b.len, "\"start_url\":\"/rover\","));
	CHECK(strstr(MH_PUB_ROVER_ICONE, "<svg") == MH_PUB_ROVER_ICONE);
	/* servie par le cœur : 404 tant qu'elle est éteinte, 200 allumée, menu avec /rover */
	mh_pub *p = mh_pub_creer();
	CHECK(p != nullptr);
	if (p != nullptr) {
		source_ctx c = {0};
		CHECK(voir(p, "/rover", nullptr, IP1, 0, &c).statut == 404);
		rg.v[MH_PUB_R_ROVER] = 1;
		mh_pub_regler(p, &rg);
		mh_pub_reponse r = voir(p, "/rover", "lang=en", IP1, 0, &c);
		CHECK(r.statut == 200 && contient(r.corps, r.n, "href=\"/rover?lang=en\" aria-current=\"page\""));
		/* scripts : les deux du hub, sous /vigie/, rien d'autre ; aucune ressource extérieure, aucun
		 * gestionnaire en ligne, aucune feuille en ligne */
		size_t nscript = 0;
		for (size_t o = 0; o + 7 <= r.n; o++)
			nscript += memcmp(r.corps + o, "<script", 7) == 0;
		CHECK(nscript == 2 && contient(r.corps, r.n, "<script src=\"/vigie/rover.js\" defer></script>"));
		static const char *const lourds[] = {"<img", "<iframe", "http://", "https://", "url(", "@import", "onclick", "onload",
						     "<style", "javascript:", "RTK Community"};
		for (size_t k = 0; k < sizeof lourds / sizeof lourds[0]; k++)
			CHECK(!contient(r.corps, r.n, lourds[k]));
		mh_pub_liberer(p);
	}
	mh_buf_free(&b);
}

int main(void)
{
	setenv("TZ", "UTC", 1); /* « Relevé du … » est écrit en heure locale */
	tzset();
	reglages();
	demandes();
	arrondi();
	eteint();
	sans_donnee_personnelle();
	recepteurs_et_bilan();
	cache();
	limite();
	etat_vigie();
	legeres();
	aide_vigie();
	vie_privee_vigie();
	fonction_eteinte();
	exploitant();
	trois_temps();
	rover_vigie();
	printf("test_publiques : %d vérifications, %d échec(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
