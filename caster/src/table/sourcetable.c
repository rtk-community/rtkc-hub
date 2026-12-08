// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Règles (docs/contrats/sourcetable.md, observées sur le caster actuel) : ligne vide ou
// commençant par « # » ignorée ; ligne commençant par « STR; » : exactement 19 champs séparés
// par « ; », latitude et longitude décimales, champ 12 entier ; toute autre ligne est un en-tête
// servi tel quel. Un point de montage en double est une erreur.

#define _POSIX_C_SOURCE 200809L

#include "table/sourcetable.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "commun/nombre.h"

struct lecture {
	struct sourcetable *st;
	struct erreur *err;
	size_t capacite_str;
	size_t capacite_entete;
};

[[nodiscard]] static char *copier(const char *d, size_t n)
{
	char *c = malloc(n + 1);
	if (c != nullptr) {
		memcpy(c, d, n);
		c[n] = '\0';
	}
	return c;
}

// Vrai si `d` contient `aiguille` sans tenir compte de la casse ASCII.
[[nodiscard]] static bool contient_sans_casse(const char *d, size_t n, const char *aiguille)
{
	size_t m = strlen(aiguille);
	for (size_t i = 0; i + m <= n; i++) {
		if (strncasecmp(d + i, aiguille, m) == 0) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] static bool ajouter_entete(struct lecture *lc, const char *d, size_t n, unsigned long numero)
{
	struct sourcetable *st = lc->st;
	if (st->nb_entete >= SOURCETABLE_ENTETE_MAX) {
		erreur_fixer(lc->err, numero, "plus de %d lignes d'en-tête", SOURCETABLE_ENTETE_MAX);
		return false;
	}
	if (st->nb_entete == lc->capacite_entete) {
		size_t c = lc->capacite_entete == 0 ? 8 : lc->capacite_entete * 2;
		char **t = realloc(st->entete, c * sizeof *t);
		if (t == nullptr) {
			erreur_fixer(lc->err, numero, "mémoire épuisée");
			return false;
		}
		st->entete = t;
		lc->capacite_entete = c;
	}
	char *c = copier(d, n);
	if (c == nullptr) {
		erreur_fixer(lc->err, numero, "mémoire épuisée");
		return false;
	}
	st->entete[st->nb_entete++] = c;
	if (n == 14 && memcmp(d, "ENDSOURCETABLE", 14) == 0) {
		if (!avertissements_ajouter(&st->avertissements, numero,
					    "« ENDSOURCETABLE » dans le fichier : servi tel quel avant la fin")) {
			erreur_fixer(lc->err, numero, "mémoire épuisée");
			return false;
		}
	} else if (strspn(c, " \t") == n) {
		if (!avertissements_ajouter(&st->avertissements, numero,
					    "ligne faite seulement d'espaces : servie telle quelle")) {
			erreur_fixer(lc->err, numero, "mémoire épuisée");
			return false;
		}
	}
	return true;
}

// Découpe une ligne STR (déjà vérifiée : pas de caractère de contrôle) et l'ajoute.
[[nodiscard]] static bool ajouter_str(struct lecture *lc, const char *d, size_t n, unsigned long numero)
{
	struct sourcetable *st = lc->st;
	const char *debut[SOURCETABLE_CHAMPS_STR];
	size_t longueur[SOURCETABLE_CHAMPS_STR];
	size_t nb = 0;
	size_t i = 0;

	for (;;) {
		const char *pv = memchr(d + i, ';', n - i);
		size_t fin = pv != nullptr ? (size_t)(pv - d) : n;
		if (nb < SOURCETABLE_CHAMPS_STR) {
			debut[nb] = d + i;
			longueur[nb] = fin - i;
		}
		nb++;
		if (pv == nullptr) {
			break;
		}
		i = fin + 1;
	}
	if (nb != SOURCETABLE_CHAMPS_STR) {
		erreur_fixer(lc->err, numero, "ligne STR de %zu champs au lieu de %d", nb, SOURCETABLE_CHAMPS_STR);
		return false;
	}
	if (longueur[1] == 0) {
		erreur_fixer(lc->err, numero, "ligne STR sans point de montage (champ 2 vide)");
		return false;
	}
	if (st->nb_str >= SOURCETABLE_STR_MAX) {
		erreur_fixer(lc->err, numero, "plus de %d lignes STR", SOURCETABLE_STR_MAX);
		return false;
	}

	struct str_entree e = { .longueur = n, .numero = numero };
	char champ[64];
	static const struct {
		int indice;
		const char *nom;
	} REELS[] = { { 9, "latitude (champ 10)" }, { 10, "longitude (champ 11)" } };
	double reels[2];
	for (size_t k = 0; k < 2; k++) {
		size_t l = longueur[REELS[k].indice];
		if (l == 0 || l >= sizeof champ) {
			erreur_fixer(lc->err, numero, "ligne STR : %s : nombre décimal attendu", REELS[k].nom);
			return false;
		}
		memcpy(champ, debut[REELS[k].indice], l);
		champ[l] = '\0';
		if (nombre_lire_reel(champ, &reels[k]) != NOMBRE_OK) {
			erreur_fixer(lc->err, numero, "ligne STR : %s : nombre décimal attendu", REELS[k].nom);
			return false;
		}
	}
	e.lat = reels[0];
	e.lon = reels[1];
	size_t l = longueur[11];
	if (l == 0 || l >= sizeof champ) {
		erreur_fixer(lc->err, numero, "ligne STR : champ 12 (NMEA) : nombre entier attendu");
		return false;
	}
	memcpy(champ, debut[11], l);
	champ[l] = '\0';
	if (nombre_lire_entier(champ, &e.nmea) != NOMBRE_OK) {
		erreur_fixer(lc->err, numero, "ligne STR : champ 12 (NMEA) : nombre entier attendu");
		return false;
	}
	e.virtuel = e.nmea != 0;
	e.no_near = contient_sans_casse(debut[18], longueur[18], "no-near");

	if (st->nb_str == lc->capacite_str) {
		size_t c = lc->capacite_str == 0 ? 16 : lc->capacite_str * 2;
		struct str_entree *t = realloc(st->str, c * sizeof *t);
		if (t == nullptr) {
			erreur_fixer(lc->err, numero, "mémoire épuisée");
			return false;
		}
		st->str = t;
		lc->capacite_str = c;
	}
	e.ligne = copier(d, n);
	e.mountpoint = copier(debut[1], longueur[1]);
	e.format = copier(debut[3], longueur[3]);
	if (e.ligne == nullptr || e.mountpoint == nullptr || e.format == nullptr) {
		free(e.ligne);
		free(e.mountpoint);
		free(e.format);
		erreur_fixer(lc->err, numero, "mémoire épuisée");
		return false;
	}
	st->str[st->nb_str++] = e;
	return true;
}

[[nodiscard]] static int comparer_str(const void *a, const void *b)
{
	const struct str_entree *x = a;
	const struct str_entree *y = b;
	int c = strcmp(x->mountpoint, y->mountpoint);
	if (c != 0) {
		return c;
	}
	return x->numero < y->numero ? -1 : (x->numero > y->numero ? 1 : 0);
}

[[nodiscard]] bool sourcetable_lire_texte(const char *texte, size_t taille, struct sourcetable *st,
					  struct erreur *err)
{
	*st = (struct sourcetable){};
	erreur_effacer(err);
	struct lecture lc = { .st = st, .err = err };
	struct lignes l;
	const char *d;
	size_t n;
	bool ok = true;

	if (taille > SOURCETABLE_TAILLE_MAX) {
		erreur_fixer(err, 0, "sourcetable trop grosse (plus de %d octets)", SOURCETABLE_TAILLE_MAX);
		return false;
	}
	lignes_debut(&l, texte, taille);
	while (ok && lignes_suivante(&l, &d, &n)) {
		if (n > SOURCETABLE_LIGNE_MAX) {
			erreur_fixer(err, l.numero, "ligne trop longue (plus de %d octets)", SOURCETABLE_LIGNE_MAX);
			ok = false;
			break;
		}
		if (n == 0 || d[0] == '#') {
			continue;
		}
		for (size_t i = 0; i < n; i++) {
			unsigned char c = (unsigned char)d[i];
			if ((c < 0x20 && c != '\t') || c == 0x7F) {
				erreur_fixer_position(err, l.numero, i + 1, "caractère de contrôle (code %u)", c);
				ok = false;
				break;
			}
		}
		if (!ok) {
			break;
		}
		if (n >= 4 && memcmp(d, "STR;", 4) == 0) {
			ok = ajouter_str(&lc, d, n, l.numero);
		} else {
			ok = ajouter_entete(&lc, d, n, l.numero);
		}
	}
	if (ok && st->nb_str > 1) {
		qsort(st->str, st->nb_str, sizeof *st->str, comparer_str);
		for (size_t k = 1; k < st->nb_str; k++) {
			if (strcmp(st->str[k - 1].mountpoint, st->str[k].mountpoint) == 0) {
				erreur_fixer(err, st->str[k].numero, "point de montage déjà décrit ligne %lu",
					     st->str[k - 1].numero);
				ok = false;
				break;
			}
		}
	}
	if (!ok) {
		sourcetable_liberer(st);
	}
	return ok;
}

[[nodiscard]] bool sourcetable_lire_fichier(const char *chemin, struct sourcetable *st, struct erreur *err)
{
	*st = (struct sourcetable){};
	erreur_effacer(err);
	char *t;
	size_t n;
	if (!fichier_lire(chemin, SOURCETABLE_TAILLE_MAX, &t, &n, err)) {
		return false;
	}
	bool ok = sourcetable_lire_texte(t, n, st, err);
	fichier_liberer(t, n);
	return ok;
}

void sourcetable_liberer(struct sourcetable *st)
{
	for (size_t k = 0; k < st->nb_entete; k++) {
		free(st->entete[k]);
	}
	free(st->entete);
	for (size_t k = 0; k < st->nb_str; k++) {
		free(st->str[k].ligne);
		free(st->str[k].mountpoint);
		free(st->str[k].format);
	}
	free(st->str);
	avertissements_liberer(&st->avertissements);
	*st = (struct sourcetable){};
}

[[nodiscard]] static int comparer_cle(const void *cle, const void *element)
{
	const struct str_entree *e = element;
	return strcmp(cle, e->mountpoint);
}

[[nodiscard]] const struct str_entree *sourcetable_chercher(const struct sourcetable *st, const char *mountpoint)
{
	if (st->nb_str == 0) {
		return nullptr;
	}
	return bsearch(mountpoint, st->str, st->nb_str, sizeof *st->str, comparer_cle);
}
