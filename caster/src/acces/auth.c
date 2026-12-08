// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community

#define _POSIX_C_SOURCE 200809L

#include "acces/auth.h"

#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>

// Empreinte au sens de l'actuel : commence par « $ » et contient au moins deux autres « $ »
// (exemple amont, sample-config/source.auth ; vérifié au banc, docs/contrats/auth.md).
[[nodiscard]] static bool forme_empreinte(const char *d, size_t n)
{
	if (n == 0 || d[0] != '$') {
		return false;
	}
	size_t dollars = 0;
	for (size_t i = 1; i < n; i++) {
		dollars += d[i] == '$';
	}
	return dollars >= 2;
}

[[nodiscard]] static char *copier(const char *d, size_t n)
{
	char *c = malloc(n + 1);
	if (c != nullptr) {
		memcpy(c, d, n);
		c[n] = '\0';
	}
	return c;
}

static void liberer_entree(struct auth_entree *e)
{
	free(e->cle);
	free(e->utilisateur);
	if (e->mot_de_passe != nullptr) {
		OPENSSL_cleanse(e->mot_de_passe, e->longueur_mdp);
		free(e->mot_de_passe);
	}
	OPENSSL_cleanse(&e->empreinte, sizeof e->empreinte);
	*e = (struct auth_entree){};
}

[[nodiscard]] static bool lire_ligne(struct table_auth *t, size_t *capacite, const char *d, size_t n,
				     unsigned long numero, struct erreur *err)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)d[i];
		if ((c < 0x20 && c != '\t') || c == 0x7F) {
			erreur_fixer_position(err, numero, i + 1, "caractère de contrôle (code %u)", c);
			return false;
		}
	}
	const char *p1 = memchr(d, ':', n);
	const char *p2 = p1 != nullptr ? memchr(p1 + 1, ':', n - (size_t)(p1 + 1 - d)) : nullptr;
	size_t champs = 1;
	for (size_t i = 0; i < n; i++) {
		champs += d[i] == ':';
	}
	if (champs != 3 || p1 == nullptr || p2 == nullptr) {
		erreur_fixer(err, numero, "%zu champ(s) séparés par « : » au lieu de 3", champs);
		return false;
	}
	size_t lc = (size_t)(p1 - d);
	size_t lu = (size_t)(p2 - p1 - 1);
	const char *m = p2 + 1;
	size_t lm = n - (size_t)(m - d);
	if (lc == 0) {
		erreur_fixer(err, numero, "champ 1 (point de montage ou hôte) vide");
		return false;
	}
	if (t->nb >= AUTH_ENTREES_MAX) {
		erreur_fixer(err, numero, "plus de %d entrées", AUTH_ENTREES_MAX);
		return false;
	}

	struct auth_entree e = { .numero = numero, .forme = AUTH_CLAIR, .longueur_mdp = lm };
	if (forme_empreinte(m, lm)) {
		const char *motif = "";
		if (!shacrypt_lire(m, lm, &e.empreinte, &motif)) {
			const char *prefixe = shacrypt_prefixe(m, lm);
			if (prefixe != nullptr) {
				erreur_fixer(err, numero, "empreinte %s refusée : %s", prefixe, motif);
			} else {
				erreur_fixer(err, numero,
					     "empreinte d'un type non pris en charge (seuls $5$, $6$, $2b$ et $y$ le sont)");
			}
			OPENSSL_cleanse(&e.empreinte, sizeof e.empreinte);
			return false;
		}
		e.forme = AUTH_EMPREINTE;
	} else if (lm == 0) {
		if (!avertissements_ajouter(&t->avertissements, numero, "mot de passe vide")) {
			erreur_fixer(err, numero, "mémoire épuisée");
			return false;
		}
	}
	if (t->nb == *capacite) {
		size_t c = *capacite == 0 ? 16 : *capacite * 2;
		struct auth_entree *nv = realloc(t->entrees, c * sizeof *nv);
		if (nv == nullptr) {
			OPENSSL_cleanse(&e.empreinte, sizeof e.empreinte);
			erreur_fixer(err, numero, "mémoire épuisée");
			return false;
		}
		t->entrees = nv;
		*capacite = c;
	}
	e.cle = copier(d, lc);
	e.utilisateur = copier(p1 + 1, lu);
	e.mot_de_passe = copier(m, lm);
	if (e.cle == nullptr || e.utilisateur == nullptr || e.mot_de_passe == nullptr) {
		liberer_entree(&e);
		erreur_fixer(err, numero, "mémoire épuisée");
		return false;
	}
	t->entrees[t->nb++] = e;
	return true;
}

// Entrée du calcul factice : la forme (clair, ou algorithme et tours d'une empreinte) la plus
// répandue du fichier, à égalité la première rencontrée ; au-delà de 32 formes différentes, les
// suivantes ne sont pas comptées. Une clé absente coûte alors autant que la plupart des entrées.
static void choisir_factice(struct table_auth *t)
{
	enum { CLASSES = 32 };
	struct {
		enum auth_forme forme;
		enum shacrypt_algo algo;
		uint32_t tours;
		size_t nb;
		size_t premier;
	} classes[CLASSES];
	size_t nb = 0;
	for (size_t k = 0; k < t->nb; k++) {
		const struct auth_entree *e = &t->entrees[k];
		bool clair = e->forme == AUTH_CLAIR;
		size_t j = 0;
		while (j < nb && (classes[j].forme != e->forme ||
				  (!clair && (classes[j].algo != e->empreinte.algo || classes[j].tours != e->empreinte.tours)))) {
			j++;
		}
		if (j == nb) {
			if (nb == CLASSES) {
				continue;
			}
			classes[nb++] = (typeof(classes[0])){.forme = e->forme, .algo = e->empreinte.algo,
							     .tours = e->empreinte.tours, .premier = k};
		}
		classes[j].nb++;
	}
	size_t m = 0;
	for (size_t j = 1; j < nb; j++) {
		if (classes[j].nb > classes[m].nb) {
			m = j;
		}
	}
	t->factice = nb > 0 ? classes[m].premier : 0;
}

[[nodiscard]] bool auth_lire_texte(const char *texte, size_t taille, struct table_auth *t, struct erreur *err)
{
	*t = (struct table_auth){};
	erreur_effacer(err);
	if (taille > AUTH_TAILLE_MAX) {
		erreur_fixer(err, 0, "fichier d'identifiants trop gros (plus de %d octets)", AUTH_TAILLE_MAX);
		return false;
	}
	struct lignes l;
	const char *d;
	size_t n;
	size_t capacite = 0;
	bool ok = true;
	lignes_debut(&l, texte, taille);
	while (ok && lignes_suivante(&l, &d, &n)) {
		if (n > AUTH_LIGNE_MAX) {
			erreur_fixer(err, l.numero, "ligne trop longue (plus de %d octets)", AUTH_LIGNE_MAX);
			ok = false;
		} else if (n > 0 && d[0] != '#') {
			ok = lire_ligne(t, &capacite, d, n, l.numero, err);
		}
	}
	if (!ok) {
		auth_liberer(t);
	} else {
		choisir_factice(t);
	}
	return ok;
}

[[nodiscard]] bool auth_lire_fichier(const char *chemin, struct table_auth *t, struct erreur *err)
{
	*t = (struct table_auth){};
	erreur_effacer(err);
	char *texte;
	size_t n;
	if (!fichier_lire(chemin, AUTH_TAILLE_MAX, &texte, &n, err)) {
		return false;
	}
	bool ok = auth_lire_texte(texte, n, t, err);
	fichier_liberer(texte, n);
	return ok;
}

void auth_liberer(struct table_auth *t)
{
	for (size_t k = 0; k < t->nb; k++) {
		liberer_entree(&t->entrees[k]);
	}
	free(t->entrees);
	avertissements_liberer(&t->avertissements);
	*t = (struct table_auth){};
}

[[nodiscard]] const struct auth_entree *auth_chercher(const struct table_auth *t, const char *cle)
{
	for (size_t k = 0; k < t->nb; k++) {
		if (strcmp(t->entrees[k].cle, cle) == 0) {
			return &t->entrees[k];
		}
	}
	return nullptr;
}

[[nodiscard]] bool auth_mot_de_passe_correct(const struct auth_entree *e, const char *mdp, size_t longueur)
{
	if (e->forme == AUTH_EMPREINTE) {
		return shacrypt_verifier(&e->empreinte, mdp, longueur);
	}
	return longueur == e->longueur_mdp && CRYPTO_memcmp(mdp, e->mot_de_passe, longueur) == 0;
}

[[nodiscard]] bool auth_compte_correct(const struct table_auth *t, const char *cle, const char *utilisateur,
				       const char *mdp, size_t longueur)
{
	if (t->nb == 0 || cle == nullptr || utilisateur == nullptr) {
		return false;
	}
	// Toute la table, sans s'arrêter à la première trouvée (la première compte, comme
	// auth_chercher) : la durée ne dit pas où est la clé, ni si elle existe.
	const struct auth_entree *e = nullptr;
	for (size_t k = 0; k < t->nb; k++) {
		bool egale = strcmp(t->entrees[k].cle, cle) == 0;
		e = e == nullptr && egale ? &t->entrees[k] : e;
	}
	// Un seul calcul dans les deux cas : l'entrée de la clé, ou la factice si elle manque.
	bool juste = auth_mot_de_passe_correct(e != nullptr ? e : &t->entrees[t->factice], mdp, longueur);
	// Nom comparé en temps constant (sa longueur seule peut se deviner).
	const char *attendu = e != nullptr ? e->utilisateur : t->entrees[t->factice].utilisateur;
	size_t la = strlen(attendu);
	bool meme_nom = strlen(utilisateur) == la && CRYPTO_memcmp(utilisateur, attendu, la) == 0;
	return e != nullptr && juste && meme_nom;
}

[[nodiscard]] bool auth_compte_jeton_correct(const struct table_auth *t, const char *cle, const char *mdp,
					     size_t longueur)
{
	if (t->nb == 0 || cle == nullptr) {
		return false;
	}
	const struct auth_entree *e = nullptr;
	for (size_t k = 0; k < t->nb; k++) {
		bool egale = strcmp(t->entrees[k].cle, cle) == 0;
		e = e == nullptr && egale ? &t->entrees[k] : e;
	}
	bool juste = auth_mot_de_passe_correct(e != nullptr ? e : &t->entrees[t->factice], mdp, longueur);
	return e != nullptr && juste;
}

[[nodiscard]] bool auth_source_autorisee(const struct table_auth *t, const char *mountpoint,
					 const char *utilisateur, const char *mdp, size_t longueur)
{
	const struct auth_entree *e = auth_chercher(t, mountpoint);
	if (e != nullptr) {
		bool bon_utilisateur = utilisateur == nullptr || strcmp(utilisateur, e->utilisateur) == 0;
		bool bon_mdp = auth_mot_de_passe_correct(e, mdp, longueur);
		return bon_utilisateur && bon_mdp;
	}
	e = auth_chercher(t, "*");
	return e != nullptr && auth_mot_de_passe_correct(e, mdp, longueur);
}
