// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Bornes « à un octet près » des lecteurs de fichiers (relecture du 02/12/2026). Sept contrôles
// de taille ou de fin de tampon pouvaient être décalés d'un octet sans qu'aucun essai échoue :
// seuls les fuzzers les voyaient. Chaque essai place ici l'entrée exactement sur la borne. Les
// textes lus sont copiés dans un tampon alloué à leur taille exacte, sans octet nul à la fin :
// un octet lu avant ou après le texte est vu par ASan et par valgrind (make asan, make
// valgrind), un octet écrit hors d'un tampon de la pile par ASan.

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "commun/fichier.h"
#include "config/config.h"
#include "config/yaml.h"
#include "harnais.h"
#include "table/sourcetable.h"

// Copie de `n` octets, à la taille exacte (nul si la mémoire manque : l'essai échoue).
[[nodiscard]] static char *exact(const char *texte, size_t n)
{
	char *t = malloc(n > 0 ? n : 1);
	VERIFIE(t != nullptr);
	if (t != nullptr && n > 0) {
		memcpy(t, texte, n);
	}
	return t;
}

// `n` fois le caractère `c`, terminé.
static void repete(char *sortie, char c, size_t n)
{
	memset(sortie, c, n);
	sortie[n] = '\0';
}

// Configuration lue depuis un tampon exact : vrai si acceptée ; sinon le message dans `err`.
[[nodiscard]] static bool config_acceptee(const char *texte, struct erreur *err)
{
	size_t n = strlen(texte);
	char *t = exact(texte, n);
	if (t == nullptr) {
		return false;
	}
	struct caster_config cfg;
	bool ok = config_lire_texte(t, n, &cfg, err);
	if (ok) {
		config_liberer(&cfg);
	}
	free(t);
	return ok;
}

// Adresse d'écoute et mandataire de confiance : le texte de l'adresse est copié dans un tampon
// de 47 octets (46 de texte). 46 octets : copié, puis refusé comme adresse ; 47 et 48 : refusés
// sans être copiés.
static void essai_adresse_config(void)
{
	char a[64];
	char yaml[256];
	struct erreur err;
	for (size_t n = 44; n <= 49; n++) {
		repete(a, '1', n);
		VERIFIE(snprintf(yaml, sizeof yaml, "listen:\n  - ip: %s\n", a) > 0);
		VERIFIE(!config_acceptee(yaml, &err));
		VERIFIE(strstr(err.texte, "adresse IPv4 ou IPv6") != nullptr);
		VERIFIE(snprintf(yaml, sizeof yaml, "listen:\n  - ip: 127.0.0.1\ntrusted_http_proxy:\n  - %s\n", a) > 0);
		VERIFIE(!config_acceptee(yaml, &err));
		VERIFIE(strstr(err.texte, "trusted_http_proxy") != nullptr);
		// Avec un préfixe : la borne porte sur ce qui précède la barre.
		VERIFIE(snprintf(yaml, sizeof yaml, "listen:\n  - ip: 127.0.0.1\ntrusted_http_proxy:\n  - %s/8\n", a) > 0);
		VERIFIE(!config_acceptee(yaml, &err));
		VERIFIE(strstr(err.texte, "trusted_http_proxy") != nullptr);
	}
	// Témoin : la plus longue adresse valide (45 octets) est acceptée.
	VERIFIE(config_acceptee("listen:\n  - ip: 0000:0000:0000:0000:0000:ffff:192.168.100.100\n", &err));
	VERIFIE(config_acceptee("listen:\n  - ip: 127.0.0.1\ntrusted_http_proxy:\n"
				"  - 0000:0000:0000:0000:0000:ffff:192.168.100.100/128\n",
				&err));
}

// Type RTCM d'un filtre : chaque morceau est copié dans un tampon de 16 octets (15 de texte).
static void essai_type_rtcm(void)
{
	static const char debut[] = "listen:\n  - ip: 127.0.0.1\nrtcm_filter:\n  - apply: NEAR4\n    pass: ";
	char m[32];
	char yaml[256];
	struct erreur err;
	for (size_t n = 14; n <= 18; n++) {
		repete(m, '0', n);
		m[n - 4] = '1'; // « 0…01005 » sur n octets : 1005 si le morceau tient
		m[n - 1] = '5';
		// Seul, en dernier, en premier d'une liste.
		for (int forme = 0; forme < 3; forme++) {
			VERIFIE(snprintf(yaml, sizeof yaml, "%s%s%s%s\n", debut, forme == 1 ? "1006," : "", m,
				 forme == 2 ? ",1006" : "") > 0);
			bool ok = config_acceptee(yaml, &err);
			if (n <= 15) {
				VERIFIE(ok); // des zéros de tête ne changent pas le nombre
			} else {
				VERIFIE(!ok && strstr(err.texte, "type RTCM vide ou trop long") != nullptr);
			}
		}
		// En liste YAML (un élément par ligne).
		VERIFIE(snprintf(yaml, sizeof yaml,
			 "listen:\n  - ip: 127.0.0.1\nrtcm_filter:\n  - apply: NEAR4\n    pass:\n      - %s\n", m) > 0);
		bool ok = config_acceptee(yaml, &err);
		if (n <= 15) {
			VERIFIE(ok);
		} else {
			VERIFIE(!ok && strstr(err.texte, "type RTCM vide ou trop long") != nullptr);
		}
	}
}

// Sourcetable : latitude, longitude (champs 10 et 11) et champ 12 sont copiés dans un tampon de
// 64 octets (63 de texte).
static void essai_champs_sourcetable(void)
{
	char c[80];
	char ligne[512];
	struct erreur err;
	struct sourcetable st;
	static const struct {
		const char *avant;
		const char *apres;
		const char *message;
		char fin; // dernier caractère du champ (le reste : des zéros de tête)
	} CHAMPS[] = {
		{"STR;B;x;RTCM 3.3;;2;GPS;N;FRA;", ";2.0;0;0;g;none;B;N;0;\n", "latitude (champ 10)", '7'},
		{"STR;B;x;RTCM 3.3;;2;GPS;N;FRA;46.0;", ";0;0;g;none;B;N;0;\n", "longitude (champ 11)", '7'},
		{"STR;B;x;RTCM 3.3;;2;GPS;N;FRA;46.0;2.0;", ";0;g;none;B;N;0;\n", "champ 12", '1'},
	};
	for (size_t k = 0; k < sizeof CHAMPS / sizeof CHAMPS[0]; k++) {
		for (size_t n = 62; n <= 66; n++) {
			repete(c, '0', n);
			c[n - 1] = CHAMPS[k].fin;
			VERIFIE(snprintf(ligne, sizeof ligne, "%s%s%s", CHAMPS[k].avant, c, CHAMPS[k].apres) > 0);
			size_t l = strlen(ligne);
			char *t = exact(ligne, l);
			if (t == nullptr) {
				continue;
			}
			bool ok = sourcetable_lire_texte(t, l, &st, &err);
			if (n <= 63) {
				VERIFIE(ok && st.nb_str == 1);
				if (ok && k == 0) {
					VERIFIE(st.str[0].lat == 7.0);
				}
				if (ok && k == 1) {
					VERIFIE(st.str[0].lon == 7.0);
				}
			} else {
				VERIFIE(!ok && strstr(err.texte, CHAMPS[k].message) != nullptr);
			}
			if (ok) {
				sourcetable_liberer(&st);
			}
			free(t);
		}
	}
}

// YAML lu depuis un tampon exact : nœud rendu (à libérer), ou nul et le message dans `err`.
[[nodiscard]] static struct yaml_noeud *yaml_exact(const char *texte, size_t n, struct erreur *err)
{
	char *t = exact(texte, n);
	if (t == nullptr) {
		return nullptr;
	}
	struct yaml_noeud *r = yaml_lire(t, n, err);
	free(t);
	return r;
}

// Caractère UTF-8 coupé par la fin du texte : refusé, sans lire après le dernier octet. Entier,
// à la fin du texte : accepté.
static void essai_yaml_utf8_en_fin(void)
{
	static const char *const entiers[] = {"a: \xC3\xA9", "a: \xE2\x82\xAC", "a: \xF0\x9F\x98\x80"};
	struct erreur err;
	for (size_t k = 0; k < sizeof entiers / sizeof entiers[0]; k++) {
		size_t n = strlen(entiers[k]);
		struct yaml_noeud *r = yaml_exact(entiers[k], n, &err);
		VERIFIE(r != nullptr && r->genre == YAML_CORRESPONDANCE && r->nb_paires == 1);
		if (r != nullptr && r->nb_paires == 1) {
			VERIFIE_CHAINES(r->paires[0].valeur->texte, entiers[k] + 3);
		}
		yaml_liberer(r);
		// Coupé à chaque octet du caractère.
		for (size_t coupe = n - 1; coupe > 3; coupe--) {
			r = yaml_exact(entiers[k], coupe, &err);
			VERIFIE(r == nullptr && strstr(err.texte, "UTF-8 invalide") != nullptr);
			yaml_liberer(r);
		}
	}
}

// Chaîne entre apostrophes dont l'apostrophe fermante est le dernier octet du texte : rien n'est
// lu après (une apostrophe doublée demande l'octet suivant : il n'y en a pas).
static void essai_yaml_apostrophe_en_fin(void)
{
	struct erreur err;
	static const struct {
		const char *texte;
		const char *valeur;
	} CAS[] = {{"a: 'x'", "x"}, {"a: ''", ""}, {"a: 'l''x'", "l'x"}, {"a: ''''", "'"}};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		struct yaml_noeud *r = yaml_exact(CAS[k].texte, strlen(CAS[k].texte), &err);
		VERIFIE(r != nullptr && r->genre == YAML_CORRESPONDANCE && r->nb_paires == 1);
		if (r != nullptr && r->nb_paires == 1) {
			VERIFIE_CHAINES(r->paires[0].valeur->texte, CAS[k].valeur);
		}
		yaml_liberer(r);
	}
	// Apostrophe doublée en dernier : la chaîne n'est pas fermée.
	struct yaml_noeud *r = yaml_exact("a: 'x''", 7, &err);
	VERIFIE(r == nullptr && strstr(err.texte, "apostrophe fermante manquante") != nullptr);
	yaml_liberer(r);
}

// Découpage en lignes : une ligne vide au tout début du texte ne fait rien lire avant le texte
// (le retour chariot d'une fin « \r\n » est cherché dans la ligne seulement).
static void essai_lignes_debut_de_texte(void)
{
	static const struct {
		const char *texte;
		size_t taille;
		size_t nb;
		size_t longueurs[3];
	} CAS[] = {
		{"\n", 1, 1, {0}},          {"\r\n", 2, 1, {0}},       {"\n\n", 2, 2, {0, 0}},
		{"\nab\r\n", 5, 2, {0, 2}}, {"\r", 1, 1, {0}},         {"a", 1, 1, {1}},
		{"a\r", 2, 1, {1}},         {"\r\r\n", 3, 1, {1}},     {"ab\n\ncd", 6, 3, {2, 0, 2}},
	};
	for (size_t k = 0; k < sizeof CAS / sizeof CAS[0]; k++) {
		char *t = exact(CAS[k].texte, CAS[k].taille);
		if (t == nullptr) {
			continue;
		}
		struct lignes l;
		lignes_debut(&l, t, CAS[k].taille);
		const char *d;
		size_t n;
		size_t nb = 0;
		while (lignes_suivante(&l, &d, &n)) {
			VERIFIE(nb < CAS[k].nb && n == CAS[k].longueurs[nb < 3 ? nb : 2]);
			VERIFIE(d >= t && d + n <= t + CAS[k].taille);
			nb++;
			VERIFIE_ENTIERS(l.numero, nb);
		}
		VERIFIE_ENTIERS(nb, CAS[k].nb);
		free(t);
	}
	// Texte vide : aucune ligne.
	struct lignes l;
	const char *d;
	size_t n;
	char *t = exact("", 0);
	lignes_debut(&l, t, 0);
	VERIFIE(!lignes_suivante(&l, &d, &n));
	free(t);
}

int main(void) // nodiscard: non, point d'entrée du programme
{
	ESSAI(essai_adresse_config);
	ESSAI(essai_type_rtcm);
	ESSAI(essai_champs_sourcetable);
	ESSAI(essai_yaml_utf8_en_fin);
	ESSAI(essai_yaml_apostrophe_en_fin);
	ESSAI(essai_lignes_debut_de_texte);
	return harnais_bilan();
}
