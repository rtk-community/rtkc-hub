// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de l'historique des connexions en CSV (src/admin/historique.c ;
// docs/extensions/historique-gelf.md § 1) : champs CSV (guillemets, virgules, fins de ligne,
// formules de tableur), bornes à l'octet près, heure et jour locaux, ligne entière, nom du
// fichier du jour, effacement des vieux fichiers, écriture (en-tête, changement de jour).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "admin/historique.h"
#include "harnais.h"

enum { T = 1764849600 }; // 2025-12-04T12:00:00Z

static char dossier[] = "/tmp/caster-essai-historique-XXXXXX";

static void fuseau(const char *tz)
{
	VERIFIE(setenv("TZ", tz, 1) == 0);
	tzset();
}

static void champ(const char *texte, const char *attendu)
{
	char s[128];
	size_t lg = 99;
	VERIFIE(historique_champ(texte, strlen(texte), s, sizeof s, &lg));
	VERIFIE_CHAINES(s, attendu);
	VERIFIE_ENTIERS(lg, strlen(attendu));
}

static void essai_champs(void)
{
	champ("", "");
	champ("BASE1", "BASE1");
	champ("alice", "alice");
	champ("2001:db8::1", "2001:db8::1");
	champ("a,b", "\"a,b\"");
	champ("a\"b", "\"a\"\"b\"");
	champ("\"", "\"\"\"\"");
	champ("a\nb", "\"a\nb\"");
	champ("a\rb", "\"a\rb\"");
	// Formules de tableur : apostrophe devant, dans les guillemets (au début seulement).
	champ("=1+1", "\"'=1+1\"");
	champ("+33", "\"'+33\"");
	champ("-alice", "\"'-alice\"");
	champ("@SUM(A1)", "\"'@SUM(A1)\"");
	champ("\tx", "\"'\tx\"");
	champ("\rx", "\"'\rx\"");
	champ("=\"a\",b", "\"'=\"\"a\"\",b\"");
	champ("a=b-c+d@e", "a=b-c+d@e");
	// Octets nuls ou de 0x80 et plus : copiés tels quels (journal_echapper est passé avant).
	char s[16];
	size_t lg;
	VERIFIE(historique_champ("a\0b", 3, s, sizeof s, &lg));
	VERIFIE_ENTIERS(lg, 3);
	VERIFIE(memcmp(s, "a\0b", 4) == 0);
}

// Bornes à l'octet près : la place de l'octet nul est comptée ; échec : sortie vide.
static void essai_champs_bornes(void)
{
	char s[16];
	size_t lg = 9;
	VERIFIE(historique_champ("abc", 3, s, 4, &lg));
	VERIFIE_CHAINES(s, "abc");
	memset(s, 'x', sizeof s);
	VERIFIE(!historique_champ("abc", 3, s, 3, &lg));
	VERIFIE_CHAINES(s, "");
	VERIFIE_ENTIERS(lg, 0);
	VERIFIE(historique_champ("a,b", 3, s, 6, &lg)); // « "a,b" » : 5 octets et le nul
	VERIFIE_CHAINES(s, "\"a,b\"");
	for (size_t t = 1; t < 6; t++) {
		memset(s, 'x', sizeof s);
		VERIFIE(!historique_champ("a,b", 3, s, t, &lg));
		VERIFIE(s[0] == '\0');
	}
	VERIFIE(historique_champ("=a", 2, s, 6, &lg)); // « "'=a" » : 5 octets et le nul
	VERIFIE_CHAINES(s, "\"'=a\"");
	for (size_t t = 1; t < 6; t++) {
		memset(s, 'x', sizeof s);
		VERIFIE(!historique_champ("=a", 2, s, t, &lg));
		VERIFIE(s[0] == '\0');
	}
	VERIFIE(historique_champ("\"", 1, s, 5, &lg)); // « """" » : 4 octets et le nul
	memset(s, 'x', sizeof s);
	VERIFIE(!historique_champ("\"", 1, s, 4, &lg));
	VERIFIE(s[0] == '\0');
	VERIFIE(!historique_champ("", 0, s, 0, &lg));
	VERIFIE(historique_champ("", 0, s, 1, &lg));
	VERIFIE_CHAINES(s, "");
}

static void essai_heure_jour(void)
{
	char h[HISTORIQUE_HEURE_TAILLE];
	char j[HISTORIQUE_JOUR_TAILLE];
	fuseau("UTC0");
	historique_heure((int64_t)T * 1000 + 123, h);
	VERIFIE_CHAINES(h, "2025-12-04T12:00:00.123+00:00");
	historique_heure(0, h);
	VERIFIE_CHAINES(h, "1970-01-01T00:00:00.000+00:00");
	historique_heure(-1, h); // avant 1970 : la milliseconde reste positive
	VERIFIE_CHAINES(h, "1969-12-31T23:59:59.999+00:00");
	historique_jour(T, 0, j);
	VERIFIE_CHAINES(j, "2025-12-04");
	historique_jour(T, 90, j);
	VERIFIE_CHAINES(j, "2025-09-05");
	historique_jour(T, 365, j);
	VERIFIE_CHAINES(j, "2024-12-04");
	fuseau("CET-1CEST,M3.5.0,M10.5.0/3");
	historique_heure((int64_t)T * 1000 + 5, h);
	VERIFIE_CHAINES(h, "2025-12-04T13:00:00.005+01:00");
	historique_heure((int64_t)1751371200 * 1000, h); // 2025-07-01T12:00:00Z, heure d'été
	VERIFIE_CHAINES(h, "2025-07-01T14:00:00.000+02:00");
	// Jour local : 23 h 30 UTC le 4 est déjà le 5 à Paris ; 90 jours avant franchit le changement
	// d'heure d'octobre sans sauter de jour.
	historique_jour(T + 11 * 3600 + 1800, 0, j);
	VERIFIE_CHAINES(j, "2025-12-05");
	historique_jour(T + 11 * 3600 + 1800, 90, j);
	VERIFIE_CHAINES(j, "2025-09-06");
	fuseau("NST+3:30");
	historique_heure((int64_t)T * 1000, h);
	VERIFIE_CHAINES(h, "2025-12-04T08:30:00.000-03:30");
	fuseau("UTC0");
}

static void essai_ligne(void)
{
	fuseau("UTC0");
	char s[HISTORIQUE_LIGNE_MAX];
	size_t n;
	struct historique_ligne l = {
		.debut_ms = (int64_t)T * 1000 + 1,
		.fin_ms = (int64_t)T * 1000 + 61002,
		.duree_ms = 61001,
		.role = "rover",
		.connexion = 42,
		.montage = "NEAR",
		.base = "BASE1",
		.utilisateur = "alice",
		.adresse = "192.0.2.10",
		.recus = 150,
		.envoyes = 123456,
		.raison = "fin_lue",
	};
	VERIFIE(historique_formater(&l, s, sizeof s, &n));
	const char *a = "2025-12-04T12:00:00.001+00:00,2025-12-04T12:01:01.002+00:00,61001,rover,42,NEAR,BASE1,alice,"
			"192.0.2.10,150,123456,fin_lue\n";
	VERIFIE_ENTIERS(n, strlen(a));
	VERIFIE(n < sizeof s && memcmp(s, a, n) == 0);
	// Champs absents : vides ; durée négative : 0 ; textes échappés comme au journal (« \xNN »),
	// puis formule et virgule.
	struct historique_ligne m = {.role = "source", .connexion = 7, .montage = "B\n1", .utilisateur = "-x,y",
				     .adresse = "2001:db8::1", .duree_ms = -5, .raison = "arret"};
	VERIFIE(historique_formater(&m, s, sizeof s, &n));
	const char *b = "1970-01-01T00:00:00.000+00:00,1970-01-01T00:00:00.000+00:00,0,source,7,B\\x0a1,,\"'-x,y\","
			"2001:db8::1,0,0,arret\n";
	VERIFIE_ENTIERS(n, strlen(b));
	VERIFIE(n < sizeof s && memcmp(s, b, n) == 0);
	// « " » et « \ » : échappés par journal_echapper (« \x22 », « \x5c »), plus de guillemets.
	struct historique_ligne q = {.role = "rover", .utilisateur = "a\"b\\", .raison = "autre"};
	VERIFIE(historique_formater(&q, s, sizeof s, &n));
	VERIFIE(strstr(s, ",a\\x22b\\x5c,") != nullptr);
	// Taille juste : la ligne tient ; un octet de moins : refusée.
	size_t juste = strlen(a);
	VERIFIE(historique_formater(&l, s, juste, &n));
	VERIFIE_ENTIERS(n, juste);
	VERIFIE(!historique_formater(&l, s, juste - 1, &n));
	VERIFIE_ENTIERS(n, 0);
	// Texte très long : coupé à HISTORIQUE_CHAMP_MAX octets, la ligne tient toujours.
	char *long_texte = malloc(10000);
	if (long_texte != nullptr) {
		memset(long_texte, ',', 9999);
		long_texte[9999] = '\0';
		struct historique_ligne g = {.role = "rover", .montage = long_texte, .base = long_texte,
					     .utilisateur = long_texte, .adresse = long_texte, .raison = long_texte};
		VERIFIE(historique_formater(&g, s, sizeof s, &n));
		VERIFIE(n < sizeof s);
		free(long_texte);
	}
	VERIFIE_ENTIERS(strlen(HISTORIQUE_ENTETE), 117);
	VERIFIE(strncmp(HISTORIQUE_ENTETE, "debut,fin,duree_ms,role,connexion,montage,base_servie,", 54) == 0);
}

static void essai_noms(void)
{
	char s[64];
	VERIFIE(historique_nom_jour("connexions.csv", "2026-12-04", s, sizeof s));
	VERIFIE_CHAINES(s, "connexions.2026-12-04.csv");
	VERIFIE(historique_nom_jour("/var/log/caster/h.csv", "2026-12-04", s, sizeof s));
	VERIFIE_CHAINES(s, "/var/log/caster/h.2026-12-04.csv");
	VERIFIE(historique_nom_jour("historique", "2026-12-04", s, sizeof s));
	VERIFIE_CHAINES(s, "historique.2026-12-04");
	VERIFIE(historique_nom_jour(".csv", "2026-12-04", s, sizeof s));
	VERIFIE_CHAINES(s, ".csv.2026-12-04");
	VERIFIE(historique_nom_jour("h.CSV", "2026-12-04", s, sizeof s));
	VERIFIE_CHAINES(s, "h.CSV.2026-12-04");
	VERIFIE(historique_nom_jour("h.csv", "2026-12-04", s, 17)); // 16 octets et le nul
	VERIFIE(!historique_nom_jour("h.csv", "2026-12-04", s, 16));
}

[[nodiscard]] static bool creer(const char *nom, const char *texte)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	FILE *f = fopen(p, "w");
	if (f == nullptr) {
		return false;
	}
	fputs(texte, f);
	return fclose(f) == 0;
}

[[nodiscard]] static bool existe(const char *nom)
{
	char p[512];
	struct stat st;
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	return lstat(p, &st) == 0;
}

static void effacer(const char *nom)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	(void)unlink(p);
	(void)rmdir(p);
}

static void essai_purge(void)
{
	static const char *const VIEUX[] = {"h.2026-01-01.csv", "h.2025-12-31.csv"};
	static const char *const GARDES[] = {
		"h.2026-03-01.csv",     // jour limite : gardé
		"h.2026-03-02.csv",
		"h.csv",                // fichier sans date
		"h.2026-1-01.csv",      // date mal formée
		"h.2026-01-01.csv.bak", // autre nom
		"hh.2026-01-01.csv",
		"h.2026-01-01",         // sans « .csv »
		"h.2026a01-01.csv",
		"autre.2026-01-01.csv",
	};
	for (size_t k = 0; k < 2; k++) {
		VERIFIE(creer(VIEUX[k], "x"));
	}
	for (size_t k = 0; k < sizeof GARDES / sizeof GARDES[0]; k++) {
		VERIFIE(creer(GARDES[k], "x"));
	}
	char p[512];
	char cible[512];
	snprintf(cible, sizeof cible, "%s/h.2026-03-02.csv", dossier);
	snprintf(p, sizeof p, "%s/h.2025-11-30.csv", dossier);
	VERIFIE(symlink(cible, p) == 0); // lien : jamais touché, ni sa cible
	snprintf(p, sizeof p, "%s/h.2025-11-29.csv", dossier);
	VERIFIE(mkdir(p, 0700) == 0); // dossier : jamais touché
	snprintf(p, sizeof p, "%s/h.csv", dossier);
	size_t echecs = 9;
	VERIFIE_ENTIERS(historique_purger(p, "2026-03-01", &echecs), 2);
	VERIFIE_ENTIERS(echecs, 0);
	for (size_t k = 0; k < 2; k++) {
		VERIFIE(!existe(VIEUX[k]));
	}
	for (size_t k = 0; k < sizeof GARDES / sizeof GARDES[0]; k++) {
		VERIFIE(existe(GARDES[k]));
	}
	VERIFIE(existe("h.2025-11-30.csv") && existe("h.2025-11-29.csv"));
	// Nom sans « .csv » : « nom.AAAA-MM-JJ » seulement.
	snprintf(p, sizeof p, "%s/h", dossier);
	VERIFIE(creer("h.2026-02-01", "x"));
	VERIFIE_ENTIERS(historique_purger(p, "2026-03-01", &echecs), 2); // h.2026-01-01 et h.2026-02-01
	VERIFIE(!existe("h.2026-01-01") && !existe("h.2026-02-01"));
	VERIFIE(existe("h.2026-03-01.csv") && existe("h.2026-01-01.csv.bak"));
	// Dossier absent : rien.
	VERIFIE_ENTIERS(historique_purger("/nonexistent-caster-essai/h.csv", "2026-03-01", &echecs), 0);
	VERIFIE_ENTIERS(echecs, 0);
	for (size_t k = 0; k < sizeof GARDES / sizeof GARDES[0]; k++) {
		effacer(GARDES[k]);
	}
	effacer("h.2025-11-30.csv");
	effacer("h.2025-11-29.csv");
}

[[nodiscard]] static char *lire(const char *nom)
{
	char p[512];
	snprintf(p, sizeof p, "%s/%s", dossier, nom);
	size_t n;
	char *t = harnais_lire_fichier(p, &n);
	if (t != nullptr) {
		t[n] = '\0'; // place sûre : la lecture est bornée sous la taille du tampon
	}
	return t;
}

static void essai_ecriture(void)
{
	char p[512];
	snprintf(p, sizeof p, "%s/h.csv", dossier);
	struct historique h;
	struct erreur err;
	VERIFIE(historique_init(&h, p, 90));
	VERIFIE(historique_ecrire(&h, "a\n", 2, "2026-12-04", &err));
	VERIFIE(historique_ecrire(&h, "b\n", 2, "2026-12-04", &err));
	VERIFIE(historique_ecrire(&h, "c\n", 2, "2026-12-05", &err)); // jour changé : autre fichier
	historique_clore(&h);
	VERIFIE(historique_ecrire(&h, "d\n", 2, "2026-12-05", &err)); // rouvert : pas d'en-tête de plus
	VERIFIE(historique_ecrire(&h, "", 0, "2026-12-06", &err));    // ouverture seule : en-tête
	historique_fermer(&h);
	char attendu[256];
	char *t = lire("h.2026-12-04.csv");
	snprintf(attendu, sizeof attendu, "%sa\nb\n", HISTORIQUE_ENTETE);
	VERIFIE(t != nullptr && strcmp(t, attendu) == 0);
	free(t);
	t = lire("h.2026-12-05.csv");
	snprintf(attendu, sizeof attendu, "%sc\nd\n", HISTORIQUE_ENTETE);
	VERIFIE(t != nullptr && strcmp(t, attendu) == 0);
	free(t);
	t = lire("h.2026-12-06.csv");
	VERIFIE(t != nullptr && strcmp(t, HISTORIQUE_ENTETE) == 0);
	free(t);
	VERIFIE(!existe("h.csv"));
	struct stat st;
	snprintf(p, sizeof p, "%s/h.2026-12-04.csv", dossier);
	VERIFIE(stat(p, &st) == 0 && (st.st_mode & 07777) == 0640); // mode exact (umask 022 posé par main)
	// Un seul fichier (retention 0) : le nom de la clé, quel que soit le jour.
	snprintf(p, sizeof p, "%s/h.csv", dossier);
	VERIFIE(historique_init(&h, p, 0));
	VERIFIE(historique_ecrire(&h, "e\n", 2, "2026-12-04", &err));
	VERIFIE(historique_ecrire(&h, "f\n", 2, "2026-12-05", &err));
	historique_fermer(&h);
	t = lire("h.csv");
	snprintf(attendu, sizeof attendu, "%se\nf\n", HISTORIQUE_ENTETE);
	VERIFIE(t != nullptr && strcmp(t, attendu) == 0);
	free(t);
	// Dossier absent : faux, raison donnée, rien de créé ; la ligne suivante réessaie.
	VERIFIE(historique_init(&h, "/nonexistent-caster-essai/h.csv", 90));
	VERIFIE(!historique_ecrire(&h, "g\n", 2, "2026-12-04", &err));
	VERIFIE(erreur_presente(&err) && strstr(err.texte, "nonexistent-caster-essai") != nullptr);
	VERIFIE(h.fd < 0);
	VERIFIE(!historique_ecrire(&h, "g\n", 2, "2026-12-04", &err));
	historique_fermer(&h);
	effacer("h.2026-12-04.csv");
	effacer("h.2026-12-05.csv");
	effacer("h.2026-12-06.csv");
	effacer("h.csv");
}

// Pose les fichiers datés d'aujourd'hui − 0 … − `n` + 1 et rend, après historique_effacer avec
// `retention`, le nombre de jours gardés à partir d'aujourd'hui (−1 : les gardés ne sont pas
// exactement les plus récents, ou le nombre d'effacés rendu est faux).
[[nodiscard]] static int jours_gardes(int64_t retention, int n)
{
	char p[512];
	char j[HISTORIQUE_JOUR_TAILLE];
	char nom[64];
	if (snprintf(p, sizeof p, "%s/h.csv", dossier) <= 0) {
		return -1;
	}
	for (int k = 0; k < n; k++) {
		historique_jour(T, k, j);
		if (!historique_nom_jour("h.csv", j, nom, sizeof nom) || !creer(nom, "x")) {
			return -1;
		}
	}
	size_t echecs = 9;
	bool douteuse = true;
	size_t effaces = historique_effacer(p, T, retention, &echecs, &douteuse);
	int gardes = 0;
	bool juste = !douteuse && echecs == 0;
	for (int k = 0; k < n; k++) {
		historique_jour(T, k, j);
		if (!historique_nom_jour("h.csv", j, nom, sizeof nom)) {
			return -1;
		}
		if (existe(nom)) {
			juste = juste && gardes == k; // aucun trou : les gardés sont les plus récents
			gardes++;
			effacer(nom);
		}
	}
	return juste && effaces == (size_t)(n - gardes) ? gardes : -1;
}

// La borne (décision du propriétaire du 05/12/2026) : aucune ligne ne dépasse `retention` jours.
// Un fichier daté d'aujourd'hui − k a, à la purge du lendemain, des lignes de k + 1 jours : le
// dernier jour gardé est donc aujourd'hui − (retention − 2), soit retention − 1 fichiers.
static void essai_borne(void)
{
	fuseau("UTC0");
	VERIFIE_ENTIERS(jours_gardes(3, 6), 2);      // aujourd'hui et hier ; aujourd'hui − 2 effacé
	VERIFIE_ENTIERS(jours_gardes(4, 6), 3);
	VERIFIE_ENTIERS(jours_gardes(182, 185), 181); // aujourd'hui − 180 gardé, − 181 et − 182 effacés
	VERIFIE_ENTIERS(jours_gardes(2, 6), 1);      // aujourd'hui seul
	VERIFIE_ENTIERS(jours_gardes(1, 6), 1);      // le fichier en cours d'écriture n'est jamais effacé
	VERIFIE_ENTIERS(jours_gardes(0, 6), 6);      // 0 : rien n'est effacé
	// Changement d'heure : la borne compte des jours du calendrier, pas des tranches de 24 h.
	fuseau("CET-1CEST,M3.5.0,M10.5.0/3");
	VERIFIE_ENTIERS(jours_gardes(3, 6), 2);
	VERIFIE_ENTIERS(jours_gardes(182, 185), 181);
	fuseau("UTC0");
}

// Garde contre une horloge fausse : sans fichier daté d'aujourd'hui − 2 jours ou après, rien
// n'est effacé ; avec un fichier d'hier, les vieux le sont.
static void essai_horloge(void)
{
	fuseau("UTC0");
	char p[512];
	char j[HISTORIQUE_JOUR_TAILLE];
	char n1[64];
	char n2[64];
	char n3[64];
	snprintf(p, sizeof p, "%s/h.csv", dossier);
	historique_jour(T, 200, j);
	VERIFIE(historique_nom_jour("h.csv", j, n1, sizeof n1));
	VERIFIE(creer("h.2020-01-01.csv", "x") && creer(n1, "x"));
	size_t echecs = 9;
	bool douteuse = false;
	VERIFIE_ENTIERS(historique_effacer(p, T, 90, &echecs, &douteuse), 0);
	VERIFIE(douteuse);
	VERIFIE(existe("h.2020-01-01.csv") && existe(n1));
	// Fichier d'aujourd'hui − 3 : pas assez récent ; un lien d'hier ne compte pas.
	historique_jour(T, 3, j);
	VERIFIE(historique_nom_jour("h.csv", j, n2, sizeof n2));
	VERIFIE(creer(n2, "x"));
	historique_jour(T, 1, j);
	VERIFIE(historique_nom_jour("h.csv", j, n3, sizeof n3));
	char lien[512];
	char cible[512];
	snprintf(lien, sizeof lien, "%s/%s", dossier, n3);
	snprintf(cible, sizeof cible, "%s/%s", dossier, n2);
	VERIFIE(symlink(cible, lien) == 0);
	VERIFIE_ENTIERS(historique_effacer(p, T, 90, &echecs, &douteuse), 0);
	VERIFIE(douteuse);
	VERIFIE(existe("h.2020-01-01.csv") && existe(n1));
	effacer(n3);
	// Fichier d'hier : les vieux sont effacés, les récents gardés.
	VERIFIE(creer(n3, "x"));
	VERIFIE_ENTIERS(historique_effacer(p, T, 90, &echecs, &douteuse), 2);
	VERIFIE(!douteuse && echecs == 0);
	VERIFIE(!existe("h.2020-01-01.csv") && !existe(n1) && existe(n2) && existe(n3));
	// Fichier d'aujourd'hui − 2 : juste assez récent.
	effacer(n3);
	historique_jour(T, 2, j);
	char n4[64];
	VERIFIE(historique_nom_jour("h.csv", j, n4, sizeof n4));
	VERIFIE(creer(n4, "x") && creer("h.2020-01-01.csv", "x"));
	VERIFIE_ENTIERS(historique_effacer(p, T, 90, &echecs, &douteuse), 1);
	VERIFIE(!douteuse);
	// Aucun fichier : douteuse aussi ; retention 0 : rien, jamais douteuse.
	effacer(n2);
	effacer(n4);
	VERIFIE_ENTIERS(historique_effacer(p, T, 90, &echecs, &douteuse), 0);
	VERIFIE(douteuse);
	VERIFIE_ENTIERS(historique_effacer(p, T, 0, &echecs, &douteuse), 0);
	VERIFIE(!douteuse);
}

// Plafond de taille : les plus vieux d'abord, jamais le fichier courant ni le fichier unique ;
// les autres noms et les liens ne comptent pas et ne sont pas touchés.
static void essai_plafond(void)
{
	char p[512];
	char cible[512];
	char lien[512];
	snprintf(p, sizeof p, "%s/m.csv", dossier);
	const char *dix = "0123456789";
	VERIFIE(creer("m.2026-01-02.csv", dix) && creer("m.2026-01-01.csv", dix) && creer("m.2026-01-03.csv", dix));
	VERIFIE(creer("m.2026-01-04.csv", dix));
	VERIFIE(creer("m.notes", "une longue note qui ne compte pas dans le plafond, bien au-dela de tout"));
	snprintf(cible, sizeof cible, "%s/m.notes", dossier);
	snprintf(lien, sizeof lien, "%s/m.2025-12-31.csv", dossier);
	VERIFIE(symlink(cible, lien) == 0);
	size_t echecs = 9;
	VERIFIE_ENTIERS(historique_plafonner(p, "2026-01-04", 0, &echecs), 0);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE_ENTIERS(historique_plafonner(p, "2026-01-04", 40, &echecs), 0); // 40 octets : tient
	VERIFIE_ENTIERS(historique_plafonner(p, "2026-01-04", 25, &echecs), 2);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(!existe("m.2026-01-01.csv") && !existe("m.2026-01-02.csv"));
	VERIFIE(existe("m.2026-01-03.csv") && existe("m.2026-01-04.csv"));
	VERIFIE(existe("m.notes") && existe("m.2025-12-31.csv"));
	// Plafond plus petit que le fichier courant : tout le reste part, lui reste.
	VERIFIE_ENTIERS(historique_plafonner(p, "2026-01-04", 5, &echecs), 1);
	VERIFIE(!existe("m.2026-01-03.csv") && existe("m.2026-01-04.csv"));
	VERIFIE_ENTIERS(historique_plafonner(p, "2026-01-04", 5, &echecs), 0);
	VERIFIE(existe("m.2026-01-04.csv") && existe("m.notes") && existe("m.2025-12-31.csv"));
	effacer("m.2026-01-04.csv");
	effacer("m.2025-12-31.csv");
	effacer("m.notes");
	// Fichier unique (retention 0) : compté, jamais effacé ; les datés d'avant partent.
	VERIFIE(creer("m.csv", "0123456789012345678901234567890") && creer("m.2026-01-01.csv", dix));
	VERIFIE_ENTIERS(historique_plafonner(p, nullptr, 35, &echecs), 1);
	VERIFIE(existe("m.csv") && !existe("m.2026-01-01.csv"));
	VERIFIE_ENTIERS(historique_plafonner(p, nullptr, 5, &echecs), 0);
	VERIFIE(existe("m.csv"));
	effacer("m.csv");
}

// Écriture incomplète retirée : le fichier revient à sa taille d'avant.
static void essai_annuler(void)
{
	char p[512];
	snprintf(p, sizeof p, "%s/annuler.csv", dossier);
	FILE *f = fopen(p, "w");
	if (f == nullptr) {
		VERIFIE(f != nullptr);
		return;
	}
	fputs("ligne entiere\n", f);
	VERIFIE(fflush(f) == 0);
	int fd = fileno(f);
	struct stat st;
	VERIFIE(fstat(fd, &st) == 0 && st.st_size == 14);
	VERIFIE(write(fd, "demi-li", 7) == 7);
	VERIFIE(historique_annuler(fd, st.st_size));
	fclose(f);
	char *t = lire("annuler.csv");
	VERIFIE(t != nullptr && strcmp(t, "ligne entiere\n") == 0);
	free(t);
	VERIFIE(!historique_annuler(-1, 0));
	effacer("annuler.csv");
}

// Un lien au nom du fichier du jour n'est jamais suivi : écriture refusée, cible intacte.
static void essai_lien(void)
{
	char p[512];
	char lien[512];
	char cible[512];
	snprintf(p, sizeof p, "%s/h.csv", dossier);
	snprintf(lien, sizeof lien, "%s/h.2026-12-07.csv", dossier);
	snprintf(cible, sizeof cible, "%s/cible", dossier);
	VERIFIE(creer("cible", "intacte\n"));
	VERIFIE(symlink(cible, lien) == 0);
	struct historique h;
	struct erreur err;
	VERIFIE(historique_init(&h, p, 90));
	VERIFIE(!historique_ecrire(&h, "x\n", 2, "2026-12-07", &err));
	VERIFIE(erreur_presente(&err) && h.fd < 0);
	historique_fermer(&h);
	char *t = lire("cible");
	VERIFIE(t != nullptr && strcmp(t, "intacte\n") == 0);
	free(t);
	// Un seul fichier (retention 0) : même règle.
	VERIFIE(historique_init(&h, lien, 0));
	VERIFIE(!historique_ecrire(&h, "x\n", 2, "2026-12-07", &err));
	historique_fermer(&h);
	effacer("h.2026-12-07.csv");
	effacer("cible");
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	umask(022);
	if (mkdtemp(dossier) == nullptr) {
		perror("mkdtemp");
		return 1;
	}
	ESSAI(essai_champs);
	ESSAI(essai_champs_bornes);
	ESSAI(essai_heure_jour);
	ESSAI(essai_ligne);
	ESSAI(essai_noms);
	ESSAI(essai_purge);
	ESSAI(essai_ecriture);
	ESSAI(essai_horloge);
	ESSAI(essai_borne);
	ESSAI(essai_plafond);
	ESSAI(essai_annuler);
	ESSAI(essai_lien);
	(void)rmdir(dossier);
	return harnais_bilan();
}
