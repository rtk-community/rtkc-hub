// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Analyse JSON par jansson. Ses allocations passent par un allocateur qui efface chaque bloc
// avant de le rendre : les mots de passe lus ne restent pas dans la mémoire libérée. Cet
// allocateur est un réglage global de jansson : il est posé une seule fois, au démarrage
// (filtre_initialiser), jamais pendant une analyse.

#define _POSIX_C_SOURCE 200809L

#include "table/filtre.h"

#include <jansson.h>
#include <openssl/crypto.h>
#include <stdckdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

// En-tête de chaque bloc : sa taille, avec l'alignement le plus strict.
union entete_bloc {
	size_t taille;
	max_align_t alignement;
};

[[nodiscard]] static void *allouer_efface(size_t taille)
{
	size_t total;
	if (ckd_add(&total, taille, sizeof(union entete_bloc))) {
		return nullptr;
	}
	union entete_bloc *b = malloc(total);
	if (b == nullptr) {
		return nullptr;
	}
	b->taille = taille;
	return b + 1;
}

static void liberer_efface(void *p)
{
	if (p != nullptr) {
		union entete_bloc *b = (union entete_bloc *)p - 1;
		OPENSSL_cleanse(p, b->taille);
		free(b);
	}
}

[[nodiscard]] static char *copier(const char *t, size_t n)
{
	char *c = malloc(n + 1);
	if (c != nullptr) {
		memcpy(c, t, n);
		c[n] = '\0';
	}
	return c;
}

static void liberer_regle(struct filtre_regle *r)
{
	free(r->mountpoint);
	free(r->utilisateur);
	if (r->mot_de_passe != nullptr) {
		OPENSSL_cleanse(r->mot_de_passe, r->longueur_mdp);
		free(r->mot_de_passe);
	}
	*r = (struct filtre_regle){};
}

// Texte facultatif d'une entrée (« user », « password ») : absent, ou chaîne sans octet nul.
[[nodiscard]] static bool texte_facultatif(json_t *objet, const char *cle, size_t indice, char **sortie,
					   size_t *longueur, struct erreur *err)
{
	*sortie = nullptr;
	json_t *v = json_object_get(objet, cle);
	if (v == nullptr) {
		return true;
	}
	if (!json_is_string(v)) {
		erreur_fixer(err, 0, "sources : entrée n° %zu : « %s » doit être une chaîne", indice, cle);
		return false;
	}
	size_t n = json_string_length(v);
	if (n > FILTRE_TEXTE_MAX) {
		erreur_fixer(err, 0, "sources : entrée n° %zu : « %s » trop long", indice, cle);
		return false;
	}
	*sortie = copier(json_string_value(v), n);
	if (*sortie == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	if (longueur != nullptr) {
		*longueur = n;
	}
	return true;
}

[[nodiscard]] static bool lire_regles(json_t *racine, struct filtre *f, struct erreur *err)
{
	if (!json_is_object(racine)) {
		erreur_fixer(err, 0, "objet JSON attendu à la racine");
		return false;
	}
	json_t *sources = json_object_get(racine, "sources");
	if (sources == nullptr) {
		return true; // comme l'actuel : aucune règle
	}
	if (!json_is_object(sources)) {
		erreur_fixer(err, 0, "« sources » doit être un objet");
		return false;
	}
	size_t nb = json_object_size(sources);
	if (nb > FILTRE_REGLES_MAX) {
		erreur_fixer(err, 0, "plus de %d règles", FILTRE_REGLES_MAX);
		return false;
	}
	if (nb == 0) {
		return true;
	}
	f->regles = calloc(nb, sizeof *f->regles);
	if (f->regles == nullptr) {
		erreur_fixer(err, 0, "mémoire épuisée");
		return false;
	}
	const char *cle;
	json_t *valeur;
	size_t indice = 0;
	json_object_foreach(sources, cle, valeur)
	{
		indice++;
		struct filtre_regle *r = &f->regles[f->nb];
		if (!json_is_object(valeur)) {
			erreur_fixer(err, 0, "sources : entrée n° %zu : objet attendu", indice);
			return false;
		}
		size_t lc = strlen(cle);
		if (lc == 0 || lc > FILTRE_TEXTE_MAX) {
			erreur_fixer(err, 0, "sources : entrée n° %zu : nom de point de montage vide ou trop long", indice);
			return false;
		}
		r->mountpoint = copier(cle, lc);
		f->nb++;
		if (r->mountpoint == nullptr) {
			erreur_fixer(err, 0, "mémoire épuisée");
			return false;
		}
		json_t *action = json_object_get(valeur, "action");
		r->action = FILTRE_GARDER;
		if (action != nullptr) {
			if (!json_is_string(action)) {
				erreur_fixer(err, 0, "sources : entrée n° %zu : « action » doit être une chaîne", indice);
				return false;
			}
			const char *a = json_string_value(action);
			if (strcmp(a, "keep") == 0) {
				r->action = FILTRE_GARDER;
			} else {
				r->action = FILTRE_RETIRER;
				if (strcmp(a, "drop") != 0 &&
				    !avertissements_ajouter(&f->avertissements, 0,
							    "sources : entrée n° %zu : action inconnue, lue comme "
							    "« drop » (comme l'actuel)",
							    indice)) {
					erreur_fixer(err, 0, "mémoire épuisée");
					return false;
				}
			}
		}
		if (!texte_facultatif(valeur, "user", indice, &r->utilisateur, nullptr, err) ||
		    !texte_facultatif(valeur, "password", indice, &r->mot_de_passe, &r->longueur_mdp, err)) {
			return false;
		}
	}
	return true;
}

void filtre_initialiser(void)
{
	json_set_alloc_funcs(allouer_efface, liberer_efface);
}

[[nodiscard]] bool filtre_lire_texte(const char *texte, size_t taille, struct filtre *f, struct erreur *err)
{
	*f = (struct filtre){};
	erreur_effacer(err);
	if (taille > FILTRE_TAILLE_MAX) {
		erreur_fixer(err, 0, "filtre trop gros (plus de %d octets)", FILTRE_TAILLE_MAX);
		return false;
	}
	json_error_t jerr;
	json_t *racine = json_loadb(texte, taille, JSON_REJECT_DUPLICATES, &jerr);
	if (racine == nullptr) {
		// Le texte de jansson cite le contenu : seules la ligne et la colonne sont reprises.
		unsigned long ligne = jerr.line > 0 ? (unsigned long)jerr.line : 0;
		unsigned long colonne = jerr.column > 0 ? (unsigned long)jerr.column : 0;
		erreur_fixer_position(err, ligne, colonne, "JSON invalide (ou clé en double)");
		OPENSSL_cleanse(&jerr, sizeof jerr);
		return false;
	}
	OPENSSL_cleanse(&jerr, sizeof jerr);
	bool ok = lire_regles(racine, f, err);
	json_decref(racine);
	if (!ok) {
		filtre_liberer(f);
	}
	return ok;
}

[[nodiscard]] bool filtre_lire_fichier(const char *chemin, struct filtre *f, struct erreur *err)
{
	*f = (struct filtre){};
	erreur_effacer(err);
	char *t;
	size_t n;
	if (!fichier_lire(chemin, FILTRE_TAILLE_MAX, &t, &n, err)) {
		return false;
	}
	bool ok = filtre_lire_texte(t, n, f, err);
	fichier_liberer(t, n);
	return ok;
}

void filtre_liberer(struct filtre *f)
{
	for (size_t k = 0; k < f->nb; k++) {
		liberer_regle(&f->regles[k]);
	}
	free(f->regles);
	avertissements_liberer(&f->avertissements);
	*f = (struct filtre){};
}

[[nodiscard]] const struct filtre_regle *filtre_regle(const struct filtre *f, const char *mountpoint)
{
	const struct filtre_regle *joker = nullptr;
	for (size_t k = 0; k < f->nb; k++) {
		if (strcmp(f->regles[k].mountpoint, mountpoint) == 0) {
			return &f->regles[k];
		}
		if (joker == nullptr && strcmp(f->regles[k].mountpoint, "*") == 0) {
			joker = &f->regles[k];
		}
	}
	return joker;
}
