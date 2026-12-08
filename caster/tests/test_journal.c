// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du journal (src/journal/journal.c). Écrits après la relecture du 02/12/2026 : aucun
// essai n'appelait journal_ecrire, et deux mutations qui font déborder un tampon de la pile
// passaient tous les essais (borne d'un échappement dans journal_echapper ; troncature d'une
// ligne trop longue dans l'écriture). Ici : les bornes, à l'octet près.

#define _POSIX_C_SOURCE 200809L

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "harnais.h"
#include "journal/journal.h"

enum {
	GARDE = 16,        // octets témoins après le tampon de sortie
	HEURE = 24,        // « AAAA-MM-JJ HH:MM:SS.mmm » et une espace
	MESSAGE_MAX = JOURNAL_LIGNE_MAX - 2 - HEURE, // octets d'un message écrit en entier
};

// Échappement attendu d'un octet (journaux.md § 2) : tel quel, ou « \xNN ». Les octets de 0x80
// ou plus ne sont pas essayés ici (leur règle change avec la correction des commandes C1).
[[nodiscard]] static size_t attendu_octet(unsigned char o, char *sortie)
{
	static const char hexa[] = "0123456789abcdef";
	if (o >= 0x20 && o != 0x7F && o != '\\' && o != '"') {
		sortie[0] = (char)o;
		return 1;
	}
	sortie[0] = '\\';
	sortie[1] = 'x';
	sortie[2] = hexa[o >> 4];
	sortie[3] = hexa[o & 0xFU];
	return 4;
}

// Pour chaque taille de sortie, de 1 à 40 octets : rien n'est écrit après le tampon, la sortie
// est terminée, elle est faite d'unités entières (jamais un « \xNN » coupé), et elle est la plus
// longue qui tienne.
static void bornes(const char *source, size_t n)
{
	for (size_t taille = 1; taille <= 40; taille++) {
		char t[40 + GARDE];
		memset(t, 0x5A, sizeof t);
		journal_echapper(source, n, t, taille);
		bool garde = true;
		for (size_t k = taille; k < sizeof t; k++) {
			garde = garde && t[k] == 0x5A;
		}
		VERIFIE(garde); // aucun octet écrit au-delà de `taille`
		char attendu[40 + 4];
		size_t k = 0;
		for (size_t i = 0; i < n; i++) {
			char u[4];
			size_t l = attendu_octet((unsigned char)source[i], u);
			if (k + l >= taille) {
				break;
			}
			memcpy(attendu + k, u, l);
			k += l;
		}
		attendu[k] = '\0';
		VERIFIE(memchr(t, '\0', taille) != nullptr);
		if (memchr(t, '\0', taille) != nullptr) {
			VERIFIE_CHAINES(t, attendu);
		}
	}
}

static void essai_echappement_bornes(void)
{
	static const char controle[] = "\r\r\r\r\r\r\r\r\r\r\r\r";
	static const char melange[] = "a\rb\n\tc\\d\"e\x7f" "fgh\x01\x1f ij";
	static const char simple[] = "abcdefghijklmnopqrstuvwxyz0123456789ABCDEFGHIJKL";
	bornes(controle, sizeof controle - 1);
	bornes(melange, sizeof melange - 1);
	bornes(simple, sizeof simple - 1);
	bornes("", 0);
	// Le cas précis de la mutation : la place de quatre octets, mais pas de l'octet nul.
	char t[8 + GARDE];
	memset(t, 0x5A, sizeof t);
	journal_echapper("\r\r", 2, t, 8);
	VERIFIE_CHAINES(t, "\\x0d");
	VERIFIE(t[8] == 0x5A);
	// Taille nulle : rien n'est écrit, pas même l'octet nul.
	memset(t, 0x5A, sizeof t);
	journal_echapper("abc", 3, t, 0);
	VERIFIE(t[0] == 0x5A);
	// Octet nul dans la source : échappé, la suite est gardée.
	journal_echapper("a\0b", 3, t, sizeof t);
	VERIFIE_CHAINES(t, "a\\x00b");
}

// Fichier d'essai relu en entier, terminé par un octet nul (harnais_lire_fichier rend au plus
// 4 Mio moins un octet dans un tampon de 4 Mio : la place y est). À libérer par free().
[[nodiscard]] static char *relire(const char *nom_complet, size_t *taille)
{
	char *t = harnais_lire_fichier(nom_complet, taille);
	if (t != nullptr && *taille >= (size_t)4 * 1024 * 1024) { // jamais : les journaux d'essai sont courts
		free(t);
		return nullptr;
	}
	if (t != nullptr) {
		t[*taille] = '\0';
	}
	return t;
}

static char dossier[] = "/tmp/caster-essai-journal-XXXXXX";

[[nodiscard]] static char *chemin(const char *nom)
{
	static char c[4][128];
	static unsigned tour;
	char *r = c[tour++ % 4];
	int ecrit = snprintf(r, sizeof c[0], "%s/%s", dossier, nom);
	if (ecrit < 0 || (size_t)ecrit >= sizeof c[0]) {
		r[0] = '\0'; // jamais : les noms des essais sont courts
	}
	return r;
}

// « AAAA-MM-JJ HH:MM:SS.mmm » puis une espace.
[[nodiscard]] static bool heure_valide(const char *l, size_t n)
{
	static const char forme[] = "dddd-dd-dd dd:dd:dd.ddd ";
	if (n < HEURE) {
		return false;
	}
	for (size_t k = 0; k < HEURE; k++) {
		if (forme[k] == 'd' ? (l[k] < '0' || l[k] > '9') : l[k] != forme[k]) {
			return false;
		}
	}
	return true;
}

static void essai_ecriture(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("general.log"), chemin("acces.log"), NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "bonjour %d %s", 42, "monde");
	journal_ecrire(NIVEAU_DEBUG, "pas écrit à ce niveau");
	journal_ecrire(NIVEAU_ERR, "erreur écrite");
	journal_acces("%s %s", "127.0.0.1:1 1", "GET / HTTP/1.1");
	VERIFIE(journal_actif(NIVEAU_ERR) && journal_actif(NIVEAU_INFO) && !journal_actif(NIVEAU_DEBUG));
	journal_niveau(NIVEAU_DEBUG);
	VERIFIE(journal_actif(NIVEAU_DEBUG));
	journal_ecrire(NIVEAU_DEBUG, "écrit maintenant");
	journal_fermer();
	size_t n;
	char *g = relire(chemin("general.log"), &n);
	VERIFIE(g != nullptr);
	if (g != nullptr) {
		VERIFIE(heure_valide(g, n));
		VERIFIE(n > HEURE && strncmp(g + HEURE, "bonjour 42 monde\n", 17) == 0);
		VERIFIE(heure_valide(g + HEURE + 17, n - HEURE - 17));
		VERIFIE(strstr(g, " erreur écrite\n") != nullptr && strstr(g, " écrit maintenant\n") != nullptr);
		VERIFIE(strstr(g, "pas écrit") == nullptr && strstr(g, "GET /") == nullptr);
		size_t lignes = 0;
		for (size_t k = 0; k < n; k++) {
			lignes += g[k] == '\n';
		}
		VERIFIE_ENTIERS(lignes, 3);
		free(g);
	}
	char *a = relire(chemin("acces.log"), &n);
	VERIFIE(a != nullptr);
	if (a != nullptr) {
		VERIFIE(heure_valide(a, n));
		VERIFIE(n == HEURE + 29 && strcmp(a + HEURE, "127.0.0.1:1 1 GET / HTTP/1.1\n") == 0);
		free(a);
	}
	// Fichiers créés en 0640 au plus (masque 0137 : rien pour les autres, pas d'écriture pour le
	// groupe) ; rouverts : les lignes s'ajoutent, rien n'est effacé.
	struct stat st;
	VERIFIE(stat(chemin("general.log"), &st) == 0 && (st.st_mode & 0137U) == 0);
	VERIFIE(stat(chemin("acces.log"), &st) == 0 && (st.st_mode & 0137U) == 0);
	VERIFIE(journal_ouvrir(chemin("general.log"), nullptr, NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "suite");
	journal_acces("jamais écrit : pas de journal d'accès");
	journal_fermer();
	g = relire(chemin("general.log"), &n);
	VERIFIE(g != nullptr && strstr(g, "bonjour 42 monde\n") != nullptr && strstr(g, " suite\n") != nullptr);
	free(g);
	a = relire(chemin("acces.log"), &n);
	VERIFIE(a != nullptr && n == HEURE + 29);
	free(a);
}

// Une ligne trop longue est tronquée à JOURNAL_LIGNE_MAX - 1 octets, fin de ligne comprise ; la
// suivante commence bien par son heure (rien n'est collé, rien n'est écrit hors du tampon).
static void essai_ligne_longue(void)
{
	static const size_t longueurs[] = {MESSAGE_MAX - 1, MESSAGE_MAX, MESSAGE_MAX + 1, MESSAGE_MAX + 2,
					   JOURNAL_LIGNE_MAX, (size_t)3 * JOURNAL_LIGNE_MAX, 60000};
	struct erreur err = {};
	static char message[60001];
	for (size_t c = 0; c < sizeof longueurs / sizeof longueurs[0]; c++) {
		size_t l = longueurs[c];
		memset(message, 'm', l);
		message[l] = '\0';
		VERIFIE(unlink(chemin("long.log")) == 0 || c == 0);
		VERIFIE(journal_ouvrir(chemin("long.log"), chemin("long-acces.log"), NIVEAU_INFO, &err));
		journal_ecrire(NIVEAU_INFO, "%s", message);
		journal_ecrire(NIVEAU_INFO, "apres");
		journal_acces("%s", message);
		journal_acces("apres");
		journal_fermer();
		for (int f = 0; f < 2; f++) {
			size_t n;
			char *g = relire(chemin(f == 0 ? "long.log" : "long-acces.log"), &n);
			VERIFIE(g != nullptr);
			if (g == nullptr) {
				continue;
			}
			size_t garde = l < MESSAGE_MAX ? l : MESSAGE_MAX;
			size_t ligne = HEURE + garde + 1;
			// Longueur de la première ligne LUE dans le fichier (jusqu'à son « \n »), et non
			// calculée : la borne de JOURNAL_LIGNE_MAX - 1 octets est celle du fichier écrit.
			// (Avant le 03/12/2026 : « ligne <= JOURNAL_LIGNE_MAX - 1 » sur la valeur attendue,
			// vrai par construction de MESSAGE_MAX.)
			const char *fin = memchr(g, '\n', n);
			size_t premiere = fin == nullptr ? n + 1 : (size_t)(fin - g) + 1;
			VERIFIE(premiere <= JOURNAL_LIGNE_MAX - 1);
			VERIFIE_ENTIERS(premiere, l < MESSAGE_MAX ? HEURE + l + 1 : (size_t)JOURNAL_LIGNE_MAX - 1);
			VERIFIE_ENTIERS(n, ligne + HEURE + 6);
			if (n == ligne + HEURE + 6) {
				bool pleins = true;
				for (size_t k = HEURE; k < HEURE + garde; k++) {
					pleins = pleins && g[k] == 'm';
				}
				VERIFIE(heure_valide(g, n) && pleins && g[ligne - 1] == '\n');
				VERIFIE(heure_valide(g + ligne, n - ligne) && strcmp(g + ligne + HEURE, "apres\n") == 0);
			}
			free(g);
			VERIFIE(unlink(chemin(f == 0 ? "long.log" : "long-acces.log")) == 0);
		}
		VERIFIE(journal_ouvrir(chemin("long.log"), nullptr, NIVEAU_INFO, &err)); // recréé pour le tour suivant
		journal_fermer();
	}
}

// Ouverture refusée : message qui nomme le fichier, et les journaux déjà ouverts sont gardés.
static void essai_ouverture_refusee(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("garde.log"), chemin("garde-acces.log"), NIVEAU_INFO, &err));
	VERIFIE(!journal_ouvrir(chemin("absent/general.log"), nullptr, NIVEAU_INFO, &err));
	VERIFIE(strstr(err.texte, "absent/general.log") != nullptr);
	err = (struct erreur){};
	VERIFIE(!journal_ouvrir(chemin("autre.log"), chemin("absent/acces.log"), NIVEAU_INFO, &err));
	VERIFIE(strstr(err.texte, "absent/acces.log") != nullptr);
	journal_ecrire(NIVEAU_INFO, "toujours ici");
	journal_acces("toujours ici aussi");
	journal_fermer();
	size_t n;
	char *g = relire(chemin("garde.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " toujours ici\n") != nullptr);
	free(g);
	g = relire(chemin("garde-acces.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " toujours ici aussi\n") != nullptr);
	free(g);
	// Après journal_fermer : plus de journal d'accès ; le journal général retourne à la sortie
	// d'erreur (pas écrit ici).
	journal_acces("nulle part");
	g = relire(chemin("garde-acces.log"), &n);
	VERIFIE(g != nullptr && strstr(g, "nulle part") == nullptr);
	free(g);
}

[[nodiscard]] static bool existe(const char *nom)
{
	struct stat st;
	return lstat(chemin(nom), &st) == 0;
}

static void creer(const char *nom)
{
	FILE *f = fopen(chemin(nom), "w");
	VERIFIE(f != nullptr);
	if (f != nullptr) {
		VERIFIE(fputs("ancien\n", f) >= 0);
		VERIFIE(fclose(f) == 0);
	}
}

// Rotation (journaux.md § 6) : renommage « nom.JOUR », réouverture sous le nom, jamais
// d'écrasement d'un fichier du jour déjà là, jour invalide refusé.
static void essai_rotation(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("r.log"), chemin("r-acces.log"), NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "veille");
	journal_acces("veille acces");
	VERIFIE(journal_tourner("2026-12-03", &err));
	journal_ecrire(NIVEAU_INFO, "jour neuf");
	journal_acces("jour neuf acces");
	size_t n;
	char *g = relire(chemin("r.log.2026-12-03"), &n);
	VERIFIE(g != nullptr && strstr(g, " veille\n") != nullptr && strstr(g, "jour neuf") == nullptr);
	free(g);
	g = relire(chemin("r.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " jour neuf\n") != nullptr && strstr(g, "veille") == nullptr);
	free(g);
	g = relire(chemin("r-acces.log.2026-12-03"), &n);
	VERIFIE(g != nullptr && strstr(g, " veille acces\n") != nullptr);
	free(g);
	g = relire(chemin("r-acces.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " jour neuf acces\n") != nullptr && strstr(g, "veille") == nullptr);
	free(g);
	// Même jour une seconde fois : rien n'est écrasé, le journal continue dans son fichier.
	err = (struct erreur){};
	VERIFIE(!journal_tourner("2026-12-03", &err));
	VERIFIE(strstr(err.texte, "r.log.2026-12-03") != nullptr);
	journal_ecrire(NIVEAU_INFO, "encore");
	g = relire(chemin("r.log.2026-12-03"), &n);
	VERIFIE(g != nullptr && strstr(g, "encore") == nullptr && strstr(g, " veille\n") != nullptr);
	free(g);
	g = relire(chemin("r.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " encore\n") != nullptr);
	free(g);
	static const char *const faux[] = {"2026-12-3", "2026/12/03", "2026-12-031", "../x-12-03", ""};
	for (size_t k = 0; k < sizeof faux / sizeof faux[0]; k++) {
		VERIFIE(!journal_tourner(faux[k], &err));
	}
	// Même fichier pour les deux journaux : renommé une fois, sans erreur.
	VERIFIE(journal_ouvrir(chemin("m.log"), chemin("m.log"), NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "un");
	VERIFIE(journal_tourner("2026-12-04", &err));
	VERIFIE(existe("m.log.2026-12-04") && existe("m.log"));
	journal_acces("deux");
	g = relire(chemin("m.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " deux\n") != nullptr && strstr(g, " un\n") == nullptr);
	free(g);
	g = relire(chemin("m.log.2026-12-04"), &n);
	VERIFIE(g != nullptr && strstr(g, " un\n") != nullptr && strstr(g, "deux") == nullptr);
	free(g);
	// Journal qui est un lien : ni le lien ni sa cible ne sont renommés, les lignes y restent.
	creer("cible.log");
	VERIFIE(symlink(chemin("cible.log"), chemin("lien.log")) == 0);
	VERIFIE(journal_ouvrir(chemin("lien.log"), nullptr, NIVEAU_INFO, &err));
	VERIFIE(journal_tourner("2026-12-04", &err));
	VERIFIE(!existe("lien.log.2026-12-04") && !existe("cible.log.2026-12-04"));
	journal_ecrire(NIVEAU_INFO, "par le lien");
	struct stat st;
	VERIFIE(lstat(chemin("lien.log"), &st) == 0 && S_ISLNK(st.st_mode));
	g = relire(chemin("cible.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " par le lien\n") != nullptr);
	free(g);
	journal_fermer();
}

// Date locale `jour` à midi.
[[nodiscard]] static time_t midi(int an, int mois, int jour)
{
	struct tm tm = {.tm_year = an - 1900, .tm_mon = mois - 1, .tm_mday = jour, .tm_hour = 12, .tm_isdst = -1};
	return mktime(&tm);
}

static void dater(const char *nom, time_t t)
{
	const struct timespec ts[2] = {{.tv_sec = t}, {.tv_sec = t}};
	VERIFIE(utimensat(AT_FDCWD, chemin(nom), ts, 0) == 0);
}

// Écrit `n` octets dans le fichier `nom` du dossier d'essai.
static void remplir(const char *nom, size_t n)
{
	FILE *f = fopen(chemin(nom), "w");
	VERIFIE(f != nullptr);
	if (f != nullptr) {
		for (size_t k = 0; k < n; k++) {
			(void)fputc('x', f);
		}
		(void)fclose(f);
	}
}

// Plafond de taille : les fichiers datés les plus anciens partent d'abord, le courant jamais.
static void essai_plafond(void)
{
	struct erreur err = {};
	remplir("c.log", 100);
	VERIFIE(journal_ouvrir(chemin("c.log"), chemin("ca.log"), NIVEAU_INFO, &err));
	remplir("ca.log", 100);
	remplir("c.log.2026-11-01", 300);  // le plus vieux : effacé
	remplir("ca.log.2026-11-02", 300); // effacé (journal d'accès, compté avec l'autre)
	remplir("c.log.2026-11-03", 300);  // gardé
	remplir("c.log.2026-11-3", 5000);  // autre nom : ni compté ni effacé
	VERIFIE(symlink(chemin("c.log.2026-11-03"), chemin("c.log.2026-10-01")) == 0); // lien : ignoré
	size_t echecs = 99;
	// 1 100 octets en tout (dont 200 courants) ; plafond 500 : deux fichiers datés partent.
	VERIFIE_ENTIERS(journal_plafonner(500, &echecs), 2);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(!existe("c.log.2026-11-01") && !existe("ca.log.2026-11-02"));
	VERIFIE(existe("c.log.2026-11-03") && existe("c.log.2026-11-3") && existe("c.log.2026-10-01") &&
		existe("c.log") && existe("ca.log"));
	// Déjà sous le plafond : rien.
	VERIFIE_ENTIERS(journal_plafonner(500, &echecs), 0);
	// Plafond plus bas que les journaux courants : tous les datés partent, les courants restent.
	VERIFIE_ENTIERS(journal_plafonner(10, &echecs), 1);
	VERIFIE(!existe("c.log.2026-11-03") && existe("c.log") && existe("ca.log"));
	journal_fermer();
	VERIFIE_ENTIERS(journal_plafonner(0, &echecs), 0); // aucun journal ouvert : rien
}

// Rattrapage au démarrage : un journal écrit un jour passé prend le nom de ce jour.
static void essai_rattrapage(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("t.log"), chemin("ta.log"), NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "lundi");
	journal_acces("mardi");
	dater("t.log", midi(2026, 11, 30));
	dater("ta.log", midi(2026, 12, 1));
	VERIFIE(journal_rattraper("2026-12-02", &err));
	journal_ecrire(NIVEAU_INFO, "mercredi");
	size_t n;
	char *g = relire(chemin("t.log.2026-11-30"), &n);
	VERIFIE(g != nullptr && strstr(g, " lundi\n") != nullptr && strstr(g, "mercredi") == nullptr);
	free(g);
	g = relire(chemin("ta.log.2026-12-01"), &n);
	VERIFIE(g != nullptr && strstr(g, " mardi\n") != nullptr);
	free(g);
	g = relire(chemin("t.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " mercredi\n") != nullptr && strstr(g, "lundi") == nullptr);
	free(g);
	// Écrit aujourd'hui (le jour donné) : gardé tel quel. Vide : gardé.
	dater("t.log", midi(2026, 12, 2));
	VERIFIE(journal_rattraper("2026-12-02", &err));
	VERIFIE(!existe("t.log.2026-12-02") && existe("t.log"));
	dater("ta.log", midi(2026, 11, 1));
	VERIFIE(journal_rattraper("2026-12-02", &err));
	VERIFIE(!existe("ta.log.2026-11-01"));
	VERIFIE(!journal_rattraper("2026-12-2", &err));
	journal_fermer();
}

// Effacement : seuls les fichiers ordinaires « nom.AAAA-MM-JJ » d'avant la limite partent.
static void essai_purge(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("p.log"), chemin("pa.log"), NIVEAU_INFO, &err));
	creer("p.log.2026-08-01");  // effacé
	creer("pa.log.2026-08-31"); // effacé (journal d'accès)
	creer("p.log.2026-09-01");  // gardé : le jour limite
	creer("p.log.2026-12-01");  // gardé
	creer("pa.log.2026-12-01"); // gardé (et rend la date du jour crédible pour le journal d'accès)
	creer("p.log.2026-8-01");   // autre nom
	creer("p.log.2026-08-01x");
	creer("pp.log.2026-01-01");
	creer("cible");
	VERIFIE(symlink(chemin("cible"), chemin("p.log.2025-02-02")) == 0); // lien : gardé, cible aussi
	VERIFIE(mkdir(chemin("p.log.2025-01-01"), 0700) == 0);            // dossier : gardé
	size_t echecs = 99;
	bool refuse = true;
	// Horloge peut-être fausse : aucun fichier daté de « recent » ou après, rien n'est effacé.
	VERIFIE_ENTIERS(journal_purger("2026-09-01", "2026-12-02", &echecs, &refuse), 0);
	VERIFIE(refuse);
	VERIFIE(existe("p.log.2026-08-01") && existe("pa.log.2026-08-31"));
	VERIFIE_ENTIERS(journal_purger("2026-09-01", "2026-12-01", &echecs, &refuse), 2);
	VERIFIE(!refuse);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(!existe("p.log.2026-08-01") && !existe("pa.log.2026-08-31"));
	VERIFIE(existe("p.log.2026-09-01") && existe("p.log.2026-12-01") && existe("p.log.2026-8-01") &&
		existe("p.log.2026-08-01x") && existe("pp.log.2026-01-01") && existe("p.log.2025-02-02") &&
		existe("cible") && existe("p.log.2025-01-01") && existe("p.log") && existe("pa.log"));
	VERIFIE_ENTIERS(journal_purger("2026-9-01", "2026-12-01", &echecs, &refuse), 0); // limite invalide : rien
	VERIFIE_ENTIERS(journal_purger("2026-09-01", "2026-12-1", &echecs, &refuse), 0);
	// Rien d'assez vieux : pas de refus annoncé, même sans fichier récent.
	VERIFIE_ENTIERS(journal_purger("2020-01-01", "2099-01-01", &echecs, &refuse), 0);
	VERIFIE(!refuse);
	journal_fermer();
	VERIFIE_ENTIERS(journal_purger("2099-01-01", "2026-12-01", &echecs, &refuse), 0); // aucun journal ouvert : rien
	VERIFIE(existe("p.log.2026-12-01"));
	VERIFIE(rmdir(chemin("p.log.2025-01-01")) == 0);
}

// Le journal courant n'est jamais effacé (journaux.md § 6), même quand son nom a la forme d'un
// fichier daté de l'autre journal (relecture du 04/12/2026 : `access_log: g.log.2020-01-01` à
// côté de `log: g.log` était effacé par l'âge et par le plafond, et ses lignes perdues).
static void essai_courant_nom_date(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("g.log"), chemin("g.log.2020-01-01"), NIVEAU_INFO, &err));
	journal_acces("acces");
	creer("g.log.2026-12-01"); // rend la date du jour crédible (garde d'horloge)
	size_t echecs = 99;
	bool refuse = true;
	VERIFIE_ENTIERS(journal_purger("2026-09-01", "2026-12-01", &echecs, &refuse), 0);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(existe("g.log.2020-01-01"));
	// 330 octets en tout (journal d'accès : 30, daté : 300) : sous un plafond de 340, rien ne
	// part (le journal d'accès n'est compté qu'une fois, pas aussi comme daté de g.log).
	remplir("g.log.2026-12-01", 300);
	VERIFIE_ENTIERS(journal_plafonner(340, &echecs), 0);
	VERIFIE(existe("g.log.2026-12-01"));
	VERIFIE_ENTIERS(journal_plafonner(0, &echecs), 1); // seul g.log.2026-12-01 part
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(existe("g.log.2020-01-01") && !existe("g.log.2026-12-01"));
	journal_acces("encore");
	journal_fermer();
	size_t n;
	char *a = relire(chemin("g.log.2020-01-01"), &n);
	VERIFIE(a != nullptr && strstr(a, " acces\n") != nullptr && strstr(a, " encore\n") != nullptr);
	free(a);
}

// Réouverture refusée après la rotation (plus de descripteur libre, dossier plein ou interdit) :
// les lignes continuent dans le fichier daté, qui est alors le journal courant et ne doit pas
// être effacé par le plafond (relecture du 04/12/2026 : il l'était, et tout ce qui suivait
// partait dans un fichier effacé jusqu'à la rotation suivante).
static void essai_reouverture_refusee(void)
{
	struct erreur err = {};
	VERIFIE(journal_ouvrir(chemin("o.log"), nullptr, NIVEAU_INFO, &err));
	journal_ecrire(NIVEAU_INFO, "veille");
	struct rlimit avant;
	VERIFIE(getrlimit(RLIMIT_NOFILE, &avant) == 0);
	struct rlimit basse = avant;
	basse.rlim_cur = 64;
	VERIFIE(setrlimit(RLIMIT_NOFILE, &basse) == 0);
	int pris[64];
	size_t nb = 0;
	while (nb < 64) {
		int fd = open("/dev/null", O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			break;
		}
		pris[nb++] = fd;
	}
	VERIFIE(!journal_tourner("2026-12-03", &err)); // renommé, mais rouvert impossible
	VERIFIE(journal_reessayer() == JOURNAL_REOUVERTURE_REFUSEE); // toujours pas de descripteur
	for (size_t k = 0; k < nb; k++) {
		(void)close(pris[k]);
	}
	VERIFIE(setrlimit(RLIMIT_NOFILE, &avant) == 0);
	// (« o.log » n'est pas vérifié absent : sous valgrind, open crée le fichier avant de rendre
	// EMFILE.)
	VERIFIE(existe("o.log.2026-12-03"));
	journal_ecrire(NIVEAU_INFO, "apres");
	size_t echecs = 99;
	VERIFIE_ENTIERS(journal_plafonner(0, &echecs), 0);
	VERIFIE_ENTIERS(echecs, 0);
	VERIFIE(existe("o.log.2026-12-03"));
	journal_ecrire(NIVEAU_INFO, "toujours");
	// Descripteurs rendus : la réouverture retentée réussit, une fois ; les lignes suivantes vont
	// au journal sous son nom.
	VERIFIE(journal_reessayer() == JOURNAL_REOUVERTS);
	VERIFIE(journal_reessayer() == JOURNAL_REOUVERTURE_RIEN);
	journal_ecrire(NIVEAU_INFO, "rouvert");
	journal_fermer();
	size_t n;
	char *g = relire(chemin("o.log.2026-12-03"), &n);
	VERIFIE(g != nullptr && strstr(g, " veille\n") != nullptr && strstr(g, " apres\n") != nullptr &&
		strstr(g, " toujours\n") != nullptr && strstr(g, "rouvert") == nullptr);
	free(g);
	g = relire(chemin("o.log"), &n);
	VERIFIE(g != nullptr && strstr(g, " rouvert\n") != nullptr && strstr(g, "toujours") == nullptr);
	free(g);
	VERIFIE(journal_reessayer() == JOURNAL_REOUVERTURE_RIEN); // fermé : rien à rouvrir
}

static void nettoyer(void)
{
	static const char *const noms[] = {"general.log", "acces.log", "long.log",       "long-acces.log",
					   "garde.log",   "autre.log", "garde-acces.log", "r.log", "r-acces.log",
					   "r.log.2026-12-03", "r-acces.log.2026-12-03", "m.log", "m.log.2026-12-04",
					   "p.log", "pa.log", "p.log.2026-09-01", "p.log.2026-12-01", "p.log.2026-8-01",
					   "p.log.2026-08-01x", "pp.log.2026-01-01", "cible", "p.log.2025-02-02", "pa.log.2026-12-01",
					   "cible.log", "lien.log", "t.log", "ta.log", "t.log.2026-11-30", "ta.log.2026-12-01", "c.log", "ca.log", "c.log.2026-11-3", "c.log.2026-10-01",
					   "g.log", "g.log.2020-01-01", "g.log.2026-12-01", "o.log", "o.log.2026-12-03"};
	for (size_t k = 0; k < sizeof noms / sizeof noms[0]; k++) {
		(void)unlink(chemin(noms[k]));
	}
	(void)rmdir(dossier);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	if (mkdtemp(dossier) == nullptr) {
		perror("mkdtemp");
		return 1;
	}
	ESSAI(essai_echappement_bornes);
	ESSAI(essai_ecriture);
	ESSAI(essai_ligne_longue);
	ESSAI(essai_ouverture_refusee);
	ESSAI(essai_rotation);
	ESSAI(essai_purge);
	ESSAI(essai_rattrapage);
	ESSAI(essai_plafond);
	ESSAI(essai_courant_nom_date);
	ESSAI(essai_reouverture_refusee);
	nettoyer();
	return harnais_bilan();
}
