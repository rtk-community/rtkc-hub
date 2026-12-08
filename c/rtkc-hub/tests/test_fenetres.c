/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Essais des fenêtres de maintenance déclarées (src/fenetres.c, propre au hub C) : règles de
 * deploy/maintenance-fenetre.sh et de deploy/endurance/fenetres.py (10 min, 12 h, motif), ligne
 * écrite au même format que le script (clés, ordre, séparateurs), ajout sous flock, droits 0644,
 * dossier créé, relecture, états (à venir, en cours, finie, annulée) et annulation avant, pendant
 * et après la fenêtre, lignes invalides ignorées comme le relevé Python.
 */
#define _DEFAULT_SOURCE 1 /* flock (comme src/fenetres.c), mkdtemp */

#include <errno.h>
#include <fcntl.h>
#include <jansson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "buf.h"
#include "fenetres.h"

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

/* 2026-12-04T12:00:00Z */
#define T0 ((int64_t)1796385600)

static const char *valider(int64_t debut, int64_t fin, const char *motif)
{
	return mh_fen_valider(T0, debut, fin, "routeur_unifi", "deux", motif, strlen(motif));
}

static void regles(void)
{
	/* début : au plus tôt 10 min avant maintenant ; à l'avance, c'est permis */
	CHECK(valider(T0, T0 + 1800, "") == nullptr);
	CHECK(valider(T0 - 600, T0 + 1800, "") == nullptr);
	CHECK(valider(T0 - 601, T0 + 1800, "") != nullptr);
	CHECK(valider(T0 + 86400 * 30, T0 + 86400 * 30 + 60, "") == nullptr);
	/* fin après le début */
	CHECK(valider(T0, T0, "") != nullptr);
	CHECK(valider(T0, T0 - 1, "") != nullptr);
	CHECK(valider(T0, T0 + 1, "") == nullptr);
	/* 12 h tout juste : permis ; 12 h et 1 s : refusé */
	CHECK(valider(T0, T0 + 43200, "") == nullptr);
	CHECK(valider(T0, T0 + 43201, "") != nullptr);
	/* identifiant « f-<début>-xxxx » : 9 à 11 chiffres (début avant l'an 5138) */
	CHECK(valider((int64_t)99999999999 - 100, (int64_t)99999999999, "") == nullptr);
	CHECK(valider((int64_t)100000000000, (int64_t)100000000000 + 60, "") != nullptr);
	/* type et portée : listes fermées */
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "box_internet", "hub", "", 0) == nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "electricite", "station", "", 0) == nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "autre", "deux", "", 0) == nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "routeur", "deux", "", 0) != nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "routeur_unifi", ".9", "", 0) != nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "routeur_unifi", "", "", 0) != nullptr);
	/* motif : 200 caractères (et non octets), sans contrôle, sans « " » ni « \ » */
	char m[512];
	memset(m, 'a', 200);
	m[200] = '\0';
	CHECK(valider(T0, T0 + 60, m) == nullptr);
	m[200] = 'a';
	m[201] = '\0';
	CHECK(valider(T0, T0 + 60, m) != nullptr);
	size_t k = 0;
	for (int i = 0; i < 200; i++) { /* « é » : 2 octets, 1 caractère */
		m[k++] = (char)0xC3;
		m[k++] = (char)0xA9;
	}
	m[k] = '\0';
	CHECK(valider(T0, T0 + 60, m) == nullptr);
	CHECK(valider(T0, T0 + 60, "Mise à jour du routeur (UniFi) : 9.0.114, côté poste d’essai / serveur d’essai") == nullptr);
	CHECK(valider(T0, T0 + 60, "avec \"guillemets\"") != nullptr);
	CHECK(valider(T0, T0 + 60, "barre \\ oblique") != nullptr);
	CHECK(valider(T0, T0 + 60, "retour\nà la ligne") != nullptr);
	CHECK(valider(T0, T0 + 60, "tab\tulation") != nullptr);
	CHECK(valider(T0, T0 + 60, "suppr\x7f") != nullptr);
	CHECK(valider(T0, T0 + 60, "c1 \xC2\x85 nel") != nullptr);
	/* séparateurs de ligne Unicode : splitlines() du relevé couperait la ligne en deux */
	CHECK(valider(T0, T0 + 60, "ls \xE2\x80\xA8 ici") != nullptr);
	CHECK(valider(T0, T0 + 60, "ps \xE2\x80\xA9 ici") != nullptr);
	/* UTF-8 invalide */
	CHECK(valider(T0, T0 + 60, "mal \xC3 forme") != nullptr);
	CHECK(mh_fen_valider(T0, T0, T0 + 60, "autre", "deux", "nul\0dedans", 10) != nullptr);
}

static void heures_et_ids(void)
{
	char h[MH_FEN_HEURE_MAX];
	CHECK(mh_fen_heure(T0, h) && strcmp(h, "2026-12-04T12:00:00Z") == 0);
	CHECK(mh_fen_heure(951782400, h) && strcmp(h, "2000-02-29T00:00:00Z") == 0);
	int64_t s = 0;
	CHECK(mh_fen_lire_heure("2026-12-04T12:00:00Z", 20, &s) && s == T0);
	CHECK(mh_fen_lire_heure("2000-02-29T00:00:00Z", 20, &s) && s == 951782400);
	CHECK(!mh_fen_lire_heure("2001-02-29T00:00:00Z", 20, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04T24:00:00Z", 20, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04T12:60:00Z", 20, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04T12:00:60Z", 20, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04T12:00Z", 17, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04 12:00:00Z", 20, &s));
	CHECK(!mh_fen_lire_heure("2026-12-04T12:00:00+00:00", 25, &s));
	CHECK(mh_fen_id_valide("f-1796385600-a1b2", 17));
	CHECK(mh_fen_id_valide("f-179638560-0000", 16));
	CHECK(!mh_fen_id_valide("f-1796385600-A1B2", 17));
	CHECK(!mh_fen_id_valide("f-17963856-a1b2", 15));
	CHECK(!mh_fen_id_valide("f-1796385600-a1b", 16));
	CHECK(!mh_fen_id_valide("g-1796385600-a1b2", 17));
	char id[MH_FEN_ID_MAX], id2[MH_FEN_ID_MAX];
	CHECK(mh_fen_nouvel_id(T0, id) == 0 && mh_fen_id_valide(id, strlen(id)) &&
	      strncmp(id, "f-1796385600-", 13) == 0);
	/* 16 bits d'aléa : deux tirages identiques sur dix, c'est qu'il n'y a pas d'aléa */
	int pareils = 0;
	for (int i = 0; i < 10; i++)
		pareils += mh_fen_nouvel_id(T0, id2) == 0 && strcmp(id, id2) == 0;
	CHECK(pareils < 2);
	/* auteur : « backoffice:<compte> », caractères du script seulement */
	char par[MH_FEN_PAR_MAX];
	mh_fen_par("admin", 5, par);
	CHECK(strcmp(par, "backoffice:admin") == 0);
	mh_fen_par("jean.dupont-2_x", 15, par);
	CHECK(strcmp(par, "backoffice:jean.dupont-2_x") == 0);
	mh_fen_par("a\"b", 3, par);
	CHECK(strcmp(par, "backoffice") == 0);
	mh_fen_par("", 0, par);
	CHECK(strcmp(par, "backoffice") == 0);
	/* motif : espaces réduits comme le script (tr -s, début et fin retirés) */
	mh_buf b;
	mh_buf_init(&b, 4096);
	CHECK(mh_fen_motif_normal("  mise   à  jour ", 18, &b) == 0 && b.len == 12 &&
	      memcmp(b.data, "mise à jour", 12) == 0);
	mh_buf_free(&b);
	mh_buf_init(&b, 4096);
	CHECK(mh_fen_motif_normal("   ", 3, &b) == 0 && b.len == 0);
	mh_buf_free(&b);
}

static mh_fenetre exemple(void)
{
	mh_fenetre f = {.declaree = T0, .debut = T0 + 600, .fin = T0 + 600 + 1800};
	snprintf(f.id, sizeof f.id, "f-%lld-a1b2", (long long)f.debut);
	snprintf(f.type, sizeof f.type, "routeur_unifi");
	snprintf(f.portee, sizeof f.portee, "deux");
	f.motif = strdup("Mise à jour UniFi 9.0");
	f.par = strdup("backoffice:admin");
	return f;
}

/* La ligne est celle que le script écrit (printf), au caractère près : le relevé Python
 * (fenetres.py) et le script (grep "\"id\": \"$ID\", \"declaree_utc\"") la relisent. */
static void format_de_ligne(void)
{
	mh_fenetre f = exemple();
	mh_buf b;
	mh_buf_init(&b, 4096);
	CHECK(mh_fen_ligne_declaration(&f, &b) == 0);
	static const char attendu[] =
	    "{\"id\": \"f-1796386200-a1b2\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", "
	    "\"debut_utc\": \"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-04T12:40:00Z\", "
	    "\"type\": \"routeur_unifi\", \"portee\": \"deux\", \"motif\": \"Mise à jour UniFi 9.0\", "
	    "\"par\": \"backoffice:admin\"}\n";
	CHECK(b.data && b.len == sizeof attendu - 1 && memcmp(b.data, attendu, b.len) == 0);
	if (b.data && strcmp(b.data, attendu) != 0)
		fprintf(stderr, "ligne : %s", b.data);
	/* champs relus un à un, comme json.loads puis ligne["…"] */
	json_error_t e;
	json_t *j = b.data ? json_loadb(b.data, b.len, 0, &e) : nullptr;
	CHECK(json_is_object(j) && json_object_size(j) == 8);
	static const char *const cles[][2] = {
	    {"id", "f-1796386200-a1b2"},	     {"declaree_utc", "2026-12-04T12:00:00Z"},
	    {"debut_utc", "2026-12-04T12:10:00Z"}, {"fin_utc", "2026-12-04T12:40:00Z"},
	    {"type", "routeur_unifi"},	     {"portee", "deux"},
	    {"motif", "Mise à jour UniFi 9.0"},   {"par", "backoffice:admin"}};
	for (size_t i = 0; i < sizeof cles / sizeof cles[0]; i++)
		CHECK(json_is_string(json_object_get(j, cles[i][0])) &&
		      strcmp(json_string_value(json_object_get(j, cles[i][0])), cles[i][1]) == 0);
	json_decref(j);
	/* annulation */
	mh_buf_reset(&b);
	CHECK(mh_fen_ligne_annulation("f-1796386200-a1b2", T0 + 60, "backoffice:admin", &b) == 0);
	static const char annul[] =
	    "{\"id\": \"f-1796386200-a1b2\", \"annulee_utc\": \"2026-12-04T12:01:00Z\", \"par\": "
	    "\"backoffice:admin\"}\n";
	CHECK(b.data && strcmp(b.data, annul) == 0);
	mh_buf_free(&b);
	mh_fenetre_free(&f);
}

/* Ligne → fenêtres, comme fenetres.py::lire (sans filtre de machine). */
static size_t analyser(const char *texte, mh_fenetres *l)
{
	if (mh_fen_analyser(texte, strlen(texte), l) != 0)
		return (size_t)-1;
	return l->n;
}

#define DECL(id, decl, debut, fin) \
	"{\"id\": \"" id "\", \"declaree_utc\": \"" decl "\", \"debut_utc\": \"" debut "\", \"fin_utc\": \"" fin \
	"\", \"type\": \"routeur_unifi\", \"portee\": \"deux\", \"motif\": \"m\", \"par\": \"script\"}\n"

static void lignes_invalides(void)
{
	mh_fenetres l = {0};
	/* une valide entourée de déchets, chacun ignoré sans arrêter la lecture */
	const char *texte =
	    "pas du json\n"
	    "[1, 2]\n"
	    "\n"
	    "{\"id\": \"f-1796386200-a1b2\"}\n"
	    DECL("f-1796386200-zzzz", "2026-12-04T12:00:00Z", "2026-12-04T12:10:00Z", "2026-12-04T12:40:00Z")
	    DECL("f-1796386200-0001", "2026-12-04T12:00:00", "2026-12-04T12:10:00Z", "2026-12-04T12:40:00Z")
	    DECL("f-1796386200-0002", "2026-12-04T12:00:00Z", "2026-12-04T12:10:00Z", "2026-12-04T12:10:00Z")
	    DECL("f-1796386200-0003", "2026-12-04T12:00:00Z", "2026-12-04T12:10:00Z", "2026-12-05T00:10:01Z")
	    /* déclarée 10 min et 1 s après son début : rien n'est deviné */
	    DECL("f-1796386200-0004", "2026-12-04T12:20:01Z", "2026-12-04T12:10:00Z", "2026-12-04T12:40:00Z")
	    "{\"id\": \"f-1796386200-0005\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", \"debut_utc\": "
	    "\"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-04T12:40:00Z\", \"type\": \"inconnu\", \"portee\": "
	    "\"deux\"}\n"
	    "{\"id\": \"f-1796386200-0006\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", \"debut_utc\": "
	    "\"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-04T12:40:00Z\", \"type\": \"autre\", \"portee\": "
	    "\".9\"}\n"
	    "{\"id\": \"f-1796386200-0007\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", \"debut_utc\": "
	    "\"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-04T12:40:00Z\", \"type\": \"autre\", \"portee\": "
	    "\"deux\", \"motif\": 5}\n"
	    /* valide : déclarée 10 min tout juste après son début, motif et auteur absents */
	    "{\"id\": \"f-1796386200-00ff\", \"declaree_utc\": \"2026-12-04T12:20:00Z\", \"debut_utc\": "
	    "\"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-05T00:10:00Z\", \"type\": \"autre\", \"portee\": "
	    "\"station\"}\r\n"
	    /* même id déclarée une seconde fois : la première compte */
	    DECL("f-1796386200-00ff", "2026-12-04T12:00:00Z", "2026-12-04T13:10:00Z", "2026-12-04T13:40:00Z")
	    "{\"id\": \"f-1796386200-0008\", \"annulee_utc\": \"pas une heure\", \"par\": \"x\"}\n"
	    "{\"id\": 5, \"annulee_utc\": \"2026-12-04T12:00:00Z\"}\n"
	    "dernière ligne sans fin";
	CHECK(analyser(texte, &l) == 1);
	if (l.n == 1) {
		const mh_fenetre *f = &l.v[0];
		CHECK(strcmp(f->id, "f-1796386200-00ff") == 0 && f->debut == T0 + 600 && f->fin == T0 + 600 + 43200 &&
		      strcmp(f->type, "autre") == 0 && strcmp(f->portee, "station") == 0 && strcmp(f->motif, "") == 0 &&
		      strcmp(f->par, "?") == 0 && !f->annulee);
	}
	mh_fenetres_free(&l);
	/* fichier vide */
	CHECK(analyser("", &l) == 0);
	mh_fenetres_free(&l);
	/* motif de 201 caractères dans le fichier : ignorée (len(motif) > 200) */
	char gros[1024];
	char m[256];
	memset(m, 'x', 201);
	m[201] = '\0';
	snprintf(gros, sizeof gros,
		 "{\"id\": \"f-1796386200-0009\", \"declaree_utc\": \"2026-12-04T12:00:00Z\", \"debut_utc\": "
		 "\"2026-12-04T12:10:00Z\", \"fin_utc\": \"2026-12-04T12:40:00Z\", \"type\": \"autre\", \"portee\": "
		 "\"deux\", \"motif\": \"%s\"}\n",
		 m);
	CHECK(analyser(gros, &l) == 0);
	mh_fenetres_free(&l);
}

static mh_fen_etat etat(const char *texte, const char *id, int64_t maintenant, int64_t *fin)
{
	mh_fenetres l = {0};
	mh_fen_etat e = (mh_fen_etat)-1;
	if (mh_fen_analyser(texte, strlen(texte), &l) == 0) {
		const mh_fenetre *f = mh_fen_trouver(&l, id);
		if (f) {
			e = mh_fen_etat_a(f, maintenant);
			if (fin)
				*fin = mh_fen_fin_effective(f);
		}
	}
	mh_fenetres_free(&l);
	return e;
}

#define W "f-1796386200-a1b2"
#define WDECL DECL(W, "2026-12-04T12:00:00Z", "2026-12-04T12:10:00Z", "2026-12-04T12:40:00Z")
#define ANNUL(quand) "{\"id\": \"" W "\", \"annulee_utc\": \"" quand "\", \"par\": \"script\"}\n"

static void etats(void)
{
	int64_t fin = 0;
	/* sans annulation */
	CHECK(etat(WDECL, W, T0, &fin) == MH_FEN_A_VENIR && fin == T0 + 2400);
	CHECK(etat(WDECL, W, T0 + 599, nullptr) == MH_FEN_A_VENIR);
	CHECK(etat(WDECL, W, T0 + 600, nullptr) == MH_FEN_EN_COURS);
	CHECK(etat(WDECL, W, T0 + 2399, nullptr) == MH_FEN_EN_COURS);
	CHECK(etat(WDECL, W, T0 + 2400, nullptr) == MH_FEN_FINIE);
	/* annulée avant son début (ou à l'instant du début) : retirée */
	CHECK(etat(WDECL ANNUL("2026-12-04T12:05:00Z"), W, T0, nullptr) == MH_FEN_ANNULEE);
	CHECK(etat(WDECL ANNUL("2026-12-04T12:10:00Z"), W, T0 + 3000, nullptr) == MH_FEN_ANNULEE);
	/* annulation écrite avant la déclaration dans le fichier : compte aussi (dictionnaire) */
	CHECK(etat(ANNUL("2026-12-04T12:05:00Z") WDECL, W, T0, nullptr) == MH_FEN_ANNULEE);
	/* pendant : la fenêtre se termine à l'annulation */
	CHECK(etat(WDECL ANNUL("2026-12-04T12:20:00Z"), W, T0 + 1199, &fin) == MH_FEN_EN_COURS && fin == T0 + 1200);
	CHECK(etat(WDECL ANNUL("2026-12-04T12:20:00Z"), W, T0 + 1200, nullptr) == MH_FEN_FINIE);
	/* après : rien ne change */
	CHECK(etat(WDECL ANNUL("2026-12-04T12:50:00Z"), W, T0 + 3000, &fin) == MH_FEN_FINIE && fin == T0 + 2400);
	/* deux annulations : la première compte (setdefault) */
	CHECK(etat(WDECL ANNUL("2026-12-04T12:20:00Z") ANNUL("2026-12-04T12:05:00Z"), W, T0 + 1000, &fin) ==
		  MH_FEN_EN_COURS &&
	      fin == T0 + 1200);
	CHECK(strcmp(mh_fen_etat_nom(MH_FEN_A_VENIR), "a_venir") == 0 &&
	      strcmp(mh_fen_etat_nom(MH_FEN_EN_COURS), "en_cours") == 0 &&
	      strcmp(mh_fen_etat_nom(MH_FEN_FINIE), "finie") == 0 &&
	      strcmp(mh_fen_etat_nom(MH_FEN_ANNULEE), "annulee") == 0);
	/* représentation de l'API */
	mh_fenetres l = {0};
	const char *t = WDECL ANNUL("2026-12-04T12:20:00Z");
	CHECK(mh_fen_analyser(t, strlen(t), &l) == 0 && l.n == 1);
	if (l.n == 1) {
		json_t *j = mh_fen_json(&l.v[0], T0 + 1000);
		CHECK(json_is_object(j));
		char *s = j ? json_dumps(j, JSON_SORT_KEYS | JSON_COMPACT) : nullptr;
		CHECK(s && strcmp(s, "{\"by\":\"script\",\"cancelled_at\":\"2026-12-04T12:20:00Z\","
				     "\"declared_at\":\"2026-12-04T12:00:00Z\",\"end\":\"2026-12-04T12:40:00Z\","
				     "\"id\":\"f-1796386200-a1b2\",\"kind\":\"routeur_unifi\",\"reason\":\"m\","
				     "\"scope\":\"deux\",\"start\":\"2026-12-04T12:10:00Z\",\"state\":\"en_cours\"}") == 0);
		free(s);
		json_decref(j);
	}
	mh_fenetres_free(&l);
	t = WDECL;
	CHECK(mh_fen_analyser(t, strlen(t), &l) == 0 && l.n == 1);
	if (l.n == 1) {
		json_t *j = mh_fen_json(&l.v[0], T0);
		CHECK(json_is_null(json_object_get(j, "cancelled_at")) &&
		      strcmp(json_string_value(json_object_get(j, "state")), "a_venir") == 0);
		json_decref(j);
	}
	mh_fenetres_free(&l);
}

static char base[64];

static void chemin(char *out, size_t n, const char *rel)
{
	snprintf(out, n, "%s/%s", base, rel);
}

static char *lire_tout(const char *p, size_t *n)
{
	FILE *f = fopen(p, "rb");
	if (!f)
		return nullptr;
	static char buf[65536];
	*n = fread(buf, 1, sizeof buf - 1, f);
	buf[*n] = '\0';
	fclose(f);
	return buf;
}

static void dossier_et_verrou(void)
{
	char dir[256], fic[256], err[256];
	/* dossier absent (deux niveaux) : créé en 0755, fichier en 0644 même sous un umask strict */
	chemin(dir, sizeof dir, "var/maintenance");
	chemin(fic, sizeof fic, "var/maintenance/fenetres.jsonl");
	mode_t ancien = umask(077);
	mh_fenetres l = {0};
	CHECK(mh_fen_lire(dir, &l, err, sizeof err) == 0 && l.n == 0); /* absent : aucune fenêtre */
	mh_fenetres_free(&l);
	CHECK(mh_fen_inscriptible(dir)); /* le parent s'écrit : le dossier pourra être créé */
	const char ligne[] = WDECL;
	CHECK(mh_fen_ajouter(dir, ligne, sizeof ligne - 1, err, sizeof err) == 0);
	umask(ancien);
	struct stat st;
	CHECK(stat(dir, &st) == 0 && S_ISDIR(st.st_mode) && (st.st_mode & 07777) == 0755);
	CHECK(stat(fic, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & 07777) == 0644);
	CHECK(mh_fen_inscriptible(dir));
	size_t n = 0;
	const char *c = lire_tout(fic, &n);
	CHECK(c && n == sizeof ligne - 1 && memcmp(c, ligne, n) == 0);
	/* ajout : la ligne précédente reste */
	const char annul[] = ANNUL("2026-12-04T12:20:00Z");
	CHECK(mh_fen_ajouter(dir, annul, sizeof annul - 1, err, sizeof err) == 0);
	c = lire_tout(fic, &n);
	CHECK(c && n == sizeof ligne - 1 + sizeof annul - 1 && memcmp(c + sizeof ligne - 1, annul, sizeof annul - 1) == 0);
	CHECK(mh_fen_lire(dir, &l, err, sizeof err) == 0 && l.n == 1 && l.v[0].annulee && l.v[0].annulee_a == T0 + 1200);
	mh_fenetres_free(&l);

	/* verrou : un autre tient flock(LOCK_EX) (comme le script) ; l'ajout attend sa libération */
	int fd = open(fic, O_WRONLY | O_APPEND | O_CLOEXEC);
	CHECK(fd >= 0 && flock(fd, LOCK_EX) == 0);
	const char autre[] = DECL("f-1796389800-beef", "2026-12-04T12:00:00Z", "2026-12-04T13:10:00Z",
				  "2026-12-04T13:40:00Z");
	fflush(stdout);
	fflush(stderr);
	pid_t p = fork();
	if (p == 0) {
		/* exit (et non _exit) : les fins d'OpenSSL (atexit) rendent sa mémoire, sinon valgrind
		 * compte ce qui reste atteignable dans l'enfant comme une erreur. */
		char e2[256];
		exit(mh_fen_ajouter(dir, autre, sizeof autre - 1, e2, sizeof e2) == 0 ? 0 : 1);
	}
	CHECK(p > 0);
	struct timespec pause = {.tv_sec = 0, .tv_nsec = 400 * 1000 * 1000};
	nanosleep(&pause, nullptr);
	size_t avant = 0;
	CHECK(lire_tout(fic, &avant) && avant == n); /* rien d'écrit tant que le verrou est tenu */
	int statut = -1;
	CHECK(waitpid(p, &statut, WNOHANG) == 0); /* l'enfant attend */
	CHECK(flock(fd, LOCK_UN) == 0);
	close(fd);
	CHECK(waitpid(p, &statut, 0) == p && WIFEXITED(statut) && WEXITSTATUS(statut) == 0);
	c = lire_tout(fic, &n);
	CHECK(c && n == avant + sizeof autre - 1 && memcmp(c + avant, autre, sizeof autre - 1) == 0);

	/* lien symbolique à la place du fichier : refusé (O_NOFOLLOW) */
	char d2[256], f2[256];
	chemin(d2, sizeof d2, "lien");
	chemin(f2, sizeof f2, "lien/fenetres.jsonl");
	CHECK(mkdir(d2, 0755) == 0 && symlink(fic, f2) == 0);
	CHECK(mh_fen_ajouter(d2, annul, sizeof annul - 1, err, sizeof err) != 0);
	CHECK(lire_tout(fic, &avant) && avant == n);
	CHECK(unlink(f2) == 0 && rmdir(d2) == 0);
	CHECK(unlink(fic) == 0 && rmdir(dir) == 0);
	chemin(dir, sizeof dir, "var");
	CHECK(rmdir(dir) == 0);
}

static void declarer_et_annuler(void)
{
	char dir[256], err[256];
	chemin(dir, sizeof dir, "m");
	mh_fenetre f = exemple();
	f.id[0] = '\0';
	CHECK(mh_fen_declarer(dir, &f, err, sizeof err) == 0 && mh_fen_id_valide(f.id, strlen(f.id)) &&
	      strncmp(f.id, "f-1796386200-", 13) == 0);
	/* une fenêtre hors des règles n'est jamais écrite */
	mh_fenetre g = exemple();
	g.fin = g.debut + 43201;
	CHECK(mh_fen_declarer(dir, &g, err, sizeof err) == 1 && err[0]);
	mh_fenetre_free(&g);
	mh_fenetres l = {0};
	CHECK(mh_fen_lire(dir, &l, err, sizeof err) == 0 && l.n == 1);
	if (l.n == 1)
		CHECK(strcmp(l.v[0].id, f.id) == 0 && strcmp(l.v[0].motif, f.motif) == 0 && l.v[0].debut == f.debut &&
		      l.v[0].fin == f.fin && l.v[0].declaree == f.declaree && strcmp(l.v[0].par, "backoffice:admin") == 0);
	mh_fenetres_free(&l);
	mh_fenetre o = {0};
	CHECK(mh_fen_annuler(dir, "f-1796386200-ffff", T0 + 60, "backoffice:admin", &o, err, sizeof err) ==
	      MH_FEN_INCONNUE);
	CHECK(mh_fen_annuler(dir, f.id, T0 + 60, "backoffice:admin", &o, err, sizeof err) == 0);
	CHECK(strcmp(o.id, f.id) == 0 && o.annulee && o.annulee_a == T0 + 60 && mh_fen_etat_a(&o, T0 + 60) == MH_FEN_ANNULEE);
	mh_fenetre_free(&o);
	CHECK(mh_fen_annuler(dir, f.id, T0 + 120, "backoffice:admin", &o, err, sizeof err) == MH_FEN_DEJA_ANNULEE);
	CHECK(mh_fen_lire(dir, &l, err, sizeof err) == 0 && l.n == 1 && l.v[0].annulee && l.v[0].annulee_a == T0 + 60);
	mh_fenetres_free(&l);
	char fic[256];
	chemin(fic, sizeof fic, "m/fenetres.jsonl");
	size_t n = 0;
	const char *c = lire_tout(fic, &n);
	/* deux lignes : la déclaration, puis l'annulation (rien n'est réécrit) */
	size_t lignes = 0;
	for (size_t i = 0; c && i < n; i++)
		lignes += c[i] == '\n';
	CHECK(lignes == 2);
	mh_fenetre_free(&f);
	CHECK(unlink(fic) == 0 && rmdir(dir) == 0);
}

int main(void)
{
	snprintf(base, sizeof base, "/tmp/mh-fenetres-XXXXXX");
	const char *tmp = getenv("TMPDIR");
	if (tmp && strlen(tmp) < 40)
		snprintf(base, sizeof base, "%s/mh-fenetres-XXXXXX", tmp);
	if (!mkdtemp(base)) {
		perror("mkdtemp");
		return 1;
	}
	regles();
	heures_et_ids();
	format_de_ligne();
	lignes_invalides();
	etats();
	dossier_et_verrou();
	declarer_et_annuler();
	CHECK(rmdir(base) == 0);
	printf("test_fenetres : %d vérifications, %d échecs\n", checks, failures);
	return failures ? 1 : 0;
}
