/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne du hub, moteur des dossiers (src/interne_regles.c, src/interne_dossiers.c) :
 *  - la table : une ligne par sorte, chacune se retrouve elle-même, la plus précise gagne, une sorte
 *    inconnue reste seule ;
 *  - chaque règle de rangement, avec ses bornes exactes, d'un côté et de l'autre : un essai par règle, qui
 *    échoue si on la retire ;
 *  - réseaux de 1, 2, 4, 5, 10 et 300 bases ; 10 000 alertes de sécurité ;
 *  - l'ordre des dossiers, « déjà vu », la limite de 20 par famille ; mémoire refusée ;
 *  - 100 000 tirages au hasard (ou le nombre donné en argument) : tests/interne_invariants.h, et la même
 *    réponse quand les alertes arrivent dans un autre ordre.
 * Lancé par make check-interne (ASan/UBSan) et make valgrind-interne.
 */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "interne_dossiers.h"
#include "interne_invariants.h"

#include "mh_common.h"

static int failures, checks;

#define CHECK(cond)                                                                        \
	do {                                                                               \
		checks++;                                                                  \
		if (!(cond)) {                                                             \
			failures++;                                                        \
			fprintf(stderr, "%s:%d: échec : %s\n", __FILE__, __LINE__, #cond); \
		}                                                                          \
	} while (0)

/* ---- une scène : des alertes, des bases, et la réponse ---- */

enum { MAX = 700 };

typedef struct {
	mh_interne_alerte a[MAX];
	mh_interne_base b[MAX];
	char cles[MAX][64], noms[MAX][16];
	json_t *j[MAX];
	size_t n, nb;
	mh_interne_hub h;
	mh_interne_dossiers d;
} scene;

static scene S;

static void neuve(uint32_t suivies)
{
	for (size_t i = 0; i < S.n; i++)
		json_decref(S.j[i]);
	mh_interne_dossiers_free(&S.d);
	memset(&S, 0, sizeof S);
	S.h = (mh_interne_hub){.bases_suivies = suivies, .demarre_s = 800000};
}

/* Alerte ouverte depuis `age` ; « * » dans la clé : le nom de la base. Rend son numéro. */
static int64_t al(const char *cle, const char *base, int64_t age)
{
	size_t i = S.n++;
	size_t l = strlen(cle);
	snprintf(S.cles[i], sizeof S.cles[i], "%.*s%s", (int)(l - (cle[l - 1] == '*')), cle, cle[l - 1] == '*' ? base : "");
	if (base)
		snprintf(S.noms[i], sizeof S.noms[i], "%s", base);
	S.a[i] = (mh_interne_alerte){.id = (int64_t)i + 1, .cle = S.cles[i], .niveau = "warning",
				     .base = base ? S.noms[i] : nullptr, .ouverte_s = age, .fermee_s = MH_ITN_ABSENT};
	return S.a[i].id;
}

static int64_t fermee(const char *cle, const char *base, int64_t age, int64_t fin)
{
	int64_t id = al(cle, base, age);
	S.a[id - 1].fermee_s = fin;
	return id;
}

static mh_interne_alerte *no(int64_t id)
{
	return &S.a[id - 1];
}

/* Panne commune : bases nommées, séparées par des espaces ; mesurée par le hub, ou dite par des Stations. */
static int64_t commune(const char *cle, int64_t age, const char *noms, bool hub)
{
	int64_t id = al(cle, nullptr, age);
	json_t *l = json_array();
	for (const char *p = noms; *p;) {
		size_t k = strcspn(p, " ");
		json_array_append_new(l, json_stringn(p, k));
		p += k + (p[k] == ' ');
	}
	S.j[id - 1] = json_pack("{s:o, s:[s]}", "mountpoints", l, "sources", hub ? "hub" : "stations");
	no(id)->donnees = S.j[id - 1];
	return id;
}

static mh_interne_base *base(const char *nom, mh_interne_etat etat, int64_t vue_s)
{
	S.b[S.nb] = (mh_interne_base){.nom = nom, .etat = etat, .vue_s = vue_s};
	return &S.b[S.nb++];
}

/* Range, et vérifie ce qui doit toujours être vrai. */
static void ranger(void)
{
	mh_interne_dossiers_free(&S.d);
	CHECK(mh_interne_ranger(S.a, S.n, S.b, S.nb, &S.h, &S.d) == 0);
	const char *faute = inv_controler(S.a, S.n, &S.h, &S.d);
	if (faute)
		fprintf(stderr, "toujours vrai : %s\n", faute);
	CHECK(!faute);
}

static const mh_interne_dossier *du(int64_t id)
{
	for (size_t i = 0; i < S.d.n; i++)
		for (size_t k = 0; k < S.d.v[i].n_alertes; k++)
			if (S.a[S.d.v[i].alertes[k]].id == id)
				return &S.d.v[i];
	return nullptr;
}

static bool ensemble(int64_t x, int64_t y)
{
	return du(x) && du(x) == du(y);
}

static bool rien(int64_t id)
{
	for (size_t i = 0; i < S.d.n_rien; i++)
		if (S.a[S.d.rien[i]].id == id)
			return true;
	return false;
}

/* ---- la table ---- */

static void essai_table(void)
{
	size_t n;
	const mh_interne_regle *r = mh_interne_regles(&n);
	size_t familles[MH_ITN_FAMILLES] = {0};
	CHECK(n > 70);
	for (size_t i = 0; i < n; i++) {
		char cle[80];
		size_t l = strlen(r[i].forme);
		bool etoile = r[i].forme[l - 1] == '*';
		snprintf(cle, sizeof cle, "%.*s%s", (int)(l - etoile), r[i].forme, etoile ? "ESSAI" : "");
		CHECK(mh_interne_regle_de(cle) == &r[i]);
		CHECK(mh_interne_regle_connue(&r[i]));
		CHECK(r[i].famille < MH_ITN_F_AUTRE && r[i].lien < MH_ITN_LIENS && r[i].classe < MH_ITN_CLASSES);
		familles[r[i].famille]++;
		if (r[i].jumelle)
			CHECK(mh_interne_regle_connue(mh_interne_regle_de(r[i].jumelle)));
		if (r[i].lien == MH_ITN_L_JOURNAL)
			CHECK(r[i].vie == MH_ITN_V_JOURNAL);
		if (r[i].perime == MH_ITN_P_RETABLIE || r[i].perime == MH_ITN_P_POSITION)
			CHECK(r[i].vie == MH_ITN_V_RESTE);
		/* Sans rien après « x: », ce n'est pas cette sorte. */
		if (etoile) {
			cle[l - 1] = '\0';
			CHECK(mh_interne_regle_de(cle) != &r[i]);
		}
	}
	for (int f = 0; f < MH_ITN_F_AUTRE; f++)
		CHECK(familles[f] > 0);
	static const char *const INCONNUES[] = {"", ":", "*", "base", "base:silent", "base:silent:", "caster:down:x", "caster:dow",
						"nouveaute:x", "Base:silent:X", "fleet:", "fleet:positions", "fleet:flux."};
	for (size_t i = 0; i < sizeof INCONNUES / sizeof *INCONNUES; i++) {
		CHECK(!mh_interne_regle_connue(mh_interne_regle_de(INCONNUES[i])));
		CHECK(mh_interne_regle_de(INCONNUES[i])->famille == MH_ITN_F_AUTRE);
	}
	const mh_interne_regle *s = mh_interne_regle_de("securite:sorte-a-venir:x");
	CHECK(!mh_interne_regle_connue(s) && s->famille == MH_ITN_F_SECURITE && s->lien == MH_ITN_L_SECURITE);
	/* La plus précise gagne. */
	CHECK(!strcmp(mh_interne_regle_de("fleet:flux.latency")->forme, "fleet:flux.latency"));
	CHECK(!strcmp(mh_interne_regle_de("fleet:flux.latency2")->forme, "fleet:flux.*"));
	CHECK(!strcmp(mh_interne_regle_de("host:container:qcx")->forme, "host:container:*"));
	CHECK(!strcmp(mh_interne_regle_de("ppp:silent:X")->forme, "ppp:silent:*"));

	const mh_interne_regle *inc = mh_interne_regle_de("nouveaute:x");
	CHECK(mh_interne_classe_de(inc, MH_ITN_N_CRITICAL) == MH_ITN_C_RISQUE);
	CHECK(mh_interne_classe_de(inc, MH_ITN_N_WARNING) == MH_ITN_C_DEGRADE);
	CHECK(mh_interne_classe_de(inc, MH_ITN_N_INFO) == MH_ITN_C_ADMIN);
	const mh_interne_regle *so = mh_interne_regle_de("service:probe:near");
	CHECK(mh_interne_classe_de(so, MH_ITN_N_CRITICAL) == MH_ITN_C_ROVERS);
	CHECK(mh_interne_classe_de(so, MH_ITN_N_WARNING) == MH_ITN_C_DEGRADE);
	CHECK(mh_interne_niveau_de("critical") == MH_ITN_N_CRITICAL && mh_interne_niveau_de("info") == MH_ITN_N_INFO);
	CHECK(mh_interne_niveau_de("warning") == MH_ITN_N_WARNING && mh_interne_niveau_de("") == MH_ITN_N_WARNING);

	CHECK(mh_interne_etat_de("validation") == MH_ITN_E_VALIDATION && mh_interne_etat_de("active") == MH_ITN_E_ACTIVE);
	CHECK(mh_interne_etat_de("degraded") == MH_ITN_E_DEGRADEE && mh_interne_etat_de("quarantine") == MH_ITN_E_QUARANTAINE);
	CHECK(mh_interne_etat_de("archived") == MH_ITN_E_ARCHIVEE);
	CHECK(mh_interne_etat_de("autre") == MH_ITN_E_INCONNU && mh_interne_etat_de(nullptr) == MH_ITN_E_INCONNU);
	/* Codes : tous là, tous différents, « ? » hors bornes. */
#define CODES(nb, fonction, type)                                                                    \
	for (int i = 0; i < (nb); i++)                                                               \
		for (int k = 0; k <= i; k++)                                                         \
			CHECK(fonction((type)i)[0] != '?' &&                                         \
			      (i == k || strcmp(fonction((type)i), fonction((type)k)) != 0));        \
	CHECK(!strcmp(fonction((type)(nb)), "?") && !strcmp(fonction((type)-1), "?"))
	CODES(MH_ITN_FAMILLES, mh_interne_famille_str, mh_interne_famille);
	CODES(MH_ITN_CLASSES, mh_interne_classe_str, mh_interne_classe);
	CODES(MH_ITN_NIVEAUX, mh_interne_niveau_str, mh_interne_niveau);
	CODES(MH_ITN_SORTES, mh_interne_sorte_str, mh_interne_sorte);
	CODES(MH_ITN_DEVANTS, mh_interne_devant_str, mh_interne_devant);
}

/* ---- chaque règle, et ses bornes ---- */

static void essai_vide(void)
{
	neuve(0);
	ranger();
	CHECK(S.d.n == 0 && S.d.n_rien == 0 && S.d.proches == 0);
	neuve(1);
	int64_t x = al("base:silent:*", "A", 90);
	ranger();
	CHECK(S.d.n == 1 && S.d.n_ouverts == 1 && du(x)->sorte == MH_ITN_S_SIMPLE && du(x)->classe == MH_ITN_C_ROVERS);
	CHECK(du(x)->n_bases == 1 && !strcmp(du(x)->bases[0], "A") && du(x)->devant == MH_ITN_D_DERNIER);
	CHECK(du(x)->depuis_s == 90 + 60 && !du(x)->vu && du(x)->montre);
	/* Ce que le hub attend avant d'ouvrir chaque alerte : la panne dure depuis plus longtemps qu'elle. */
	static const struct {
		const char *cle;
		int64_t attente;
	} T[] = {{"qc:unreachable:*", 60}, {"watch:silent:*", 600}, {"regle:muette:*", 1800}, {"qc:latency:*", 0},
		 {"ppp:silent:*", 1800}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		neuve(1);
		x = al(T[i].cle, "A", 90);
		ranger();
		CHECK(du(x)->depuis_s == 90 + T[i].attente);
	}
}

static void essai_rien_a_faire(void)
{
	static const struct {
		const char *cle;
		mh_interne_etat etat;
		bool rien;
	} T[] = {{"base:state:*", MH_ITN_E_ACTIVE, true},	   {"network:adopt:*", MH_ITN_E_INCONNU, true},
		 {"watch:action:*", MH_ITN_E_ACTIVE, true},	   {"watch:action:*", MH_ITN_E_DEGRADEE, false},
		 {"watch:action:*", MH_ITN_E_QUARANTAINE, false},  {"watch:action:*", MH_ITN_E_INCONNU, false},
		 {"base:register:*", MH_ITN_E_VALIDATION, false},  {"base:register:*", MH_ITN_E_ACTIVE, true},
		 {"base:register:*", MH_ITN_E_ARCHIVEE, true},	   {"base:register:*", MH_ITN_E_INCONNU, false},
		 {"pairing-auto:*", MH_ITN_E_VALIDATION, false},   {"pairing-auto:*", MH_ITN_E_ACTIVE, true},
		 {"base:silent:*", MH_ITN_E_ACTIVE, false},	   {"decipede:tilt:*", MH_ITN_E_ACTIVE, false}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		neuve(4);
		int64_t x = al(T[i].cle, "A", 90000);
		base("A", T[i].etat, 5);
		ranger();
		CHECK(rien(x) == T[i].rien && !!du(x) != T[i].rien);
	}
	/* Base inconnue du hub : au moindre doute, un dossier. */
	neuve(4);
	int64_t x = al("base:register:*", "A", 90000);
	ranger();
	CHECK(du(x));
	/* Antenne inclinée : position bonne, depuis une heure, et aucune autre alerte de position. */
	for (int k = 0; k < 4; k++) {
		neuve(4);
		x = al("decipede:tilt:*", "A", k == 1 ? MH_ITN_POSITION_S - 1 : MH_ITN_POSITION_S);
		base("A", MH_ITN_E_ACTIVE, 5)->position_bonne = k != 2;
		int64_t y = k == 3 ? al("watch:declared:*", "A", 100) : 0;
		ranger();
		CHECK(rien(x) == (k == 0));
		CHECK(!y || ensemble(x, y));
	}
}

static void essai_securite(void)
{
	neuve(4);
	int64_t x = al("securite:connexion:ip:*", "A", 500), y = al("securite:leurre:*", nullptr, 400);
	int64_t z = al("securite:sorte-a-venir:x", nullptr, 3), b = al("qc:latency:*", "A", 300);
	no(y)->niveau = "critical";
	ranger();
	/* Une alerte de sécurité qui nomme une base n'entraîne pas les alertes de cette base. */
	CHECK(S.d.n == 2 && ensemble(x, y) && ensemble(x, z) && !ensemble(x, b));
	CHECK(du(x)->sorte == MH_ITN_S_SECURITE && du(x)->classe == MH_ITN_C_RISQUE && du(x)->niveau == MH_ITN_N_CRITICAL);
}

static void essai_dix_mille(void)
{
	enum { N = 10000 };
	static char cles[N][64];
	static mh_interne_alerte a[N];
	for (size_t i = 0; i < N; i++) {
		snprintf(cles[i], sizeof cles[i], "securite:connexion:ip:2001:db8:%zx::/64", i);
		a[i] = (mh_interne_alerte){.id = (int64_t)i + 1, .cle = cles[i], .niveau = "warning", .ouverte_s = (int64_t)(i % 977),
					   .fermee_s = MH_ITN_ABSENT};
	}
	mh_interne_hub h = {.bases_suivies = 5, .demarre_s = MH_ITN_ABSENT};
	mh_interne_dossiers d;
	CHECK(mh_interne_ranger(a, N, nullptr, 0, &h, &d) == 0);
	CHECK(d.n == 1 && d.v[0].n_alertes == N && d.v[0].n_non_vues == N && !inv_controler(a, N, &h, &d));
	mh_interne_dossiers_free(&d);
	/* Dix mille bases différentes : autant de dossiers, vingt montrés, en un temps d'affichage. */
	for (size_t i = 0; i < N; i++) {
		snprintf(cles[i], sizeof cles[i], "qc:latency:B%zu", i);
		a[i].base = cles[i] + 11;
	}
	struct timespec t0, t1;
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t0);
	CHECK(mh_interne_ranger(a, N, nullptr, 0, &h, &d) == 0);
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t1);
	CHECK(d.n == N && d.autres[MH_ITN_F_FLUX] == N - 20 && !inv_controler(a, N, &h, &d));
	mh_interne_dossiers_free(&d);
	printf("10 000 bases en alerte : %" PRId64 " ms de calcul\n",
	       (int64_t)(t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
}

static void essai_inconnue(void)
{
	neuve(4);
	int64_t x = al("nouveaute:x", "A", 100), y = al("nouveaute:y", "A", 100), z = al("base:silent:*", "A", 100);
	int64_t v = al("nouveaute:v", nullptr, 100);
	no(v)->niveau = "critical";
	ranger();
	CHECK(S.d.n == 4 && du(x)->sorte == MH_ITN_S_INCONNUE && du(y)->n_alertes == 1 && !ensemble(x, z));
	CHECK(du(v)->classe == MH_ITN_C_RISQUE && du(x)->classe == MH_ITN_C_DEGRADE && du(x)->famille == MH_ITN_F_AUTRE);
}

static void essai_caster(void)
{
	/* Caster perdu il y a 1000 s. A tombe avec lui, B à la borne, C une seconde avant la borne, D bien avant. */
	neuve(10);
	int64_t c = al("caster:down", nullptr, 1000);
	int64_t a = al("base:silent:*", "A", 950), b = al("base:silent:*", "B", 1000), d = al("base:silent:*", "D", 9000);
	int64_t cc = al("base:silent:*", "C", 1001), w = al("watch:silent:*", "A", 400);
	int64_t hs = commune("fleet:hub.silent", 940, "A B C D", true), co = al("host:container:caster", nullptr, 990);
	int64_t so = al("service:probe:near", nullptr, 900), so2 = al("service:probe:x", nullptr, 1061);
	int64_t pu = al("ssr:publish", nullptr, 1060), vb = al("vbs:probe:silent:*", "V", 500);
	int64_t sc = al("qc:score:*", "A", 300), pp = al("ppp:silent:*", "A", 10), po = al("watch:moved:*", "A", 100);
	int64_t bs = commune("bases:silence", 940, "A B", true);
	int64_t av = al("qc:score:*", "A", 1100);
	ranger();
	CHECK(du(c)->sorte == MH_ITN_S_CASTER && du(c)->classe == MH_ITN_C_ROVERS);
	CHECK(ensemble(c, a) && ensemble(c, b) && ensemble(c, w) && !ensemble(c, cc) && !ensemble(c, d) && !ensemble(cc, d));
	CHECK(ensemble(c, bs));
	CHECK(ensemble(c, hs) && ensemble(c, co) && ensemble(c, so) && !ensemble(c, so2) && ensemble(c, pu) && ensemble(c, vb));
	/* Ce qui suit la chute de A est une suite ; sa position et un défaut d'avant n'en sont pas. */
	CHECK(ensemble(c, sc) && ensemble(c, pp) && !ensemble(c, po) && !ensemble(c, av));
	/* La dernière présence au caster, si elle est d'avant l'alerte, dit quand la base est tombée. */
	neuve(10);
	c = al("caster:down", nullptr, 1000);
	a = al("watch:silent:*", "A", 300);
	b = al("base:silent:*", "B", 300);
	base("A", MH_ITN_E_ACTIVE, 5000);
	base("B", MH_ITN_E_ACTIVE, 1060);
	ranger();
	CHECK(!ensemble(c, a) && ensemble(c, b));
	/* Coupure finie : elle garde les bases tombées pendant, pas avant, ni après, ni celle encore muette. */
	neuve(10);
	c = fermee("caster:down", nullptr, 5000, 4000);
	a = fermee("base:silent:*", "A", 4900, 3990);
	b = fermee("base:silent:*", "B", 6000, 3990);
	d = fermee("base:silent:*", "D", 3939, 3900);
	int64_t e = fermee("base:silent:*", "E", 3940, 3900), f = al("base:silent:*", "F", 4900);
	S.h.bases_suivies = 300;
	ranger();
	CHECK(ensemble(c, a) && !ensemble(c, b) && !ensemble(c, d) && ensemble(c, e) && !ensemble(c, f));
	CHECK(du(c)->revenu && !du(f)->revenu && S.d.n_ouverts == 1);
	/* Bases muettes comptées par le hub : une suite du caster, même sans l'alerte de chaque base ; dites par
	 * les seules Stations, non. */
	neuve(10);
	c = al("caster:down", nullptr, 1000);
	hs = commune("fleet:hub.silent", 900, "A B", true);
	ranger();
	CHECK(ensemble(c, hs) && du(c)->n_bases == 2);
	neuve(10);
	c = al("caster:down", nullptr, 1000);
	hs = commune("fleet:hub.silent", 900, "A B", false);
	ranger();
	CHECK(!ensemble(c, hs) && du(hs)->sorte == MH_ITN_S_ANNONCE && du(hs)->classe == MH_ITN_C_DEGRADE);
}

static void essai_demarrage(void)
{
	/* Hub démarré il y a 599 s, puis 600 s : A 1 s après, B à 120 s, C à 121 s, D avant le démarrage. */
	for (int k = 0; k < 2; k++) {
		neuve(300);
		int64_t h = S.h.demarre_s = MH_ITN_DEMARRAGE_S - 1 + k;
		int64_t a = al("base:silent:*", "A", h), b = al("qc:unreachable:*", "B", h - 120), c = al("base:silent:*", "C", h - 121);
		int64_t d = al("base:silent:*", "D", h + 1), d2 = al("watch:silent:*", "D", h - 5), q = al("hub:qc_stalled", nullptr, h - 30);
		int64_t l = al("qc:latency:*", "L", h - 30), tr = al("hub:transform_stalled", nullptr, h - 60);
		ranger();
		CHECK(ensemble(a, b) == (k == 0) && ensemble(a, q) == (k == 0) && ensemble(a, tr) == (k == 0));
		CHECK((du(a)->sorte == MH_ITN_S_DEMARRAGE) == (k == 0));
		CHECK(du(a)->classe == (k == 0 ? MH_ITN_C_RISQUE : MH_ITN_C_ROVERS));
		CHECK(!ensemble(a, c) && !ensemble(a, d) && ensemble(d, d2) && !ensemble(a, l));
	}
	neuve(300);
	S.h.demarre_s = MH_ITN_ABSENT;
	int64_t a = al("base:silent:*", "A", 10), b = al("base:silent:*", "B", 10);
	ranger();
	CHECK(!ensemble(a, b));
}

/* k bases muettes sur `suivies`, la dernière `ecart` secondes après la première. */
static int64_t tombees(uint32_t suivies, int k, int64_t ecart)
{
	neuve(suivies);
	for (int i = 0; i < k; i++) {
		char nom[16];
		snprintf(nom, sizeof nom, "B%03d", i);
		al("base:silent:*", nom, 2000 - (i + 1 == k ? ecart : 0));
	}
	ranger();
	return 1;
}

static void essai_groupe(void)
{
	static const struct {
		uint32_t suivies;
		int k;
		int64_t ecart;
		bool groupe;
	} T[] = {{1, 1, 0, false},   {2, 2, 600, true},	  {2, 2, 601, false},	{4, 2, 600, true},  {5, 2, 600, true},
		 {5, 2, 601, false}, {5, 1, 0, false},	  {10, 3, 600, true},	{10, 2, 0, false},  {10, 3, 601, false},
		 {6, 2, 0, true},    {7, 2, 0, false},	  {300, 90, 600, true}, {300, 89, 0, false}, {300, 300, 5, true},
		 {0, 40, 0, false}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		tombees(T[i].suivies, T[i].k, T[i].ecart);
		size_t total = (size_t)T[i].k;
		if (T[i].groupe)
			CHECK(S.d.n == 1 && S.d.v[0].sorte == MH_ITN_S_GROUPE && S.d.v[0].n_bases == total && !S.d.proches);
		else if (T[i].ecart <= 600)
			CHECK(S.d.n == total && S.d.proches == (total > 1 ? total : 0) && (total < 2 || S.d.v[0].proche));
	}
	/* Deux pannes sans rapport de deux bases sur cinq, à plus de 10 minutes : deux dossiers. */
	neuve(5);
	int64_t a = al("base:silent:*", "A", 5000), b = al("base:silent:*", "B", 4399);
	ranger();
	CHECK(!ensemble(a, b) && S.d.proches == 0 && !du(a)->proche);
	/* Une base en attente, archivée, ou jamais vue n'entre pas dans la part ; et aucun rover ne la perd. */
	static const struct {
		mh_interne_etat etat;
		int64_t vue;
		bool compte;
	} E[] = {{MH_ITN_E_VALIDATION, 2060, false}, {MH_ITN_E_ARCHIVEE, 2060, false}, {MH_ITN_E_ACTIVE, MH_ITN_JAMAIS, false},
		 {MH_ITN_E_DEGRADEE, 2060, true},    {MH_ITN_E_QUARANTAINE, 2060, true}, {MH_ITN_E_INCONNU, 2060, true},
		 {MH_ITN_E_ACTIVE, MH_ITN_ABSENT, true}};
	for (size_t i = 0; i < sizeof E / sizeof *E; i++) {
		neuve(4);
		a = al("base:silent:*", "A", 2000);
		b = al("base:silent:*", "B", 2000);
		base("B", E[i].etat, E[i].vue);
		ranger();
		CHECK(ensemble(a, b) == E[i].compte && (E[i].compte || du(b)->classe == MH_ITN_C_ADMIN));
	}
	/* Deux groupes à deux moments : deux dossiers. Une base revenue compte aussi. */
	neuve(6);
	a = al("base:silent:*", "A", 9000);
	b = al("base:silent:*", "B", 8900);
	int64_t c = al("base:silent:*", "C", 900), d = fermee("base:silent:*", "D", 800, 10);
	ranger();
	CHECK(ensemble(a, b) && ensemble(c, d) && !ensemble(a, c) && S.d.n == 2);
	/* A est revenue. La fenêtre A-B ne doit pas faire oublier les deux silences B-C. */
	neuve(5);
	a = fermee("base:silent:*", "A", 1140, 900);
	b = al("base:silent:*", "B", 1640);
	base("B", MH_ITN_E_ACTIVE, 1700);
	c = al("base:silent:*", "C", 2140);
	ranger();
	CHECK(!ensemble(a, b) && ensemble(b, c) && du(b)->sorte == MH_ITN_S_GROUPE && !S.d.proches);
	/* Tombée deux fois dans la même fenêtre : une seule base, un seul dossier. */
	neuve(5);
	a = al("base:silent:*", "A", 900);
	b = fermee("base:silent:*", "B", 1000, 950);
	c = fermee("base:silent:*", "B", 1300, 1200);
	d = fermee("base:silent:*", "A", 1301, 1200);
	ranger();
	CHECK(ensemble(a, b) && ensemble(a, c) && ensemble(a, d) && S.d.n == 1);
	/* Le flux et la note de A, ouverts pendant sa panne, en sont la suite ; ceux d'avant non ; sa position non plus. */
	neuve(4);
	a = al("base:silent:*", "A", 90000);
	b = al("base:silent:*", "B", 90000);
	int64_t s = al("qc:score:*", "A", 100), l = al("qc:latency:*", "A", 90200), p = al("watch:moved:*", "A", 100);
	ranger();
	CHECK(ensemble(a, b) && ensemble(a, s) && !ensemble(a, l) && !ensemble(a, p));
}

static void essai_silence_commun(void)
{
	/* fleet:hub.silent : avec le groupe s'il y en a un, sinon avec la base tombée en dernier, sinon seule. */
	neuve(5);
	int64_t a = al("base:silent:*", "A", 90000), b = al("base:silent:*", "B", 500);
	int64_t f = commune("fleet:hub.silent", 480, "A B", true);
	ranger();
	/* A a déjà son dossier : celui de B ne la compte pas, et garde le lien vers sa seule base. */
	CHECK(!ensemble(a, b) && ensemble(f, b) && du(b)->sorte == MH_ITN_S_SIMPLE);
	CHECK(du(a)->n_bases == 1 && du(b)->n_bases == 1 && !strcmp(du(b)->bases[0], "B"));
	int64_t c = al("base:silent:*", "C", 510);
	ranger();
	CHECK(ensemble(b, c) && ensemble(f, b) && !ensemble(a, b) && du(b)->sorte == MH_ITN_S_GROUPE);
	neuve(5);
	f = commune("fleet:hub.silent", 480, "A B", true);
	ranger();
	CHECK(du(f)->sorte == MH_ITN_S_COMMUNE && du(f)->classe == MH_ITN_C_ROVERS && du(f)->n_bases == 2);
	/* Dite par les Stations : elle ne rejoint rien. */
	neuve(5);
	a = al("base:silent:*", "A", 500);
	f = commune("fleet:hub.silent", 480, "A B", false);
	ranger();
	CHECK(!ensemble(a, f));
	/* Le cas réel : A muette depuis 10 jours, B et C présentes puis C tombe ; le hub cite A et C. */
	neuve(5);
	a = al("base:silent:*", "A", 864000);
	c = al("base:silent:*", "C", 3600);
	int64_t w = al("watch:silent:*", "C", 3000);
	f = commune("fleet:hub.silent", 3000, "A C", true);
	base("A", MH_ITN_E_ACTIVE, 864060);
	base("B", MH_ITN_E_ACTIVE, 1);
	base("C", MH_ITN_E_ACTIVE, 3660);
	ranger();
	CHECK(S.d.n == 2 && ensemble(c, f) && ensemble(c, w) && !ensemble(a, c));
	CHECK(du(a)->n_bases == 1 && !strcmp(du(a)->bases[0], "A") && du(c)->n_bases == 1 && !strcmp(du(c)->bases[0], "C"));
	/* Le caster injoignable, et les bases citées sans alerte à elles : ce sont les seules à nommer. */
	neuve(5);
	int64_t k = al("caster:down", nullptr, 500);
	f = commune("fleet:hub.silent", 480, "A B", true);
	ranger();
	CHECK(ensemble(k, f) && du(k)->n_bases == 2);
}

/* « sources » : le hub et des Stations. */
static void meler(int64_t id)
{
	json_array_append_new(json_object_get(S.j[id - 1], "sources"), json_string("stations"));
}

/* Une annonce mêlée : une Station peut y avoir ajouté sa base. Elle ne réunit que ce que le hub a jugé seul. */
static void essai_melee(void)
{
	static const struct {
		const char *commune, *jugee, *annoncee;
	} T[] = {{"fleet:position", "watch:moved:*", "watch:declared:*"},
		 {"fleet:position", "watch:moved:*", "adoption:*"},
		 {"fleet:flux.latency", "watch:network:*", "qc:latency:*"},
		 {"fleet:materiel.equipment", "watch:equipment:*", "qc:score:*"}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		/* Le hub a jugé A ; la Station de B dit la même chose de B : deux pannes, et une annonce à part. */
		neuve(5);
		int64_t a = al(T[i].jugee, "A", 900), b = al(T[i].annoncee, "B", 800), f = commune(T[i].commune, 700, "A B C", true);
		meler(f);
		ranger();
		CHECK(!ensemble(a, b) && !ensemble(a, f) && !ensemble(b, f) && du(f)->sorte == MH_ITN_S_ANNONCE);
		CHECK(du(a)->n_bases == 1 && du(b)->n_bases == 1 && du(a)->sorte == MH_ITN_S_SIMPLE);
		/* Le hub en a jugé deux sur cinq : elles, et pas celle que la Station ajoute. */
		int64_t c = al(T[i].jugee, "C", 850);
		ranger();
		CHECK(ensemble(a, c) && ensemble(a, f) && !ensemble(a, b) && du(f)->sorte == MH_ITN_S_COMMUNE && du(f)->n_bases == 2);
		/* Deux sur sept : sans les Stations, le hub n'aurait rien annoncé. */
		S.h.bases_suivies = 7;
		ranger();
		CHECK(!ensemble(a, c) && !ensemble(a, f) && du(f)->sorte == MH_ITN_S_ANNONCE);
	}
	/* Un défaut dont le hub ne garde pas d'alerte par base : rien ne dit ce qu'il a mesuré. */
	neuve(5);
	int64_t f = commune("fleet:materiel.power", 700, "A B", true);
	ranger();
	CHECK(du(f)->sorte == MH_ITN_S_COMMUNE);
	meler(f);
	ranger();
	CHECK(du(f)->sorte == MH_ITN_S_ANNONCE);
	/* Le silence, lui, seul le hub le voit. */
	neuve(5);
	int64_t a = al("base:silent:*", "A", 500);
	f = commune("fleet:hub.silent", 480, "A B", true);
	meler(f);
	ranger();
	CHECK(ensemble(a, f));
}

static void essai_commune(void)
{
	static const struct {
		const char *commune, *base;
		bool meme;
	} T[] = {{"fleet:position", "watch:moved:*", true},	      {"fleet:position", "qc:latency:*", false},
		 {"fleet:flux.latency", "watch:network:*", true},     {"fleet:flux.latency", "qc:score:*", false},
		 {"fleet:materiel.equipment", "qc:score:*", true},    {"fleet:signal.sats", "watch:equipment:*", true},
		 {"fleet:signal.jamming", "watch:equipment:*", false}, {"fleet:flux.reconnects", "qc:latency:*", false}};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		neuve(100);
		int64_t a = al(T[i].base, "A", 900), b = al(T[i].base, "B", 800), f = commune(T[i].commune, 700, "A B", true);
		ranger();
		CHECK(ensemble(a, f) == T[i].meme && ensemble(b, f) == T[i].meme && ensemble(a, b) == T[i].meme);
		CHECK(du(f)->sorte == MH_ITN_S_COMMUNE);
	}
	/* Bornes : A nommée 1 h avant, B 1 s de trop, C pas nommée mais ouverte pendant l'heure qui suit, D après, E avant. */
	neuve(100);
	int64_t f = commune("fleet:position", 10000, "A B X", true), x = al("watch:moved:*", "X", 9990);
	int64_t a = al("watch:moved:*", "A", 13600), b = al("watch:moved:*", "B", 13601), c = al("watch:moved:*", "C", 6400);
	int64_t d = al("watch:moved:*", "D", 6399), e = al("watch:moved:*", "E", 10001);
	int64_t s = al("ppp:offset:*", "C", 100), q = al("qc:score:*", "C", 100);
	int64_t r0 = fermee("watch:moved:*", "R", 9900, 1), u = fermee("watch:declared:*", "A", 10100, 10001);
	ranger();
	CHECK(ensemble(f, a) && ensemble(f, x) && !ensemble(f, b) && ensemble(f, c) && !ensemble(f, d) && !ensemble(f, e));
	/* La suite, sur une base déjà prise : sa position oui, son matériel non. */
	CHECK(ensemble(f, s) && !ensemble(f, q));
	/* Une alerte finie avant la panne commune n'en est pas ; finie pendant, si. */
	CHECK(ensemble(f, r0) && !ensemble(f, u));
	/* Deux alertes de la même base ne font pas deux bases. */
	neuve(100);
	f = commune("fleet:position", 700, "A B", true);
	a = al("watch:moved:*", "A", 800);
	al("watch:declared:*", "A", 800);
	ranger();
	CHECK(!ensemble(f, a));
	/* Une seule base avec son alerte : rien à réunir. Les Stations seules : rien non plus. */
	neuve(100);
	f = commune("fleet:position", 700, "A B", true);
	a = al("watch:moved:*", "A", 800);
	ranger();
	CHECK(!ensemble(f, a));
	neuve(100);
	f = commune("fleet:position", 700, "A B", false);
	a = al("watch:moved:*", "A", 800);
	b = al("watch:moved:*", "B", 800);
	ranger();
	CHECK(!ensemble(f, a) && !ensemble(a, b) && du(f)->sorte == MH_ITN_S_ANNONCE && du(f)->n_bases == 2);
	/* Une panne commune finie avant l'alerte d'une base n'a rien à voir avec elle ; finie avec elle, si. */
	neuve(100);
	f = commune("fleet:position", 5000, "A B C D", true);
	no(f)->fermee_s = 3000;
	a = al("watch:moved:*", "A", 4000);
	b = fermee("watch:moved:*", "B", 4000, 2000);
	c = fermee("watch:moved:*", "C", 5100, 3000);
	d = fermee("watch:moved:*", "D", 2999, 2000);
	e = fermee("watch:moved:*", "D", 6000, 5001);
	ranger();
	CHECK(!ensemble(f, a) && ensemble(f, b) && ensemble(f, c) && !ensemble(f, d) && !ensemble(f, e));
	/* near:antennes : les antennes jugées déplacées à moins d'une heure ; pas une autre alerte de position. */
	neuve(100);
	int64_t n = al("near:antennes", nullptr, 10000);
	a = al("watch:moved:*", "A", 13600);
	b = al("watch:moved:*", "B", 6400);
	c = al("watch:moved:*", "C", 13601);
	d = al("watch:declared:*", "D", 10000);
	ranger();
	CHECK(ensemble(n, a) && ensemble(n, b) && !ensemble(n, c) && !ensemble(n, d));
	no(n)->fermee_s = 6401;
	no(a)->fermee_s = 10001;
	no(c)->ouverte_s = 13600;
	no(c)->fermee_s = 10000;
	ranger();
	CHECK(!ensemble(n, a) && !ensemble(n, b) && ensemble(n, c));
}

static void essai_meme_base(void)
{
	/* Flux et matériel ensemble ; position à part ; mise à jour du récepteur à part. */
	neuve(10);
	int64_t l = al("qc:latency:*", "A", 900), s = al("qc:score:*", "A", 800), e = al("watch:equipment:*", "A", 700);
	int64_t p = al("watch:moved:*", "A", 600), pa = al("watch:action:*", "A", 500), pd = al("qc:position:*", "A", 900000);
	int64_t r = al("receiver:update:*", "A", 400), rs = al("receiver:update-stalled:*", "A", 300);
	int64_t k = al("bench:spread:*", "A", 200), o = al("qc:latency:*", "B", 900);
	ranger();
	CHECK(ensemble(l, s) && ensemble(l, e) && ensemble(p, pa) && ensemble(p, pd) && ensemble(r, rs));
	CHECK(!ensemble(l, p) && !ensemble(l, r) && !ensemble(p, r) && !ensemble(k, p) && !ensemble(l, o) && S.d.n == 5);
	CHECK(du(r)->classe == MH_ITN_C_ADMIN && du(p)->classe == MH_ITN_C_DEGRADE);
	/* À 24 h, la même panne ; une seconde de plus, une autre. */
	for (int i = 0; i < 2; i++) {
		neuve(10);
		l = al("qc:latency:*", "A", 100 + MH_ITN_EPISODE_S + i);
		s = al("qc:score:*", "A", 100);
		ranger();
		CHECK(ensemble(l, s) == (i == 0));
		/* Muette depuis des jours : la note qui baisse ensuite en est la suite. */
		neuve(10);
		l = al("base:silent:*", "A", 100 + 3 * MH_ITN_EPISODE_S);
		s = al("qc:score:*", "A", i ? 100 : 161 + 4 * MH_ITN_EPISODE_S);
		ranger();
		CHECK(ensemble(l, s) == (i == 1));
	}
	/* Un flux revenu et une panne du matériel : ensemble s'ils se sont chevauchés. Même nature : à moins de 24 h. */
	neuve(10);
	l = fermee("qc:latency:*", "A", 900, 500);
	s = al("qc:score:*", "A", 500);
	e = fermee("qc:latency:*", "B", 900, 501);
	p = al("qc:score:*", "B", 500);
	r = fermee("base:silent:*", "C", 80000, 79000);
	rs = al("base:silent:*", "C", 100);
	ranger();
	int64_t d1 = al("qc:score:*", "D", 500), d2 = fermee("qc:latency:*", "D", 900, 501);
	ranger();
	CHECK(ensemble(l, s) && !ensemble(e, p) && ensemble(r, rs) && !du(l)->revenu && du(e)->revenu && !ensemble(d1, d2));
	/* Plus de calcul PPP parce que la base se tait : la suite. Avant, ou sur une autre base : non. */
	neuve(10);
	l = al("base:silent:*", "A", 3000);
	s = al("ppp:silent:*", "A", 1200);
	e = al("base:silent:*", "B", 1000);
	p = al("ppp:silent:*", "B", 9000);
	ranger();
	CHECK(ensemble(l, s) && !ensemble(e, p) && !ensemble(s, p));
	/* Le même récepteur sous deux noms. */
	neuve(10);
	l = al("qc:duplicate:*", "A", 300);
	s = al("qc:duplicate:*", "B", 90000);
	e = al("qc:duplicate:*", "C", 300);
	S.j[0] = json_pack("{s:s}", "other", "B");
	S.j[2] = json_pack("{s:s}", "other", "Z");
	no(l)->donnees = S.j[0];
	no(e)->donnees = S.j[2];
	ranger();
	CHECK(ensemble(l, s) && !ensemble(l, e) && du(l)->n_bases == 2);
	/* Base présente au caster alors que l'alerte est ouverte : plus aucun rover n'en est privé. */
	for (int i = 0; i < 2; i++) {
		neuve(10);
		l = al("qc:unreachable:*", "A", 500);
		base("A", MH_ITN_E_ACTIVE, MH_ITN_CASTER_S - 1 + i);
		ranger();
		CHECK(du(l)->classe == (i ? MH_ITN_C_ROVERS : MH_ITN_C_DEGRADE));
	}
	neuve(10);	/* vue il y a 40 s, alerte ouverte depuis : elle vient de tomber */
	l = al("base:silent:*", "A", 40);
	base("A", MH_ITN_E_ACTIVE, 40);
	ranger();
	CHECK(du(l)->classe == MH_ITN_C_ROVERS);
}

static void essai_services(void)
{
	/* Le moteur de positions (retard de 1800 s) et la source SSR arrêtés dans les mêmes 10 minutes. */
	neuve(10);
	int64_t a = al("ssr:source:x", nullptr, 3000), b = al("ginan:silent", nullptr, 600), c = al("ginan:silent", nullptr, 1801);
	int64_t p = al("ppp:silent:*", "A", 1200), k = al("ssr:crs:x", nullptr, 3000), t = al("transform:*", "A", 3000);
	ranger();
	CHECK(ensemble(a, b) && !ensemble(a, c) && ensemble(a, p) && !ensemble(a, k) && !ensemble(a, t) && !ensemble(k, t));
	/* Services de la machine : dans les mêmes 10 minutes, ou parce que l'un dit la même chose que l'autre. */
	neuve(10);
	a = al("host:container:db", nullptr, 5000);
	b = al("host:container:ssr", nullptr, 4400);
	c = al("host:container:ppp", nullptr, 3799);
	int64_t q = al("host:container:qc", nullptr, 100000), q2 = al("hub:qc_stalled", nullptr, 90000);
	int64_t f = al("host:container:frontal", nullptr, 200000), f2 = al("frontal:down", nullptr, 190000);
	int64_t t1 = al("host:container:transform", nullptr, 300000), t2 = al("hub:transform_stalled", nullptr, 290000);
	ranger();
	CHECK(ensemble(a, b) && !ensemble(b, c) && ensemble(q, q2) && ensemble(f, f2) && ensemble(t1, t2) && !ensemble(q, a));
	neuve(10);
	a = al("host:disk", nullptr, 5000);
	b = al("host:storage:fill", nullptr, 90);
	c = al("host:temp", nullptr, 5000);
	int64_t d = al("host:throttled", nullptr, 90), e = al("host:mem", nullptr, 5000), g = al("host:storage:smart", nullptr, 90);
	ranger();
	CHECK(ensemble(a, b) && ensemble(c, d) && !ensemble(a, c) && !ensemble(a, e) && !ensemble(a, g) && S.d.n == 4);
	/* Le volume plein avait cessé avant, ou non, que le disque le soit. */
	no(b)->ouverte_s = 9000;
	no(b)->fermee_s = 5001;
	ranger();
	CHECK(!ensemble(a, b));
	no(b)->fermee_s = 5000;
	ranger();
	CHECK(ensemble(a, b));
	/* Répartition DNS : par groupe. */
	neuve(10);
	a = al("dns-repartition:g1:s1", nullptr, 5000);
	b = al("dns-repartition:g1:s2", nullptr, 5);
	c = al("dns-repartition:g2:s1", nullptr, 5000);
	d = al("dns-repartition:g1", nullptr, 50);
	e = al("dns-repartition:g1a:s1", nullptr, 50);
	ranger();
	CHECK(ensemble(a, b) && !ensemble(a, d) && !ensemble(a, c) && !ensemble(a, e) && S.d.n == 4);
}

/* ---- ordre, « déjà vu », limite ---- */

static void essai_ordre(void)
{
	neuve(100);
	int64_t re = fermee("base:silent:*", "R", 5000, 100), ad = al("pairing:x", nullptr, 100);
	int64_t dg = al("qc:latency:*", "A", 100), di = al("host:disk", nullptr, 100), mu = al("base:silent:*", "M", 100);
	int64_t vu = al("base:silent:*", "V", 100000);
	no(vu)->vue = true;
	ranger();
	const int64_t O[] = {mu, di, dg, ad, vu, re};
	const mh_interne_devant D[] = {MH_ITN_D_CLASSE, MH_ITN_D_CLASSE, MH_ITN_D_CLASSE, MH_ITN_D_VU, MH_ITN_D_DERNIER,
				       MH_ITN_D_DERNIER};
	CHECK(S.d.n == 6 && S.d.n_ouverts == 5);
	for (size_t i = 0; i < S.d.n; i++)
		CHECK(du(O[i]) == &S.d.v[i] && S.d.v[i].devant == D[i]);
	/* Même classe : niveau, puis nombre de bases, puis ancienneté, puis numéro. */
	neuve(100);
	int64_t a = al("qc:latency:*", "A", 100), b = al("qc:latency:*", "B", 100), c = al("qc:latency:*", "C", 200);
	int64_t d1 = al("qc:duplicate:*", "D", 5), n = al("watch:network:*", "N", 5);
	S.j[3] = json_pack("{s:s}", "other", "E");
	no(d1)->donnees = S.j[3];
	al("qc:duplicate:*", "E", 5);
	no(n)->niveau = "critical";
	ranger();
	const int64_t P[] = {n, d1, c, a, b};
	const mh_interne_devant E[] = {MH_ITN_D_NIVEAU, MH_ITN_D_BASES, MH_ITN_D_AGE, MH_ITN_D_AGE, MH_ITN_D_DERNIER};
	CHECK(S.d.n == 5);
	for (size_t i = 0; i < S.d.n; i++)
		CHECK(du(P[i]) == &S.d.v[i] && S.d.v[i].devant == E[i]);
}

/* « J'ai vu », donné il y a `vue_s`. */
static void vue(int64_t id, int64_t vue_s)
{
	no(id)->vue = true;
	no(id)->vue_s = vue_s;
}

static void essai_deja_vu(void)
{
	/* Une alerte de plus sur la même base : toujours vu. Plus grave, ou une autre base : à revoir. */
	neuve(100);
	int64_t a = al("qc:latency:*", "A", 900), b = al("qc:score:*", "A", 100);
	vue(a, 500);
	ranger();
	CHECK(du(a)->vu && du(a)->n_non_vues == 1);
	no(b)->niveau = "critical";
	ranger();
	CHECK(!du(a)->vu);
	no(a)->niveau = "critical";
	ranger();
	CHECK(du(a)->vu);
	/* Déjà ouverte au moment du « J'ai vu », qui ne l'a pas acquittée : elle n'était pas montrée. */
	no(b)->ouverte_s = 499;
	ranger();
	CHECK(du(a)->vu);
	no(b)->ouverte_s = 500;
	ranger();
	CHECK(!du(a)->vu);
	/* Le dernier « J'ai vu » compte, pas le premier. */
	no(b)->ouverte_s = 100;
	int64_t c = al("qc:crc:*", "A", 700);
	vue(c, 90);
	ranger();
	CHECK(!du(a)->vu);
	vue(b, 80);
	ranger();
	CHECK(du(a)->vu && !du(a)->n_non_vues);
	neuve(4);
	a = al("base:silent:*", "A", 900);
	b = al("base:silent:*", "B", 890);
	vue(a, 895);
	ranger();
	CHECK(ensemble(a, b) && !du(a)->vu);
	/* Vue puis fermée : cela ne vaut pas pour ce qui s'ouvre après. */
	neuve(100);
	a = fermee("qc:latency:*", "A", 900, 100);
	b = al("qc:latency:*", "A", 90);
	no(b)->niveau = "info";
	vue(a, 500);
	ranger();
	CHECK(ensemble(a, b) && !du(b)->vu);
	/* Une adresse de plus : rien de nouveau. Un piège touché, un administrateur ailleurs : à revoir. */
	static const char *const T[] = {"securite:connexion:ip:y", "securite:pare-feu:piege:y", "securite:admin-nouvelle-adresse:y"};
	for (size_t i = 0; i < 3; i++) {
		neuve(100);
		a = al("securite:connexion:ip:x", nullptr, 900);
		b = al("securite:pare-feu:piege:x", nullptr, 900);
		c = al("securite:admin-nouvelle-adresse:x", nullptr, 900);
		vue(a, 500);
		vue(b, 500);
		vue(c, 500);
		al(T[i], nullptr, 5);
		ranger();
		CHECK(du(a)->vu == (i == 0) && du(a)->n_non_vues == 1);
	}
	/* Deux alertes de sécurité qui citent la même base restent deux faits. */
	neuve(100);
	a = al("securite:pair-wireguard:*", "A", 900);
	b = al("securite:admin:*", "A", 5);
	vue(a, 500);
	ranger();
	CHECK(ensemble(a, b) && !du(a)->vu);
}

/* Une base déjà vue se dégrade encore : une classe plus urgente se revoit, même au même niveau. */
static void essai_classe_plus_urgente(void)
{
	neuve(100);
	int64_t a = al("osnma:*", "X", 80000), b = al("base:silent:*", "X", 300);
	no(a)->niveau = no(b)->niveau = "critical";
	vue(a, 70000);
	base("X", MH_ITN_E_ACTIVE, 360);
	ranger();
	CHECK(ensemble(a, b) && du(a)->classe == MH_ITN_C_ROVERS && !du(a)->vu);
	/* L'inverse n'apprend rien : la base est muette, et vue comme telle. */
	neuve(100);
	b = al("base:silent:*", "X", 900);
	a = al("osnma:*", "X", 300);
	vue(b, 600);
	base("X", MH_ITN_E_ACTIVE, 960);
	ranger();
	CHECK(ensemble(a, b) && du(b)->vu);
	/* Vue quand seul le contrôle qualité ne la lisait plus ; depuis, le caster ne la reçoit plus non plus. */
	neuve(100);
	a = al("qc:unreachable:*", "X", 900);
	b = al("base:silent:*", "X", 240);
	vue(a, 600);
	base("X", MH_ITN_E_ACTIVE, 300);
	ranger();
	CHECK(ensemble(a, b) && du(a)->classe == MH_ITN_C_ROVERS && !du(a)->vu);
	/* Déjà partie du caster au moment du « J'ai vu » : rien de nouveau. */
	S.b[0].vue_s = 600;
	ranger();
	CHECK(du(a)->vu);
}

/* Dix mille adresses, « J'ai vu » sur les 200 montrées : il en reste 9 800 que personne n'a vues. */
static void essai_un_clic(void)
{
	enum { N = 10000, VUES = 200 };
	static char cles[N][64];
	static mh_interne_alerte a[N];
	mh_interne_hub h = {.bases_suivies = 5, .demarre_s = MH_ITN_ABSENT};
	mh_interne_dossiers d;
	for (size_t i = 0; i < N; i++) {
		snprintf(cles[i], sizeof cles[i], "securite:connexion:ip:2001:db8:%zx::/64", i);
		a[i] = (mh_interne_alerte){.id = (int64_t)i + 1, .cle = cles[i], .niveau = "warning", .ouverte_s = 1000,
					   .fermee_s = MH_ITN_ABSENT, .vue = i < VUES, .vue_s = 300};
	}
	/* Toutes ouvertes avant le clic ; puis toutes sauf une vues ; puis `apres` ouvertes après le clic. */
	static const struct {
		size_t vues, apres;
		bool vu;
	} T[] = {{VUES, 0, false},	{N - 1, 0, false},
		 {N, 0, true},		{N - MH_ITN_REPETE_MAX, MH_ITN_REPETE_MAX, true},
		 {N - MH_ITN_REPETE_MAX - 1, MH_ITN_REPETE_MAX + 1, false}};
	for (size_t t = 0; t < sizeof T / sizeof *T; t++) {
		for (size_t i = 0; i < N; i++) {
			a[i].vue = i < T[t].vues;
			a[i].ouverte_s = i < N - T[t].apres ? 1000 : 100;
		}
		CHECK(mh_interne_ranger(a, N, nullptr, 0, &h, &d) == 0);
		CHECK(d.n == 1 && d.v[0].vu == T[t].vu && d.v[0].n_non_vues == N - T[t].vues && !inv_controler(a, N, &h, &d));
		mh_interne_dossiers_free(&d);
	}
}

static int64_t cpu_us(void)
{
	struct timespec t;
	clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
	return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

/* Vingt mille alertes, la limite de la page, dont la moitié déjà vues : le même temps que sans aucune. */
static void essai_duree(void)
{
	enum { N = 20000 };
	static char cles[N][64], noms[N][16];
	static mh_interne_alerte a[N];
	mh_interne_hub h = {.bases_suivies = 5, .demarre_s = MH_ITN_ABSENT};
	mh_interne_dossiers d;
	int64_t us[2][2];
	for (int groupe = 0; groupe < 2; groupe++) {
		for (size_t i = 0; i < N; i++) {
			snprintf(noms[i], sizeof noms[i], "B%zu", i);
			if (groupe)
				snprintf(cles[i], sizeof cles[i], "base:silent:%s", noms[i]);
			else
				snprintf(cles[i], sizeof cles[i], "securite:connexion:ip:2001:db8:%zx::/64", i);
			a[i] = (mh_interne_alerte){.id = (int64_t)i + 1, .cle = cles[i], .niveau = "warning",
						   .base = groupe ? noms[i] : "", .ouverte_s = 100, .fermee_s = MH_ITN_ABSENT,
						   .vue_s = 200};
		}
		h.bases_suivies = groupe ? N : 5;
		for (int moitie = 0; moitie < 2; moitie++) {
			for (size_t i = 0; i < N; i++)
				a[i].vue = moitie && i % 2;
			int64_t t0 = cpu_us();
			CHECK(mh_interne_ranger(a, N, nullptr, 0, &h, &d) == 0);
			us[groupe][moitie] = cpu_us() - t0;
			CHECK(d.n == 1 && !d.v[0].vu);
			mh_interne_dossiers_free(&d);
		}
		/* Le second passage n'est pas plus long que trois fois le premier, plus 50 ms pour une machine chargée. */
		CHECK(us[groupe][1] <= 3 * us[groupe][0] + 50000);
	}
	printf("20 000 alertes, la moitié déjà vues : %" PRId64 " ms (sécurité), %" PRId64 " ms (panne de groupe)\n", us[0][1] / 1000,
	       us[1][1] / 1000);
}

static void essai_limite(void)
{
	/* 21 bases d'une famille, 20 d'une autre : la limite se compte par famille. */
	neuve(300);
	for (int i = 0; i < 41; i++) {
		char nom[16];
		snprintf(nom, sizeof nom, "B%02d", i);
		al(i < 21 ? "qc:latency:*" : "watch:moved:*", nom, 100 + i);
	}
	fermee("qc:latency:*", "R", 100, 10);
	ranger();
	size_t montres = 0;
	for (size_t i = 0; i < S.d.n; i++)
		montres += S.d.v[i].montre;
	CHECK(S.d.n == 42 && S.d.n_ouverts == 41 && montres == 40);
	CHECK(S.d.autres[MH_ITN_F_FLUX] == 1 && S.d.autres[MH_ITN_F_POSITION] == 0);
	CHECK(!du(1)->montre && du(2)->montre);	/* la plus récente reste derrière le « et 1 autre » */
}

/* Données d'une Station : n'importe quel JSON. */
static void essai_donnees(void)
{
	static const char *const T[] = {"null", "3", "[]", "{}", "{\"mountpoints\":3}", "{\"mountpoints\":{\"A\":1}}",
					"{\"mountpoints\":[null,3,[],{},\"\",\"C\\u0000D\"],\"sources\":[1,\"hub\"]}",
					"{\"mountpoints\":[\"A\",\"A\",\"B\"],\"sources\":\"hub\"}",
					"{\"mountpoints\":[\"A\",\"A\",\"B\"],\"sources\":[\"HUB\",\"hub2\"]}"};
	for (size_t i = 0; i < sizeof T / sizeof *T; i++) {
		neuve(4);
		int64_t f = al("fleet:position", nullptr, 100), a = al("watch:moved:*", "A", 90), b = al("watch:moved:*", "B", 90);
		S.j[0] = json_loads(T[i], JSON_DECODE_ANY | JSON_ALLOW_NUL, nullptr);
		CHECK(S.j[0]);
		no(f)->donnees = S.j[0];
		ranger();
		/* Seule la 7e dit que le hub l'a mesurée ; ses bases touchées juste après la rejoignent. */
		CHECK(ensemble(f, a) == (i == 6) && ensemble(f, b) == (i == 6) && (i != 6 || du(f)->n_bases == 2));
	}
	/* Âges impossibles, base vide, fermée avant d'être ouverte : rangés quand même. */
	neuve(4);
	al("base:silent:*", "", INT64_MIN);
	al("base:silent:*", "A", INT64_MAX);
	fermee("qc:latency:*", "A", 5, INT64_MAX);
	base("A", MH_ITN_E_ACTIVE, INT64_MAX);
	S.h.demarre_s = INT64_MIN;
	ranger();
	CHECK(S.d.n > 0);
}

/* Mémoire refusée à chacune des demandes du moteur, l'une après l'autre (éditeur de liens : --wrap=calloc). */
static int avant_refus = -1;

void *__real_calloc(size_t n, size_t t);
void *__wrap_calloc(size_t n, size_t t);
void *__wrap_calloc(size_t n, size_t t)
{
	if (avant_refus >= 0 && avant_refus-- == 0)
		return nullptr;
	return __real_calloc(n, t);
}

static void essai_memoire(void)
{
	int refus = 0;
	neuve(4);
	commune("fleet:position", 100, "A B", true);
	al("watch:moved:*", "A", 90);
	al("base:silent:*", "B", 90);
	base("A", MH_ITN_E_ACTIVE, 5);
	for (; refus < 100; refus++) {
		avant_refus = refus;
		int rc = mh_interne_ranger(S.a, S.n, S.b, S.nb, &S.h, &S.d);
		bool sans = avant_refus >= 0;	/* aucune demande refusée : toutes ont été essayées */
		avant_refus = -1;
		CHECK(rc == (sans ? 0 : -1) && (sans || (!S.d.v && !S.d.n && !S.d.rangs && !S.d.textes)));
		if (sans)
			break;
	}
	CHECK(refus > 10 && refus < 100);
}

/* ---- tirages au hasard ---- */

static uint64_t graine = 20261228;

static uint32_t hasard(uint32_t n)
{
	graine += 0x9E3779B97F4A7C15u;
	uint64_t z = graine;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9u;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBu;
	return (uint32_t)((z ^ (z >> 31)) >> 32) % n;
}

/* Souvent autour des bornes des règles. */
static int64_t age_au_hasard(void)
{
	static const int64_t BORNES[] = {0, 60, 120, 600, 1200, 1800, 3600, 4200, 7200, 86400, 90000, 172800};
	int64_t t = BORNES[hasard(sizeof BORNES / sizeof *BORNES)];
	return hasard(4) ? t + hasard(200) : t + hasard(3);
}

static void tirage(size_t *groupes, size_t *casters, size_t *communes)
{
	static const char *const NOMS[] = {"B0", "B1", "B2", "B3", "B4", "B5", "B6", "B7", "B8", "B9"};
	static const char *const VUES[] = {"info", "warning", "critical"};
	size_t nr;
	const mh_interne_regle *r = mh_interne_regles(&nr);
	uint32_t nb = 1 + hasard(10);
	neuve(hasard(8) ? nb + hasard(1 + hasard(20)) : 0);
	S.h.demarre_s = hasard(4) ? 800000 : hasard(1300);
	size_t n = hasard(24);
	for (size_t i = 0; i < n; i++) {
		/* Une fois sur trois une base muette, une fois sur vingt une sorte inconnue. */
		const char *forme = !hasard(3) ? r[hasard(4)].forme : !hasard(20) ? "nouveaute:*" : r[hasard((uint32_t)nr)].forme;
		const mh_interne_regle *x = mh_interne_regle_de(forme);
		bool avec = strchr(forme, '*') && x->famille != MH_ITN_F_SECURITE;
		const char *nom = avec ? NOMS[hasard(nb)] : nullptr;
		int64_t id = x->lien == MH_ITN_L_COMMUNE ? commune(forme, age_au_hasard(), hasard(2) ? "B0 B1 B2" : "B3 B1", hasard(4))
							 : al(forme, nom ? nom : "x", age_au_hasard());
		mh_interne_alerte *a = no(id);
		if (!nom)
			a->base = nullptr;
		a->niveau = VUES[hasard(3)];
		a->vue = !hasard(3);
		a->vue_s = hasard((uint32_t)a->ouverte_s + 1);
		if (x->lien == MH_ITN_L_COMMUNE && !hasard(4))
			meler(id);
		if (!hasard(4))
			a->fermee_s = hasard((uint32_t)a->ouverte_s + 1);
		if (x->lien == MH_ITN_L_DOUBLON) {
			S.j[id - 1] = json_pack("{s:s}", "other", NOMS[hasard(nb)]);
			a->donnees = S.j[id - 1];
		}
	}
	for (uint32_t i = 0; i < nb; i++)
		if (hasard(4))
			base(NOMS[i], hasard(3) ? MH_ITN_E_ACTIVE : (mh_interne_etat)hasard(6),
			     hasard(3) ? age_au_hasard() : -(int64_t)hasard(3))
				->position_bonne = hasard(2);
	int avant = failures;
	ranger();
	bool oublie = inv_groupe_oublie(S.a, S.n, S.b, S.nb, &S.h, &S.d);
	CHECK(!oublie);
	/* Les mêmes alertes et les mêmes bases, dans un autre ordre. */
	static mh_interne_alerte m[MAX];
	static mh_interne_base mb[MAX];
	memcpy(m, S.a, S.n * sizeof *m);
	memcpy(mb, S.b, S.nb * sizeof *mb);
	for (size_t i = S.n; i > 1; i--) {
		size_t k = hasard((uint32_t)i);
		mh_interne_alerte t = m[i - 1];
		m[i - 1] = m[k];
		m[k] = t;
	}
	for (size_t i = S.nb; i > 1; i--) {
		size_t k = hasard((uint32_t)i);
		mh_interne_base t = mb[i - 1];
		mb[i - 1] = mb[k];
		mb[k] = t;
	}
	mh_interne_dossiers d;
	CHECK(mh_interne_ranger(m, S.n, mb, S.nb, &S.h, &d) == 0);
	CHECK(inv_pareil(S.a, &S.d, m, &d));
	mh_interne_dossiers_free(&d);
	for (size_t i = 0; i < S.d.n; i++) {
		*groupes += S.d.v[i].sorte == MH_ITN_S_GROUPE;
		*casters += S.d.v[i].sorte == MH_ITN_S_CASTER && S.d.v[i].n_alertes > 1;
		*communes += S.d.v[i].sorte == MH_ITN_S_COMMUNE && S.d.v[i].n_alertes > 1;
	}
	for (size_t i = 0; failures > avant && i < S.n; i++)
		fprintf(stderr, "  %zu %s ouverte %" PRId64 " fermée %" PRId64 "%s\n", i + 1, S.a[i].cle, S.a[i].ouverte_s,
			S.a[i].fermee_s, S.a[i].vue ? " vue" : "");
}

int main(int argc, char **argv)
{
	long tirages = argc > 1 ? strtol(argv[1], nullptr, 10) : 100000;
	essai_table();
	essai_vide();
	essai_rien_a_faire();
	essai_securite();
	essai_dix_mille();
	essai_inconnue();
	essai_caster();
	essai_demarrage();
	essai_groupe();
	essai_silence_commun();
	essai_commune();
	essai_melee();
	essai_meme_base();
	essai_services();
	essai_ordre();
	essai_deja_vu();
	essai_classe_plus_urgente();
	essai_un_clic();
	essai_duree();
	essai_limite();
	essai_donnees();
	essai_memoire();
	size_t groupes = 0, casters = 0, communes = 0;
	long k = 0;
	for (; k < tirages && failures < 20; k++)
		tirage(&groupes, &casters, &communes);
	/* Des tirages qui ne produiraient jamais une panne large n'éprouveraient rien. */
	CHECK(tirages < 1000 || (groupes > (size_t)tirages / 100 && casters > (size_t)tirages / 100 && communes > (size_t)tirages / 1000));
	neuve(0);
	printf("interne : %d contrôles, %d échec(s), %ld tirages (%zu pannes de groupe, %zu coupures du caster, %zu pannes communes)\n",
	       checks, failures, k, groupes, casters, communes);
	return failures ? 1 : 0;
}
