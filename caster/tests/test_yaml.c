// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Essais du lecteur YAML (docs/contrats/yaml.md).

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config/yaml.h"
#include "harnais.h"

[[nodiscard]] static struct yaml_noeud *lire(const char *texte, struct erreur *err)
{
	return yaml_lire(texte, strlen(texte), err);
}

// Vérifie que `texte` est refusé à la ligne `ligne` avec un message contenant `fragment`.
static void refuse_n(const char *texte, size_t taille, unsigned long ligne, const char *fragment,
		     const char *fichier, int ligne_source)
{
	struct erreur err;
	struct yaml_noeud *n = yaml_lire(texte, taille, &err);
	harnais_verifier(n == nullptr, "document refusé", fichier, ligne_source);
	yaml_liberer(n);
	harnais_verifier_entiers((long long)err.ligne, (long long)ligne, "ligne de l'erreur", fichier,
				 ligne_source);
	bool trouve = strstr(err.texte, fragment) != nullptr;
	harnais_verifier(trouve, fragment, fichier, ligne_source);
	if (!trouve) {
		fprintf(stderr, "    message : %s\n", err.texte);
	}
}

#define REFUSE(texte, ligne, fragment) refuse_n((texte), strlen(texte), (ligne), (fragment), __FILE__, __LINE__)

[[nodiscard]] static const char *valeur(const struct yaml_noeud *map, const char *cle)
{
	const struct yaml_paire *p = yaml_chercher(map, cle);
	if (p == nullptr || p->valeur->genre != YAML_SCALAIRE) {
		return nullptr;
	}
	return p->valeur->texte;
}

// ---------------------------------------------------------------------------------------------

static void essai_correspondance_simple(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("a: 1\nb:   deux mots  \nc:\t\ttrois\n", &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(n->genre, YAML_CORRESPONDANCE);
	VERIFIE_ENTIERS(n->nb_paires, 3);
	VERIFIE_CHAINES(valeur(n, "a"), "1");
	VERIFIE_CHAINES(valeur(n, "b"), "deux mots");
	VERIFIE_CHAINES(valeur(n, "c"), "trois");
	VERIFIE_ENTIERS(yaml_chercher(n, "c")->ligne, 3);
	VERIFIE(yaml_chercher(n, "d") == nullptr);
	VERIFIE(!yaml_chercher(n, "a")->valeur->entre_guillemets);
	yaml_liberer(n);
}

static void essai_sequence_de_correspondances(void)
{
	struct erreur err;
	const char *t = "#\n"
			"listen:\n"
			"  - port:\t\t2101\n"
			"    ip:\t\t\t127.0.0.1\n"
			"  # commentaire entre deux éléments\n"
			"\t# commentaire après tabulation\n"
			"  - port:   2104\n"
			"\n"
			"    ip:     ::1\n"
			"    proxy_protocol: true # fin de ligne\n"
			"log: x\n";
	struct yaml_noeud *n = lire(t, &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	const struct yaml_paire *p = yaml_chercher(n, "listen");
	VERIFIE(p != nullptr && p->valeur->genre == YAML_SEQUENCE);
	if (p != nullptr && p->valeur->genre == YAML_SEQUENCE) {
		VERIFIE_ENTIERS(p->valeur->nb_elements, 2);
		VERIFIE_CHAINES(valeur(p->valeur->elements[0], "ip"), "127.0.0.1");
		VERIFIE_CHAINES(valeur(p->valeur->elements[1], "ip"), "::1");
		VERIFIE_CHAINES(valeur(p->valeur->elements[1], "proxy_protocol"), "true");
		VERIFIE_ENTIERS(p->valeur->elements[1]->ligne, 7);
	}
	VERIFIE_CHAINES(valeur(n, "log"), "x");
	yaml_liberer(n);
}

static void essai_sequence_au_niveau_de_la_cle(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("a:\n- x: 1\n  y: 2\n- z: 3\nb: 4\n", &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		return;
	}
	const struct yaml_paire *p = yaml_chercher(n, "a");
	VERIFIE(p->valeur->genre == YAML_SEQUENCE && p->valeur->nb_elements == 2);
	VERIFIE_CHAINES(valeur(p->valeur->elements[0], "y"), "2");
	VERIFIE_CHAINES(valeur(n, "b"), "4");
	yaml_liberer(n);
}

static void essai_sequence_de_scalaires(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("t:\n  - 172.31.254.2/32\n  - 'b'\n  -   c  # note\n", &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		return;
	}
	const struct yaml_noeud *s = yaml_chercher(n, "t")->valeur;
	VERIFIE_ENTIERS(s->nb_elements, 3);
	VERIFIE_CHAINES(s->elements[0]->texte, "172.31.254.2/32");
	VERIFIE_CHAINES(s->elements[1]->texte, "b");
	VERIFIE_CHAINES(s->elements[2]->texte, "c");
	yaml_liberer(n);
}

static void essai_sequences_en_ligne(void)
{
	struct erreur err;
	struct yaml_noeud *n =
		lire("a:\t[ \"127.0.0.1\" ]\nb: [\"127.0.0.1/32\"]\nc: [x, y ,z,]\nd: []\ne: ['p''q', \"r\"] # n\n",
		     &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	const struct yaml_noeud *a = yaml_chercher(n, "a")->valeur;
	VERIFIE(a->genre == YAML_SEQUENCE && a->nb_elements == 1);
	VERIFIE_CHAINES(a->elements[0]->texte, "127.0.0.1");
	VERIFIE_CHAINES(yaml_chercher(n, "b")->valeur->elements[0]->texte, "127.0.0.1/32");
	const struct yaml_noeud *c = yaml_chercher(n, "c")->valeur;
	VERIFIE_ENTIERS(c->nb_elements, 3);
	VERIFIE_CHAINES(c->elements[1]->texte, "y");
	VERIFIE_CHAINES(c->elements[2]->texte, "z");
	VERIFIE_ENTIERS(yaml_chercher(n, "d")->valeur->nb_elements, 0);
	VERIFIE_ENTIERS(yaml_chercher(n, "d")->valeur->genre, YAML_SEQUENCE);
	VERIFIE_CHAINES(yaml_chercher(n, "e")->valeur->elements[0]->texte, "p'q");
	yaml_liberer(n);
}

static void essai_guillemets(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("a: \"x\\ty\\x41\\u00e9\\\"\\\\\\/ #\"  # c\nb: 'l''apostrophe #'\n"
				    "c: \"\"\nd: '/tmp/%Y%m%d-%H%M%S.log'\n",
				    &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	VERIFIE_CHAINES(valeur(n, "a"), "x\tyAé\"\\/ #");
	VERIFIE_CHAINES(valeur(n, "b"), "l'apostrophe #");
	VERIFIE_CHAINES(valeur(n, "c"), "");
	VERIFIE_CHAINES(valeur(n, "d"), "/tmp/%Y%m%d-%H%M%S.log");
	VERIFIE(yaml_chercher(n, "a")->valeur->entre_guillemets);
	yaml_liberer(n);
}

static void essai_scalaires_simples(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("u: http://h:80/x\nv: a#b\nw: 1005,1006, 1008\nx: -1\ny: 12:30\n"
				    "z: é è « »\n",
				    &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	VERIFIE_CHAINES(valeur(n, "u"), "http://h:80/x");
	VERIFIE_CHAINES(valeur(n, "v"), "a#b");
	VERIFIE_CHAINES(valeur(n, "w"), "1005,1006, 1008");
	VERIFIE_CHAINES(valeur(n, "x"), "-1");
	VERIFIE_CHAINES(valeur(n, "y"), "12:30");
	VERIFIE_CHAINES(valeur(n, "z"), "é è « »");
	yaml_liberer(n);
}

static void essai_valeurs_nulles_et_suivantes(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("a:\nb: 1\nc:  # rien\nd:\n  valeur seule\n", &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		return;
	}
	VERIFIE_ENTIERS(yaml_chercher(n, "a")->valeur->genre, YAML_NUL);
	VERIFIE_ENTIERS(yaml_chercher(n, "c")->valeur->genre, YAML_NUL);
	VERIFIE_CHAINES(valeur(n, "d"), "valeur seule");
	yaml_liberer(n);
}

static void essai_imbrication(void)
{
	struct erreur err;
	const char *t = "rtcm_filter:\n"
			"    - apply:\t\tNEAR4\n"
			"      pass:\t\t1005,1006\n"
			"      convert:\n"
			"        - types:\t1077,1087\n"
			"          conversion:\tmsm7_4\n"
			"        -\n"
			"          types: 1\n"
			"x: - - 1\n";
	struct yaml_noeud *n = lire(t, &err);
	VERIFIE(n == nullptr); // « x: - - 1 » est refusé
	VERIFIE_ENTIERS(err.ligne, 9);
	n = yaml_lire(t, strlen(t) - strlen("x: - - 1\n"), &err);
	VERIFIE(n != nullptr);
	if (n == nullptr) {
		fprintf(stderr, "    %lu: %s\n", err.ligne, err.texte);
		return;
	}
	const struct yaml_noeud *f = yaml_chercher(n, "rtcm_filter")->valeur->elements[0];
	VERIFIE_CHAINES(valeur(f, "apply"), "NEAR4");
	const struct yaml_noeud *c = yaml_chercher(f, "convert")->valeur;
	VERIFIE_ENTIERS(c->nb_elements, 2);
	VERIFIE_CHAINES(valeur(c->elements[0], "conversion"), "msm7_4");
	VERIFIE_CHAINES(valeur(c->elements[1], "types"), "1");
	yaml_liberer(n);

	n = lire("- - a\n  - b\n- c\n-\n", &err);
	VERIFIE(n != nullptr && n->genre == YAML_SEQUENCE && n->nb_elements == 3);
	if (n != nullptr) {
		VERIFIE_ENTIERS(n->elements[0]->nb_elements, 2);
		VERIFIE_CHAINES(n->elements[0]->elements[1]->texte, "b");
		VERIFIE_ENTIERS(n->elements[2]->genre, YAML_NUL);
	}
	yaml_liberer(n);
}

static void essai_fins_de_ligne_bom_documents(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("\xEF\xBB\xBF" "a: 1\r\nb: 2", &err);
	VERIFIE(n != nullptr);
	if (n != nullptr) {
		VERIFIE_CHAINES(valeur(n, "a"), "1");
		VERIFIE_CHAINES(valeur(n, "b"), "2");
	}
	yaml_liberer(n);

	n = lire("", &err);
	VERIFIE(n != nullptr && n->genre == YAML_NUL);
	yaml_liberer(n);
	n = lire("# rien\n\n   \t\n", &err);
	VERIFIE(n != nullptr && n->genre == YAML_NUL);
	yaml_liberer(n);
	n = lire("# en-tête\n--- # début\na: 1\n", &err);
	VERIFIE(n != nullptr && n->genre == YAML_CORRESPONDANCE);
	yaml_liberer(n);
	n = lire("  a: 1\n  b: 2\n", &err);
	VERIFIE(n != nullptr && n->nb_paires == 2);
	yaml_liberer(n);
}

static void essai_refus_structure(void)
{
	REFUSE("a:\n\tb: 1\n", 2, "tabulation dans l'indentation");
	REFUSE("a:\n  b: 1\n   c: 2\n", 3, "indentation inattendue");
	REFUSE("a: 1\n  b: 2\n", 2, "plusieurs lignes");
	REFUSE("a:\n  b: 1\n c: 2\n", 3, "indentation inattendue");
	REFUSE("  a: 1\nb: 2\n", 2, "indentation inattendue");
	REFUSE("a: 1\n- b\n", 2, "inattendu ici");
	REFUSE("l:\n  - a\n    b: 1\n", 3, "indentation inattendue");
	REFUSE("l:\n  -\tb\n", 2, "tabulation après « - »");
	REFUSE("a: 1\na: 2\n", 2, "clé en double « a » (déjà ligne 1)");
	REFUSE("a: 1\n\"b\": 2\n", 2, "clé entre guillemets");
	REFUSE("'b': 2\n", 1, "clé entre guillemets");
	REFUSE("a: 1\n? b\n", 2, "clé complexe");
	REFUSE("a: 1\nb c\n", 2, "« clé: valeur » attendu");
	REFUSE("a: 1\n---\nb: 2\n", 2, "plusieurs documents");
	REFUSE("--- a\n", 1, "après « --- »");
	REFUSE("a: 1\n...\n", 2, "fin de document");
	REFUSE("%YAML 1.2\na: 1\n", 1, "directive");
	REFUSE("a: |\n  x\n", 1, "scalaire en bloc");
	REFUSE("a: >\n", 1, "scalaire en bloc");
	REFUSE("a: &x 1\n", 1, "ancres");
	REFUSE("a: *x\n", 1, "ancres");
	REFUSE("a: !!str 1\n", 1, "ancres");
	REFUSE("a: {b: 1}\n", 1, "{ }");
	REFUSE("a: b: c\n", 1, "« : » dans une valeur");
	REFUSE("a: b:\n", 1, "« : » dans une valeur");
	REFUSE("a: - b\n", 1, "« - » inattendu");
	REFUSE("a: @x\n", 1, "indicateur YAML");
	REFUSE("a: `x\n", 1, "indicateur YAML");
	REFUSE("a: 'x' y\n", 1, "texte inattendu après la valeur");
	REFUSE("a: \"x\"# c\n", 1, "texte inattendu");
}

static void essai_refus_valeurs(void)
{
	REFUSE("a: \"x\n", 1, "guillemet fermant manquant");
	REFUSE("a: 'x\n", 1, "apostrophe fermante manquante");
	REFUSE("a: [x, y\n", 1, "« ] » manquant");
	REFUSE("a: [x # c]\n", 1, "« ] » manquant");
	REFUSE("a: [x, [y]]\n", 1, "imbriquée");
	REFUSE("a: [x, {y: 1}]\n", 1, "imbriquée");
	REFUSE("a: [x,,y]\n", 1, "élément vide");
	REFUSE("a: [x y z w: v]\n", 1, "« : » dans une valeur");
	REFUSE("a: [\"x\" y]\n", 1, "« , » ou « ] » attendu");
	REFUSE("a: [x] y\n", 1, "texte inattendu");
	REFUSE("a: \"\\n\"\n", 1, "contrôle interdit");
	REFUSE("a: \"\\0\"\n", 1, "contrôle interdit");
	REFUSE("a: \"\\q\"\n", 1, "inconnu");
	REFUSE("a: \"\\x4\"\n", 1, "hexadécimaux");
	REFUSE("a: \"\\u0000\"\n", 1, "interdit");
	REFUSE("a: \"\\x85\"\n", 1, "interdit");
	REFUSE("a: \"\\ud800\"\n", 1, "interdit");
	REFUSE("a: \"x\\", 1, "échappement incomplet");
}

static void essai_refus_octets(void)
{
	refuse_n("a: x\0y\n", 7, 1, "caractère interdit", __FILE__, __LINE__);
	REFUSE("a: 1\nb: \xC3\x28\n", 2, "UTF-8 invalide");
	REFUSE("a: \xE0\x80\x80\n", 1, "UTF-8 invalide");     // trop longue
	REFUSE("a: \xED\xA0\x80\n", 1, "UTF-8 invalide");     // surrogat
	REFUSE("a: \xF4\x90\x80\x80\n", 1, "UTF-8 invalide"); // au-delà de U+10FFFF
	REFUSE("a: \xC3", 1, "UTF-8 invalide");               // tronquée
	REFUSE("a: 1\rb: 2\n", 1, "retour chariot isolé");
	REFUSE("a: \x1b[0m\n", 1, "caractère interdit");
	REFUSE("a: \x7f\n", 1, "caractère interdit");
	REFUSE("a: \xC2\x85\n", 1, "caractère interdit");
}

static void essai_bornes(void)
{
	// Ligne trop longue.
	size_t n = YAML_LIGNE_MAX + 10;
	char *t = malloc(n + 1);
	VERIFIE(t != nullptr);
	if (t == nullptr) {
		return;
	}
	memset(t, 'x', n);
	memcpy(t, "a: ", 3);
	t[n] = '\0';
	REFUSE(t, 1, "ligne trop longue");
	t[YAML_LIGNE_MAX] = '\0'; // exactement la longueur maximale : admise
	struct erreur err;
	struct yaml_noeud *r = lire(t, &err);
	VERIFIE(r != nullptr);
	yaml_liberer(r);
	free(t);

	// Fichier trop gros (rien n'est lu au-delà de la taille).
	t = calloc((size_t)YAML_TAILLE_MAX + 1, 1);
	VERIFIE(t != nullptr);
	if (t != nullptr) {
		refuse_n(t, (size_t)YAML_TAILLE_MAX + 1, 0, "fichier trop gros", __FILE__, __LINE__);
		free(t);
	}

	// Imbrication : sur une ligne (« - - - … ») et par l'indentation.
	char profond[256] = "";
	for (int k = 0; k < YAML_PROFONDEUR_MAX + 2; k++) {
		strcat(profond, "- ");
	}
	strcat(profond, "x\n");
	REFUSE(profond, 1, "imbrication trop profonde");
	char admis[256] = "";
	for (int k = 0; k < YAML_PROFONDEUR_MAX - 1; k++) {
		strcat(admis, "- ");
	}
	strcat(admis, "x\n");
	r = lire(admis, &err);
	VERIFIE(r != nullptr);
	yaml_liberer(r);
	char marches[2048] = "";
	for (int k = 0; k < YAML_PROFONDEUR_MAX + 2; k++) {
		size_t l = strlen(marches);
		snprintf(marches + l, sizeof marches - l, "%*sa:\n", 2 * k, "");
	}
	strcat(marches, "                                          x\n");
	REFUSE(marches, YAML_PROFONDEUR_MAX + 1, "imbrication trop profonde");

	// Trop d'éléments dans une séquence, trop de clés.
	size_t taille = 4 * (YAML_ELEMENTS_MAX + 1) + 1;
	t = malloc(taille * 4);
	VERIFIE(t != nullptr);
	if (t == nullptr) {
		return;
	}
	t[0] = '\0';
	size_t pos = 0;
	for (int k = 0; k <= YAML_ELEMENTS_MAX; k++) {
		memcpy(t + pos, "- a\n", 4);
		pos += 4;
	}
	t[pos] = '\0';
	REFUSE(t, YAML_ELEMENTS_MAX + 1, "trop d'éléments");
	pos = 0;
	for (int k = 0; k <= YAML_ELEMENTS_MAX; k++) {
		pos += (size_t)sprintf(t + pos, "k%d: 1\n", k);
	}
	REFUSE(t, YAML_ELEMENTS_MAX + 1, "trop de clés");
	free(t);

	// Trop de nœuds : 40 lignes de 2000 éléments en ligne.
	taille = 40 * 4100 + 1;
	t = malloc(taille);
	VERIFIE(t != nullptr);
	if (t == nullptr) {
		return;
	}
	pos = 0;
	for (int ligne = 0; ligne < 40; ligne++) {
		memcpy(t + pos, "- [", 3);
		pos += 3;
		for (int k = 0; k < 2000; k++) {
			memcpy(t + pos, "a,", 2);
			pos += 2;
		}
		memcpy(t + pos, "]\n", 2);
		pos += 2;
	}
	t[pos] = '\0';
	r = lire(t, &err);
	VERIFIE(r == nullptr && strstr(err.texte, "document trop gros") != nullptr);
	yaml_liberer(r);
	free(t);
}

// `n` lignes « a: » imbriquées (indentation 0, 2, …), puis les lignes `l1` et `l2` (facultative),
// indentées de 2 n.
static void escalier(char *sortie, size_t taille, int n, const char *l1, const char *l2)
{
	sortie[0] = '\0';
	for (int k = 0; k < n; k++) {
		size_t l = strlen(sortie);
		snprintf(sortie + l, taille - l, "%*sa:\n", 2 * k, "");
	}
	size_t l = strlen(sortie);
	snprintf(sortie + l, taille - l, "%*s%s\n", 2 * n, "", l1);
	if (l2 != nullptr) {
		l = strlen(sortie);
		snprintf(sortie + l, taille - l, "%*s%s\n", 2 * n, "", l2);
	}
}

// Relecture : la profondeur est vérifiée à la création de chaque nœud. Règle uniforme : racine
// au niveau 1, chaque enfant (valeur, élément, scalaire, valeur nulle) au niveau du parent + 1,
// aucun nœud au-delà de YAML_PROFONDEUR_MAX.
static void essai_profondeur_uniforme(void)
{
	char t[2048];
	struct erreur err;
	struct yaml_noeud *n;

	// Relecture 1 : séquence en ligne sous une correspondance du niveau 16.
	escalier(t, sizeof t, 15, "b: [x]", nullptr);
	REFUSE(t, 16, "imbrication trop profonde");
	// Relecture 2 : séquence au niveau de la clé, élément vide, sous le niveau 16.
	escalier(t, sizeof t, 15, "b:", "-");
	REFUSE(t, 17, "imbrication trop profonde");
	// Scalaire et valeur nulle comptent comme une séquence ou une correspondance.
	escalier(t, sizeof t, 15, "b: x", nullptr);
	REFUSE(t, 16, "imbrication trop profonde");
	escalier(t, sizeof t, 15, "b:", nullptr);
	REFUSE(t, 16, "imbrication trop profonde");
	// Au niveau 16 exactement : admis, quelle que soit la construction.
	escalier(t, sizeof t, 14, "b: x", nullptr);
	n = lire(t, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
	escalier(t, sizeof t, 14, "b:", nullptr);
	n = lire(t, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
	escalier(t, sizeof t, 13, "b: [x]", nullptr);
	n = lire(t, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
	escalier(t, sizeof t, 13, "b:", "-");
	n = lire(t, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
	// Séquences : un élément scalaire ou une valeur de correspondance, même règle.
	char tirets[256] = "";
	for (int k = 0; k < YAML_PROFONDEUR_MAX - 1; k++) {
		strcat(tirets, "- ");
	}
	char essai[300];
	snprintf(essai, sizeof essai, "%sx\n", tirets); // scalaire au niveau 16
	n = lire(essai, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
	snprintf(essai, sizeof essai, "%sk: x\n", tirets); // valeur au niveau 17
	REFUSE(essai, 1, "imbrication trop profonde");
	snprintf(essai, sizeof essai, "%s[x]\n", tirets); // élément de [ ] au niveau 17
	REFUSE(essai, 1, "imbrication trop profonde");
	snprintf(essai, sizeof essai, "%s[]\n", tirets); // [ ] vide au niveau 16
	n = lire(essai, &err);
	VERIFIE(n != nullptr);
	yaml_liberer(n);
}

// --- Essai de propriété : toutes les combinaisons de constructions imbriquées ----------------
//
// Un chemin est une suite de conteneurs, de la racine vers la feuille :
//   M : correspondance, enfant plus indenté (ou sur la ligne : « k: x », « k: [x] », « k: »)
//   m : correspondance dont l'enfant séquence est au niveau de la clé (sinon comme M)
//   S : séquence, enfant sur la ligne du tiret (« - k: v », « - - x », « - x », « - [x] »)
//   s : séquence, tiret seul puis enfant sur la ligne suivante, plus indenté
//   I : séquence en ligne (toujours le dernier conteneur)
// puis une feuille : v (scalaire « x ») ou n (nulle : « k: », « - » seul, « [] »).

enum { PROP_MAX = 20 };

struct tampon {
	char texte[16384];
	size_t n;
};

static void ajouter(struct tampon *t, const char *s)
{
	size_t l = strlen(s);
	if (t->n + l < sizeof t->texte) {
		memcpy(t->texte + t->n, s, l + 1);
		t->n += l;
	}
}

static void espaces(struct tampon *t, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		ajouter(t, " ");
	}
}

static void feuille_en_ligne(struct tampon *t, char feuille)
{
	ajouter(t, feuille == 'v' ? "[x]" : "[]");
}

// Écrit le conteneur chemin[i] et sa descendance. `sur_ligne` : la ligne courante est déjà
// commencée jusqu'à la colonne `indentation` (après « - »).
static void rendre(struct tampon *t, const char *chemin, size_t nb, size_t i, char feuille,
		   size_t indentation, bool sur_ligne)
{
	char c = chemin[i];
	bool dernier = i + 1 == nb;
	char enfant = dernier ? feuille : chemin[i + 1];

	if (!sur_ligne) {
		espaces(t, indentation);
	}
	switch (c) {
	case 'I':
		feuille_en_ligne(t, feuille);
		ajouter(t, "\n");
		return;
	case 'M':
	case 'm':
		ajouter(t, "k:");
		if (dernier) {
			ajouter(t, feuille == 'v' ? " x\n" : "\n");
		} else if (enfant == 'I') {
			ajouter(t, " ");
			feuille_en_ligne(t, feuille);
			ajouter(t, "\n");
		} else {
			ajouter(t, "\n");
			bool meme = c == 'm' && (enfant == 'S' || enfant == 's');
			rendre(t, chemin, nb, i + 1, feuille, meme ? indentation : indentation + 2, false);
		}
		return;
	case 'S':
		if (dernier) {
			ajouter(t, feuille == 'v' ? "- x\n" : "-\n");
		} else if (enfant == 'I') {
			ajouter(t, "- ");
			feuille_en_ligne(t, feuille);
			ajouter(t, "\n");
		} else {
			ajouter(t, "- ");
			rendre(t, chemin, nb, i + 1, feuille, indentation + 2, true);
		}
		return;
	case 's':
		ajouter(t, "-\n");
		if (dernier) {
			if (feuille == 'v') {
				espaces(t, indentation + 2);
				ajouter(t, "x\n");
			}
		} else {
			rendre(t, chemin, nb, i + 1, feuille, indentation + 2, false);
		}
		return;
	default:
		return;
	}
}

// Profondeur maximale d'un arbre (racine : 1).
[[nodiscard]] static size_t profondeur_arbre(const struct yaml_noeud *n)
{
	size_t p = 0;
	for (size_t k = 0; k < n->nb_paires; k++) {
		size_t q = profondeur_arbre(n->paires[k].valeur);
		p = q > p ? q : p;
	}
	for (size_t k = 0; k < n->nb_elements; k++) {
		size_t q = profondeur_arbre(n->elements[k]);
		p = q > p ? q : p;
	}
	return p + 1;
}

static size_t prop_acceptes;
static size_t prop_refuses;
static size_t prop_echecs;

static void verifier_chemin(const char *chemin, size_t nb, char feuille)
{
	struct tampon t = { .n = 0 };
	t.texte[0] = '\0';
	rendre(&t, chemin, nb, 0, feuille, 0, false);
	// Profondeur attendue : un niveau par conteneur, plus la feuille (sauf « [] »).
	size_t attendue = nb + (chemin[nb - 1] == 'I' && feuille == 'n' ? 0 : 1);
	struct erreur err;
	struct yaml_noeud *n = lire(t.texte, &err);
	bool ok;
	if (n != nullptr) {
		size_t p = profondeur_arbre(n);
		ok = p <= YAML_PROFONDEUR_MAX && p == attendue;
		prop_acceptes++;
		yaml_liberer(n);
	} else {
		ok = attendue > YAML_PROFONDEUR_MAX && strstr(err.texte, "imbrication trop profonde") != nullptr;
		prop_refuses++;
	}
	if (!ok) {
		if (prop_echecs++ < 5) {
			fprintf(stderr, "    chemin %.*s+%c (attendue %zu) : %s\n%s", (int)nb, chemin, feuille,
				attendue, n != nullptr ? "admis" : err.texte, t.texte);
		}
	}
}

static const char CONSTRUCTIONS[] = "MmSsI";

// Suite numéro `numero` en base 5 sur `nb` positions ; faux si « I » n'est pas en dernier.
[[nodiscard]] static bool chemin_numero(unsigned long numero, size_t nb, char *chemin)
{
	for (size_t k = 0; k < nb; k++) {
		chemin[k] = CONSTRUCTIONS[numero % 5];
		numero /= 5;
		if (chemin[k] == 'I' && k + 1 != nb) {
			return false;
		}
	}
	return true;
}

static void essai_propriete_profondeur(void)
{
	char chemin[PROP_MAX + 1];
	prop_acceptes = prop_refuses = prop_echecs = 0;
	// 1) Toutes les combinaisons jusqu'à 6 conteneurs.
	for (size_t nb = 1; nb <= 6; nb++) {
		unsigned long total = 1;
		for (size_t k = 0; k < nb; k++) {
			total *= 5;
		}
		for (unsigned long numero = 0; numero < total; numero++) {
			if (chemin_numero(numero, nb, chemin)) {
				verifier_chemin(chemin, nb, 'v');
				verifier_chemin(chemin, nb, 'n');
			}
		}
	}
	// 2) De 7 à 20 conteneurs, autour de la limite : un préfixe répété d'une construction, puis
	//    toutes les fins de 4 constructions.
	for (size_t nb = 7; nb <= PROP_MAX; nb++) {
		for (size_t base = 0; base < 4; base++) {
			for (unsigned long fin = 0; fin < 625; fin++) {
				for (size_t k = 0; k + 4 < nb; k++) {
					chemin[k] = CONSTRUCTIONS[base];
				}
				if (chemin_numero(fin, 4, chemin + nb - 4)) {
					verifier_chemin(chemin, nb, 'v');
					verifier_chemin(chemin, nb, 'n');
				}
			}
		}
	}
	// 3) Mélanges pseudo-aléatoires (générateur fixe, rejouable) de 1 à 20 conteneurs.
	unsigned long graine = 12345;
	for (int essai = 0; essai < 20000; essai++) {
		graine = graine * 1103515245UL + 12345UL;
		size_t nb = 1 + (graine >> 16) % PROP_MAX;
		for (size_t k = 0; k < nb; k++) {
			graine = graine * 1103515245UL + 12345UL;
			chemin[k] = CONSTRUCTIONS[(graine >> 16) % (k + 1 == nb ? 5 : 4)];
		}
		verifier_chemin(chemin, nb, (graine >> 20) % 2 ? 'v' : 'n');
	}
	VERIFIE_ENTIERS(prop_echecs, 0);
	VERIFIE(prop_acceptes > 1000 && prop_refuses > 1000);
	printf("  propriété de profondeur : %zu documents admis, %zu refusés\n", prop_acceptes,
	       prop_refuses);
}

static void essai_colonne_apres_bom(void)
{
	struct erreur err;
	const struct yaml_noeud *n = lire("\xEF\xBB\xBF" "a: 'x' y\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.ligne, 1);
	VERIFIE_ENTIERS(err.colonne, 8);
	n = lire("\xEF\xBB\xBF" "a: x\x01\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.colonne, 5);
	n = lire("\xEF\xBB\xBF" "a: 1\nb: 'x' y\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.colonne, 8);
}

// Relecture : les indicateurs refusés en contexte bloc le sont aussi dans une séquence en ligne.
static void essai_indicateurs_en_ligne(void)
{
	REFUSE("zz: [&a]\n", 1, "ancres");
	REFUSE("zz: [x, *a]\n", 1, "ancres");
	REFUSE("zz: [!b]\n", 1, "ancres");
	REFUSE("zz: [|c]\n", 1, "scalaire en bloc");
	REFUSE("zz: [>d]\n", 1, "scalaire en bloc");
	REFUSE("zz: [?e]\n", 1, "indicateur YAML");
	REFUSE("zz: [%f]\n", 1, "indicateur YAML");
	REFUSE("zz: [@g]\n", 1, "indicateur YAML");
	REFUSE("zz: [`h]\n", 1, "indicateur YAML");
	REFUSE("zz: [&a, !b, |c, >d, ?e]\n", 1, "ancres");
	struct erreur err;
	struct yaml_noeud *n = lire("zz: [a&, b!, c?]\n", &err); // indicateurs hors du début : texte
	VERIFIE(n != nullptr);
	yaml_liberer(n);
}

// Relecture : un CR final sans LF termine la dernière ligne.
static void essai_cr_final(void)
{
	struct erreur err;
	struct yaml_noeud *n = lire("a: 1\r", &err);
	VERIFIE(n != nullptr);
	if (n != nullptr) {
		VERIFIE_CHAINES(valeur(n, "a"), "1");
	}
	yaml_liberer(n);
	n = lire("a: 1\r\nb: 2\r", &err);
	VERIFIE(n != nullptr && n->nb_paires == 2);
	if (n != nullptr) {
		VERIFIE_CHAINES(valeur(n, "b"), "2");
	}
	yaml_liberer(n);
	REFUSE("a: 1\r\r", 1, "retour chariot isolé");
	REFUSE("a: 1\rb", 1, "retour chariot isolé");
}

static void essai_colonnes(void)
{
	struct erreur err;
	const struct yaml_noeud *n = lire("a: 1\nbb: 'x' y\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.ligne, 2);
	VERIFIE_ENTIERS(err.colonne, 9);
	n = lire("a: \"ab\\q\"\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.colonne, 7);
	n = lire("a: x\x01\n", &err);
	VERIFIE(n == nullptr);
	VERIFIE_ENTIERS(err.colonne, 5);
}

// Relecture : aucun message du lecteur ne recopie le texte lu (il peut contenir un secret).
static const char *const FUITES[] = {
	"authorization: \"Bearer x\" SECRET-SENTINELLE\n",
	"authorization: 'SECRET-SENTINELLE\n",
	"authorization: \"SECRET-SENTINELLE\n",
	"authorization: \"SECRET-SENTINELLE\\q\"\n",
	"authorization: \"SECRET-SENTINELLE\\x4\"\n",
	"authorization: \"SECRET-SENTINELLE\\u0001\"\n",
	"authorization: \"SECRET-SENTINELLE\\n\"\n",
	"authorization: \"SECRET-SENTINELLE\\",
	"authorization: SECRET-SENTINELLE: x\n",
	"authorization: [SECRET-SENTINELLE\n",
	"authorization: [SECRET-SENTINELLE, [x]]\n",
	"authorization: [SECRET-SENTINELLE x: y]\n",
	"authorization: [\"SECRET-SENTINELLE\" x]\n",
	"authorization: [SECRET-SENTINELLE{]\n",
	"authorization: SECRET-SENTINELLE\x01\n",
	"authorization: SECRET-SENTINELLE\xC3\x28\n",
	"authorization: SECRET-SENTINELLE\rx\n",
	"authorization: 1\n  SECRET-SENTINELLE\n",
	"a: 1\nSECRET-SENTINELLE sans deux-points\n",
	"\"SECRET-SENTINELLE\": 1\n",
	"a: 1\n? SECRET-SENTINELLE\n",
	"- SECRET-SENTINELLE\n  b: 1\n",
	"authorization: |SECRET-SENTINELLE\n",
	"authorization: &SECRET-SENTINELLE\n",
	"authorization: {SECRET-SENTINELLE}\n",
	"authorization: @SECRET-SENTINELLE\n",
	"authorization: \"x\" # ok\nautre: 'SECRET-SENTINELLE' z\n",
};

static void essai_pas_de_fuite(void)
{
	for (size_t k = 0; k < sizeof FUITES / sizeof FUITES[0]; k++) {
		struct erreur err;
		struct yaml_noeud *n = lire(FUITES[k], &err);
		VERIFIE(n == nullptr);
		yaml_liberer(n);
		bool fuite = strstr(err.texte, "SECRET") != nullptr;
		VERIFIE(!fuite);
		if (fuite || n != nullptr) {
			fprintf(stderr, "    cas %zu : %s\n", k, err.texte);
		}
	}
}

// Vrai si `s` est de l'UTF-8 valide.
[[nodiscard]] static bool utf8_valide(const char *s)
{
	const unsigned char *p = (const unsigned char *)s;
	while (*p != 0) {
		size_t n = *p < 0x80U ? 1 : (*p & 0xE0U) == 0xC0U ? 2 : (*p & 0xF0U) == 0xE0U ? 3 : (*p & 0xF8U) == 0xF0U ? 4 : 0;
		if (n == 0) {
			return false;
		}
		for (size_t k = 1; k < n; k++) {
			if ((p[k] & 0xC0U) != 0x80U) {
				return false;
			}
		}
		p += n;
	}
	return true;
}

// Relecture : la troncature d'un message ne coupe jamais un caractère UTF-8.
static void essai_troncature_utf8(void)
{
	char long_texte[600] = "";
	for (int decalage = 0; decalage < 4; decalage++) {
		long_texte[0] = '\0';
		for (int k = 0; k < decalage; k++) {
			strcat(long_texte, "x");
		}
		while (strlen(long_texte) < 500) {
			strcat(long_texte, "é€😀");
		}
		struct erreur err;
		erreur_fixer(&err, 1, "%s", long_texte);
		VERIFIE(strlen(err.texte) < ERREUR_TEXTE_MAX);
		VERIFIE(strlen(err.texte) >= ERREUR_TEXTE_MAX - 4);
		VERIFIE(utf8_valide(err.texte));
	}
	char coupe[8] = "ab\xC3";
	utf8_retirer_coupure(coupe);
	VERIFIE_CHAINES(coupe, "ab");
	char entier[16] = "a\xF0\x9F\x98\x80";
	utf8_retirer_coupure(entier);
	VERIFIE_CHAINES(entier, "a\xF0\x9F\x98\x80");
	char trois[16] = "a\xF0\x9F\x98";
	utf8_retirer_coupure(trois);
	VERIFIE_CHAINES(trois, "a");
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_correspondance_simple);
	ESSAI(essai_sequence_de_correspondances);
	ESSAI(essai_sequence_au_niveau_de_la_cle);
	ESSAI(essai_sequence_de_scalaires);
	ESSAI(essai_sequences_en_ligne);
	ESSAI(essai_guillemets);
	ESSAI(essai_scalaires_simples);
	ESSAI(essai_valeurs_nulles_et_suivantes);
	ESSAI(essai_imbrication);
	ESSAI(essai_fins_de_ligne_bom_documents);
	ESSAI(essai_refus_structure);
	ESSAI(essai_refus_valeurs);
	ESSAI(essai_refus_octets);
	ESSAI(essai_bornes);
	ESSAI(essai_profondeur_uniforme);
	ESSAI(essai_propriete_profondeur);
	ESSAI(essai_colonne_apres_bom);
	ESSAI(essai_indicateurs_en_ligne);
	ESSAI(essai_cr_final);
	ESSAI(essai_colonnes);
	ESSAI(essai_pas_de_fuite);
	ESSAI(essai_troncature_utf8);
	return harnais_bilan();
}
