/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Annonce des versions publiées du hub (src/versions_hub.c) : forme et ordre des étiquettes, tirage
 * stable et réparti, étalement, gravité jamais devinée et héritée, version suspendue, version
 * candidate, recherche avant le tour de ce hub, et « impossible à vérifier » jamais dit « à jour ».
 * Les routes sont essayées par tools/essai_versions_hub.py.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "versions_etiquette.h"
#include "versions_hub.h"

static int failures, checks;

#define CHECK(cond)                                                                                \
	do {                                                                                       \
		checks++;                                                                          \
		if (!(cond)) {                                                                     \
			failures++;                                                                \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond);         \
		}                                                                                  \
	} while (0)

#define T0 1799571600 /* 2027-01-10T09:00:00Z, publication */
#define JOUR 86400
#define HUB "11111111-2222-3333-4444-555555555555"

static json_t *entree(const char *tag, const char *gravite, const char *etat)
{
	return json_pack("{s:s, s:s, s:s, s:s, s:s, s:[[ii],[ii],[ii]], s:b, s:s}", "tag", tag, "published_at",
			 "2027-01-10T09:00:00Z", "severity", gravite, "fr", "Corrige la carte.", "en", "Fixes the map.",
			 "rollout", 0, 10, 3, 50, 7, 100, "suspended", 0, "state", etat);
}

/* Relevé réussi à `lu` (secondes), avec ces entrées (références prises). */
static json_t *releve(const char *lu, json_t *a, json_t *b)
{
	json_t *l = json_array();
	if (a)
		json_array_append_new(l, a);
	if (b)
		json_array_append_new(l, b);
	return json_pack("{s:i, s:s, s:s, s:b, s:i, s:b, s:n, s:o}", "v", 1, "tried_at", lu, "checked_at", lu, "ok", 1,
			 "ignored", 0, "unfinished", 0, "installed_tag", "items", l);
}

static const char *txt(const json_t *o, const char *k)
{
	const char *s = json_string_value(json_object_get(o, k));
	return s ? s : "(null)";
}

static bool est(const json_t *d, const char *etat, const char *montree, const char *bandeau)
{
	bool ok = !strcmp(txt(d, "state"), etat) && !strcmp(txt(json_object_get(d, "version"), "tag"), montree) &&
		  !strcmp(txt(json_object_get(d, "banner"), "tag"), bandeau);
	if (!ok) {
		char *s = json_dumps(d, 0);
		fprintf(stderr, "reçu : %s\n", s);
		free(s);
	}
	return ok;
}

#define NON "(null)"

/* Décision, vérifiée, puis libérée ; `r` est rendu à l'appelant. */
static bool vaut(const json_t *r, const char *hub, bool rc, const json_t *vues, int64_t t, const char *etat, const char *m,
		 const char *b)
{
	json_t *d = mh_vh_decider(r, hub, rc, vues, t);
	bool ok = d && est(d, etat, m, b);
	json_decref(d);
	return ok;
}

static const char *raison(const json_t *r, int64_t t)
{
	static char s[32];
	json_t *d = mh_vh_decider(r, HUB, false, nullptr, t);
	snprintf(s, sizeof s, "%s", txt(d, "reason"));
	CHECK(!strcmp(txt(d, "state"), s[0] == '(' ? txt(d, "state") : "non_verifiable"));
	json_decref(d);
	return s;
}

/* Un identifiant de hub dont le tirage pour `tag` est dans [min, max[. */
static const char *hub_tire(const char *tag, unsigned min, unsigned max)
{
	static char b[4][48];
	static int k;
	char *s = b[k++ & 3];
	for (int i = 0; i < 100000; i++) {
		snprintf(s, 48, "hub-%d", i);
		unsigned t = mh_vh_tirage(s, tag);
		if (t >= min && t < max)
			return s;
	}
	CHECK(false);
	return s;
}

static void etiquettes(void)
{
	static const char *const BON[] = {"v0.9.9", "v1.0.0-rc.2", "v1.0.0-rc.10", "v1.0.0", "v1.0.2", "v1.0.10", "v1.1.0", "v99999.0.0"};
	static const char *const MAL[] = {"", "v", "1.0.0", "v1.0", "v1.0.0.0", "v01.0.0", "v1.0.0-rc", "v1.0.0-rc.", "v1.0.0-rc.0",
					  "v1.0.0-rc.01", "v1.0.0-beta.1", "v1.0.0 ", "v1.0.0\n", "V1.0.0", "v100000.0.0", "v1..0",
					  "v1.0.0-rc.1.2", "v-1.0.0", "v1.0.0-rc.100000", "--force"};
	mh_vh_rang p = {0}, r;
	for (size_t i = 0; i < sizeof BON / sizeof *BON; i++) {
		CHECK(mh_vh_etiquette(BON[i], strlen(BON[i]), &r));
		CHECK(i == 0 || (mh_vh_comparer(&p, &r) < 0 && mh_vh_comparer(&r, &p) > 0));
		CHECK(mh_vh_comparer(&r, &r) == 0);
		p = r;
	}
	for (size_t i = 0; i < sizeof MAL / sizeof *MAL; i++)
		CHECK(!mh_vh_etiquette(MAL[i], strlen(MAL[i]), &r));
	CHECK(!mh_vh_etiquette("v1.0.0\0x", 8, &r));
	CHECK(!mh_vh_etiquette(nullptr, 0, &r));
	CHECK(mh_vh_demandee("hub-update@v1.0.1") && !strcmp(mh_vh_demandee("hub-update@v1.0.1"), "v1.0.1"));
	CHECK(!mh_vh_demandee("hub-update") && !mh_vh_demandee("hub-update@main") && !mh_vh_demandee(nullptr));
}

/* Version dite par le rapport technique : la candidate installée, sinon le numéro du programme. */
static bool dite(const char *etiquette, const char *lu, const char *attendue)
{
	json_t *r = json_pack("{s:s?, s:s?}", "installed_tag", etiquette, "tried_at", lu);
	const char *v = mh_vh_installee(r, "1.0.0", 1799571600); /* 2027-01-10T09:00:00Z */
	bool ok = !strcmp(v, attendue);
	if (!ok)
		fprintf(stderr, "%s lue à %s : %s\n", etiquette ? etiquette : "(aucune)", lu ? lu : "(aucune)", v);
	json_decref(r);
	return ok;
}

static void installee(void)
{
	CHECK(dite("v1.0.0-rc.1", "2027-01-10T08:55:00Z", "1.0.0-rc.1"));
	CHECK(dite("v1.0.0-rc.10", "2027-01-10T08:55:00Z", "1.0.0-rc.10"));
	static const char *const AUTRES[] = {nullptr, "", "v1.0.0", "v1.0.1-rc.1", "v1.0.10-rc.1", "v11.0.0-rc.1", "v0.9.0",
					     "1.0.0-rc.1", "v1.0.0-rc.0", "v1.0.0-rc.1 ", "v1.0.0-beta.1", "main"};
	for (size_t i = 0; i < sizeof AUTRES / sizeof *AUTRES; i++)
		CHECK(dite(AUTRES[i], "2027-01-10T08:55:00Z", "1.0.0"));
	/* Relevé de plus d'une heure, daté du futur ou sans date lisible : le numéro du programme. */
	CHECK(dite("v1.0.0-rc.1", "2027-01-10T08:00:00Z", "1.0.0-rc.1"));
	CHECK(dite("v1.0.0-rc.1", "2027-01-10T07:59:59Z", "1.0.0"));
	CHECK(dite("v1.0.0-rc.1", "2027-01-10T10:00:01Z", "1.0.0"));
	CHECK(dite("v1.0.0-rc.1", "hier", "1.0.0"));
	CHECK(dite("v1.0.0-rc.1", nullptr, "1.0.0"));
	CHECK(!strcmp(mh_vh_installee(nullptr, "1.0.0", 1799571600), "1.0.0"));
}

static void tirage(void)
{
	/* Valeur gardée : changer le calcul changerait le tour de tous les hubs. calculée à part (SHA-256, huit premiers octets). */
	CHECK(mh_vh_tirage(HUB, "v1.0.1") == 412);
	int n10 = 0, n50 = 0, memes = 0;
	for (int i = 0; i < 10000; i++) {
		char h[32];
		snprintf(h, sizeof h, "hub-%d", i);
		unsigned a = mh_vh_tirage(h, "v1.0.1"), b = mh_vh_tirage(h, "v1.0.2");
		CHECK(a < 10000);
		n10 += a < 1000;
		n50 += a < 5000;
		memes += a < 1000 && b < 1000;
	}
	CHECK(n10 > 850 && n10 < 1150);
	CHECK(n50 > 4750 && n50 < 5250);
	/* Tirage impossible : au dernier palier, jamais en avance. */
	char trop[200];
	memset(trop, 'a', sizeof trop - 1);
	trop[sizeof trop - 1] = '\0';
	CHECK(mh_vh_tirage(trop, "v1.0.1") == 9999);
	CHECK(memes > 50 && memes < 160); /* autres hubs à la version suivante : environ 1 % */
}

static void etalement(void)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "normale", "disponible"), nullptr);
	const char *tot = hub_tire("v1.0.1", 0, 1000), *milieu = hub_tire("v1.0.1", 1000, 5000), *tard = hub_tire("v1.0.1", 5000, 10000);
	CHECK(vaut(r, tot, false, nullptr, T0, "disponible", "v1.0.1", "v1.0.1"));
	/* Avant son tour : ni bandeau, ni « à jour ». */
	CHECK(vaut(r, milieu, false, nullptr, T0, "non_annoncee", NON, NON));
	CHECK(vaut(r, tard, false, nullptr, T0, "non_annoncee", NON, NON));
	json_t *vues = json_pack("[s]", "v1.0.1");
	json_t *d = mh_vh_decider(r, tard, false, vues, T0); /* « Rechercher » la montre, sans bandeau */
	const json_t *v = json_object_get(d, "version");
	CHECK(est(d, "disponible", "v1.0.1", NON) && json_is_false(json_object_get(v, "announced")) &&
	      !strcmp(txt(v, "due_at"), "2027-01-17T09:00:00Z"));
	json_decref(d);
	json_decref(vues);
	/* Une version plus haute annoncée remplace celle que la dernière recherche avait trouvée. */
	json_t *deux = releve("2027-01-10T09:00:00Z", entree("v1.0.2", "securite", "disponible"), entree("v1.0.1", "normale", "disponible"));
	vues = json_pack("[s]", "v1.0.1");
	CHECK(vaut(deux, tard, false, vues, T0, "disponible", "v1.0.2", "v1.0.2"));
	json_decref(vues);
	json_decref(deux);
	struct {
		int64_t t;
		const char *lu;
	} J3 = {T0 + 3 * JOUR, "2027-01-13T09:00:00Z"}, J7 = {T0 + 7 * JOUR, "2027-01-17T09:00:00Z"};
	json_object_set_new(r, "checked_at", json_string(J3.lu));
	CHECK(vaut(r, milieu, false, nullptr, J3.t - 1, "non_annoncee", NON, NON));
	CHECK(vaut(r, milieu, false, nullptr, J3.t, "disponible", "v1.0.1", "v1.0.1"));
	CHECK(vaut(r, tard, false, nullptr, J3.t, "non_annoncee", NON, NON));
	json_object_set_new(r, "checked_at", json_string(J7.lu));
	CHECK(vaut(r, tard, false, nullptr, J7.t, "disponible", "v1.0.1", "v1.0.1"));
	/* Date de publication à venir : pas annoncée, même au premier palier. */
	json_object_set_new(r, "checked_at", json_string("2027-01-10T08:00:00Z"));
	CHECK(vaut(r, tot, false, nullptr, T0 - 3600, "non_annoncee", NON, NON));
	/* L'étalement est celui de la version. */
	json_object_set_new(r, "checked_at", json_string("2027-01-10T09:00:00Z"));
	json_t *e = json_array_get(json_object_get(r, "items"), 0);
	json_object_set_new(e, "rollout", json_pack("[[ii]]", 0, 100));
	CHECK(vaut(r, tard, false, nullptr, T0, "disponible", "v1.0.1", "v1.0.1"));
	static const char *const FAUX[] = {"[]", "[[0,10]]", "[[0,200]]", "[[3,50],[0,100]]", "[[0,50],[1,20],[2,100]]", "[[0]]", "3",
					   "[[0,\"100\"]]", "[[-1,100]]", "[[366,100]]",
					   "[[0,1],[1,2],[2,3],[3,4],[4,5],[5,6],[6,7],[7,8],[8,9],[9,10],[10,100]]"};
	for (size_t k = 0; k < sizeof FAUX / sizeof *FAUX; k++) { /* illisible : 10, 50, 100 % */
		json_object_set_new(e, "rollout", json_loads(FAUX[k], JSON_DECODE_ANY, nullptr));
		CHECK(vaut(r, milieu, false, nullptr, T0, "non_annoncee", NON, NON));
		CHECK(vaut(r, tot, false, nullptr, T0, "disponible", "v1.0.1", "v1.0.1"));
	}
	json_decref(r);
}

static void gravite(void)
{
	const char *tard = hub_tire("v1.0.1", 9000, 10000);
	static const char *const G[][2] = {{"securite", "securite"}, {"defaut-grave", "defaut-grave"}};
	for (int k = 0; k < 2; k++) { /* rouge : tous, tout de suite */
		json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", G[k][0], "disponible"), nullptr);
		json_t *d = mh_vh_decider(r, tard, false, nullptr, T0);
		CHECK(est(d, "disponible", "v1.0.1", "v1.0.1") &&
		      !strcmp(txt(json_object_get(d, "banner"), "severity"), G[k][1]));
		json_decref(d);
		json_decref(r);
	}
	static const char *const INCONNUES[] = {"critique", "SECURITE", "", "securite "};
	for (int k = 0; k < 4; k++) { /* jamais devinée */
		json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", INCONNUES[k], "disponible"), nullptr);
		CHECK(vaut(r, tard, false, nullptr, T0, "non_annoncee", NON, NON));
		json_decref(r);
	}
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "normale", "disponible"), nullptr);
	json_object_del(json_array_get(json_object_get(r, "items"), 0), "severity");
	json_t *d = mh_vh_decider(r, hub_tire("v1.0.1", 0, 1000), false, nullptr, T0);
	CHECK(!strcmp(txt(json_object_get(d, "banner"), "severity"), "normale"));
	json_decref(d);
	json_decref(r);
	/* Une version ordinaire publiée après la correction de sécurité ne la cache pas. */
	r = releve("2027-01-10T09:00:00Z", entree("v1.0.2", "normale", "disponible"), entree("v1.0.1", "securite", "disponible"));
	d = mh_vh_decider(r, hub_tire("v1.0.2", 0, 1000), false, nullptr, T0);
	CHECK(est(d, "disponible", "v1.0.2", "v1.0.2") && !strcmp(txt(json_object_get(d, "banner"), "severity"), "securite"));
	json_decref(d);
	/* v1.0.2 pas encore à son tour : v1.0.1 est annoncée. */
	CHECK(vaut(r, hub_tire("v1.0.2", 5000, 10000), false, nullptr, T0, "disponible", "v1.0.1", "v1.0.1"));
	/* Correction déjà installée : la suite redevient ordinaire. */
	json_object_set_new(json_array_get(json_object_get(r, "items"), 1), "state", json_string("installee"));
	d = mh_vh_decider(r, hub_tire("v1.0.2", 0, 1000), false, nullptr, T0);
	CHECK(!strcmp(txt(json_object_get(d, "banner"), "severity"), "normale"));
	json_decref(d);
	json_decref(r);
}

/* Gravité du bandeau de `annoncee` (normale, premier palier) quand `autre` est aussi dans le relevé. */
static bool heritee(const char *annoncee, json_t *autre, const char *attendue)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree(annoncee, "normale", "disponible"), autre);
	json_t *d = mh_vh_decider(r, hub_tire(annoncee, 0, 1000), false, nullptr, T0);
	bool ok = est(d, "disponible", annoncee, annoncee) && !strcmp(txt(json_object_get(d, "banner"), "severity"), attendue) &&
		  !strcmp(txt(json_object_get(d, "version"), "severity"), attendue);
	json_decref(d);
	json_decref(r);
	return ok;
}

static void gravite_heritee(void)
{
	json_t *susp = entree("v1.0.1", "securite", "disponible");
	json_object_set_new(susp, "suspended", json_true());
	CHECK(heritee("v1.0.2", entree("v1.0.1", "securite", "inconnue"), "securite"));
	CHECK(heritee("v1.0.2", susp, "normale"));
	CHECK(heritee("v1.0.2", entree("v1.0.2-rc.1", "securite", "disponible"), "normale"));
	/* Une version plus haute que celle annoncée n'est pas apportée par elle. */
	CHECK(heritee("v1.0.2", entree("v1.0.3", "securite", "inconnue"), "normale"));
	/* Hub très en retard : la correction de sécurité reste vue derrière 20 candidates et 23 versions. */
	json_t *r = releve("2027-01-10T09:00:00Z", nullptr, nullptr), *items = json_object_get(r, "items");
	char tag[24];
	for (int i = 20; i > 0; i--) {
		snprintf(tag, sizeof tag, "v1.1.0-rc.%d", i);
		json_array_append_new(items, entree(tag, "normale", "disponible"));
	}
	for (int i = 24; i > 1; i--) {
		snprintf(tag, sizeof tag, "v1.0.%d", i);
		json_array_append_new(items, entree(tag, "normale", "disponible"));
	}
	json_array_append_new(items, entree("v1.0.1", "securite", "disponible"));
	json_t *d = mh_vh_decider(r, hub_tire("v1.0.24", 0, 1000), false, nullptr, T0);
	CHECK(est(d, "disponible", "v1.0.24", "v1.0.24") && !strcmp(txt(json_object_get(d, "banner"), "severity"), "securite") &&
	      json_integer_value(json_object_get(d, "hidden_candidates")) == 20);
	json_decref(d);
	json_decref(r);
}

/* Numéro plus bas étiqueté plus tard : pas une mise à jour, même grave ou trouvée par une recherche. */
static void numero_plus_bas(void)
{
	json_t *vues = json_pack("[s]", "v1.0.5");
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.1.0", "normale", "installee"), entree("v1.0.5", "securite", "disponible"));
	CHECK(vaut(r, HUB, false, vues, T0, "a_jour", NON, NON));
	json_array_remove(json_object_get(r, "items"), 0); /* version installée retirée de la liste : son étiquette suffit */
	json_object_set_new(r, "installed_tag", json_string("v1.1.0"));
	CHECK(vaut(r, HUB, false, vues, T0, "a_jour", NON, NON));
	json_object_set_new(json_array_get(json_object_get(r, "items"), 0), "state", json_string("divergente"));
	CHECK(vaut(r, HUB, false, nullptr, T0, "a_jour", NON, NON));
	json_object_set_new(json_array_get(json_object_get(r, "items"), 0), "tag", json_string("v1.1.0-rc.2"));
	json_t *d = mh_vh_decider(r, HUB, false, nullptr, T0);
	CHECK(json_integer_value(json_object_get(d, "hidden_candidates")) == 0);
	json_decref(d);
	json_decref(r);
	json_decref(vues);
}

/* Code local modifié : rien d'installable, mais une correction grave qui manque est dite. */
static void a_reprendre_a_la_main(void)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.9", "normale", "divergente"), entree("v1.0.1", "normale", "installee"));
	const char *tot = hub_tire("v1.0.9", 0, 1000), *tard = hub_tire("v1.0.9", 5000, 10000);
	CHECK(vaut(r, tot, false, nullptr, T0, "divergente", NON, NON));
	json_array_append_new(json_object_get(r, "items"), entree("v1.0.8", "defaut-grave", "divergente"));
	json_t *d = mh_vh_decider(r, tot, false, nullptr, T0); /* la 1.0.9 contient la correction de la 1.0.8 */
	const json_t *b = json_object_get(d, "banner"), *m = json_object_get(d, "manual");
	CHECK(est(d, "divergente", NON, "v1.0.9") && json_is_true(json_object_get(b, "manual")) &&
	      !strcmp(txt(b, "severity"), "defaut-grave") && !strcmp(txt(m, "tag"), "v1.0.9") &&
	      !strcmp(txt(m, "severity"), "defaut-grave") && !strcmp(txt(m, "published_at"), "2027-01-10T09:00:00Z"));
	json_decref(d);
	CHECK(vaut(r, tard, false, nullptr, T0, "divergente", NON, "v1.0.8")); /* 1.0.9 pas encore à son tour */
	/* Une version installable l'emporte : bandeau ordinaire, avec bouton. */
	json_array_append_new(json_object_get(r, "items"), entree("v1.0.7", "securite", "disponible"));
	d = mh_vh_decider(r, tot, false, nullptr, T0);
	CHECK(est(d, "disponible", "v1.0.7", "v1.0.7") && json_is_null(json_object_get(d, "manual")) &&
	      json_is_false(json_object_get(json_object_get(d, "banner"), "manual")));
	json_decref(d);
	json_decref(r);
}

static void suspendue(void)
{
	json_t *vues = json_pack("[s]", "v1.0.1");
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "securite", "disponible"), nullptr);
	json_t *e = json_array_get(json_object_get(r, "items"), 0);
	static const char *const S[] = {"true", "\"false\"", "0", "null"};
	for (int k = 0; k < 4; k++) { /* même rouge, même déjà trouvée par une recherche ; tout sauf « false » suspend */
		json_object_set_new(e, "suspended", json_loads(S[k], JSON_DECODE_ANY, nullptr));
		CHECK(vaut(r, HUB, false, vues, T0, "aucune_proposee", NON, NON));
	}
	json_object_set_new(r, "installed_tag", json_string("v1.0.1"));
	json_object_set_new(e, "state", json_string("installee"));
	json_t *d = mh_vh_decider(r, HUB, false, nullptr, T0);
	CHECK(json_is_true(json_object_get(d, "installed_suspended")));
	json_decref(d);
	json_decref(r);
	/* La version d'avant reste proposée. */
	r = releve("2027-01-10T09:00:00Z", entree("v1.0.2", "normale", "disponible"), entree("v1.0.1", "securite", "disponible"));
	json_object_set_new(json_array_get(json_object_get(r, "items"), 0), "suspended", json_true());
	CHECK(vaut(r, HUB, false, nullptr, T0, "disponible", "v1.0.1", "v1.0.1"));
	json_decref(r);
	json_decref(vues);
}

static void candidates(void)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.1.0-rc.1", "securite", "disponible"), entree("v1.0.0", "normale", "installee"));
	json_t *vues = json_pack("[s]", "v1.1.0-rc.1");
	json_t *d = mh_vh_decider(r, HUB, false, vues, T0); /* même demandée par « Rechercher » : écartée, mais comptée */
	CHECK(est(d, "a_jour", NON, NON) && json_integer_value(json_object_get(d, "hidden_candidates")) == 1);
	json_decref(d);
	CHECK(vaut(r, HUB, true, nullptr, T0, "disponible", "v1.1.0-rc.1", "v1.1.0-rc.1"));
	json_t *deja = releve("2027-01-10T09:00:00Z", entree("v1.0.0", "normale", "installee"), entree("v1.0.0-rc.1", "normale", "installee"));
	d = mh_vh_decider(deja, HUB, false, nullptr, T0); /* candidate déjà dépassée ici : rien n'est écarté */
	CHECK(est(d, "a_jour", NON, NON) && json_integer_value(json_object_get(d, "hidden_candidates")) == 0);
	json_decref(d);
	json_decref(deja);
	json_object_set_new(r, "installed_tag", json_string("v1.0.0-rc.3"));
	CHECK(vaut(r, HUB, false, nullptr, T0, "disponible", "v1.1.0-rc.1", "v1.1.0-rc.1"));
	json_object_set_new(r, "installed_tag", json_string("v1.0.0"));
	CHECK(vaut(r, HUB, false, nullptr, T0, "a_jour", NON, NON));
	json_object_set_new(r, "installed_tag", json_string("n'importe quoi"));
	CHECK(vaut(r, HUB, false, nullptr, T0, "a_jour", NON, NON));
	json_array_remove(json_object_get(r, "items"), 1);
	CHECK(vaut(r, HUB, false, nullptr, T0, "aucune_proposee", NON, NON));
	json_decref(vues);
	json_decref(r);
}

static void jamais_a_jour_sans_verification(void)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "securite", "installee"), nullptr);
	CHECK(vaut(r, HUB, false, nullptr, T0, "a_jour", NON, NON));
	CHECK(vaut(r, HUB, false, nullptr, T0 + MH_VH_PERIME_S, "a_jour", NON, NON));
	CHECK(!strcmp(raison(r, T0 + MH_VH_PERIME_S + 1), "stale"));
	CHECK(!strcmp(raison(r, T0 - MH_VH_PERIME_S - 1), "stale")); /* horloge fausse */
	json_object_set_new(r, "ok", json_false());
	CHECK(!strcmp(raison(r, T0), "failed"));
	/* Lecture ratée : la date de la dernière réussite reste rendue. */
	json_t *d = mh_vh_decider(r, HUB, false, nullptr, T0);
	CHECK(!strcmp(txt(d, "checked_at"), "2027-01-10T09:00:00Z"));
	json_decref(d);
	json_object_set_new(r, "ok", json_true());
	json_object_set_new(r, "checked_at", json_string("hier"));
	CHECK(!strcmp(raison(r, T0), "failed"));
	json_object_set_new(r, "checked_at", json_string("2027-01-10T09:00:00Z"));
	json_object_set_new(r, "ignored", json_integer(1));
	CHECK(!strcmp(raison(r, T0), "partial"));
	json_object_set_new(r, "ignored", json_integer(0));
	json_object_set_new(r, "unfinished", json_true());
	CHECK(!strcmp(raison(r, T0), "unfinished"));
	json_object_del(r, "unfinished"); /* clé absente : on ne sait pas, donc pas « fini » */
	CHECK(!strcmp(raison(r, T0), "unfinished"));
	json_object_set_new(r, "unfinished", json_false());
	json_t *e = json_array_get(json_object_get(r, "items"), 0);
	json_object_set_new(e, "state", json_string("autre"));
	CHECK(!strcmp(raison(r, T0), "history"));
	json_object_set_new(e, "state", json_string("divergente"));
	CHECK(vaut(r, HUB, false, nullptr, T0, "divergente", NON, "v1.0.1"));
	json_array_append_new(json_object_get(r, "items"), json_string("x"));
	CHECK(!strcmp(raison(r, T0), "partial"));
	json_object_set_new(r, "v", json_integer(2));
	CHECK(!strcmp(raison(r, T0), "no_report"));
	CHECK(!strcmp(raison(nullptr, T0), "no_report"));
	json_decref(r);
	r = releve("2027-01-10T09:00:00Z", nullptr, nullptr);
	CHECK(vaut(r, HUB, false, nullptr, T0, "aucune_publiee", NON, NON));
	json_decref(r);
	/* Lecture ratée ou ancienne : une faille déjà connue reste annoncée, l'état dit ce qu'il en est. */
	r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "securite", "disponible"), nullptr);
	CHECK(vaut(r, HUB, false, nullptr, T0 + JOUR, "non_verifiable", "v1.0.1", "v1.0.1"));
	json_decref(r);
}

static void resume_nettoye(void)
{
	json_t *r = releve("2027-01-10T09:00:00Z", entree("v1.0.1", "securite", "disponible"), nullptr);
	json_t *e = json_array_get(json_object_get(r, "items"), 0);
	char long_[1300] = "";
	for (int k = 0; k < 400; k++)
		strcat(long_, "é");
	json_object_set_new(e, "fr", json_string("a\x01\u202e<b>\u200bé\u2028"));
	json_object_set_new(e, "en", json_string(long_));
	json_t *d = mh_vh_decider(r, HUB, false, nullptr, T0);
	const json_t *b = json_object_get(d, "banner");
	CHECK(!strcmp(txt(b, "fr"), "a<b>é"));
	CHECK(strlen(txt(b, "en")) == 600);
	json_decref(d);
	json_object_set_new(e, "fr", json_integer(3));
	json_object_set_new(e, "en", json_string("\x02"));
	d = mh_vh_decider(r, HUB, false, nullptr, T0);
	b = json_object_get(d, "banner");
	CHECK(json_is_null(json_object_get(b, "fr")) && json_is_null(json_object_get(b, "en")));
	json_decref(d);
	json_decref(r);
}

int main(void)
{
	etiquettes();
	installee();
	tirage();
	etalement();
	gravite();
	gravite_heritee();
	numero_plus_bas();
	a_reprendre_a_la_main();
	suspendue();
	candidates();
	jamais_a_jour_sans_verification();
	resume_nettoye();
	printf("test_versions_hub : %d contrôles, %d échec(s)\n", checks, failures);
	return failures ? 1 : 0;
}
