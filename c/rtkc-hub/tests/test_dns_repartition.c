/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * DNS dynamique, parties pures : réglages (éteints par défaut, bornes, lecture stricte, retour au
 * défaut), calcul de la liste voulue (hystérésis, poids, serveurs sains minimum, tous en panne, un
 * changement par intervalle, secours seulement) avec des suites aléatoires de mesures (propriétés),
 * état gardé, et couche fournisseur sans réseau (lecture des réponses Cloudflare et OVH inventées,
 * différence, sauvegarde d'origine). Aucun réseau.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "buf.h"
#include "dns_fournisseur.h"
#include "dns_repartition.h"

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

static uint64_t graine = 0x2026121700ULL;
static uint64_t alea(void)
{
	graine = graine * 6364136223846793005ULL + 1442695040888963407ULL;
	return graine >> 33;
}

static json_t *J(const char *txt)
{
	json_error_t e;
	json_t *j = json_loads(txt, JSON_DECODE_ANY, &e);
	if (!j)
		fprintf(stderr, "JSON d'essai illisible : %s\n", txt);
	return j;
}

static bool lire(const char *txt, mh_dnsr_reglage *r, char *err, size_t el)
{
	json_t *j = J(txt);
	bool ok = j && mh_dnsr_reglage_de_json(j, r, err, el);
	json_decref(j);
	return ok;
}

/* groupe d'essai : n serveurs a, b, c… */
static void groupe(mh_dnsr_groupe *g, size_t n)
{
	mh_dnsr_groupe_defaut(g);
	snprintf(g->id, sizeof g->id, "ntrip");
	snprintf(g->nom_dns, sizeof g->nom_dns, "ntrip.exemple.org");
	snprintf(g->acces, sizeof g->acces, "dns_abcdef");
	g->n = n;
	for (size_t i = 0; i < n; i++) {
		snprintf(g->s[i].nom, sizeof g->s[i].nom, "s%zu", i);
		snprintf(g->s[i].adresse, sizeof g->s[i].adresse, "192.0.2.%zu", i + 1);
		snprintf(g->s[i].sonde, sizeof g->s[i].sonde, "sonde-%zu", i);
		g->s[i].poids = 100;
		g->s[i].role = MH_DNSR_PRINCIPAL;
	}
	g->cycles_retrait = 3;
	g->cycles_retour = 2;
	g->intervalle_s = 120;
}

static void obs_tous(mh_dnsr_sante *o, size_t n, mh_dnsr_sante s)
{
	for (size_t i = 0; i < n; i++)
		o[i] = s;
}

/* ---------------------------------------------------------------- réglages */

static void test_reglages(void)
{
	mh_dnsr_reglage r;
	mh_dnsr_reglage_defaut(&r);
	CHECK(!r.allume && r.mode == MH_DNSR_BLANC && r.ng == 0 && r.journal_jours == 90);
	char err[200];
	CHECK(lire("{}", &r, err, sizeof err) && !r.allume && r.mode == MH_DNSR_BLANC);
	const char *bon = "{\"allume\":true,\"mode\":\"actif\",\"journal_jours\":30,\"groupes\":[{\"id\":\"ntrip\","
			  "\"acces\":\"dns_abcdef\",\"nom\":\"ntrip.exemple.org\",\"serveurs\":[{\"nom\":\"a\","
			  "\"adresse\":\"192.0.2.1\",\"sonde\":\"p1\",\"poids\":50,\"role\":\"principal\"},{\"nom\":\"b\","
			  "\"adresse\":\"2001:db8::1\",\"sonde\":\"p2\",\"role\":\"secours\"}],\"sains_min\":2,"
			  "\"si_tous\":\"tous\",\"ttl_s\":300,\"secours_seul\":true}]}";
	CHECK(lire(bon, &r, err, sizeof err));
	CHECK(r.allume && r.mode == MH_DNSR_ACTIF && r.journal_jours == 30 && r.ng == 1 && r.g[0].n == 2);
	CHECK(r.g[0].s[0].poids == 50 && r.g[0].s[1].poids == 100 && r.g[0].s[1].role == MH_DNSR_SECOURS);
	CHECK(r.g[0].sains_min == 2 && r.g[0].si_tous == MH_DNSR_TOUS && r.g[0].ttl_s == 300 && r.g[0].secours_seul);
	CHECK(r.g[0].degrade_pct == 25 && r.g[0].cycles_retrait == 3 && r.g[0].intervalle_s == 120 && r.g[0].alertes);
	/* échéance totale des appels au fournisseur (D5) : 60 s par défaut, réglable de 5 à 600, retour au défaut */
	CHECK(r.g[0].echeance_s == 60);
	CHECK(lire("{\"groupes\":[{\"id\":\"a\",\"echeance_s\":5}]}", &r, err, sizeof err) && r.g[0].echeance_s == 5);
	CHECK(mh_dnsr_defaut_champ(&r, "a", "echeance_s") && r.g[0].echeance_s == 60);
	CHECK(lire(bon, &r, err, sizeof err));
	/* aller-retour */
	json_t *v = mh_dnsr_reglage_vers_json(&r);
	mh_dnsr_reglage r2;
	CHECK(v && mh_dnsr_reglage_de_json(v, &r2, err, sizeof err));
	json_t *v2 = mh_dnsr_reglage_vers_json(&r2);
	CHECK(v2 && json_equal(v, v2));
	json_decref(v);
	json_decref(v2);
	/* refus : champ inconnu à chaque niveau, type faux, bornes, doublons, adresses */
	static const char *const MAUVAIS[] = {
		"{\"x\":1}", "{\"allume\":1}", "{\"mode\":\"autre\"}", "{\"journal_jours\":0}", "{\"journal_jours\":183}",
		"{\"journal_jours\":\"9\"}", "{\"groupes\":{}}", "{\"groupes\":[1]}", "[]", "null",
		"{\"groupes\":[{\"id\":\"A\"}]}", "{\"groupes\":[{\"id\":\"\"}]}", "{\"groupes\":[{\"x\":1,\"id\":\"a\"}]}",
		"{\"groupes\":[{\"id\":\"a\",\"ttl_s\":29}]}", "{\"groupes\":[{\"id\":\"a\",\"ttl_s\":86401}]}",
		"{\"groupes\":[{\"id\":\"a\",\"intervalle_s\":29}]}", "{\"groupes\":[{\"id\":\"a\",\"degrade_pct\":101}]}",
		"{\"groupes\":[{\"id\":\"a\",\"echeance_s\":4}]}", "{\"groupes\":[{\"id\":\"a\",\"echeance_s\":601}]}",
		"{\"groupes\":[{\"id\":\"a\",\"echeance_s\":\"60\"}]}",
		"{\"groupes\":[{\"id\":\"a\",\"sains_min\":0}]}", "{\"groupes\":[{\"id\":\"a\",\"sains_min\":17}]}",
		"{\"groupes\":[{\"id\":\"a\",\"cycles_retrait\":0}]}", "{\"groupes\":[{\"id\":\"a\",\"cycles_retour\":21}]}",
		"{\"groupes\":[{\"id\":\"a\",\"si_tous\":\"rien\"}]}", "{\"groupes\":[{\"id\":\"a\",\"alertes\":\"oui\"}]}",
		"{\"groupes\":[{\"id\":\"a\",\"nom\":\"Majuscule.org\"}]}", "{\"groupes\":[{\"id\":\"a\",\"nom\":\"sans-point\"}]}",
		"{\"groupes\":[{\"id\":\"a\"},{\"id\":\"a\"}]}",
		"{\"groupes\":[{\"id\":\"a\",\"nom\":\"x.org\"},{\"id\":\"b\",\"nom\":\"x.org\"}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"pas-une-ip\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"0.0.0.0\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"224.0.0.1\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"::\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\",\"poids\":1001}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\",\"role\":\"chef\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\",\"z\":1}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\"},{\"nom\":\"s\","
		"\"adresse\":\"192.0.2.2\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\"},{\"nom\":\"t\","
		"\"adresse\":\"192.0.2.1\",\"sonde\":\"p\"}]}]}",
		"{\"groupes\":[{\"id\":\"a\",\"sains_min\":2,\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"192.0.2.1\",\"sonde\":\"p\"}]}]}",
	};
	for (size_t i = 0; i < sizeof MAUVAIS / sizeof *MAUVAIS; i++) {
		mh_dnsr_reglage x;
		bool ok = lire(MAUVAIS[i], &x, err, sizeof err);
		if (ok)
			fprintf(stderr, "accepté à tort : %s\n", MAUVAIS[i]);
		CHECK(!ok);
	}
	/* adresse non canonique refusée à l'écriture, canonisée à la lecture */
	mh_dnsr_reglage c;
	CHECK(lire("{\"groupes\":[{\"id\":\"a\",\"serveurs\":[{\"nom\":\"s\",\"adresse\":\"2001:0DB8:0:0:0:0:0:1\","
		   "\"sonde\":\"p\"}]}]}", &c, err, sizeof err));
	CHECK(!strcmp(c.g[0].s[0].adresse, "2001:db8::1"));
	/* 9 groupes refusés */
	char gros[4096] = "{\"groupes\":[";
	for (int i = 0; i < 9; i++)
		snprintf(gros + strlen(gros), sizeof gros - strlen(gros), "%s{\"id\":\"g%d\"}", i ? "," : "", i);
	snprintf(gros + strlen(gros), sizeof gros - strlen(gros), "]}");
	mh_dnsr_reglage big;
	CHECK(!lire(gros, &big, err, sizeof err));
	/* retour au défaut */
	CHECK(lire(bon, &r, err, sizeof err));
	CHECK(mh_dnsr_defaut_champ(&r, nullptr, "allume") && !r.allume);
	CHECK(mh_dnsr_defaut_champ(&r, nullptr, "mode") && r.mode == MH_DNSR_BLANC);
	CHECK(mh_dnsr_defaut_champ(&r, nullptr, "journal_jours") && r.journal_jours == 90);
	CHECK(mh_dnsr_defaut_champ(&r, "ntrip", "ttl_s") && r.g[0].ttl_s == 60);
	CHECK(mh_dnsr_defaut_champ(&r, "ntrip", "sains_min") && r.g[0].sains_min == 1);
	CHECK(mh_dnsr_defaut_champ(&r, "ntrip", "si_tous") && r.g[0].si_tous == MH_DNSR_GARDER);
	CHECK(mh_dnsr_defaut_champ(&r, "ntrip", "secours_seul") && !r.g[0].secours_seul);
	CHECK(!mh_dnsr_defaut_champ(&r, "ntrip", "inconnu") && !mh_dnsr_defaut_champ(&r, "absent", "ttl_s"));
	CHECK(!mh_dnsr_defaut_champ(&r, nullptr, "ttl_s") && !mh_dnsr_defaut_champ(&r, nullptr, nullptr));
	/* noms */
	CHECK(mh_dnsr_nom_dns_ok("a.b") && !mh_dnsr_nom_dns_ok("a") && !mh_dnsr_nom_dns_ok("-a.b") &&
	      !mh_dnsr_nom_dns_ok("a..b") && !mh_dnsr_nom_dns_ok("a.b.") && !mh_dnsr_nom_dns_ok("A.b"));
	CHECK(mh_dnsr_nom_dans_zone("ntrip.exemple.org", "exemple.org") && mh_dnsr_nom_dans_zone("exemple.org", "exemple.org") &&
	      !mh_dnsr_nom_dans_zone("xexemple.org", "exemple.org") && !mh_dnsr_nom_dans_zone("exemple.org", "ntrip.exemple.org"));
}

/* ---------------------------------------------------------------- calcul */

/* un cycle, et si ECRIRE, on « publie » à now */
static mh_dnsr_decision cycle(const mh_dnsr_groupe *g, const mh_dnsr_sante *obs, int64_t now, mh_dnsr_etat *e,
			      mh_dnsr_resultat *r)
{
	CHECK(mh_dnsr_pas(g, obs, now, e, r) == 0);
	if (r->d == MH_DNSR_ECRIRE)
		mh_dnsr_valider(g, e, &r->voulue, now);
	return r->d;
}

static void test_hysteresis(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 2);
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[2] = {MH_DNSR_OK, MH_DNSR_OK};
	mh_dnsr_resultat r;
	CHECK(cycle(&g, o, 1000, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2);
	CHECK(cycle(&g, o, 1010, &e, &r) == MH_DNSR_RIEN);
	/* serveur 1 en panne : sort au 3e cycle concordant, pas avant */
	o[1] = MH_DNSR_PANNE;
	CHECK(cycle(&g, o, 2000, &e, &r) == MH_DNSR_RIEN && e.s[1].retenu == MH_DNSR_OK);
	CHECK(cycle(&g, o, 2010, &e, &r) == MH_DNSR_RIEN && e.s[1].retenu == MH_DNSR_OK);
	/* un cycle bon entre deux : le décompte repart */
	o[1] = MH_DNSR_OK;
	CHECK(cycle(&g, o, 2020, &e, &r) == MH_DNSR_RIEN && e.s[1].pire == 0);
	o[1] = MH_DNSR_PANNE;
	CHECK(cycle(&g, o, 2030, &e, &r) == MH_DNSR_RIEN);
	CHECK(cycle(&g, o, 2040, &e, &r) == MH_DNSR_RIEN);
	CHECK(cycle(&g, o, 2050, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 1 && r.voulue.idx[0] == 0 && r.retires == 1);
	/* retour : 2 cycles concordants, puis l'intervalle (120 s depuis 2050) */
	o[1] = MH_DNSR_OK;
	CHECK(cycle(&g, o, 2060, &e, &r) == MH_DNSR_RIEN);
	CHECK(cycle(&g, o, 2070, &e, &r) == MH_DNSR_ATTENTE && r.reste_s == 100 && r.revenus == 1);
	CHECK(cycle(&g, o, 2169, &e, &r) == MH_DNSR_ATTENTE && r.reste_s == 1);
	CHECK(cycle(&g, o, 2170, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2);
	/* sans mesure : aucune observation, rien ne bouge */
	o[0] = o[1] = MH_DNSR_SANS_MESURE;
	for (int i = 0; i < 10; i++)
		CHECK(cycle(&g, o, 3000 + i, &e, &r) == MH_DNSR_RIEN);
	/* jamais mesuré : rien à écrire */
	mh_dnsr_etat_init(&e);
	CHECK(cycle(&g, o, 4000, &e, &r) == MH_DNSR_SANS_DONNEE && r.voulue.n == 0);
	/* suspendu : calcule mais n'écrit pas */
	mh_dnsr_etat_init(&e);
	o[0] = o[1] = MH_DNSR_OK;
	mh_dnsr_suspendre(&e, true);
	CHECK(cycle(&g, o, 5000, &e, &r) == MH_DNSR_SUSPENDU && r.voulue.n == 2);
	mh_dnsr_suspendre(&e, false);
	CHECK(cycle(&g, o, 5001, &e, &r) == MH_DNSR_ECRIRE);
	/* une écriture ratée impose la même attente */
	o[0] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 6000 + i, &e, &r);
	CHECK(r.d == MH_DNSR_ECRIRE);
	mh_dnsr_echec(&e, 6002);
	CHECK(mh_dnsr_pas(&g, o, 6003, &e, &r) == 0 && r.d == MH_DNSR_ATTENTE);
	CHECK(mh_dnsr_pas(&g, o, 6122, &e, &r) == 0 && r.d == MH_DNSR_ECRIRE);
}

static void vrais(const mh_dnsr_groupe *g, mh_dnsr_etat *e, const size_t *lus, size_t n)
{
	mh_dnsr_constater(g, e, nullptr);
	for (size_t i = 0; i < n; i++)
		mh_dnsr_constater(g, e, g->s[lus[i]].adresse);
}

/* Après une écriture ratée, la liste publiée n'est plus crue : jamais « rien à changer » sans relire le fournisseur. */
static void test_relire_apres_echec(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 2);
	mh_dnsr_etat e, e2;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[2] = {MH_DNSR_OK, MH_DNSR_OK};
	mh_dnsr_resultat r;
	CHECK(cycle(&g, o, 1000, &e, &r) == MH_DNSR_ECRIRE);
	o[1] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		CHECK(mh_dnsr_pas(&g, o, 2000 + i, &e, &r) == 0);
	CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 1);
	mh_dnsr_echec(&e, 2002); /* suppression faite, réponse perdue */
	json_t *j = mh_dnsr_etat_vers_json(&g, &e);
	CHECK(j && mh_dnsr_etat_de_json(j, &g, &e2) && e2.a_relire); /* survit à un redémarrage */
	json_decref(j);
	o[1] = MH_DNSR_OK;
	for (int i = 0; i < 3; i++)
		CHECK(mh_dnsr_pas(&g, o, 2010 + i, &e, &r) == 0);
	CHECK(r.d == MH_DNSR_ATTENTE);
	CHECK(mh_dnsr_pas(&g, o, 3000, &e, &r) == 0 && r.d == MH_DNSR_ECRIRE && r.voulue.n == 2);
	mh_dnsr_valider(&g, &e, &r.voulue, 3000);
	CHECK(mh_dnsr_pas(&g, o, 3001, &e, &r) == 0 && r.d == MH_DNSR_RIEN);
	j = J("{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false,\"a_relire\":0}");
	CHECK(j && !mh_dnsr_etat_de_json(j, &g, &e2));
	json_decref(j);
	j = J("{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false}");
	CHECK(j && mh_dnsr_etat_de_json(j, &g, &e2) && !e2.a_relire);
	json_decref(j);
}

/* Un serveur publié et sans mesure valable n'est jamais retiré ; non publié, il n'est pas ajouté. */
static void test_sans_mesure(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	const mh_dnsr_sante o[3] = {MH_DNSR_OK, MH_DNSR_SANS_MESURE, MH_DNSR_SANS_MESURE};
	mh_dnsr_resultat r;
	CHECK(mh_dnsr_pas(&g, o, 100, &e, &r) == 0 && r.d == MH_DNSR_ECRIRE);
	vrais(&g, &e, (const size_t[]){0, 1}, 2); /* lu chez le fournisseur : 0 et 1 */
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 2 && r.voulue.idx[1] == 1 && r.sans_mesure_gardes == 1);
	/* en panne confirmée mais mesure périmée au moment d'écrire : gardé aussi */
	e.s[1].connu = true;
	e.s[1].retenu = MH_DNSR_PANNE;
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 2);
	/* retenu dégradé, part gardée à 0 : sorti par sa santé, donc jamais sans mesure valable */
	g.degrade_pct = 0;
	e.s[1].retenu = MH_DNSR_DEGRADE;
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 2 && r.voulue.idx[1] == 1);
	g.s[1].poids = 0; /* de réserve : il sort parce que les autres suffisent */
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 1);
	g.s[1].poids = 100;
	e.s[1].retenu = MH_DNSR_PANNE;
	/* seul le serveur sans mesure est publié et aucun n'est sain : on ne vide pas, on garde */
	const mh_dnsr_sante p[3] = {MH_DNSR_PANNE, MH_DNSR_SANS_MESURE, MH_DNSR_SANS_MESURE};
	e.s[0].retenu = MH_DNSR_PANNE;
	e.a_publie = true;
	CHECK(mh_dnsr_calculer(&g, p, 100, &e, &r) == 0 && r.d == MH_DNSR_GARDE);
}

/* Jamais une famille d'adresses publiée (IPv4, IPv6) vidée. */
static void test_familles(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 4);
	snprintf(g.s[2].adresse, sizeof g.s[2].adresse, "2001:db8::3");
	snprintf(g.s[3].adresse, sizeof g.s[3].adresse, "2001:db8::4");
	for (int pond = 0; pond < 2; pond++) {
		g.repartition = pond ? MH_DNSR_PONDERE : MH_DNSR_LISTE_SIMPLE;
		mh_dnsr_etat e;
		mh_dnsr_etat_init(&e);
		mh_dnsr_sante o[4];
		obs_tous(o, 4, MH_DNSR_OK);
		mh_dnsr_resultat r;
		CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 4 && !r.famille_gardee);
		o[0] = MH_DNSR_PANNE;
		for (int i = 0; i < 3; i++)
			(void)cycle(&g, o, 1000 + i, &e, &r);
		CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 3 && r.voulue.idx[0] == 1 && !r.famille_gardee);
		o[1] = o[2] = MH_DNSR_PANNE; /* plus aucune IPv4 saine, une seule IPv6 saine */
		for (int i = 0; i < 3; i++)
			(void)cycle(&g, o, 2000 + i, &e, &r);
		CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[0] == 1 && r.voulue.idx[1] == 3 && r.famille_gardee);
		CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_PRESENT_GARDE);
		CHECK(mh_dnsr_presence_panne(&g, o, &e, 0) == MH_DNSR_ABSENT);
		o[0] = MH_DNSR_OK; /* une IPv4 saine revient : l'autre peut sortir */
		for (int i = 0; i < 2; i++)
			(void)cycle(&g, o, 3000 + i, &e, &r);
		CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[0] == 0 && r.voulue.idx[1] == 3);
	}
}

/* Une famille publiée réduite à des serveurs en panne : un serveur sain de la famille y entre, même de réserve ; une
 * adresse qui n'est celle d'aucun serveur compte comme publiée et n'est pas retirée sans remplaçante. */
static void test_famille_reserve(void)
{
	for (int cas = 0; cas < 3; cas++) { /* secours seulement, poids 0, part gardée si dégradé à 0 */
		mh_dnsr_groupe g;
		groupe(&g, 3);
		snprintf(g.s[2].adresse, sizeof g.s[2].adresse, "2001:db8::3");
		mh_dnsr_sante o[3] = {MH_DNSR_OK, MH_DNSR_OK, MH_DNSR_OK};
		if (cas == 0) {
			g.secours_seul = true;
			g.s[1].role = MH_DNSR_SECOURS;
		} else if (cas == 1) {
			g.s[1].poids = 0;
		} else {
			g.degrade_pct = 0;
			o[1] = MH_DNSR_DEGRADE;
		}
		mh_dnsr_etat e;
		mh_dnsr_etat_init(&e);
		mh_dnsr_resultat r;
		CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[1] == 2);
		o[0] = MH_DNSR_PANNE;
		for (int i = 0; i < 4; i++)
			(void)cycle(&g, o, 1000 + 1000 * i, &e, &r);
		CHECK(!e.s[0].publie && e.s[1].publie && e.s[2].publie); /* le secours IPv4 remplace l'IPv4 en panne */
		CHECK(cycle(&g, o, 9000, &e, &r) == MH_DNSR_RIEN);	  /* et la liste est stable */
		o[0] = MH_DNSR_OK;
		for (int i = 0; i < 3; i++)
			(void)cycle(&g, o, 10000 + 1000 * i, &e, &r);
		CHECK(e.s[0].publie && !e.s[1].publie && e.s[2].publie);
		/* en panne, sans mesure à ce cycle : gardé, mais le secours sain entre quand même */
		e.s[0].retenu = MH_DNSR_PANNE;
		o[0] = MH_DNSR_SANS_MESURE;
		CHECK(mh_dnsr_calculer(&g, o, 20000, &e, &r) == 0 && r.voulue.n == 3 && r.famille_gardee);
	}
	/* adresse IPv4 publiée d'aucun serveur ; le serveur IPv4 du groupe est en panne et n'est pas publié */
	mh_dnsr_groupe g;
	groupe(&g, 2);
	snprintf(g.s[1].adresse, sizeof g.s[1].adresse, "2001:db8::2");
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[2] = {MH_DNSR_PANNE, MH_DNSR_OK};
	mh_dnsr_resultat r;
	CHECK(mh_dnsr_pas(&g, o, 100, &e, &r) == 0 && !r.autres_gardees[0] && !r.autres_gardees[1]);
	mh_dnsr_constater(&g, &e, nullptr);
	mh_dnsr_constater(&g, &e, "203.0.113.99");
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 1 && r.voulue.idx[0] == 1);
	CHECK(r.autres_gardees[0] && !r.autres_gardees[1]);
	mh_dnsr_constater(&g, &e, "2001:db8::99"); /* l'IPv6 a son serveur sain : l'ancienne IPv6 peut sortir */
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.autres_gardees[0] && !r.autres_gardees[1]);
	e.s[0].retenu = MH_DNSR_OK; /* le serveur IPv4 est sain : il remplace l'ancienne adresse */
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 2 && !r.autres_gardees[0]);
	mh_dnsr_constater(&g, &e, nullptr);
	CHECK(!e.autres[0] && !e.autres[1]);
	/* un groupe sans serveur IPv6 : l'ancienne IPv6 sort, le groupe n'en publie pas */
	groupe(&g, 2);
	mh_dnsr_constater(&g, &e, "2001:db8::99");
	CHECK(mh_dnsr_calculer(&g, o, 100, &e, &r) == 0 && r.voulue.n == 2 && !r.autres_gardees[0] && !r.autres_gardees[1]);
}

/* Ce que l'alerte dit d'un serveur en panne : présent, gardé, absent, inconnu, suspendu. */
static void test_presence(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 2);
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[2] = {MH_DNSR_OK, MH_DNSR_PANNE};
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_INCONNU);
	vrais(&g, &e, (const size_t[]){0, 1}, 2);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_PRESENT_A_RETIRER);
	o[0] = MH_DNSR_PANNE;
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_PRESENT_GARDE);
	mh_dnsr_suspendre(&e, true);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_PRESENT_SUSPENDU);
	mh_dnsr_suspendre(&e, false);
	vrais(&g, &e, (const size_t[]){0}, 1);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_ABSENT);
	mh_dnsr_echec(&e, 10);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_INCONNU);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 2) == MH_DNSR_INCONNU);
	mh_dnsr_suspendre(&e, true); /* retour arrière coupé : on ne sait pas non plus */
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_INCONNU);
	/* suppression peut-être faite, réponse perdue : noté publié, mais « encore présent » n'est pas sûr */
	vrais(&g, &e, (const size_t[]){0, 1}, 2);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_INCONNU);
	mh_dnsr_suspendre(&e, false);
	CHECK(mh_dnsr_presence_panne(&g, o, &e, 1) == MH_DNSR_INCONNU);
	CHECK(!strcmp(mh_dnsr_presence_nom(MH_DNSR_INCONNU), "inconnu") && !strcmp(mh_dnsr_presence_nom(MH_DNSR_PRESENT_SUSPENDU), "suspendu"));
}

static void test_poids_roles(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	g.s[0].poids = 100;
	g.s[1].poids = 40;
	g.s[2].poids = 0;
	CHECK(mh_dnsr_poids_effectif(&g, 0, MH_DNSR_OK) == 100 && mh_dnsr_poids_effectif(&g, 0, MH_DNSR_DEGRADE) == 25);
	CHECK(mh_dnsr_poids_effectif(&g, 1, MH_DNSR_DEGRADE) == 10 && mh_dnsr_poids_effectif(&g, 0, MH_DNSR_PANNE) == 0);
	g.degrade_pct = 0;
	CHECK(mh_dnsr_poids_effectif(&g, 0, MH_DNSR_DEGRADE) == 0);
	g.degrade_pct = 1;
	g.s[1].poids = 3;
	CHECK(mh_dnsr_poids_effectif(&g, 1, MH_DNSR_DEGRADE) == 1); /* réduit sans le retirer */
	/* poids 0 : réserve, n'entre que si les autres sont en panne */
	g.degrade_pct = 25;
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[3] = {MH_DNSR_OK, MH_DNSR_OK, MH_DNSR_OK};
	mh_dnsr_resultat r;
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[0] == 0 && r.voulue.idx[1] == 1);
	o[0] = o[1] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 1000 + i, &e, &r);
	CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 1 && r.voulue.idx[0] == 2 && r.voulue.poids[0] >= 1);
	/* secours seulement */
	groupe(&g, 3);
	g.secours_seul = true;
	g.s[2].role = MH_DNSR_SECOURS;
	mh_dnsr_etat_init(&e);
	obs_tous(o, 3, MH_DNSR_OK);
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2 && !(r.voulue.idx[0] == 2 || r.voulue.idx[1] == 2));
	o[0] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 1000 + i, &e, &r);
	CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 1 && r.voulue.idx[0] == 1); /* sains_min 1 tenu sans le secours */
	g.sains_min = 2;
	mh_dnsr_etat_init(&e);
	obs_tous(o, 3, MH_DNSR_OK);
	(void)cycle(&g, o, 100, &e, &r);
	o[0] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 1000 + i, &e, &r);
	CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[1] == 2); /* le secours entre : un seul ne suffit pas */
	/* sans le réglage « secours seul », le rôle secours est un serveur comme un autre */
	g.secours_seul = false;
	g.sains_min = 1;
	mh_dnsr_etat_init(&e);
	obs_tous(o, 3, MH_DNSR_OK);
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 3);
}

static void test_minimum_et_tous_en_panne(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	g.sains_min = 2;
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[3];
	obs_tous(o, 3, MH_DNSR_OK);
	mh_dnsr_resultat r;
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 3);
	/* deux serveurs tombent : il en reste un seul, le minimum est 2 → on garde un serveur en panne déjà publié */
	o[0] = o[1] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 1000 + i, &e, &r);
	CHECK(r.d == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.minimum_applique);
	bool a_sain = false;
	for (size_t k = 0; k < r.voulue.n; k++)
		a_sain = a_sain || r.voulue.idx[k] == 2;
	CHECK(a_sain);
	/* tous en panne : garder le dernier état, jamais de liste vide */
	mh_dnsr_etat_init(&e);
	groupe(&g, 2);
	obs_tous(o, 2, MH_DNSR_OK);
	(void)cycle(&g, o, 100, &e, &r);
	obs_tous(o, 2, MH_DNSR_PANNE);
	for (int i = 0; i < 6; i++) {
		(void)mh_dnsr_pas(&g, o, 5000 + i, &e, &r);
		CHECK(r.d != MH_DNSR_ECRIRE);
	}
	CHECK(r.d == MH_DNSR_GARDE && r.tous_en_panne && r.voulue.n == 0);
	/* … ou remettre tous les serveurs */
	g.si_tous = MH_DNSR_TOUS;
	mh_dnsr_etat_init(&e);
	obs_tous(o, 2, MH_DNSR_OK);
	g.s[0].poids = 0;
	(void)cycle(&g, o, 100, &e, &r);
	CHECK(r.voulue.n == 2 || r.voulue.n == 1);
	obs_tous(o, 2, MH_DNSR_PANNE);
	for (int i = 0; i < 3; i++)
		(void)mh_dnsr_pas(&g, o, 9000 + i, &e, &r);
	CHECK(r.tous_en_panne && (r.d == MH_DNSR_ECRIRE || r.d == MH_DNSR_RIEN) && r.voulue.n == 2);
	/* premier cycle, tous en panne, rien publié : rien à garder */
	g.si_tous = MH_DNSR_GARDER;
	mh_dnsr_etat_init(&e);
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_SANS_DONNEE);
	/* dégradé : poids réduit mais toujours dans la liste */
	groupe(&g, 2);
	mh_dnsr_etat_init(&e);
	o[0] = MH_DNSR_DEGRADE;
	o[1] = MH_DNSR_OK;
	CHECK(cycle(&g, o, 100, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.poids[0] == 25 &&
	      r.voulue.poids[1] == 100);
}

/* Propriétés sur des suites aléatoires. */
static void test_proprietes(void)
{
	for (int essai = 0; essai < 300; essai++) {
		mh_dnsr_groupe g;
		size_t n = 1 + (size_t)(alea() % MH_DNSR_SERVEURS_MAX);
		groupe(&g, n);
		g.sains_min = 1 + (uint32_t)(alea() % n);
		g.cycles_retrait = 1 + (uint32_t)(alea() % 5);
		g.cycles_retour = 1 + (uint32_t)(alea() % 5);
		g.intervalle_s = 30 + (uint32_t)(alea() % 300);
		g.si_tous = (mh_dnsr_si_tous)(alea() % 2);
		g.secours_seul = alea() % 2;
		g.degrade_pct = alea() % 4 ? (uint32_t)(alea() % 101) : 0;
		for (size_t i = 0; i < n; i++) {
			g.s[i].poids = alea() % 4 ? (uint32_t)(alea() % 200) : 0;
			g.s[i].role = (mh_dnsr_role)(alea() % 3);
			if (essai % 2 && alea() % 2)
				snprintf(g.s[i].adresse, sizeof g.s[i].adresse, "2001:db8::%zx", i + 1);
		}
		mh_dnsr_etat e;
		mh_dnsr_etat_init(&e);
		int64_t now = 1000000, derniere_ecriture = 0;
		mh_dnsr_sante hist[MH_DNSR_SERVEURS_MAX][8];
		size_t nh = 0;
		memset(hist, 0, sizeof hist);
		for (int pas = 0; pas < 400; pas++) {
			now += 5 + (int64_t)(alea() % 60);
			mh_dnsr_sante o[MH_DNSR_SERVEURS_MAX];
			for (size_t i = 0; i < n; i++) {
				uint64_t a = alea() % 20;
				o[i] = a < 10 ? MH_DNSR_OK : a < 13 ? MH_DNSR_DEGRADE : a < 17 ? MH_DNSR_PANNE : MH_DNSR_SANS_MESURE;
				if (essai % 3 == 0 && pas > 100 && pas < 200)
					o[i] = MH_DNSR_PANNE; /* panne générale */
			}
			mh_dnsr_etat avant = e;
			mh_dnsr_resultat r;
			CHECK(mh_dnsr_pas(&g, o, now, &e, &r) == 0);
			/* hystérésis : un état retenu ne change que sur des mesures concordantes */
			for (size_t i = 0; i < n; i++) {
				if (!avant.s[i].connu || e.s[i].retenu == avant.s[i].retenu)
					continue;
				bool pire = e.s[i].retenu > avant.s[i].retenu;
				uint32_t k = pire ? g.cycles_retrait : g.cycles_retour;
				CHECK(o[i] == e.s[i].retenu); /* la mesure du cycle est la nouvelle valeur */
				/* le compteur de cycles concordants a atteint le réglage : l'état d'avant portait k-1 */
				CHECK((pire ? avant.s[i].pire : avant.s[i].mieux) + 1 >= k);
			}
			/* une écriture n'est jamais vide, jamais trop grande, ordonnée, sans doublon, avec des poids ≥ 1 */
			if (r.d == MH_DNSR_ECRIRE) {
				CHECK(r.voulue.n >= 1 && r.voulue.n <= n);
				for (size_t k = 0; k < r.voulue.n; k++) {
					CHECK(r.voulue.idx[k] < n && r.voulue.poids[k] >= 1);
					CHECK(k == 0 || r.voulue.idx[k] > r.voulue.idx[k - 1]);
				}
				/* un serveur en panne n'est dans la liste que pour tenir le minimum, une famille d'adresses, si
				 * « tous », ou s'il est déjà publié et sans mesure valable */
				bool veut[MH_DNSR_SERVEURS_MAX] = {false};
				for (size_t k = 0; k < r.voulue.n; k++) {
					size_t i = r.voulue.idx[k];
					veut[i] = true;
					if (e.s[i].connu && e.s[i].retenu == MH_DNSR_PANNE)
						CHECK(r.minimum_applique || r.tous_en_panne || (r.famille_gardee && avant.s[i].publie) ||
						      (o[i] == MH_DNSR_SANS_MESURE && avant.s[i].publie));
				}
				/* jamais de retrait pour cause de santé sans mesure valable, jamais une famille publiée vidée */
				bool avait[2] = {false, false}, a[2] = {false, false}, sain[2] = {false, false}, vivant[2] = {false, false};
				for (size_t i = 0; i < n; i++) {
					const bool v6 = strchr(g.s[i].adresse, ':') != nullptr;
					avait[v6] = avait[v6] || avant.s[i].publie;
					a[v6] = a[v6] || veut[i];
					const bool panne = e.s[i].connu && e.s[i].retenu == MH_DNSR_PANNE;
					sain[v6] = sain[v6] || (e.s[i].connu && !panne);
					vivant[v6] = vivant[v6] || (veut[i] && !panne);
					if (avant.s[i].publie && o[i] == MH_DNSR_SANS_MESURE && e.s[i].retenu == MH_DNSR_DEGRADE &&
					    g.degrade_pct == 0 && g.s[i].poids > 0 && !(g.secours_seul && g.s[i].role == MH_DNSR_SECOURS))
						CHECK(veut[i]);
					if (avant.s[i].publie && o[i] == MH_DNSR_SANS_MESURE &&
					    (!e.s[i].connu || e.s[i].retenu == MH_DNSR_PANNE))
						CHECK(veut[i]);
				}
				CHECK((!avait[0] || a[0]) && (!avait[1] || a[1]));
				/* une famille publiée n'est jamais laissée à des serveurs en panne quand un autre est sain */
				CHECK((!avait[0] || !sain[0] || vivant[0]) && (!avait[1] || !sain[1] || vivant[1]));
				/* un changement au plus par intervalle */
				if (derniere_ecriture)
					CHECK(now - derniere_ecriture >= (int64_t)g.intervalle_s);
				derniere_ecriture = now;
				mh_dnsr_valider(&g, &e, &r.voulue, now);
				/* secours seul : tant que les autres suffisent, le secours reste dehors */
				if (g.secours_seul) {
					size_t autres = 0;
					for (size_t k = 0; k < r.voulue.n; k++)
						autres += g.s[r.voulue.idx[k]].role != MH_DNSR_SECOURS ? 1 : 0;
					if (autres >= g.sains_min && !r.tous_en_panne && !r.minimum_applique && !r.famille_gardee &&
					    !r.sans_mesure_gardes)
						for (size_t k = 0; k < r.voulue.n; k++)
							CHECK(g.s[r.voulue.idx[k]].role != MH_DNSR_SECOURS);
				}
			} else {
				if (r.d == MH_DNSR_GARDE || r.d == MH_DNSR_SANS_DONNEE)
					CHECK(r.voulue.n == 0);
				if (r.d == MH_DNSR_ATTENTE)
					CHECK(r.reste_s >= 1 && r.reste_s <= (int64_t)g.intervalle_s);
			}
			/* rien ne s'est écrit sans que `valider` le dise : la liste publiée n'est jamais vide si a_publie */
			if (e.a_publie) {
				size_t np = 0;
				for (size_t i = 0; i < n; i++)
					np += e.s[i].publie ? 1 : 0;
				CHECK(np >= 1);
			}
			(void)hist;
			(void)nh;
		}
	}
}

static void test_etat_json(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	mh_dnsr_etat e, e2;
	mh_dnsr_etat_init(&e);
	mh_dnsr_sante o[3] = {MH_DNSR_OK, MH_DNSR_DEGRADE, MH_DNSR_PANNE};
	mh_dnsr_resultat r;
	(void)cycle(&g, o, 777, &e, &r);
	json_t *j = mh_dnsr_etat_vers_json(&g, &e);
	CHECK(j && mh_dnsr_etat_de_json(j, &g, &e2));
	CHECK(!memcmp(&e.s[0], &e2.s[0], sizeof e.s[0]) && e2.a_publie == e.a_publie &&
	      e2.dernier_changement == 777 && e2.s[1].retenu == MH_DNSR_DEGRADE);
	/* un serveur retiré du réglage disparaît, un nouveau repart inconnu */
	mh_dnsr_groupe g2 = g;
	snprintf(g2.s[1].nom, sizeof g2.s[1].nom, "neuf");
	CHECK(mh_dnsr_etat_de_json(j, &g2, &e2) && !e2.s[1].connu && e2.s[0].connu);
	json_decref(j);
	static const char *const MAUVAIS[] = {"null", "{}", "{\"serveurs\":1}",
		"{\"serveurs\":[],\"a_publie\":1,\"dernier_changement\":0,\"suspendu\":false}",
		"{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":-1,\"suspendu\":false}",
		("{\"serveurs\":[{\"nom\":\"s0\",\"connu\":true,\"retenu\":\"x\",\"pire\":0,\"mieux\":0,\"publie\":true}],"
		 "\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false}")};
	for (size_t i = 0; i < sizeof MAUVAIS / sizeof *MAUVAIS; i++) {
		json_t *m = J(MAUVAIS[i]);
		CHECK(m && !mh_dnsr_etat_de_json(m, &g, &e2));
		json_decref(m);
	}
	/* trace d'une écriture pondérée (D3) : relue, réécrite ; absente d'un état ancien = pondere_publie */
	mh_dnsr_etat_init(&e);
	e.pondere_touche = true;
	j = mh_dnsr_etat_vers_json(&g, &e);
	CHECK(j && mh_dnsr_etat_de_json(j, &g, &e2) && e2.pondere_touche && !e2.pondere_publie);
	json_decref(j);
	static const struct {
		const char *txt;
		bool ok, touche;
	} PT[] = {
		{"{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false,\"pondere_publie\":true}", true, true},
		{"{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false}", true, false},
		{"{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false,\"pondere_publie\":true,"
		 "\"pondere_touche\":false}", true, false},
		{"{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false,\"pondere_touche\":1}", false, false},
	};
	/* rafraîchissement OVH à refaire (D4) : relu, réécrit ; absent = faux ; de travers = refus */
	mh_dnsr_etat_init(&e);
	e.rafraichir_du = true;
	j = mh_dnsr_etat_vers_json(&g, &e);
	CHECK(j && mh_dnsr_etat_de_json(j, &g, &e2) && e2.rafraichir_du);
	json_decref(j);
	json_t *rd = J("{\"serveurs\":[],\"a_publie\":true,\"dernier_changement\":1,\"suspendu\":false,\"rafraichir_du\":0}");
	CHECK(rd && !mh_dnsr_etat_de_json(rd, &g, &e2));
	json_decref(rd);
	for (size_t i = 0; i < sizeof PT / sizeof *PT; i++) {
		json_t *m = J(PT[i].txt);
		bool ok = m && mh_dnsr_etat_de_json(m, &g, &e2);
		CHECK(ok == PT[i].ok && (!ok || e2.pondere_touche == PT[i].touche));
		json_decref(m);
	}
}

/* ---------------------------------------------------------------- fournisseur (sans réseau) */

static void test_fournisseur(void)
{
	char s[64];
	CHECK(mh_dnsf_sous_domaine("ntrip.exemple.org", "exemple.org", s, sizeof s) && !strcmp(s, "ntrip"));
	CHECK(mh_dnsf_sous_domaine("a.b.exemple.org", "exemple.org", s, sizeof s) && !strcmp(s, "a.b"));
	CHECK(mh_dnsf_sous_domaine("exemple.org", "exemple.org", s, sizeof s) && !strcmp(s, ""));
	CHECK(!mh_dnsf_sous_domaine("autre.org", "exemple.org", s, sizeof s));
	CHECK(!mh_dnsf_sous_domaine("a.b.exemple.org", "exemple.org", s, 3));
	/* M6 : les identifiants ouverts sont effacés sur place avant json_decref (à tout niveau) */
	{
		json_t *cr = J("{\"api_token\":\"jeton-secret-123\",\"x\":{\"y\":[\"secret-2\"]},\"n\":3}");
		const char *t1 = json_string_value(json_object_get(cr, "api_token"));
		const char *t2 = json_string_value(json_array_get(json_object_get(json_object_get(cr, "x"), "y"), 0));
		mh_dnsf_cred_effacer(cr);
		bool zeros = t1 && t2;
		for (size_t i = 0; zeros && i < 16; i++)
			zeros = t1[i] == 0;
		for (size_t i = 0; zeros && i < 8; i++)
			zeros = t2[i] == 0;
		CHECK(zeros && json_integer_value(json_object_get(cr, "n")) == 3);
		json_decref(cr);
		mh_dnsf_cred_effacer(nullptr);
	}
	/* M3 : OVH à la racine de la zone : refusé AVANT toute requête (adresse de base injoignable : un envoi raterait
	 * autrement sur « transport_failed ») */
	{
		json_t *cr = J("{\"application_key\":\"a\",\"application_secret\":\"b\",\"consumer_key\":\"c\"}");
		mh_dnsf_acces ao = {.fournisseur = "ovh", .zone = "exemple.net", .base = "http://127.0.0.1:1", .cred = cr};
		mh_dnsf_liste lo;
		const char *e = mh_dnsf_lire(&ao, "exemple.net", &lo);
		CHECK(e && !strcmp(e, "apex_unsupported"));
		json_decref(cr);
	}

	/* Cloudflare : réponse inventée valide */
	mh_dnsf_liste l;
	json_t *j = J("{\"success\":true,\"result\":[{\"id\":\"abc123\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\","
		      "\"content\":\"192.0.2.1\",\"ttl\":300,\"proxied\":false},{\"id\":\"abc124\",\"type\":\"AAAA\","
		      "\"name\":\"ntrip.exemple.org\",\"content\":\"2001:DB8::1\",\"ttl\":1},{\"id\":\"t1\",\"type\":\"TXT\","
		      "\"name\":\"ntrip.exemple.org\",\"content\":\"texte libre\",\"ttl\":60}],"
		      "\"result_info\":{\"total_pages\":1}}");
	CHECK(!mh_dnsf_cloudflare_liste(j, "ntrip.exemple.org", &l) && l.n == 2 && !strcmp(l.v[1].contenu, "2001:db8::1") &&
	      l.v[0].ttl == 300 && !strcmp(l.v[0].id, "abc123") && !strcmp(l.v[1].type, "AAAA"));
	json_decref(j);
	static const struct {
		const char *txt, *code;
	} CF[] = {
		{"{\"success\":false,\"result\":[]}", "invalid_response"},
		{"{\"success\":true}", "invalid_response"},
		{"[]", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"autre.exemple.org\",\"content\":\"192.0.2.1\",\"ttl\":60}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a/../b\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.1\",\"ttl\":60}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"pas-ip\",\"ttl\":60}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"2001:db8::1\",\"ttl\":60}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.1\",\"ttl\":-4}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.1\"}]}", "invalid_response"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.1\",\"ttl\":60,\"proxied\":true}]}", "proxied_record"},
		{"{\"success\":true,\"result\":[{\"id\":\"a\",\"type\":\"CNAME\",\"name\":\"ntrip.exemple.org\",\"content\":\"x.org\",\"ttl\":60}]}", "cname_present"},
		{"{\"success\":true,\"result\":[],\"result_info\":{\"total_pages\":2}}", "too_many_records"},
	};
	for (size_t i = 0; i < sizeof CF / sizeof *CF; i++) {
		j = J(CF[i].txt);
		const char *e = j ? mh_dnsf_cloudflare_liste(j, "ntrip.exemple.org", &l) : "x";
		CHECK(e && !strcmp(e, CF[i].code));
		json_decref(j);
	}
	/* trop d'enregistrements */
	mh_buf b;
	mh_buf_init(&b, 0);
	mh_buf_puts(&b, "{\"success\":true,\"result\":[");
	for (int i = 0; i < 40; i++)
		mh_buf_putf(&b, "%s{\"id\":\"i%d\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.%d\",\"ttl\":60}", i ? "," : "", i, i + 1);
	mh_buf_puts(&b, "]}");
	j = J(b.data);
	CHECK(!strcmp(mh_dnsf_cloudflare_liste(j, "ntrip.exemple.org", &l), "too_many_records"));
	json_decref(j);
	mh_buf_free(&b);
	/* M5 : seuls A et AAAA comptent dans le plafond de 32 ; 40 TXT et 2 A sous le nom passent, 33 A non, et une page
	 * de plus de 100 lignes non plus */
	for (int cas = 0; cas < 3; cas++) {
		int ntxt = cas == 0 ? 40 : cas == 1 ? 0 : 99, na = cas == 0 ? 2 : cas == 1 ? 33 : 2;
		mh_buf_init(&b, 0);
		mh_buf_puts(&b, "{\"success\":true,\"result\":[");
		for (int i = 0; i < ntxt; i++)
			mh_buf_putf(&b, "%s{\"id\":\"t%d\",\"type\":\"TXT\",\"name\":\"ntrip.exemple.org\",\"content\":\"x\",\"ttl\":60}", i ? "," : "", i);
		for (int i = 0; i < na; i++)
			mh_buf_putf(&b, "%s{\"id\":\"a%d\",\"type\":\"A\",\"name\":\"ntrip.exemple.org\",\"content\":\"192.0.2.%d\",\"ttl\":60}",
				    ntxt || i ? "," : "", i, i + 1);
		mh_buf_puts(&b, "]}");
		j = J(b.data);
		const char *e = j ? mh_dnsf_cloudflare_liste(j, "ntrip.exemple.org", &l) : "x";
		CHECK(cas == 0 ? (!e && l.n == 2) : (e && !strcmp(e, "too_many_records")));
		json_decref(j);
		mh_buf_free(&b);
	}

	/* OVH */
	mh_dnsf_enr en;
	int64_t ids[MH_DNSF_ENR_MAX];
	size_t ni;
	j = J("[11,22]");
	CHECK(!mh_dnsf_ovh_ids(j, ids, &ni) && ni == 2 && ids[1] == 22);
	json_decref(j);
	j = J("[11,\"x\"]");
	CHECK(mh_dnsf_ovh_ids(j, ids, &ni) != nullptr);
	json_decref(j);
	j = J("{}");
	CHECK(mh_dnsf_ovh_ids(j, ids, &ni) != nullptr);
	json_decref(j);
	j = J("{\"id\":11,\"fieldType\":\"A\",\"subDomain\":\"ntrip\",\"target\":\"192.0.2.9\",\"ttl\":120}");
	CHECK(!mh_dnsf_ovh_enr(j, "ntrip", "A", &en) && !strcmp(en.id, "11") && en.ttl == 120 && !strcmp(en.contenu, "192.0.2.9"));
	CHECK(mh_dnsf_ovh_enr(j, "autre", "A", &en) != nullptr && mh_dnsf_ovh_enr(j, "ntrip", "AAAA", &en) != nullptr);
	json_decref(j);
	j = J("{\"id\":0,\"fieldType\":\"A\",\"subDomain\":\"\",\"target\":\"192.0.2.9\",\"ttl\":120}");
	CHECK(mh_dnsf_ovh_enr(j, "", "A", &en) != nullptr);
	json_decref(j);
	j = J("{\"id\":5,\"fieldType\":\"A\",\"target\":\"192.0.2.9\",\"ttl\":0}");
	CHECK(!mh_dnsf_ovh_enr(j, "", "A", &en) && en.ttl == 0);
	json_decref(j);

	/* différence : créer, TTL, supprimer ; jamais de liste vide ; idempotence */
	mh_dnsf_liste cur = {.n = 3};
	snprintf(cur.v[0].id, sizeof cur.v[0].id, "1");
	snprintf(cur.v[0].type, sizeof cur.v[0].type, "A");
	snprintf(cur.v[0].contenu, sizeof cur.v[0].contenu, "192.0.2.1");
	cur.v[0].ttl = 300;
	snprintf(cur.v[1].id, sizeof cur.v[1].id, "2");
	snprintf(cur.v[1].type, sizeof cur.v[1].type, "A");
	snprintf(cur.v[1].contenu, sizeof cur.v[1].contenu, "192.0.2.2");
	cur.v[1].ttl = 60;
	snprintf(cur.v[2].id, sizeof cur.v[2].id, "3");
	snprintf(cur.v[2].type, sizeof cur.v[2].type, "A");
	snprintf(cur.v[2].contenu, sizeof cur.v[2].contenu, "192.0.2.1"); /* doublon */
	cur.v[2].ttl = 60;
	mh_dnsf_voulu want[2] = {{"192.0.2.1", 60}, {"192.0.2.9", 60}};
	mh_dnsf_plan p;
	CHECK(!mh_dnsf_plan_calculer(&cur, want, 2, false, &p) && p.n == 4);
	CHECK(p.v[0].t == MH_DNSF_CREER && !strcmp(p.v[0].enr.contenu, "192.0.2.9"));
	CHECK(p.v[1].t == MH_DNSF_TTL && !strcmp(p.v[1].enr.id, "1") && p.v[1].enr.ttl == 60);
	CHECK(p.v[2].t == MH_DNSF_SUPPRIMER && p.v[3].t == MH_DNSF_SUPPRIMER);
	/* appliquer le plan à la main, puis re-calculer : rien à faire */
	mh_dnsf_liste apres = {.n = 0};
	for (size_t i = 0; i < cur.n; i++) {
		bool sup = false;
		for (size_t k = 0; k < p.n; k++)
			sup = sup || (p.v[k].t == MH_DNSF_SUPPRIMER && !strcmp(p.v[k].enr.id, cur.v[i].id));
		if (!sup)
			apres.v[apres.n++] = cur.v[i];
	}
	for (size_t k = 0; k < p.n; k++) {
		if (p.v[k].t == MH_DNSF_TTL)
			for (size_t i = 0; i < apres.n; i++)
				if (!strcmp(apres.v[i].id, p.v[k].enr.id))
					apres.v[i].ttl = p.v[k].enr.ttl;
		if (p.v[k].t == MH_DNSF_CREER) {
			apres.v[apres.n] = p.v[k].enr;
			snprintf(apres.v[apres.n].id, sizeof apres.v[0].id, "n%zu", k);
			apres.n++;
		}
	}
	CHECK(!mh_dnsf_plan_calculer(&apres, want, 2, false, &p) && p.n == 0);
	CHECK(!strcmp(mh_dnsf_plan_calculer(&cur, want, 0, false, &p), "empty_list"));
	CHECK(!mh_dnsf_plan_calculer(&cur, want, 0, true, &p) && p.n == 3); /* retour arrière à « rien » seulement */
	mh_dnsf_voulu mauvais[1] = {{"192.0.2.001", 60}};
	CHECK(mh_dnsf_plan_calculer(&cur, mauvais, 1, false, &p) != nullptr);
	mh_dnsf_voulu dbl[2] = {{"192.0.2.1", 60}, {"192.0.2.1", 60}};
	CHECK(mh_dnsf_plan_calculer(&cur, dbl, 2, false, &p) != nullptr);
	/* IPv6 : type AAAA */
	mh_dnsf_voulu v6[1] = {{"2001:db8::7", 60}};
	mh_dnsf_liste vide = {.n = 0};
	CHECK(!mh_dnsf_plan_calculer(&vide, v6, 1, false, &p) && p.n == 1 && !strcmp(p.v[0].enr.type, "AAAA"));
	/* sauvegarde d'origine : aller-retour et lecture stricte */
	j = mh_dnsf_liste_vers_json(&cur);
	mh_dnsf_liste cur2;
	CHECK(j && mh_dnsf_liste_de_json(j, &cur2) && cur2.n == 3 && cur2.v[1].ttl == 60 && !strcmp(cur2.v[0].contenu, "192.0.2.1"));
	json_decref(j);
	static const char *const MAUVAIS[] = {"{}", "[1]", "[{\"type\":\"A\",\"contenu\":\"192.0.2.1\",\"ttl\":60,\"x\":1}]",
					      "[{\"type\":\"AAAA\",\"contenu\":\"192.0.2.1\",\"ttl\":60}]",
					      "[{\"type\":\"A\",\"contenu\":\"192.0.2.1\",\"ttl\":-1}]"};
	for (size_t i = 0; i < sizeof MAUVAIS / sizeof *MAUVAIS; i++) {
		j = J(MAUVAIS[i]);
		CHECK(j && !mh_dnsf_liste_de_json(j, &cur2));
		json_decref(j);
	}
	/* aucun secret : la sauvegarde ne contient pas d'identifiant du fournisseur */
	j = mh_dnsf_liste_vers_json(&cur);
	char *t = json_dumps(j, JSON_COMPACT);
	CHECK(t && !strstr(t, "\"id\""));
	free(t);
	json_decref(j);
}

/* ---------------------------------------------------------------- partage pondéré */

static uint32_t somme_pct(const uint8_t *p, size_t n)
{
	uint32_t s = 0;
	for (size_t i = 0; i < n; i++)
		s += p[i];
	return s;
}

static void test_parts(void)
{
	uint8_t pct[16];
	/* 70 / 30 */
	uint32_t w1[2] = {70, 30};
	CHECK(mh_dnsr_parts(w1, 2, pct) && pct[0] == 70 && pct[1] == 30);
	/* tiers : 34 / 33 / 33, somme 100 (plus fort reste, à égalité le premier) */
	uint32_t w2[3] = {100, 100, 100};
	CHECK(mh_dnsr_parts(w2, 3, pct) && pct[0] == 34 && pct[1] == 33 && pct[2] == 33 && somme_pct(pct, 3) == 100);
	/* un seul : 100 % */
	uint32_t w3[1] = {5};
	CHECK(mh_dnsr_parts(w3, 1, pct) && pct[0] == 100);
	/* écart énorme : jamais 0 % pour un serveur retenu, somme toujours 100 */
	uint32_t w4[3] = {1000, 1, 1};
	CHECK(mh_dnsr_parts(w4, 3, pct) && pct[1] >= 1 && pct[2] >= 1 && somme_pct(pct, 3) == 100 && pct[0] == 98);
	/* poids 0 traité comme 1 (jamais de division par zéro) */
	uint32_t w5[2] = {0, 0};
	CHECK(mh_dnsr_parts(w5, 2, pct) && pct[0] == 50 && pct[1] == 50);
	CHECK(!mh_dnsr_parts(w5, 0, pct) && !mh_dnsr_parts(nullptr, 2, pct) && !mh_dnsr_parts(w5, 2, nullptr));
	/* propriété : sur des poids aléatoires, somme 100 et chaque part ≥ 1, jusqu'à 16 serveurs */
	for (int k = 0; k < 20000; k++) {
		size_t n = 1 + alea() % 16;
		uint32_t w[16];
		for (size_t i = 0; i < n; i++)
			w[i] = 1 + (uint32_t)(alea() % 1000);
		CHECK(mh_dnsr_parts(w, n, pct) && somme_pct(pct, n) == 100);
		for (size_t i = 0; i < n; i++)
			CHECK(pct[i] >= 1);
		/* un poids plus fort ne reçoit jamais une part plus faible */
		for (size_t i = 0; i < n; i++)
			for (size_t j = 0; j < n; j++)
				if (w[i] > w[j])
					CHECK(pct[i] >= pct[j]);
	}
}

static void test_pondere_calcul(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	g.repartition = MH_DNSR_PONDERE;
	g.s[0].poids = 70;
	g.s[1].poids = 30;
	g.s[2].poids = 100;
	g.sains_min = 1;
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_resultat r;
	mh_dnsr_sante o[3];
	/* a et b seulement sains, c en panne : 70 / 30 */
	o[0] = o[1] = MH_DNSR_OK;
	o[2] = MH_DNSR_PANNE;
	CHECK(cycle(&g, o, 1000, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2);
	CHECK(r.voulue.idx[0] == 0 && r.voulue.idx[1] == 1 && r.voulue.pct[0] == 70 && r.voulue.pct[1] == 30);
	CHECK(e.pondere_publie && e.s[0].pct == 70 && e.s[1].pct == 30 && e.s[2].pct == 0);
	/* même mesure : rien à faire (hystérésis et état publié) */
	CHECK(cycle(&g, o, 1010, &e, &r) == MH_DNSR_RIEN);
	/* c revient : 3 serveurs, parts selon les poids 70/30/100 → 35/15/50 */
	o[2] = MH_DNSR_OK;
	CHECK(cycle(&g, o, 1100, &e, &r) == MH_DNSR_RIEN); /* un cycle concordant ne suffit pas (retour = 2) */
	CHECK(cycle(&g, o, 1200, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 3);
	CHECK(somme_pct(r.voulue.pct, 3) == 100 && r.voulue.pct[0] == 35 && r.voulue.pct[1] == 15 && r.voulue.pct[2] == 50);
	/* b dégradé (25 %) : poids 30 → 7 ; parts 70/7/100 → somme 100, b garde une part réduite et non nulle */
	o[1] = MH_DNSR_DEGRADE;
	for (int i = 0; i < 3; i++)
		(void)cycle(&g, o, 1300 + i, &e, &r);
	CHECK(e.s[1].retenu == MH_DNSR_DEGRADE);
	CHECK(cycle(&g, o, 1400, &e, &r) == MH_DNSR_ECRIRE && somme_pct(r.voulue.pct, r.voulue.n) == 100 &&
	      r.voulue.n == 3 && r.voulue.pct[1] >= 1 && r.voulue.pct[1] < 15);
	/* un seul serveur sain : 100 % */
	o[0] = MH_DNSR_PANNE;
	o[1] = MH_DNSR_PANNE;
	o[2] = MH_DNSR_OK;
	for (int i = 0; i < 3; i++)
		(void)cycle(&g, o, 1500 + i, &e, &r);
	CHECK(cycle(&g, o, 1700, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 1 && r.voulue.idx[0] == 2 && r.voulue.pct[0] == 100);
	/* tous en panne, si_tous = garder : rien ne s'écrit, la dernière liste (100 % sur c) reste */
	o[2] = MH_DNSR_PANNE;
	for (int i = 0; i < 3; i++)
		(void)cycle(&g, o, 1800 + i, &e, &r);
	CHECK(r.d == MH_DNSR_GARDE && r.tous_en_panne && r.voulue.n == 0 && e.s[2].pct == 100);
	/* tous en panne, si_tous = tous : tous remis, parts selon les poids, somme 100 */
	g.si_tous = MH_DNSR_TOUS;
	CHECK(cycle(&g, o, 2000, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 3 && somme_pct(r.voulue.pct, 3) == 100);
}

static void test_pondere_minimum_et_modes(void)
{
	mh_dnsr_groupe g;
	groupe(&g, 3);
	g.repartition = MH_DNSR_PONDERE;
	g.sains_min = 2;
	g.s[2].poids = 0; /* ne reçoit que si les autres ne suffisent pas */
	mh_dnsr_etat e;
	mh_dnsr_etat_init(&e);
	mh_dnsr_resultat r;
	mh_dnsr_sante o[3] = {MH_DNSR_OK, MH_DNSR_PANNE, MH_DNSR_OK};
	/* minimum 2 : c (poids 0) entre pour tenir le minimum, avec au moins 1 % ; somme 100 */
	CHECK(cycle(&g, o, 1000, &e, &r) == MH_DNSR_ECRIRE && r.voulue.n == 2 && r.voulue.idx[1] == 2);
	CHECK(somme_pct(r.voulue.pct, 2) == 100 && r.voulue.pct[1] >= 1 && r.voulue.pct[0] > r.voulue.pct[1]);
	/* bascule liste simple → pondéré : même liste mais « pondere_publie » faux : une écriture est due */
	mh_dnsr_groupe s = g;
	s.repartition = MH_DNSR_LISTE_SIMPLE;
	mh_dnsr_etat e2;
	mh_dnsr_etat_init(&e2);
	CHECK(cycle(&s, o, 1000, &e2, &r) == MH_DNSR_ECRIRE && !e2.pondere_publie);
	CHECK(cycle(&s, o, 1010, &e2, &r) == MH_DNSR_RIEN);
	CHECK(mh_dnsr_pas(&g, o, 1200, &e2, &r) == 0 && r.d == MH_DNSR_ECRIRE && r.retires == 0 && r.revenus == 0);
	mh_dnsr_valider(&g, &e2, &r.voulue, 1200);
	CHECK(e2.pondere_publie && cycle(&g, o, 1210, &e2, &r) == MH_DNSR_RIEN);
	/* et retour au simple : une écriture est due (défaire l'équilibreur), même liste de serveurs */
	CHECK(mh_dnsr_pas(&s, o, 1400, &e2, &r) == 0 && r.d == MH_DNSR_ECRIRE);
	mh_dnsr_valider(&s, &e2, &r.voulue, 1400);
	CHECK(!e2.pondere_publie && e2.s[0].pct == 0 && cycle(&s, o, 1410, &e2, &r) == MH_DNSR_RIEN);
	/* en liste simple, aucune part n'est calculée */
	CHECK(r.voulue.pct[0] == 0);
	/* défaut du réglage, lecture et écriture */
	mh_dnsr_reglage rg;
	char err[200];
	CHECK(lire("{\"groupes\":[{\"id\":\"a\"}]}", &rg, err, sizeof err) && rg.g[0].repartition == MH_DNSR_LISTE_SIMPLE);
	CHECK(lire("{\"groupes\":[{\"id\":\"a\",\"mode_repartition\":\"pondere\"}]}", &rg, err, sizeof err) &&
	      rg.g[0].repartition == MH_DNSR_PONDERE);
	json_t *v = mh_dnsr_reglage_vers_json(&rg);
	const char *txt = json_string_value(json_object_get(json_array_get(json_object_get(v, "groupes"), 0), "mode_repartition"));
	CHECK(txt && !strcmp(txt, "pondere"));
	mh_dnsr_reglage r2;
	CHECK(mh_dnsr_reglage_de_json(v, &r2, err, sizeof err) && r2.g[0].repartition == MH_DNSR_PONDERE);
	json_decref(v);
	CHECK(mh_dnsr_defaut_champ(&rg, "a", "mode_repartition") && rg.g[0].repartition == MH_DNSR_LISTE_SIMPLE);
	CHECK(!lire("{\"groupes\":[{\"id\":\"a\",\"mode_repartition\":\"autre\"}]}", &rg, err, sizeof err));
	CHECK(!lire("{\"groupes\":[{\"id\":\"a\",\"mode_repartition\":1}]}", &rg, err, sizeof err));
	/* état gardé : part et indicateur relus ; ancien état (sans ces champs) encore lisible ; faux refusés */
	mh_dnsr_etat e3, e4;
	mh_dnsr_etat_init(&e3);
	g.n = 3;
	CHECK(mh_dnsr_pas(&g, o, 1000, &e3, &r) == 0);
	mh_dnsr_valider(&g, &e3, &r.voulue, 1000);
	v = mh_dnsr_etat_vers_json(&g, &e3);
	CHECK(v && mh_dnsr_etat_de_json(v, &g, &e4) && e4.pondere_publie && e4.s[0].pct == e3.s[0].pct && e4.s[2].pct == e3.s[2].pct);
	json_object_del(v, "pondere_publie");
	CHECK(mh_dnsr_etat_de_json(v, &g, &e4) && !e4.pondere_publie);
	json_object_set_new(v, "pondere_publie", json_integer(1));
	CHECK(!mh_dnsr_etat_de_json(v, &g, &e4));
	json_decref(v);
	CHECK(!strcmp(mh_dnsr_repart_nom(MH_DNSR_PONDERE), "pondere") && !strcmp(mh_dnsr_repart_nom(MH_DNSR_LISTE_SIMPLE), "liste_simple"));
}

static void test_pondere_proprietes(void)
{
	/* suites aléatoires : en pondéré, jamais d'écriture vide, somme 100, chaque part ≥ 1, un changement par intervalle */
	for (int k = 0; k < 400; k++) {
		mh_dnsr_groupe g;
		size_t n = 1 + alea() % 6;
		groupe(&g, n);
		g.repartition = MH_DNSR_PONDERE;
		g.sains_min = 1 + (uint32_t)(alea() % n);
		g.si_tous = (mh_dnsr_si_tous)(alea() & 1);
		g.secours_seul = alea() & 1;
		for (size_t i = 0; i < n; i++) {
			g.s[i].poids = (uint32_t)(alea() % 4 ? 1 + alea() % 500 : 0);
			g.s[i].role = (mh_dnsr_role)(alea() % 3);
		}
		mh_dnsr_etat e;
		mh_dnsr_etat_init(&e);
		int64_t now = 100000, der = 0;
		for (int t = 0; t < 120; t++) {
			mh_dnsr_sante o[MH_DNSR_SERVEURS_MAX];
			for (size_t i = 0; i < n; i++)
				o[i] = (mh_dnsr_sante)(alea() % 4);
			now += 1 + (int64_t)(alea() % 90);
			mh_dnsr_resultat r;
			CHECK(mh_dnsr_pas(&g, o, now, &e, &r) == 0);
			if (r.d == MH_DNSR_ECRIRE) {
				CHECK(r.voulue.n >= 1 && r.voulue.n <= n && somme_pct(r.voulue.pct, r.voulue.n) == 100);
				for (size_t i = 0; i < r.voulue.n; i++)
					CHECK(r.voulue.pct[i] >= 1);
				CHECK(!der || now - der >= (int64_t)g.intervalle_s);
				der = now;
				mh_dnsr_valider(&g, &e, &r.voulue, now);
				uint32_t tot = 0;
				for (size_t i = 0; i < n; i++)
					tot += e.s[i].pct;
				CHECK(tot == 100 && e.pondere_publie);
			}
		}
	}
}

static mh_dnsf_origine orig(const char *nom, const char *ip, uint32_t pct)
{
	mh_dnsf_origine o = {.pct = pct};
	snprintf(o.nom, sizeof o.nom, "%s", nom);
	snprintf(o.contenu, sizeof o.contenu, "%s", ip);
	return o;
}

static void test_fournisseur_pondere(void)
{
	/* ce qui sait pondérer */
	CHECK(mh_dnsf_pondere_possible("cloudflare") && !mh_dnsf_pondere_possible("ovh") && !mh_dnsf_pondere_possible(nullptr) &&
	      !mh_dnsf_pondere_possible(""));
	char np[300];
	CHECK(mh_dnsf_nom_pool("ntrip.exemple.org", np, sizeof np) && !strcmp(np, "mh-ntrip-exemple-org"));
	CHECK(!mh_dnsf_nom_pool("ntrip.exemple.org", np, 8) && !mh_dnsf_nom_pool("", np, sizeof np));

	/* lecture des réserves et des équilibreurs (formes inventées, non vérifiées) */
	mh_dnsf_pondere_etat st;
	memset(&st, 0, sizeof st);
	json_t *j = J("{\"success\":true,\"result\":[{\"id\":\"p1\",\"name\":\"autre\",\"origins\":[]},"
		      "{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"description\":\"" MH_DNSF_MARQUE_POOL "\",\"origins\":["
		      "{\"name\":\"a\",\"address\":\"192.0.2.1\",\"enabled\":true,\"weight\":0.7},"
		      "{\"name\":\"b\",\"address\":\"192.0.2.2\",\"enabled\":true,\"weight\":0.3}]}]}");
	CHECK(j && !mh_dnsf_cloudflare_pools(j, "mh-ntrip-exemple-org", &st) && st.pool && !strcmp(st.pool_id, "p2") &&
	      st.no == 2 && st.orig[0].pct == 70 && st.orig[1].pct == 30);
	json_decref(j);
	j = J("{\"success\":true,\"result\":[]}");
	CHECK(!mh_dnsf_cloudflare_pools(j, "mh-ntrip-exemple-org", &st) && !st.pool && st.no == 0);
	json_decref(j);
	static const char *const MAUVAIS_POOL[] = {
		"{}", "{\"success\":false,\"result\":[]}", "{\"success\":true,\"result\":{}}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[{\"name\":\"a\",\"address\":\"nope\",\"weight\":0.5}]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[{\"name\":\"a\",\"address\":\"192.0.2.1\",\"weight\":2}]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[{\"name\":\"a\",\"address\":\"192.0.2.1\",\"weight\":\"x\"}]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"../x\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[]},{\"id\":\"p3\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[]}]}",
		"{\"success\":true,\"result\":[],\"result_info\":{\"total_pages\":3}}"};
	for (size_t i = 0; i < sizeof MAUVAIS_POOL / sizeof *MAUVAIS_POOL; i++) {
		j = J(MAUVAIS_POOL[i]);
		CHECK(j && mh_dnsf_cloudflare_pools(j, "mh-ntrip-exemple-org", &st) != nullptr);
		json_decref(j);
	}
	/* M2 : une réserve de ce nom sans la marque du hub (ou avec une autre description) n'est jamais reprise */
	static const char *const ETRANGERE[] = {
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"origins\":[]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"description\":\"a moi\",\"origins\":[]}]}",
		"{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"description\":7,\"origins\":[]}]}"};
	for (size_t i = 0; i < sizeof ETRANGERE / sizeof *ETRANGERE; i++) {
		j = J(ETRANGERE[i]);
		const char *e = j ? mh_dnsf_cloudflare_pools(j, "mh-ntrip-exemple-org", &st) : nullptr;
		CHECK(e && !strcmp(e, "foreign_pool"));
		json_decref(j);
	}
	/* une origine désactivée ne reçoit rien (part 0) */
	j = J("{\"success\":true,\"result\":[{\"id\":\"p2\",\"name\":\"mh-ntrip-exemple-org\",\"description\":\""
	      MH_DNSF_MARQUE_POOL "\",\"origins\":[{\"name\":\"a\",\"address\":\"192.0.2.1\",\"enabled\":false,\"weight\":1}]}]}");
	CHECK(!mh_dnsf_cloudflare_pools(j, "mh-ntrip-exemple-org", &st) && st.orig[0].pct == 0);
	json_decref(j);

	/* équilibreurs : le nôtre ; un équilibreur étranger est refusé */
	j = J("{\"success\":true,\"result\":[{\"id\":\"lb1\",\"name\":\"NTRIP.exemple.org\",\"default_pools\":[\"p2\"],\"ttl\":60}]}");
	memset(&st, 0, sizeof st);
	snprintf(st.pool_id, sizeof st.pool_id, "p2");
	st.pool = true;
	CHECK(!mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st) && st.lb && !strcmp(st.lb_id, "lb1") && st.lb_ttl == 60);
	json_decref(j);
	j = J("{\"success\":true,\"result\":[{\"id\":\"lb1\",\"name\":\"ntrip.exemple.org\",\"default_pools\":[\"autre\"],\"ttl\":60}]}");
	CHECK(!strcmp(mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st), "foreign_load_balancer"));
	json_decref(j);
	j = J("{\"success\":true,\"result\":[{\"id\":\"lb1\",\"name\":\"ntrip.exemple.org\",\"default_pools\":[\"p2\",\"p3\"]}]}");
	CHECK(!strcmp(mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st), "foreign_load_balancer"));
	json_decref(j);
	st.pool = false; /* équilibreur de ce nom mais pas de réserve du hub */
	j = J("{\"success\":true,\"result\":[{\"id\":\"lb1\",\"name\":\"ntrip.exemple.org\",\"default_pools\":[\"p2\"]}]}");
	CHECK(!strcmp(mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st), "foreign_load_balancer"));
	json_decref(j);
	j = J("{\"success\":true,\"result\":[{\"id\":\"lb9\",\"name\":\"autre.exemple.org\",\"default_pools\":[\"x\"]}]}");
	CHECK(!mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st) && !st.lb);
	json_decref(j);
	j = J("{\"success\":true,\"result\":3}");
	CHECK(mh_dnsf_cloudflare_lbs(j, "ntrip.exemple.org", &st) != nullptr);
	json_decref(j);

	/* plans */
	mh_dnsf_liste cur = {.n = 1};
	snprintf(cur.v[0].id, sizeof cur.v[0].id, "r1");
	snprintf(cur.v[0].type, sizeof cur.v[0].type, "A");
	snprintf(cur.v[0].contenu, sizeof cur.v[0].contenu, "192.0.2.1");
	cur.v[0].ttl = 300;
	mh_dnsf_liste vide = {.n = 0};
	mh_dnsf_origine og[2] = {orig("a", "192.0.2.1", 70), orig("b", "192.0.2.2", 30)};
	mh_dnsf_pondere_etat rien;
	memset(&rien, 0, sizeof rien);
	mh_dnsf_plan p;
	/* première fois : réserve, équilibreur, PUIS suppression des enregistrements simples (jamais avant) */
	CHECK(!mh_dnsf_plan_pondere(&cur, &rien, og, 2, 60, &p) && p.n == 3 && p.no == 2);
	CHECK(p.v[0].t == MH_DNSF_POOL_CREER && p.v[1].t == MH_DNSF_LB_CREER && p.v[1].enr.id[0] == 0 && p.v[1].enr.ttl == 60);
	CHECK(p.v[2].t == MH_DNSF_SUPPRIMER && !strcmp(p.v[2].enr.id, "r1"));
	CHECK(p.orig[0].pct == 70 && p.orig[1].pct == 30);
	j = mh_dnsf_plan_vers_json(&p);
	char *t = json_dumps(j, JSON_COMPACT);
	CHECK(t && strstr(t, "reserve_creer") && strstr(t, "\"pct\":70") && strstr(t, "equilibreur_creer"));
	free(t);
	json_decref(j);
	/* déjà en place et identique : rien à faire (idempotence) */
	mh_dnsf_pondere_etat ok = {.pool = true, .no = 2, .lb = true, .lb_ttl = 60};
	snprintf(ok.pool_id, sizeof ok.pool_id, "p2");
	snprintf(ok.lb_id, sizeof ok.lb_id, "lb1");
	ok.orig[0] = orig("a", "192.0.2.1", 70);
	ok.orig[1] = orig("b", "192.0.2.2", 30);
	CHECK(!mh_dnsf_plan_pondere(&vide, &ok, og, 2, 60, &p) && p.n == 0);
	/* parts différentes : la réserve seule est mise à jour (différence) ; TTL différent : TTL seul */
	og[0].pct = 50;
	og[1].pct = 50;
	CHECK(!mh_dnsf_plan_pondere(&vide, &ok, og, 2, 60, &p) && p.n == 1 && p.v[0].t == MH_DNSF_POOL_MAJ && !strcmp(p.v[0].enr.id, "p2"));
	og[0].pct = 70;
	og[1].pct = 30;
	CHECK(!mh_dnsf_plan_pondere(&vide, &ok, og, 2, 120, &p) && p.n == 1 && p.v[0].t == MH_DNSF_LB_TTL && p.v[0].enr.ttl == 120);
	/* M7 : mêmes adresses et parts, serveur renommé : la réserve est mise à jour (le nom de l'origine compte) */
	mh_dnsf_origine og_renomme[2] = {orig("z", "192.0.2.1", 70), orig("b", "192.0.2.2", 30)};
	CHECK(!mh_dnsf_plan_pondere(&vide, &ok, og_renomme, 2, 60, &p) && p.n == 1 && p.v[0].t == MH_DNSF_POOL_MAJ);
	/* réserve présente sans équilibreur : l'équilibreur reprend la réserve existante */
	mh_dnsf_pondere_etat sans_lb = ok;
	sans_lb.lb = false;
	CHECK(!mh_dnsf_plan_pondere(&vide, &sans_lb, og, 2, 60, &p) && p.n == 1 && p.v[0].t == MH_DNSF_LB_CREER && !strcmp(p.v[0].enr.id, "p2"));
	/* un seul serveur : 100 % */
	mh_dnsf_origine un[1] = {orig("a", "192.0.2.1", 100)};
	CHECK(!mh_dnsf_plan_pondere(&vide, &rien, un, 1, 60, &p) && p.n == 2);
	/* refus : liste vide, parts de travers, adresse fausse, doublons */
	CHECK(!strcmp(mh_dnsf_plan_pondere(&vide, &rien, og, 0, 60, &p), "empty_list"));
	og[1].pct = 31;
	CHECK(!strcmp(mh_dnsf_plan_pondere(&vide, &rien, og, 2, 60, &p), "invalid_weights"));
	og[1].pct = 0;
	og[0].pct = 100;
	CHECK(!strcmp(mh_dnsf_plan_pondere(&vide, &rien, og, 2, 60, &p), "invalid_weights"));
	og[0].pct = 60;
	og[1].pct = 40;
	snprintf(og[1].contenu, sizeof og[1].contenu, "192.0.2.001");
	CHECK(!strcmp(mh_dnsf_plan_pondere(&vide, &rien, og, 2, 60, &p), "invalid_address"));
	snprintf(og[1].contenu, sizeof og[1].contenu, "192.0.2.1");
	CHECK(!strcmp(mh_dnsf_plan_pondere(&vide, &rien, og, 2, 60, &p), "invalid_address"));
	/* nettoyage : équilibreur d'abord, réserve ensuite ; rien s'il n'y a rien */
	p.n = 0;
	CHECK(!mh_dnsf_plan_nettoyage(&ok, &p) && p.n == 2 && p.v[0].t == MH_DNSF_LB_SUPPRIMER && p.v[1].t == MH_DNSF_POOL_SUPPRIMER);
	p.n = 0;
	CHECK(!mh_dnsf_plan_nettoyage(&rien, &p) && p.n == 0);
	/* fournisseur sans poids : appliquer refuse AVANT tout envoi (aucun réseau ici : le code le prouve) */
	mh_dnsf_acces ovh = {.fournisseur = "ovh", .zone = "exemple.net", .base = "http://127.0.0.1:1"};
	mh_dnsf_pondere_etat lu;
	CHECK(!strcmp(mh_dnsf_lire_pondere(&ovh, "ntrip.exemple.net", &lu), "weighted_unsupported"));
	p.n = 0;
	CHECK(!mh_dnsf_plan_pondere(&vide, &rien, un, 1, 60, &p));
	size_t faites = 99;
	CHECK(!strcmp(mh_dnsf_appliquer(&ovh, "ntrip.exemple.net", &p, &faites), "weighted_unsupported") && faites == 0);
	/* trop d'opérations : refus net */
	mh_dnsf_liste gros = {.n = MH_DNSF_ENR_MAX};
	for (size_t i = 0; i < gros.n; i++) {
		snprintf(gros.v[i].id, sizeof gros.v[i].id, "r%zu", i);
		snprintf(gros.v[i].type, sizeof gros.v[i].type, "A");
		snprintf(gros.v[i].contenu, sizeof gros.v[i].contenu, "198.51.100.%zu", i + 1);
	}
	CHECK(!mh_dnsf_plan_pondere(&gros, &rien, un, 1, 60, &p) && p.n == 2 + MH_DNSF_ENR_MAX);
	/* état lu rendu en JSON, sans identifiant du fournisseur */
	j = mh_dnsf_pondere_vers_json(&ok);
	t = json_dumps(j, JSON_COMPACT);
	CHECK(t && strstr(t, "\"pct\":70") && !strstr(t, "p2") && !strstr(t, "lb1"));
	free(t);
	json_decref(j);
}

int main(void)
{
	test_reglages();
	test_hysteresis();
	test_relire_apres_echec();
	test_sans_mesure();
	test_familles();
	test_famille_reserve();
	test_presence();
	test_poids_roles();
	test_minimum_et_tous_en_panne();
	test_proprietes();
	test_etat_json();
	test_fournisseur();
	test_parts();
	test_pondere_calcul();
	test_pondere_minimum_et_modes();
	test_pondere_proprietes();
	test_fournisseur_pondere();
	printf("dns_repartition : %d vérifications, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
