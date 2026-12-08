// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecteur du sous-ensemble YAML décrit dans docs/contrats/yaml.md.
//
// Deux passes : 1) découpage en lignes utiles (UTF-8 vérifié, commentaires et lignes vides
// retirés, indentation mesurée) ; 2) descente récursive guidée par l'indentation. Pour un
// élément de séquence « - clé: valeur », la ligne est raccourcie sur place (le tiret retiré,
// l'indentation augmentée d'autant) puis relue comme un bloc ordinaire.

#define _POSIX_C_SOURCE 200809L

#include "config/yaml.h"

#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct ligne {
	unsigned long no;  // numéro dans le fichier (1 pour la première)
	size_t indentation; // colonne du premier caractère utile
	const char *debut; // premier caractère utile
	const char *fin;   // juste après le dernier caractère (fin de ligne exclue)
};

struct lecteur {
	struct ligne *lignes;
	size_t nb;
	size_t i; // ligne courante
	size_t nb_noeuds;
	struct erreur *err;
	const char *texte; // début du texte lu, pour calculer les colonnes
};

// Règle des messages : jamais de contenu du fichier (il peut contenir un secret), seulement la
// ligne, la colonne et, au plus, un nom de clé (limité à [A-Za-z0-9_.-]).

// ---------------------------------------------------------------------------------------------
// Outils

[[nodiscard]] static bool est_blanc(char c)
{
	return c == ' ' || c == '\t';
}

[[nodiscard]] static bool est_alnum(char c)
{
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Agrandit un tableau dynamique pour qu'il puisse recevoir un élément de plus.
[[nodiscard]] static bool agrandir(void **tableau, size_t *capacite, size_t nb, size_t taille_element)
{
	if (nb < *capacite) {
		return true;
	}
	size_t nouvelle;
	size_t octets;
	if (ckd_mul(&nouvelle, *capacite == 0 ? (size_t)2 : *capacite, (size_t)2) ||
	    ckd_mul(&octets, nouvelle, taille_element)) {
		return false;
	}
	void *p = realloc(*tableau, octets);
	if (p == nullptr) {
		return false;
	}
	*tableau = p;
	*capacite = nouvelle;
	return true;
}

// Décode une séquence UTF-8 ; rend sa longueur, ou 0 si elle est invalide (tronquée, trop longue,
// surrogat, au-delà de U+10FFFF).
[[nodiscard]] static size_t utf8_decoder(const unsigned char *s, size_t reste, uint32_t *point)
{
	unsigned char c = s[0];
	size_t n;
	uint32_t v;
	uint32_t minimum;

	if (c < 0x80U) {
		*point = c;
		return 1;
	}
	if (c >= 0xC2U && c <= 0xDFU) {
		n = 2;
		v = c & 0x1FU;
		minimum = 0x80U;
	} else if (c >= 0xE0U && c <= 0xEFU) {
		n = 3;
		v = c & 0x0FU;
		minimum = 0x800U;
	} else if (c >= 0xF0U && c <= 0xF4U) {
		n = 4;
		v = c & 0x07U;
		minimum = 0x10000U;
	} else {
		return 0;
	}
	if (reste < n) {
		return 0;
	}
	for (size_t k = 1; k < n; k++) {
		if ((s[k] & 0xC0U) != 0x80U) {
			return 0;
		}
		v = (v << 6) | (s[k] & 0x3FU);
	}
	if (v < minimum || v > 0x10FFFFU || (v >= 0xD800U && v <= 0xDFFFU)) {
		return 0;
	}
	*point = v;
	return n;
}

// Caractères admis dans le texte et dans les valeurs : tabulation, ASCII imprimable, et tout
// point de code au-delà des caractères de contrôle C1.
[[nodiscard]] static bool caractere_admis(uint32_t point)
{
	return point == '\t' || (point >= 0x20U && point <= 0x7EU) || point >= 0xA0U;
}

// Écrit `point` en UTF-8 dans `sortie` ; rend le nombre d'octets écrits (1 à 4).
[[nodiscard]] static size_t utf8_encoder(uint32_t point, char *sortie)
{
	unsigned char *o = (unsigned char *)sortie;
	if (point < 0x80U) {
		o[0] = (unsigned char)point;
		return 1;
	}
	if (point < 0x800U) {
		o[0] = (unsigned char)(0xC0U | (point >> 6));
		o[1] = (unsigned char)(0x80U | (point & 0x3FU));
		return 2;
	}
	if (point < 0x10000U) {
		o[0] = (unsigned char)(0xE0U | (point >> 12));
		o[1] = (unsigned char)(0x80U | ((point >> 6) & 0x3FU));
		o[2] = (unsigned char)(0x80U | (point & 0x3FU));
		return 3;
	}
	o[0] = (unsigned char)(0xF0U | (point >> 18));
	o[1] = (unsigned char)(0x80U | ((point >> 12) & 0x3FU));
	o[2] = (unsigned char)(0x80U | ((point >> 6) & 0x3FU));
	o[3] = (unsigned char)(0x80U | (point & 0x3FU));
	return 4;
}

[[nodiscard]] static int valeur_hexa(char c)
{
	if (c >= '0' && c <= '9') {
		return c - '0';
	}
	if (c >= 'a' && c <= 'f') {
		return c - 'a' + 10;
	}
	if (c >= 'A' && c <= 'F') {
		return c - 'A' + 10;
	}
	return -1;
}

// Colonne (en octets, depuis 1) de `p` dans sa ligne.
[[nodiscard]] static unsigned long colonne(const struct lecteur *l, const char *p)
{
	const char *d = p;
	while (d > l->texte && d[-1] != '\n') {
		d--;
	}
	return (unsigned long)(p - d) + 1;
}

// ---------------------------------------------------------------------------------------------
// Nœuds

// Tout nœud est créé ici : c'est le seul endroit où la profondeur est vérifiée, si bien qu'aucun
// chemin du lecteur ne peut la contourner. Racine : profondeur 1 ; enfant : parent + 1.
[[nodiscard]] static struct yaml_noeud *noeud_nouveau(struct lecteur *l, enum yaml_genre genre, unsigned long ligne,
						      size_t profondeur)
{
	if (profondeur > YAML_PROFONDEUR_MAX) {
		erreur_fixer(l->err, ligne, "imbrication trop profonde (plus de %d niveaux)",
			     YAML_PROFONDEUR_MAX);
		return nullptr;
	}
	if (l->nb_noeuds >= YAML_NOEUDS_MAX) {
		erreur_fixer(l->err, ligne, "document trop gros (plus de %d valeurs)", YAML_NOEUDS_MAX);
		return nullptr;
	}
	struct yaml_noeud *n = calloc(1, sizeof *n);
	if (n == nullptr) {
		erreur_fixer(l->err, ligne, "mémoire épuisée");
		return nullptr;
	}
	l->nb_noeuds++;
	n->genre = genre;
	n->ligne = ligne;
	return n;
}

void yaml_liberer(struct yaml_noeud *n)
{
	if (n == nullptr) {
		return;
	}
	if (n->texte != nullptr) {
		OPENSSL_cleanse(n->texte, n->longueur);
		free(n->texte);
	}
	for (size_t k = 0; k < n->nb_paires; k++) {
		free(n->paires[k].cle);
		yaml_liberer(n->paires[k].valeur);
	}
	free(n->paires);
	for (size_t k = 0; k < n->nb_elements; k++) {
		yaml_liberer(n->elements[k]);
	}
	free(n->elements);
	free(n);
}

[[nodiscard]] const struct yaml_paire *yaml_chercher(const struct yaml_noeud *correspondance, const char *cle)
{
	if (correspondance == nullptr || correspondance->genre != YAML_CORRESPONDANCE) {
		return nullptr;
	}
	for (size_t k = 0; k < correspondance->nb_paires; k++) {
		if (strcmp(correspondance->paires[k].cle, cle) == 0) {
			return &correspondance->paires[k];
		}
	}
	return nullptr;
}

// Ajoute `element` à une séquence ; en cas d'échec, `element` est libéré.
[[nodiscard]] static bool sequence_ajouter(struct lecteur *l, struct yaml_noeud *seq, size_t *capacite,
					   struct yaml_noeud *element, unsigned long ligne)
{
	if (seq->nb_elements >= YAML_ELEMENTS_MAX) {
		erreur_fixer(l->err, ligne, "trop d'éléments dans une séquence (plus de %d)",
			     YAML_ELEMENTS_MAX);
		yaml_liberer(element);
		return false;
	}
	void *tableau = seq->elements;
	if (!agrandir(&tableau, capacite, seq->nb_elements, sizeof *seq->elements)) {
		erreur_fixer(l->err, ligne, "mémoire épuisée");
		yaml_liberer(element);
		return false;
	}
	seq->elements = tableau;
	seq->elements[seq->nb_elements++] = element;
	return true;
}

// ---------------------------------------------------------------------------------------------
// Passe 1 : découpage en lignes utiles

[[nodiscard]] static bool decouper(struct lecteur *l, const char *texte, size_t taille)
{
	const unsigned char *s = (const unsigned char *)texte;
	size_t pos = 0;
	size_t capacite = 0;
	unsigned long no = 0;
	bool contenu_vu = false;

	if (taille > YAML_TAILLE_MAX) {
		erreur_fixer(l->err, 0, "fichier trop gros (plus de %d octets)", YAML_TAILLE_MAX);
		return false;
	}
	if (taille >= 3 && s[0] == 0xEFU && s[1] == 0xBBU && s[2] == 0xBFU) {
		pos = 3;
		l->texte = texte + 3; // les colonnes de la ligne 1 se comptent après la marque
	}
	while (pos < taille) {
		no++;
		size_t debut = pos;
		size_t fin = pos;
		while (fin < taille && s[fin] != '\n') {
			if (s[fin] == '\r') {
				// CR LF, ou CR final (dernière ligne sans LF) : fin de ligne.
				if (fin + 1 == taille || s[fin + 1] == '\n') {
					break;
				}
				erreur_fixer_position(l->err, no, fin - debut + 1, "retour chariot isolé");
				return false;
			}
			uint32_t point;
			size_t n = utf8_decoder(s + fin, taille - fin, &point);
			if (n == 0) {
				erreur_fixer_position(l->err, no, fin - debut + 1, "UTF-8 invalide");
				return false;
			}
			if (!caractere_admis(point)) {
				erreur_fixer_position(l->err, no, fin - debut + 1,
						      "caractère interdit (caractère de contrôle)");
				return false;
			}
			fin += n;
			if (fin - debut > YAML_LIGNE_MAX) {
				erreur_fixer(l->err, no, "ligne trop longue (plus de %d octets)",
					     YAML_LIGNE_MAX);
				return false;
			}
		}
		size_t fin_contenu = fin;
		if (fin < taille && s[fin] == '\r') {
			fin++;
		}
		if (fin < taille && s[fin] == '\n') {
			fin++;
		}
		pos = fin;

		size_t k = debut;
		while (k < fin_contenu && s[k] == ' ') {
			k++;
		}
		size_t j = k;
		while (j < fin_contenu && est_blanc((char)s[j])) {
			j++;
		}
		if (j == fin_contenu || s[j] == '#') {
			continue; // ligne vide ou commentaire
		}
		if (j != k) {
			erreur_fixer(l->err, no, "tabulation dans l'indentation : indenter avec des espaces");
			return false;
		}
		if (k == debut) {
			if (s[k] == '%') {
				erreur_fixer(l->err, no, "directive « %% » non prise en charge");
				return false;
			}
			bool trois_tirets = fin_contenu - k >= 3 && memcmp(s + k, "---", 3) == 0 &&
					    (fin_contenu - k == 3 || est_blanc((char)s[k + 3]));
			bool trois_points = fin_contenu - k >= 3 && memcmp(s + k, "...", 3) == 0 &&
					    (fin_contenu - k == 3 || est_blanc((char)s[k + 3]));
			if (trois_points) {
				erreur_fixer(l->err, no, "marqueur de fin de document « ... » non pris en charge");
				return false;
			}
			if (trois_tirets) {
				if (contenu_vu) {
					erreur_fixer(l->err, no, "plusieurs documents non pris en charge");
					return false;
				}
				size_t r = k + 3;
				while (r < fin_contenu && est_blanc((char)s[r])) {
					r++;
				}
				if (r < fin_contenu && s[r] != '#') {
					erreur_fixer(l->err, no, "contenu après « --- » non pris en charge");
					return false;
				}
				contenu_vu = true;
				continue;
			}
		}
		contenu_vu = true;
		void *tableau = l->lignes;
		if (!agrandir(&tableau, &capacite, l->nb, sizeof *l->lignes)) {
			erreur_fixer(l->err, no, "mémoire épuisée");
			return false;
		}
		l->lignes = tableau;
		l->lignes[l->nb++] = (struct ligne){
			.no = no,
			.indentation = k - debut,
			.debut = texte + k,
			.fin = texte + fin_contenu,
		};
	}
	return true;
}

// ---------------------------------------------------------------------------------------------
// Valeurs sur une ligne

// Vérifie qu'après une valeur (de `apres` à `fin`) il n'y a que des blancs et un commentaire.
[[nodiscard]] static bool reste_propre(struct lecteur *l, const char *apres, const char *fin,
				       unsigned long ligne)
{
	const char *r = apres;
	while (r < fin && est_blanc(*r)) {
		r++;
	}
	// Un commentaire doit suivre un blanc ; `apres` n'est jamais le début de la ligne.
	if (r == fin || (*r == '#' && est_blanc(r[-1]))) {
		return true;
	}
	erreur_fixer_position(l->err, ligne, colonne(l, r), "texte inattendu après la valeur");
	return false;
}

[[nodiscard]] static struct yaml_noeud *scalaire_nouveau(struct lecteur *l, unsigned long ligne, size_t profondeur,
							 char *texte,
					   size_t longueur, bool guillemets)
{
	struct yaml_noeud *n = noeud_nouveau(l, YAML_SCALAIRE, ligne, profondeur);
	if (n == nullptr) {
		OPENSSL_cleanse(texte, longueur);
		free(texte);
		return nullptr;
	}
	n->texte = texte;
	n->longueur = longueur;
	n->entre_guillemets = guillemets;
	return n;
}

// Chaîne entre guillemets doubles ; `p` pointe sur le guillemet ouvrant.
[[nodiscard]] static struct yaml_noeud *lire_guillemets(struct lecteur *l, const char *p, const char *fin,
					  unsigned long ligne, size_t profondeur, const char **suite)
{
	size_t taille = (size_t)(fin - p);
	char *sortie = malloc(taille + 1);
	size_t n = 0;
	const char *q = p + 1;

	if (sortie == nullptr) {
		erreur_fixer(l->err, ligne, "mémoire épuisée");
		return nullptr;
	}
	for (;;) {
		if (q >= fin) {
			erreur_fixer(l->err, ligne,
				     "guillemet fermant manquant (chaîne sur une seule ligne seulement)");
			goto echec;
		}
		if (*q == '"') {
			q++;
			break;
		}
		if (*q != '\\') {
			sortie[n++] = *q++;
			continue;
		}
		q++;
		if (q >= fin) {
			erreur_fixer_position(l->err, ligne, colonne(l, q - 1), "échappement incomplet en fin de ligne");
			goto echec;
		}
		char e = *q++;
		uint32_t point;
		int chiffres = 0;
		switch (e) {
		case '\\':
		case '"':
		case '/':
		case ' ':
			sortie[n++] = e;
			continue;
		case 't':
		case '\t':
			sortie[n++] = '\t';
			continue;
		case 'x':
			chiffres = 2;
			break;
		case 'u':
			chiffres = 4;
			break;
		case '0':
		case 'a':
		case 'b':
		case 'n':
		case 'v':
		case 'f':
		case 'r':
		case 'e':
		case 'N':
			erreur_fixer_position(l->err, ligne, colonne(l, q - 2),
					      "échappement refusé : caractère de contrôle interdit");
			goto echec;
		default:
			erreur_fixer_position(l->err, ligne, colonne(l, q - 2), "échappement inconnu");
			goto echec;
		}
		point = 0;
		for (int k = 0; k < chiffres; k++) {
			int h = q < fin ? valeur_hexa(*q) : -1;
			if (h < 0) {
				erreur_fixer_position(l->err, ligne, colonne(l, q),
						      "échappement : %d chiffres hexadécimaux attendus", chiffres);
				goto echec;
			}
			point = (point << 4) | (uint32_t)h;
			q++;
		}
		if (!caractere_admis(point) || (point >= 0xD800U && point <= 0xDFFFU)) {
			erreur_fixer_position(l->err, ligne, colonne(l, q - 1),
					      "échappement : caractère de contrôle ou demi-codet interdit");
			goto echec;
		}
		// \xhh (4 octets écrits) donne au plus 2 octets, \uhhhh (6) au plus 3 : la sortie ne
		// dépasse jamais l'entrée.
		n += utf8_encoder(point, sortie + n);
	}
	sortie[n] = '\0';
	*suite = q;
	return scalaire_nouveau(l, ligne, profondeur, sortie, n, true);
echec:
	OPENSSL_cleanse(sortie, taille + 1);
	free(sortie);
	return nullptr;
}

// Chaîne entre apostrophes ; `p` pointe sur l'apostrophe ouvrante.
[[nodiscard]] static struct yaml_noeud *lire_apostrophes(struct lecteur *l, const char *p, const char *fin,
					   unsigned long ligne, size_t profondeur, const char **suite)
{
	size_t taille = (size_t)(fin - p);
	char *sortie = malloc(taille + 1);
	size_t n = 0;
	const char *q = p + 1;

	if (sortie == nullptr) {
		erreur_fixer(l->err, ligne, "mémoire épuisée");
		return nullptr;
	}
	for (;;) {
		if (q >= fin) {
			erreur_fixer(l->err, ligne,
				     "apostrophe fermante manquante (chaîne sur une seule ligne seulement)");
			OPENSSL_cleanse(sortie, taille + 1);
			free(sortie);
			return nullptr;
		}
		if (*q == '\'') {
			if (q + 1 < fin && q[1] == '\'') {
				sortie[n++] = '\'';
				q += 2;
				continue;
			}
			q++;
			break;
		}
		sortie[n++] = *q++;
	}
	sortie[n] = '\0';
	*suite = q;
	return scalaire_nouveau(l, ligne, profondeur, sortie, n, true);
}

// Indicateurs YAML qui ne peuvent pas commencer un scalaire simple ; `nullptr` si `p` peut le
// commencer. Les messages nomment la classe d'indicateurs, jamais le texte lu.
[[nodiscard]] static const char *debut_interdit(const char *p, const char *fin, bool en_ligne)
{
	char c = *p;
	bool suivi_blanc = p + 1 == fin || est_blanc(p[1]);

	if (c == '&' || c == '*' || c == '!') {
		return "ancres, alias et étiquettes (« & * ! ») non pris en charge";
	}
	if (c == '|' || c == '>') {
		return "scalaire en bloc (« | » ou « > ») non pris en charge";
	}
	if (c == '{') {
		return "correspondance en ligne « { } » non prise en charge";
	}
	if (strchr("]},#%@`", c) != nullptr) {
		return "indicateur YAML (« ] } , # % @ ` ») en début de valeur : la mettre entre guillemets";
	}
	if (c == '-' && suivi_blanc) {
		return "« - » inattendu : une séquence commence sur la ligne suivante, plus indentée";
	}
	if ((c == ':' && suivi_blanc) || (c == '?' && (suivi_blanc || en_ligne))) {
		return "indicateur YAML (« ? » ou « : ») en début de valeur : la mettre entre guillemets";
	}
	return nullptr;
}

// Scalaire simple. En séquence en ligne (`en_ligne`), il s'arrête aussi à « , » et « ] ».
[[nodiscard]] static struct yaml_noeud *lire_simple(struct lecteur *l, const char *p, const char *fin,
						    unsigned long ligne, size_t profondeur, bool en_ligne, const char **suite)
{
	const char *refus = debut_interdit(p, fin, en_ligne);
	if (refus != nullptr) {
		erreur_fixer_position(l->err, ligne, colonne(l, p), "%s", refus);
		return nullptr;
	}
	const char *q = p;
	while (q < fin) {
		if (*q == '#' && q > p && est_blanc(q[-1])) {
			break;
		}
		if (en_ligne) {
			if (*q == ',' || *q == ']') {
				break;
			}
			if (*q == '[' || *q == '{' || *q == '}') {
				erreur_fixer_position(l->err, ligne, colonne(l, q),
						      "crochet ou accolade dans une séquence en ligne : "
						      "imbrication non prise en charge");
				return nullptr;
			}
		}
		q++;
	}
	const char *e = q;
	while (e > p && est_blanc(e[-1])) {
		e--;
	}
	for (const char *r = p; r < e; r++) {
		if (*r == ':' && (r + 1 == e || est_blanc(r[1]))) {
			erreur_fixer_position(l->err, ligne, colonne(l, r),
					      "« : » dans une valeur : la mettre entre guillemets (ou corriger "
					      "l'indentation)");
			return nullptr;
		}
	}
	size_t longueur = (size_t)(e - p);
	char *texte = malloc(longueur + 1);
	if (texte == nullptr) {
		erreur_fixer(l->err, ligne, "mémoire épuisée");
		return nullptr;
	}
	memcpy(texte, p, longueur);
	texte[longueur] = '\0';
	*suite = q;
	return scalaire_nouveau(l, ligne, profondeur, texte, longueur, false);
}

// Séquence en ligne `[a, "b", 'c']`, sur une seule ligne, sans imbrication.
[[nodiscard]] static struct yaml_noeud *lire_sequence_en_ligne(struct lecteur *l, const char *p,
							       const char *fin, unsigned long ligne, size_t profondeur,
							       const char **suite)
{
	struct yaml_noeud *seq = noeud_nouveau(l, YAML_SEQUENCE, ligne, profondeur);
	size_t capacite = 0;
	const char *q = p + 1;

	if (seq == nullptr) {
		return nullptr;
	}
	for (;;) {
		while (q < fin && est_blanc(*q)) {
			q++;
		}
		if (q >= fin) {
			goto manque_crochet;
		}
		if (*q == ']') {
			q++;
			break;
		}
		struct yaml_noeud *el;
		const char *apres = q;
		if (*q == '"') {
			el = lire_guillemets(l, q, fin, ligne, profondeur + 1, &apres);
		} else if (*q == '\'') {
			el = lire_apostrophes(l, q, fin, ligne, profondeur + 1, &apres);
		} else if (*q == '[' || *q == '{') {
			erreur_fixer_position(l->err, ligne, colonne(l, q),
					      "séquence en ligne imbriquée non prise en charge");
			goto echec;
		} else if (*q == ',') {
			erreur_fixer_position(l->err, ligne, colonne(l, q),
					      "élément vide dans une séquence en ligne");
			goto echec;
		} else {
			el = lire_simple(l, q, fin, ligne, profondeur + 1, true, &apres);
		}
		if (el == nullptr || !sequence_ajouter(l, seq, &capacite, el, ligne)) {
			goto echec;
		}
		q = apres;
		while (q < fin && est_blanc(*q)) {
			q++;
		}
		if (q >= fin || *q == '#') {
			goto manque_crochet;
		}
		if (*q == ',') {
			q++;
			continue;
		}
		if (*q == ']') {
			q++;
			break;
		}
		erreur_fixer_position(l->err, ligne, colonne(l, q),
				      "« , » ou « ] » attendu dans une séquence en ligne");
		goto echec;
	}
	*suite = q;
	return seq;
manque_crochet:
	erreur_fixer_position(l->err, ligne, colonne(l, p),
			      "« ] » manquant (séquence en ligne sur une seule ligne seulement)");
echec:
	yaml_liberer(seq);
	return nullptr;
}

// Valeur occupant la fin de la ligne, à partir de `p` (non blanc, pas un commentaire), au niveau
// d'imbrication `profondeur` (ses éléments, pour une séquence en ligne, au niveau suivant).
[[nodiscard]] static struct yaml_noeud *lire_valeur(struct lecteur *l, const char *p, const char *fin,
						    unsigned long ligne, size_t profondeur)
{
	struct yaml_noeud *n;
	const char *suite = fin;

	switch (*p) {
	case '"':
		n = lire_guillemets(l, p, fin, ligne, profondeur, &suite);
		break;
	case '\'':
		n = lire_apostrophes(l, p, fin, ligne, profondeur, &suite);
		break;
	case '[':
		n = lire_sequence_en_ligne(l, p, fin, ligne, profondeur, &suite);
		break;
	default:
		n = lire_simple(l, p, fin, ligne, profondeur, false, &suite);
		break;
	}
	if (n != nullptr && !reste_propre(l, suite, fin, ligne)) {
		yaml_liberer(n);
		return nullptr;
	}
	return n;
}

// ---------------------------------------------------------------------------------------------
// Passe 2 : blocs

// Longueur de la clé si la ligne commence par « clé: » (':' suivi d'un blanc ou de la fin).
[[nodiscard]] static size_t cle_en_tete(const char *p, const char *fin)
{
	const char *q = p;
	if (q >= fin || !(est_alnum(*q) || *q == '_')) {
		return 0;
	}
	while (q < fin && (est_alnum(*q) || *q == '_' || *q == '-' || *q == '.')) {
		q++;
	}
	if (q < fin && *q == ':' && (q + 1 == fin || est_blanc(q[1]))) {
		return (size_t)(q - p);
	}
	return 0;
}

// Vrai si la ligne commence par une chaîne entre guillemets suivie de « : » (clé entre
// guillemets, hors du sous-ensemble) : seulement pour donner un message clair.
[[nodiscard]] static bool cle_entre_guillemets(const struct ligne *L)
{
	char q = L->debut[0];
	if (q != '"' && q != '\'') {
		return false;
	}
	const char *p = L->debut + 1;
	while (p < L->fin && *p != q) {
		p += (*p == '\\' && q == '"' && p + 1 < L->fin) ? 2 : 1;
	}
	if (p >= L->fin) {
		return false;
	}
	p++;
	while (p < L->fin && est_blanc(*p)) {
		p++;
	}
	return p < L->fin && *p == ':';
}

[[nodiscard]] static bool est_tiret(const struct ligne *L)
{
	return L->debut[0] == '-' && (L->debut + 1 == L->fin || est_blanc(L->debut[1]));
}

[[nodiscard]] static struct yaml_noeud *lire_bloc(struct lecteur *l, size_t indentation, size_t profondeur);

[[nodiscard]] static struct yaml_noeud *lire_sequence(struct lecteur *l, size_t indentation, size_t profondeur)
{
	struct yaml_noeud *seq = noeud_nouveau(l, YAML_SEQUENCE, l->lignes[l->i].no, profondeur);
	size_t capacite = 0;

	if (seq == nullptr) {
		return nullptr;
	}
	while (l->i < l->nb) {
		struct ligne *L = &l->lignes[l->i];
		if (L->indentation != indentation || !est_tiret(L)) {
			break;
		}
		unsigned long no = L->no;
		const char *q = L->debut + 1;
		while (q < L->fin && *q == ' ') {
			q++;
		}
		if (q < L->fin && *q == '\t') {
			erreur_fixer(l->err, no, "tabulation après « - » : utiliser des espaces");
			goto echec;
		}
		struct yaml_noeud *el;
		if (q == L->fin || *q == '#') {
			l->i++;
			if (l->i < l->nb && l->lignes[l->i].indentation > indentation) {
				el = lire_bloc(l, l->lignes[l->i].indentation, profondeur + 1);
			} else {
				el = noeud_nouveau(l, YAML_NUL, no, profondeur + 1);
			}
		} else {
			L->indentation = indentation + (size_t)(q - L->debut);
			L->debut = q;
			el = lire_bloc(l, L->indentation, profondeur + 1);
		}
		if (el == nullptr || !sequence_ajouter(l, seq, &capacite, el, no)) {
			goto echec;
		}
		if (l->i < l->nb && l->lignes[l->i].indentation > indentation) {
			erreur_fixer(l->err, l->lignes[l->i].no, "indentation inattendue");
			goto echec;
		}
	}
	return seq;
echec:
	yaml_liberer(seq);
	return nullptr;
}

[[nodiscard]] static struct yaml_noeud *lire_correspondance(struct lecteur *l, size_t indentation, size_t profondeur)
{
	struct yaml_noeud *map = noeud_nouveau(l, YAML_CORRESPONDANCE, l->lignes[l->i].no, profondeur);
	size_t capacite = 0;

	if (map == nullptr) {
		return nullptr;
	}
	while (l->i < l->nb) {
		struct ligne *L = &l->lignes[l->i];
		unsigned long no = L->no;
		if (L->indentation < indentation) {
			break;
		}
		if (L->indentation > indentation) {
			erreur_fixer(l->err, no, "indentation inattendue");
			goto echec;
		}
		if (est_tiret(L)) {
			erreur_fixer(l->err, no, "élément de séquence « - » inattendu ici");
			goto echec;
		}
		size_t lc = cle_en_tete(L->debut, L->fin);
		if (lc == 0) {
			if (L->debut[0] == '"' || L->debut[0] == '\'') {
				erreur_fixer(l->err, no, "clé entre guillemets non prise en charge");
			} else if (L->debut[0] == '?') {
				erreur_fixer(l->err, no, "clé complexe « ? » non prise en charge");
			} else {
				erreur_fixer(l->err, no,
					     "« clé: valeur » attendu (clé : lettres, chiffres, _ - .)");
			}
			goto echec;
		}
		for (size_t k = 0; k < map->nb_paires; k++) {
			if (strlen(map->paires[k].cle) == lc && memcmp(map->paires[k].cle, L->debut, lc) == 0) {
				erreur_fixer(l->err, no, "clé en double « %s » (déjà ligne %lu)",
					     map->paires[k].cle, map->paires[k].ligne);
				goto echec;
			}
		}
		if (map->nb_paires >= YAML_ELEMENTS_MAX) {
			erreur_fixer(l->err, no, "trop de clés dans une correspondance (plus de %d)",
				     YAML_ELEMENTS_MAX);
			goto echec;
		}
		char *cle = strndup(L->debut, lc);
		if (cle == nullptr) {
			erreur_fixer(l->err, no, "mémoire épuisée");
			goto echec;
		}
		const char *q = L->debut + lc + 1;
		while (q < L->fin && est_blanc(*q)) {
			q++;
		}
		struct yaml_noeud *v;
		if (q == L->fin || *q == '#') {
			l->i++;
			if (l->i < l->nb && l->lignes[l->i].indentation > indentation) {
				v = lire_bloc(l, l->lignes[l->i].indentation, profondeur + 1);
			} else if (l->i < l->nb && l->lignes[l->i].indentation == indentation &&
				   est_tiret(&l->lignes[l->i])) {
				v = lire_sequence(l, indentation, profondeur + 1);
			} else {
				v = noeud_nouveau(l, YAML_NUL, no, profondeur + 1);
			}
		} else {
			v = lire_valeur(l, q, L->fin, no, profondeur + 1);
			l->i++;
			if (v != nullptr && l->i < l->nb && l->lignes[l->i].indentation > indentation) {
				erreur_fixer(l->err, l->lignes[l->i].no,
					     "indentation inattendue (une valeur sur plusieurs lignes n'est "
					     "pas prise en charge)");
				yaml_liberer(v);
				v = nullptr;
			}
		}
		if (v == nullptr) {
			free(cle);
			goto echec;
		}
		void *tableau = map->paires;
		if (!agrandir(&tableau, &capacite, map->nb_paires, sizeof *map->paires)) {
			erreur_fixer(l->err, no, "mémoire épuisée");
			free(cle);
			yaml_liberer(v);
			goto echec;
		}
		map->paires = tableau;
		map->paires[map->nb_paires++] = (struct yaml_paire){ .cle = cle, .valeur = v, .ligne = no };
	}
	return map;
echec:
	yaml_liberer(map);
	return nullptr;
}

[[nodiscard]] static struct yaml_noeud *lire_bloc(struct lecteur *l, size_t indentation, size_t profondeur)
{
	struct ligne *L = &l->lignes[l->i];

	if (est_tiret(L)) {
		return lire_sequence(l, indentation, profondeur);
	}
	if (cle_en_tete(L->debut, L->fin) > 0) {
		return lire_correspondance(l, indentation, profondeur);
	}
	if (cle_entre_guillemets(L)) {
		erreur_fixer(l->err, L->no, "clé entre guillemets non prise en charge");
		return nullptr;
	}
	struct yaml_noeud *n = lire_valeur(l, L->debut, L->fin, L->no, profondeur);
	l->i++;
	return n;
}

// ---------------------------------------------------------------------------------------------

[[nodiscard]] struct yaml_noeud *yaml_lire(const char *texte, size_t taille, struct erreur *err)
{
	struct lecteur l = { .err = err, .texte = texte };
	struct yaml_noeud *racine = nullptr;

	erreur_effacer(err);
	if (!decouper(&l, texte, taille)) {
		goto fin;
	}
	if (l.nb == 0) {
		racine = noeud_nouveau(&l, YAML_NUL, 0, 1);
		goto fin;
	}
	racine = lire_bloc(&l, l.lignes[0].indentation, 1);
	if (racine != nullptr && l.i < l.nb) {
		erreur_fixer(err, l.lignes[l.i].no, "indentation inattendue");
		yaml_liberer(racine);
		racine = nullptr;
	}
fin:
	free(l.lignes);
	if (racine == nullptr && !erreur_presente(err)) {
		erreur_fixer(err, 0, "erreur de lecture");
	}
	return racine;
}
