// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais de la lecture de sourcetable.dat (docs/contrats/sourcetable.md), dont tous les fichiers
// réels connus : banc (banc/config/rtkc/), en-tête du déploiement, et les jeux fabriqués
// pour ce dépôt (tests/donnees/fabriquees/). À lancer depuis la racine du dépôt.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "harnais.h"
#include "table/sourcetable.h"

#define BANC "banc/config/rtkc/"
#define FAB "tests/donnees/fabriquees/"

[[nodiscard]] static bool charger(const char *chemin, struct sourcetable *st)
{
	struct erreur err;
	bool ok = sourcetable_lire_fichier(chemin, st, &err);
	if (!ok) {
		fprintf(stderr, "    %s:%lu: %s\n", chemin, err.ligne, err.texte);
	}
	return ok;
}

// Vérifie l'ordre des points de montage (ordre des octets).
static void verifier_tri(const struct sourcetable *st)
{
	for (size_t k = 1; k < st->nb_str; k++) {
		VERIFIE(strcmp(st->str[k - 1].mountpoint, st->str[k].mountpoint) < 0);
	}
}

static void essai_banc(void)
{
	struct sourcetable st;
	VERIFIE(charger(BANC "sourcetable.dat", &st));
	VERIFIE_ENTIERS(st.nb_entete, 2);
	VERIFIE_ENTIERS(st.nb_str, 6);
	if (st.nb_str != 6) {
		sourcetable_liberer(&st);
		return;
	}
	verifier_tri(&st);
	VERIFIE(strncmp(st.entete[0], "CAS;banc.invalid;2101;", 22) == 0);
	VERIFIE(strncmp(st.entete[1], "NET;BANC;", 9) == 0);
	// Ordre servi par l'actuel (01-sourcetable, API sourcetables) : BASE1 BASE2 BASE3 NEAR
	// NONEAR1 SSR1, alors que NEAR est la dernière ligne du fichier.
	static const char *const ORDRE[] = { "BASE1", "BASE2", "BASE3", "NEAR", "NONEAR1", "SSR1" };
	for (size_t k = 0; k < 6; k++) {
		VERIFIE_CHAINES(st.str[k].mountpoint, ORDRE[k]);
	}
	const struct str_entree *e = sourcetable_chercher(&st, "BASE1");
	VERIFIE(e != nullptr && e->lat == 48.85 && e->lon == 2.35 && !e->virtuel && !e->no_near);
	VERIFIE(e != nullptr && e->numero == 3);
	VERIFIE(e != nullptr && strcmp(e->ligne, "STR;BASE1;Paris;RTCM 3.3;1004(1),1005(10),1077(1);2;GPS;BANC;"
					   "FRA;48.85;2.35;0;0;Banc;none;B;N;9600;") == 0);
	e = sourcetable_chercher(&st, "NEAR");
	VERIFIE(e != nullptr && e->virtuel && e->nmea == 1);
	e = sourcetable_chercher(&st, "NONEAR1");
	VERIFIE(e != nullptr && e->no_near && !e->virtuel);
	e = sourcetable_chercher(&st, "SSR1");
	VERIFIE(e != nullptr && strcmp(e->format, "RTCM3 SSR") == 0);
	VERIFIE(sourcetable_chercher(&st, "base1") == nullptr); // casse comprise
	VERIFIE(sourcetable_chercher(&st, "INCONNU") == nullptr);
	VERIFIE_ENTIERS(st.avertissements.nb, 0);
	sourcetable_liberer(&st);

	VERIFIE(charger(BANC "sourcetable-base1-nonear.dat", &st));
	e = sourcetable_chercher(&st, "BASE1");
	VERIFIE(e != nullptr && e->no_near);
	VERIFIE_ENTIERS(st.nb_str, 6);
	sourcetable_liberer(&st);

	VERIFIE(charger(BANC "sourcetable-recharge.dat", &st));
	VERIFIE_ENTIERS(st.nb_str, 4);
	e = sourcetable_chercher(&st, "BASE4");
	VERIFIE(e != nullptr && e->lon == -0.58);
	sourcetable_liberer(&st);
}

// Jeux fabriqués pour ce dépôt (valeurs factices) : commentaires, lignes vides et en-têtes
// mêlés, STR dans le désordre, bases réelles et virtuelles (NMEA 1, 2, -1), `no-near`, format
// SSR, fins de ligne CRLF, fichier sans en-tête ni fin de ligne finale.
static void essai_fabriquees(void)
{
	struct sourcetable st;
	VERIFIE(charger(FAB "table-complete.dat", &st));
	VERIFIE_ENTIERS(st.nb_entete, 2);
	VERIFIE_ENTIERS(st.nb_str, 8);
	VERIFIE_ENTIERS(st.avertissements.nb, 0);
	verifier_tri(&st);
	if (st.nb_entete == 2) {
		VERIFIE(strncmp(st.entete[0], "CAS;essai.invalid;2101;", 23) == 0);
		VERIFIE(strncmp(st.entete[1], "NET;ESSAI;", 10) == 0);
	}
	static const char *const ORDRE[] = { "GRE2", "LYON1", "NEAR", "NEARMSM4", "PROCHE", "SSRX", "VIENN", "VRS1" };
	for (size_t k = 0; k < 8 && k < st.nb_str; k++) {
		VERIFIE_CHAINES(st.str[k].mountpoint, ORDRE[k]);
	}
	size_t virtuels = 0;
	for (size_t k = 0; k < st.nb_str; k++) {
		virtuels += st.str[k].virtuel;
	}
	VERIFIE_ENTIERS(virtuels, 4); // NEAR, NEARMSM4, PROCHE, VRS1
	const struct str_entree *e = sourcetable_chercher(&st, "LYON1");
	VERIFIE(e != nullptr && e->lat == 45.76 && e->lon == 4.84 && !e->virtuel && !e->no_near);
	VERIFIE(e != nullptr && e->numero == 11); // deux commentaires, un vide, CAS, un vide, NET, ...
	e = sourcetable_chercher(&st, "VRS1");
	VERIFIE(e != nullptr && e->virtuel && e->nmea == -1);
	e = sourcetable_chercher(&st, "NEARMSM4");
	VERIFIE(e != nullptr && e->virtuel && e->nmea == 2);
	e = sourcetable_chercher(&st, "VIENN");
	VERIFIE(e != nullptr && e->no_near && !e->virtuel);
	e = sourcetable_chercher(&st, "SSRX");
	VERIFIE(e != nullptr && strcmp(e->format, "RTCM 3 SSR") == 0 && !e->virtuel);
	VERIFIE(sourcetable_chercher(&st, "lyon1") == nullptr); // casse comprise
	sourcetable_liberer(&st);

	// Fins de ligne CRLF : le \r est retiré de chaque ligne.
	VERIFIE(charger(FAB "table-crlf.dat", &st));
	e = sourcetable_chercher(&st, "CRLF2");
	VERIFIE(e != nullptr && strchr(e->ligne, '\r') == nullptr && e->lon == -1.55);
	VERIFIE(st.nb_entete == 0 || strchr(st.entete[0], '\r') == nullptr);
	sourcetable_liberer(&st);

	static const struct {
		const char *fichier;
		size_t nb_str;
		size_t nb_entete;
	} AUTRES[] = {
		{ FAB "table-une-base.dat", 1, 0 },
		{ FAB "table-proches.dat", 3, 2 },
		{ FAB "table-sans-proche.dat", 2, 2 },
		{ FAB "table-crlf.dat", 2, 2 },
		{ "tests/donnees/deploy-sourcetable.header", 1, 2 },
	};
	for (size_t k = 0; k < sizeof AUTRES / sizeof AUTRES[0]; k++) {
		VERIFIE(charger(AUTRES[k].fichier, &st));
		VERIFIE_ENTIERS(st.nb_str, AUTRES[k].nb_str);
		VERIFIE_ENTIERS(st.nb_entete, AUTRES[k].nb_entete);
		VERIFIE_ENTIERS(st.avertissements.nb, 0);
		sourcetable_liberer(&st);
	}
	// Virtuels : un dans table-proches.dat, aucun dans table-sans-proche.dat.
	VERIFIE(charger(FAB "table-proches.dat", &st));
	e = sourcetable_chercher(&st, "PRES");
	VERIFIE(e != nullptr && e->virtuel && e->nmea == 1);
	sourcetable_liberer(&st);
	VERIFIE(charger(FAB "table-sans-proche.dat", &st));
	for (size_t k = 0; k < st.nb_str; k++) {
		VERIFIE(!st.str[k].virtuel);
	}
	sourcetable_liberer(&st);
}

[[nodiscard]] static bool lire(const char *texte, struct sourcetable *st, struct erreur *err)
{
	return sourcetable_lire_texte(texte, strlen(texte), st, err);
}

#define STR_OK(mp) "STR;" mp ";x;RTCM 3.3;;2;GPS;N;FRA;46.0;2.0;0;0;g;none;B;N;0;\n"

// En-têtes : servies telles quelles et dans l'ordre ; ce que l'actuel garde, on le garde.
static void essai_entetes(void)
{
	struct sourcetable st;
	struct erreur err;
	const char *t = "# commentaire\r\n"
			"\r\n"
			"CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/\r\n"
			"   \n"
			"FOO;ligne inconnue\n"
			"str;MIN;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n"
			"  STR;ESP;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;\n"
			"ENDSOURCETABLE\n" STR_OK("B") STR_OK("A") "STR;SANSFIN;s;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;";
	VERIFIE(lire(t, &st, &err));
	VERIFIE_ENTIERS(st.nb_entete, 6);
	VERIFIE_ENTIERS(st.nb_str, 3);
	if (st.nb_entete == 6) {
		VERIFIE_CHAINES(st.entete[0], "CAS;h;2101;X;Y;0;FRA;1;2;0.0.0.0;0;http://h/");
		VERIFIE_CHAINES(st.entete[1], "   ");
		VERIFIE_CHAINES(st.entete[2], "FOO;ligne inconnue");
		VERIFIE(strncmp(st.entete[3], "str;MIN", 7) == 0);
		VERIFIE(strncmp(st.entete[4], "  STR;ESP", 9) == 0);
		VERIFIE_CHAINES(st.entete[5], "ENDSOURCETABLE");
	}
	VERIFIE_ENTIERS(st.avertissements.nb, 2);
	if (st.avertissements.nb == 2) {
		VERIFIE(strstr(st.avertissements.textes[0], "ligne 4 :") != nullptr);
		VERIFIE(strstr(st.avertissements.textes[1], "ligne 8 :") != nullptr);
	}
	if (st.nb_str == 3) {
		VERIFIE_CHAINES(st.str[0].mountpoint, "A");
		VERIFIE_CHAINES(st.str[2].mountpoint, "SANSFIN");
		VERIFIE(st.str[2].virtuel);
	}
	sourcetable_liberer(&st);

	// Fichier vide : table vide (l'actuel sert alors « ENDSOURCETABLE » seul).
	VERIFIE(lire("", &st, &err));
	VERIFIE(st.nb_str == 0 && st.nb_entete == 0);
	sourcetable_liberer(&st);

	// Valeurs que l'actuel accepte et que l'on garde : position hors bornes, champ 12 négatif ou
	// 2, champs divers non numériques, longue ligne, espace dans un point de montage.
	t = "STR;LAT100;s;RTCM;;2;GPS;N;FRA;100;400;1;0;g;none;B;N;0;\n"
	    "STR;NM;m;RTCM;;2;GPS;N;FRA;46;2;-1;0;g;none;B;N;0;\n"
	    "STR;V2;m;RTCM;;2;GPS;N;FRA;46;2;2;0;g;none;B;N;0;\n"
	    "STR;BX;m;RTCM;;x;GPS;N;FRA;46;2;0;x;g;none;B;N;x;\n"
	    "STR;A B;m;RTCM;;2;GPS;N;FRA;1e1;2;0;0;g;none;B;N;0;relais NO-NEAR\n";
	VERIFIE(lire(t, &st, &err));
	VERIFIE_ENTIERS(st.nb_str, 5);
	const struct str_entree *e = sourcetable_chercher(&st, "NM");
	VERIFIE(e != nullptr && e->virtuel && e->nmea == -1);
	e = sourcetable_chercher(&st, "A B");
	VERIFIE(e != nullptr && e->no_near && e->lat == 10.0);
	sourcetable_liberer(&st);
}

static void refuse_n(const char *texte, size_t taille, unsigned long ligne, const char *fragment,
		     const char *fichier, int ligne_source)
{
	struct sourcetable st;
	struct erreur err;
	bool ok = sourcetable_lire_texte(texte, taille, &st, &err);
	harnais_verifier(!ok, "sourcetable refusée", fichier, ligne_source);
	if (ok) {
		sourcetable_liberer(&st);
		return;
	}
	harnais_verifier_entiers((long long)err.ligne, (long long)ligne, "ligne de l'erreur", fichier, ligne_source);
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
	harnais_verifier(strstr(err.texte, "SECRET") == nullptr, "aucune valeur lue dans le message", fichier,
			 ligne_source);
	harnais_verifier(st.str == nullptr && st.entete == nullptr && st.nb_str == 0, "table vide après échec",
			 fichier, ligne_source);
}

#define REFUSE(t, ligne, fragment) refuse_n((t), strlen(t), (ligne), (fragment), __FILE__, __LINE__)

// Refus : les cas où l'actuel s'arrête (« Can't parse line N in sourcetable ») et ceux qu'il
// ignore sans rien dire ou accepte de travers, refusés ici (écarts voulus, contrat § 2).
static void essai_refus(void)
{
	REFUSE("STR;COURT;SECRET;RTCM 3\n", 1, "4 champs au lieu de 19");
	REFUSE("CAS;x\nSTR;F18;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0\n", 2, "18 champs au lieu de 19");
	REFUSE("STR;F25;m;RTCM;;2;GPS;N;FRA;46;2;0;0;g;none;B;N;0;a;b;c;d;e;f;g\n", 1, "25 champs");
	REFUSE("STR;LATX;m;RTCM;;2;GPS;N;FRA;SECRET;xyz;0;0;g;none;B;N;0;\n", 1, "latitude (champ 10)");
	REFUSE("STR;LV;m;RTCM;;2;GPS;N;FRA;;2;0;0;g;none;B;N;0;\n", 1, "latitude");
	REFUSE("STR;LX;m;RTCM;;2;GPS;N;FRA;48.85x;2;0;0;g;none;B;N;0;\n", 1, "latitude");
	REFUSE("STR;LN;m;RTCM;;2;GPS;N;FRA;nan;2;0;0;g;none;B;N;0;\n", 1, "latitude");
	REFUSE("STR;LC;m;RTCM;;2;GPS;N;FRA;48,85;2;0;0;g;none;B;N;0;\n", 1, "latitude");
	REFUSE("STR;LO;m;RTCM;;2;GPS;N;FRA;48;1e400;0;0;g;none;B;N;0;\n", 1, "longitude (champ 11)");
	REFUSE("STR;NX;m;RTCM;;2;GPS;N;FRA;46;2;x;0;g;none;B;N;0;\n", 1, "champ 12");
	REFUSE("STR;NV;m;RTCM;;2;GPS;N;FRA;46;2;;0;g;none;B;N;0;\n", 1, "champ 12");
	REFUSE("STR;N1X;m;RTCM;;2;GPS;N;FRA;46;2;1x;0;g;none;B;N;0;\n", 1, "champ 12");
	REFUSE("STR;;s;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n", 1, "sans point de montage");
	REFUSE(STR_OK("D") "# c\n" STR_OK("D"), 3, "déjà décrit ligne 1");
	REFUSE("STR;CR;m\rx;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n", 1, "caractère de contrôle");
	REFUSE("CAS;\x01;x\n", 1, "caractère de contrôle (code 1)");
	static const char NUL[] = "STR;NUL;s\0x;RTCM;;2;GPS;N;FRA;46;2;1;0;g;none;B;N;0;\n";
	refuse_n(NUL, sizeof NUL - 1, 1, "caractère de contrôle (code 0)", __FILE__, __LINE__);

	// Ligne trop longue, trop de lignes, fichier trop gros.
	size_t n = SOURCETABLE_LIGNE_MAX + 2;
	char *t = malloc(n + 1);
	if (t != nullptr) {
		memset(t, 'x', n);
		t[n - 1] = '\n';
		t[n] = '\0';
		REFUSE(t, 1, "ligne trop longue");
		free(t);
	}
	size_t entetes = SOURCETABLE_ENTETE_MAX + 1;
	t = malloc(entetes * 4 + 1);
	if (t != nullptr) {
		for (size_t k = 0; k < entetes; k++) {
			memcpy(t + 4 * k, "CA;\n", 4);
		}
		t[entetes * 4] = '\0';
		REFUSE(t, (unsigned long)entetes, "lignes d'en-tête");
		free(t);
	}
	struct sourcetable st;
	struct erreur err;
	VERIFIE(!sourcetable_lire_texte("", (size_t)SOURCETABLE_TAILLE_MAX + 1, &st, &err));
	VERIFIE(strstr(err.texte, "trop grosse") != nullptr);
	VERIFIE(!sourcetable_lire_fichier("tests/donnees/absent.dat", &st, &err));
	VERIFIE(strstr(err.texte, "impossible d'ouvrir") != nullptr);
}

// Beaucoup de lignes STR : tri et recherche sur une grande table.
static void essai_grande_table(void)
{
	enum { NB = 5000 };
	size_t taille = (size_t)NB * 80 + 1;
	char *t = malloc(taille);
	if (t == nullptr) {
		VERIFIE(false);
		return;
	}
	size_t p = 0;
	for (int k = NB - 1; k >= 0; k--) {
		int n = snprintf(t + p, taille - p, "STR;M%05d;x;RTCM 3.3;;2;GPS;N;FRA;46.%d;2.0;0;0;g;none;B;N;0;\n", k,
				 k);
		p += (size_t)n;
	}
	struct sourcetable st;
	struct erreur err;
	VERIFIE(sourcetable_lire_texte(t, p, &st, &err));
	VERIFIE_ENTIERS(st.nb_str, NB);
	verifier_tri(&st);
	const struct str_entree *e = sourcetable_chercher(&st, "M04321");
	VERIFIE(e != nullptr && e->numero == NB - 4321);
	VERIFIE(sourcetable_chercher(&st, "M5") == nullptr);
	sourcetable_liberer(&st);
	free(t);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_banc);
	ESSAI(essai_fabriquees);
	ESSAI(essai_entetes);
	ESSAI(essai_refus);
	ESSAI(essai_grande_table);
	return harnais_bilan();
}
