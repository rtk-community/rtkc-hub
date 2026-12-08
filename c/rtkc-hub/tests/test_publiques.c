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

#include <jansson.h>

#include "publiques.h"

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
	{.nom = "DEMO2", .accord_public = true, .position_connue = false, .en_ligne = false},
	{.nom = NOM_SECRET2, .accord_public = false, .position_connue = true, .lat = 43.555555, .lon = 3.888888},
	{.nom = "<script>alert(1)</script>&\"'", .accord_public = true, .position_connue = true, .lat = -33.9, .lon = 151.2},
	{.nom = "mal\xC3(\xFF form\xE9", .accord_public = true, .position_connue = true, .lat = 91.0, .lon = 0.0},
};
static const mh_pub_service SERVICES[] = {
	{"Caster NTRIP", "NTRIP caster", MH_PUB_S_OK},
	{"Site des comptes", nullptr, MH_PUB_S_DEGRADE},
	{nullptr, "Archive", MH_PUB_S_PANNE},
	{"Sonde", "Probe", (mh_pub_etat_service)77},
};
static const mh_pub_recepteur RECEPTEURS[] = {
	{"Marque-Essai", "Modèle A", MH_PUB_C_COMPATIBLE, "Essayé en 2026.", "Tested in 2026."},
	{"Marque-Essai", "Modèle <B>", MH_PUB_C_PARTIEL, "Sans Galileo.", nullptr},
	{"Autre", "C", MH_PUB_C_NON, nullptr, nullptr},
};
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
	bool sans_bilan;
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
	d->recepteurs = RECEPTEURS;
	d->n_recepteurs = sizeof RECEPTEURS / sizeof RECEPTEURS[0];
	d->histo = HISTO;
	d->n_histo = sizeof HISTO / sizeof HISTO[0];
	d->bilan = c->sans_bilan ? nullptr : &BILAN;
	return 0;
}

static const unsigned char IP1[4] = {203, 0, 113, 77}; /* TEST-NET-3 */
static const unsigned char IP2[4] = {198, 51, 100, 9}; /* TEST-NET-2 */
static const char *const CHEMINS[] = {"/etat", "/couverture", "/couverture.geojson", "/recepteurs", "/bilan"};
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
		CHECK(r.statut == 404 && r.corps == nullptr && r.n == 0);
	}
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
				if (contient(r.corps, r.n, interdits[k]))
					fprintf(stderr, "  %s %s : « %s »\n", CHEMINS[i], langues[l], interdits[k]);
				CHECK(!contient(r.corps, r.n, interdits[k]));
			}
		}
	}
	/* la station qui a donné son accord paraît, avec sa position arrondie et rien d'autre */
	mh_pub_reponse r = voir(p, "/couverture", "lang=fr", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, "<td>DEMO1</td><td>45.1222</td><td>5.6527</td><td>en ligne</td>"));
	CHECK(contient(r.corps, r.n, "<td>DEMO2</td><td colspan=\"2\">position non connue</td><td>hors ligne</td>"));
	CHECK(contient(r.corps, r.n, "6 stations dans le réseau, dont 4 affichées ici."));
	CHECK(contient(r.corps, r.n, "(environ 1000 m)"));
	CHECK(contient(r.corps, r.n, "&lt;script&gt;alert(1)&lt;/script&gt;&amp;&quot;&#39;"));
	CHECK(contient(r.corps, r.n, "mal\xEF\xBF\xBD(\xEF\xBF\xBD form\xEF\xBF\xBD")); /* octets hors UTF-8 remplacés */
	r = voir(p, "/couverture", "lang=en", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, "6 stations in the network, 4 of them listed here."));
	CHECK(contient(r.corps, r.n, "<html lang=\"en\">") && contient(r.corps, r.n, "<td>online</td>"));
	/* /etat ne donne que des nombres : aucun nom de station, même avec accord */
	r = voir(p, "/etat", "lang=fr", IP1, 5000, &c);
	CHECK(contient(r.corps, r.n, "Stations en ligne : 2 / 6") && !contient(r.corps, r.n, "DEMO1"));
	CHECK(contient(r.corps, r.n, "<td>Caster NTRIP</td><td class=\"s0\">en service</td>"));
	CHECK(contient(r.corps, r.n, "<td>Site des comptes</td><td class=\"s1\">dégradé</td>"));
	CHECK(contient(r.corps, r.n, "<td>Archive</td><td class=\"s2\">en panne</td>")); /* nom anglais à défaut */
	CHECK(contient(r.corps, r.n, "<td>Sonde</td><td class=\"s3\">inconnu</td>")); /* état illisible : inconnu */
	CHECK(contient(r.corps, r.n, "Relevé du 2026-12-06"));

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
	CHECK(contient(voir(p, "/couverture", "lang=fr", IP1, 10000, &c).corps, 4000, "DEMO1"));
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
	CHECK(contient(r.corps, r.n, "Aucune station n'est affichée") && !contient(r.corps, r.n, "<table"));
	CHECK(contient(r.corps, r.n, "1 stations dans le réseau, dont 0 affichées ici.") && !contient(r.corps, r.n, NOM_SECRET));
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
	CHECK(contient(r.corps, r.n, "<td>Marque-Essai</td><td>Modèle A</td><td class=\"s0\">compatible</td><td>Essayé en 2026.</td>"));
	CHECK(contient(r.corps, r.n, "<td>Modèle &lt;B&gt;</td><td class=\"s1\">compatible en partie</td>"));
	CHECK(contient(r.corps, r.n, "<td class=\"s2\">non compatible</td><td></td>"));
	CHECK(contient(r.corps, r.n, "Historique de la liste") && contient(r.corps, r.n, "<td>2026-11-01</td><td>Ajout du Modèle A</td>"));
	CHECK(contient(r.corps, r.n, "<td>non renseigné</td><td>Date inconnue</td>"));
	r = voir(p, "/recepteurs", "lang=en", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<td>Tested in 2026.</td>") && contient(r.corps, r.n, "<td>Sans Galileo.</td>"));
	CHECK(contient(r.corps, r.n, "<td>Model A added</td>") && contient(r.corps, r.n, "<td>not provided</td><td>Date inconnue</td>"));

	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<h3>Bilan de l'année 2026</h3>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Stations</th><td>42</td></tr>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Comptes</th><td>non renseigné</td></tr>"));
	CHECK(contient(r.corps, r.n, "<td>99,99 %</td>")); /* 99,996 ne devient pas 100,00 */
	CHECK(contient(r.corps, r.n, "<td>1,2 To</td>"));
	CHECK(contient(r.corps, r.n, "<td>Serveur : 600 €<br>Nom de domaine : 15 €</td>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Soutiens</th><td>non renseigné</td></tr>")); /* des blancs seuls : non renseigné */
	CHECK(!contient(r.corps, r.n, "Période mesurée") && !contient(r.corps, r.n, "relevés le")); /* non précisées : rien */
	BILAN.mesure_debut = 1793491200; /* 2026-11-01 */
	BILAN.mesure_fin = 1796515200; /* 2026-12-06 00:00, exclue */
	BILAN.releve_le = 1796515200;
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<tr><th>Période mesurée (disponibilité et volume)</th><td>du 2026-11-01 au 2026-12-05</td></tr>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Nombres de stations et de comptes relevés le</th><td>2026-12-06</td></tr>"));
	r = voir(p, "/bilan", "lang=en", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<td>from 2026-11-01 to 2026-12-05</td>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Station and account counts taken on</th><td>2026-12-06</td></tr>"));
	BILAN.mesure_fin = BILAN.mesure_debut; /* période vide ou à l'envers : rien n'est écrit */
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(!contient(r.corps, r.n, "Période mesurée"));
	BILAN.mesure_debut = BILAN.mesure_fin = BILAN.releve_le = 0;
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=en&annee=2026", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<td>99.99 %</td>") && contient(r.corps, r.n, "<td>1.2 TB</td>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Accounts</th><td>not provided</td></tr>"));
	CHECK(contient(r.corps, r.n, "<td>Serveur : 600 €<br>")); /* texte français à défaut d'anglais */
	CHECK(contient(r.corps, r.n, "href=\"/bilan?lang=fr&amp;annee=2026\""));

	/* valeurs impossibles : non renseigné, jamais un nombre faux */
	mh_pub_bilan garde = BILAN;
	BILAN.stations = (mh_pub_entier){true, -1};
	BILAN.disponibilite_pct = (mh_pub_reel){true, 100.5};
	BILAN.volume_octets = (mh_pub_entier){false, 999};
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
	CHECK(contient(r.corps, r.n, "<tr><th>Stations</th><td>non renseigné</td></tr>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Disponibilité du service (part des contrôles automatiques réussis)</th><td>non renseigné</td></tr>"));
	CHECK(contient(r.corps, r.n, "<tr><th>Volume de données servi</th><td>non renseigné</td></tr>") && !contient(r.corps, r.n, "999"));
	static const struct {
		double v;
		const char *attendu;
	} D[] = {{0.0, "<td>0,00 %</td>"}, {100.0, "<td>100,00 %</td>"}, {7.5, "<td>7,50 %</td>"}, {NAN, "<td>non renseigné</td>"},
		 /* valeurs exactes à deux décimales que le binaire représente juste en dessous (0,29 × 100 = 28,999…) */
		 {0.29, "<td>0,29 %</td>"}, {99.99, "<td>99,99 %</td>"}, {0.57, "<td>0,57 %</td>"}, {1.13, "<td>1,13 %</td>"},
		 {99.999, "<td>99,99 %</td>"}, {99.9999999, "<td>99,99 %</td>"}};
	for (size_t i = 0; i < sizeof D / sizeof D[0]; i++) {
		BILAN.disponibilite_pct = (mh_pub_reel){true, D[i].v};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
		CHECK(contient(r.corps, r.n, D[i].attendu));
	}
	static const struct {
		int64_t v;
		const char *attendu;
	} V[] = {{0, "<td>0 o</td>"}, {999, "<td>999 o</td>"}, {1000, "<td>1,0 ko</td>"}, {1999999, "<td>1,9 Mo</td>"},
		 {INT64_C(5000000000), "<td>5,0 Go</td>"}, {INT64_MAX, "<td>9223372,0 To</td>"}};
	for (size_t i = 0; i < sizeof V / sizeof V[0]; i++) {
		BILAN.volume_octets = (mh_pub_entier){true, V[i].v};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, 0, &c);
		CHECK(contient(r.corps, r.n, V[i].attendu));
	}
	/* toute valeur à deux décimales, de 0,00 à 100,00, s'écrit telle quelle */
	int justes = 0;
	for (int i = 0; i <= 10000; i++) {
		char attendu[40];
		snprintf(attendu, sizeof attendu, "<td>%d,%02d %%</td>", i / 100, i % 100);
		BILAN.disponibilite_pct = (mh_pub_reel){true, (double)i / 100.0};
		mh_pub_vider_cache(p);
		r = voir(p, "/bilan", "lang=fr", IP1, (int64_t)i * 1000, &c); /* une visite par seconde : sous la limite */
		justes += r.statut == 200 && contient(r.corps, r.n, attendu);
	}
	CHECK(justes == 10001);
	BILAN = garde;
	/* aucun bilan : la page le dit */
	source_ctx c2 = {.sans_bilan = true};
	mh_pub_vider_cache(p);
	r = voir(p, "/bilan", "lang=fr", IP1, 0, &c2);
	CHECK(r.statut == 200 && contient(r.corps, r.n, "Aucun bilan n'est publié") && !contient(r.corps, r.n, "<table"));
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
	CHECK(contient(r.corps, r.n, "<td>45.1222</td>"));
	mh_pub_reglages rg;
	mh_pub_reglages_defaut(&rg);
	rg.v[MH_PUB_R_COUVERTURE] = 1;
	rg.v[MH_PUB_R_ARRONDI_M] = 10000;
	rg.v[MH_PUB_R_CACHE_S] = 5;
	mh_pub_regler(p, &rg);
	r = voir(p, "/couverture", nullptr, IP1, 200001, &c);
	CHECK(!r.du_cache && r.max_age_s == 5 && !contient(r.corps, r.n, "45.1222") && contient(r.corps, r.n, "(environ 10000 m)"));
	double la, lo;
	char t[64];
	CHECK(mh_pub_arrondir(45.123456, 5.654321, 10000, &la, &lo));
	snprintf(t, sizeof t, "<td>%.4f</td><td>%.4f</td>", la, lo);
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

static void legeres(void)
{
	mh_pub *p = tout_allume();
	CHECK(p != nullptr);
	if (p == nullptr)
		return;
	source_ctx c = {0};
	static const char *const lourds[] = {"<script", "<img", "<link", "<iframe", "http://", "https://", "//", "url(", "@import",
					     "onclick", "onload"};
	for (size_t i = 0; i < NCHEMINS; i++) {
		mh_pub_reponse r = voir(p, CHEMINS[i], nullptr, IP1, 0, &c);
		CHECK(r.statut == 200 && r.n < 4096); /* une page d'essai entière tient en 4 ko */
		printf("%-20s %zu octets\n", CHEMINS[i], r.n);
		for (size_t k = 0; k < sizeof lourds / sizeof lourds[0]; k++)
			CHECK(!contient(r.corps, r.n, lourds[k])); /* ni script ni ressource extérieure */
		if (strcmp(CHEMINS[i], "/couverture.geojson") != 0) {
			CHECK(memcmp(r.corps, "<!doctype html>\n<html lang=\"fr\">", 32) == 0);
			CHECK(contient(r.corps, r.n, "<meta charset=\"utf-8\">") && contient(r.corps, r.n, "</html>\n"));
			CHECK(contient(r.corps, r.n, "hreflang=\"en\">English</a>"));
			CHECK(contient(r.corps, r.n, "<h1>Réseau d&#39;essai</h1>"));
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
		CHECK(r.statut == 200 && r.n > 100 * 2000 && r.n < 100 * 2200);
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
		CHECK(contient(b.data, b.len, "<h1>RTK Community</h1>") && contient(b.data, b.len, "Relevé du 1970-01-01"));
		CHECK(!contient(b.data, b.len, "<nav><a")); /* tout est éteint : menu vide */
	}
	mh_buf_free(&b);
	mh_pub_liberer(p);
}

int main(void)
{
	reglages();
	demandes();
	arrondi();
	eteint();
	sans_donnee_personnelle();
	recepteurs_et_bilan();
	cache();
	limite();
	legeres();
	printf("test_publiques : %d vérifications, %d échec(s)\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
