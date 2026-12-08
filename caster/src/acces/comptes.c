// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Lecture en deux passes : les groupes d'abord (une ligne « user » peut nommer un groupe écrit
// plus bas), puis les comptes, dont les droits « @NOM » sont résolus aussitôt.

#define _POSIX_C_SOURCE 200809L

#include "acces/comptes.h"

#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>

#include "commun/nombre.h"

enum { CHAMPS_MAX = 5 };

struct champs {
	const char *d[CHAMPS_MAX];
	size_t n[CHAMPS_MAX];
	size_t nb; // nombre de champs (peut dépasser CHAMPS_MAX : seuls les premiers sont gardés)
};

static void couper(const char *d, size_t n, struct champs *c)
{
	*c = (struct champs){};
	size_t debut = 0;
	for (size_t i = 0; i <= n; i++) {
		if (i == n || d[i] == ':') {
			if (c->nb < CHAMPS_MAX) {
				c->d[c->nb] = d + debut;
				c->n[c->nb] = i - debut;
			}
			c->nb++;
			debut = i + 1;
		}
	}
}

[[nodiscard]] static bool est(const struct champs *c, size_t k, const char *mot)
{
	size_t l = strlen(mot);
	return c->n[k] == l && memcmp(c->d[k], mot, l) == 0;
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

[[nodiscard]] static int comparer_chaines(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void liberer_liste(char **l, size_t n)
{
	for (size_t k = 0; k < n; k++) {
		free(l[k]);
	}
	free(l);
}

// Nom de compte ou de groupe : 1 à COMPTES_NOM_MAX octets ; un nom de groupe n'a pas de « , ».
[[nodiscard]] static bool nom_valide(const char *d, size_t n, bool groupe)
{
	if (n == 0 || n > COMPTES_NOM_MAX) {
		return false;
	}
	return !groupe || memchr(d, ',', n) == nullptr;
}

// Point de montage d'une liste : 1 à COMPTES_MONTAGE_MAX octets, ni « @ » en tête, ni « * » seul.
[[nodiscard]] static bool montage_valide(const char *d, size_t n)
{
	return n > 0 && n <= COMPTES_MONTAGE_MAX && d[0] != '@' && !(n == 1 && d[0] == '*');
}

// Ajoute `d` (n octets) au tableau extensible `*liste`.
[[nodiscard]] static bool ajouter(char ***liste, size_t *nb, size_t *capacite, const char *d, size_t n)
{
	if (*nb == *capacite) {
		size_t c = *capacite == 0 ? 4 : *capacite * 2;
		char **nv = realloc(*liste, c * sizeof *nv);
		if (nv == nullptr) {
			return false;
		}
		*liste = nv;
		*capacite = c;
	}
	char *e = copier(d, n);
	if (e == nullptr) {
		return false;
	}
	(*liste)[(*nb)++] = e;
	return true;
}

[[nodiscard]] static int comparer_groupes(const void *a, const void *b)
{
	return strcmp(((const struct groupe_comptes *)a)->nom, ((const struct groupe_comptes *)b)->nom);
}

[[nodiscard]] static int comparer_comptes(const void *a, const void *b)
{
	return strcmp(((const struct compte *)a)->nom, ((const struct compte *)b)->nom);
}

[[nodiscard]] static const struct groupe_comptes *chercher_groupe(const struct table_comptes *t, const char *nom)
{
	struct groupe_comptes cle = {.nom = (char *)(uintptr_t)nom};
	return t->nb_groupes == 0 ? nullptr : bsearch(&cle, t->groupes, t->nb_groupes, sizeof cle, comparer_groupes);
}

static void liberer_compte(struct compte *c)
{
	free(c->nom);
	liberer_liste(c->montages, c->nb_montages);
	free(c->groupes);
	OPENSSL_cleanse(&c->empreinte, sizeof c->empreinte);
	*c = (struct compte){};
}

// Ligne « group:NOM:LISTE ».
[[nodiscard]] static bool lire_groupe(struct table_comptes *t, size_t *capacite, const struct champs *ch,
				      unsigned long numero, struct erreur *err)
{
	if (ch->nb != 3) {
		erreur_fixer(err, numero, "ligne « group » : %zu champ(s) séparés par « : » au lieu de 3", ch->nb);
		return false;
	}
	if (!nom_valide(ch->d[1], ch->n[1], true)) {
		erreur_fixer(err, numero, "nom de groupe vide, trop long (plus de %d octets) ou avec « , »",
			     COMPTES_NOM_MAX);
		return false;
	}
	if (t->nb_groupes >= COMPTES_GROUPES_MAX) {
		erreur_fixer(err, numero, "plus de %d groupes", COMPTES_GROUPES_MAX);
		return false;
	}
	struct groupe_comptes g = {.numero = numero};
	size_t cap = 0;
	bool ok = true;
	const char *l = ch->d[2];
	size_t n = ch->n[2];
	for (size_t debut = 0, i = 0; ok && n > 0 && i <= n; i++) {
		if (i < n && l[i] != ',') {
			continue;
		}
		if (!montage_valide(l + debut, i - debut)) {
			erreur_fixer(err, numero,
				     "groupe : point de montage vide, trop long (plus de %d octets), « * » ou « @… »",
				     COMPTES_MONTAGE_MAX);
			ok = false;
		} else if (!ajouter(&g.montages, &g.nb, &cap, l + debut, i - debut)) {
			erreur_fixer(err, numero, "mémoire épuisée");
			ok = false;
		}
		debut = i + 1;
	}
	if (ok && g.nb == 0 && !avertissements_ajouter(&t->avertissements, numero, "groupe sans point de montage")) {
		erreur_fixer(err, numero, "mémoire épuisée");
		ok = false;
	}
	if (ok) {
		g.nom = copier(ch->d[1], ch->n[1]);
		ok = g.nom != nullptr;
		if (!ok) {
			erreur_fixer(err, numero, "mémoire épuisée");
		}
	}
	if (ok && t->nb_groupes == *capacite) {
		size_t c = *capacite == 0 ? 8 : *capacite * 2;
		struct groupe_comptes *nv = realloc(t->groupes, c * sizeof *nv);
		if (nv == nullptr) {
			erreur_fixer(err, numero, "mémoire épuisée");
			ok = false;
		} else {
			t->groupes = nv;
			*capacite = c;
		}
	}
	if (!ok) {
		free(g.nom);
		liberer_liste(g.montages, g.nb);
		return false;
	}
	if (g.nb > 0) {
		qsort(g.montages, g.nb, sizeof *g.montages, comparer_chaines);
	}
	t->groupes[t->nb_groupes++] = g;
	return true;
}

// Ajoute le groupe « @NOM » (`e`, `le` octets, « @ » compris) aux droits de `c`.
[[nodiscard]] static bool ajouter_groupe(const struct table_comptes *t, struct compte *c, size_t *cap_groupes,
					 const char *e, size_t le, unsigned long numero, struct erreur *err)
{
	char nom[COMPTES_NOM_MAX + 1];
	if (le - 1 > COMPTES_NOM_MAX) {
		erreur_fixer(err, numero, "droits : groupe inconnu");
		return false;
	}
	memcpy(nom, e + 1, le - 1);
	nom[le - 1] = '\0';
	const struct groupe_comptes *g = chercher_groupe(t, nom);
	if (g == nullptr) {
		erreur_fixer(err, numero, "droits : groupe inconnu (aucune ligne « group » de ce nom)");
		return false;
	}
	if (c->nb_groupes == *cap_groupes) {
		size_t nc = *cap_groupes == 0 ? 2 : *cap_groupes * 2;
		size_t *nv = realloc(c->groupes, nc * sizeof *nv);
		if (nv == nullptr) {
			erreur_fixer(err, numero, "mémoire épuisée");
			return false;
		}
		c->groupes = nv;
		*cap_groupes = nc;
	}
	c->groupes[c->nb_groupes++] = (size_t)(g - t->groupes);
	return true;
}

struct capacites {
	size_t montages;
	size_t groupes;
};

// Liste de droits `l` (`n` octets) : « * », points de montage, groupes « @NOM », ajoutés à `c`.
// Avec `exclus` (ligne « public ») : un élément « !… » (point de montage, groupe ou « * ») va
// dans `exclus`. Les droits sont triés à la fin.
[[nodiscard]] static bool lire_droits(const struct table_comptes *t, const char *l, size_t n, struct compte *c,
				      struct compte *exclus, unsigned long numero, struct erreur *err)
{
	struct capacites cap = {};
	struct capacites cap_exclus = {};
	bool ok = true;
	for (size_t debut = 0, i = 0; ok && n > 0 && i <= n; i++) {
		if (i < n && l[i] != ',') {
			continue;
		}
		const char *e = l + debut;
		size_t le = i - debut;
		debut = i + 1;
		struct compte *cible = c;
		struct capacites *capa = &cap;
		if (exclus != nullptr && le > 0 && e[0] == '!') {
			cible = exclus;
			capa = &cap_exclus;
			e++;
			le--;
			if (le > 0 && e[0] == '!') {
				erreur_fixer(err, numero, "droits : « ! » doublé");
				ok = false;
				break;
			}
		}
		if (le == 1 && e[0] == '*') {
			cible->tous = true;
		} else if (le > 1 && e[0] == '@') {
			ok = ajouter_groupe(t, cible, &capa->groupes, e, le, numero, err);
		} else if (!montage_valide(e, le)) {
			erreur_fixer(err, numero, "droits : élément vide, trop long (plus de %d octets) ou « @ » seul",
				     COMPTES_MONTAGE_MAX);
			ok = false;
		} else if (!ajouter(&cible->montages, &cible->nb_montages, &capa->montages, e, le)) {
			erreur_fixer(err, numero, "mémoire épuisée");
			ok = false;
		}
	}
	if (ok && c->nb_montages > 0) {
		qsort(c->montages, c->nb_montages, sizeof *c->montages, comparer_chaines);
	}
	if (ok && exclus != nullptr && exclus->nb_montages > 0) {
		qsort(exclus->montages, exclus->nb_montages, sizeof *exclus->montages, comparer_chaines);
	}
	return ok;
}

// Ligne « public:LISTE » (au plus une) : points de montage servis sans compte.
[[nodiscard]] static bool lire_public(struct table_comptes *t, const struct champs *ch, unsigned long numero,
				      struct erreur *err)
{
	if (ch->nb != 2) {
		erreur_fixer(err, numero, "ligne « public » : %zu champ(s) séparés par « : » au lieu de 2", ch->nb);
		return false;
	}
	if (t->public_present) {
		erreur_fixer(err, numero, "ligne « public » en double (même rôle que ligne %lu)", t->public_oui.numero);
		return false;
	}
	if (ch->n[1] == 0) {
		erreur_fixer(err, numero, "ligne « public » : liste vide");
		return false;
	}
	struct compte oui = {.numero = numero};
	struct compte non = {.numero = numero};
	if (!lire_droits(t, ch->d[1], ch->n[1], &oui, &non, numero, err)) {
		liberer_compte(&oui);
		liberer_compte(&non);
		return false;
	}
	if (!oui.tous && oui.nb_montages == 0 && oui.nb_groupes == 0 &&
	    !avertissements_ajouter(&t->avertissements, numero, "ligne « public » sans point de montage public")) {
		erreur_fixer(err, numero, "mémoire épuisée");
		liberer_compte(&oui);
		liberer_compte(&non);
		return false;
	}
	t->public_oui = oui;
	t->public_non = non;
	t->public_present = true;
	return true;
}

// Ligne « user:NOM:EMPREINTE:SESSIONS:DROITS ».
[[nodiscard]] static bool lire_compte(struct table_comptes *t, size_t *capacite, const struct champs *ch,
				      unsigned long numero, struct erreur *err)
{
	if (ch->nb != 5) {
		erreur_fixer(err, numero, "ligne « user » : %zu champ(s) séparés par « : » au lieu de 5", ch->nb);
		return false;
	}
	if (!nom_valide(ch->d[1], ch->n[1], false)) {
		erreur_fixer(err, numero, "nom de compte vide ou trop long (plus de %d octets)", COMPTES_NOM_MAX);
		return false;
	}
	if (t->nb >= COMPTES_MAX) {
		erreur_fixer(err, numero, "plus de %d comptes", COMPTES_MAX);
		return false;
	}
	struct compte c = {.numero = numero};
	const char *motif = "";
	if (ch->n[2] < 3 || ch->d[2][0] != '$') {
		erreur_fixer(err, numero, "mot de passe en clair refusé : empreinte $5$ ou $6$ attendue");
		return false;
	}
	if (!shacrypt_lire(ch->d[2], ch->n[2], &c.empreinte, &motif)) {
		const char *prefixe = shacrypt_prefixe(ch->d[2], ch->n[2]);
		if (prefixe != nullptr) {
			erreur_fixer(err, numero, "empreinte %s refusée : %s", prefixe, motif);
		} else {
			erreur_fixer(err, numero, "empreinte d'un type non pris en charge (seuls $5$, $6$, $2b$ et $y$ le sont)");
		}
		OPENSSL_cleanse(&c.empreinte, sizeof c.empreinte);
		return false;
	}
	char nombre[16];
	int64_t s = 0;
	if (ch->n[3] == 0 || ch->n[3] >= sizeof nombre) {
		erreur_fixer(err, numero, "sessions : entier de -1 à %d attendu", COMPTES_SESSIONS_MAX);
		OPENSSL_cleanse(&c.empreinte, sizeof c.empreinte);
		return false;
	}
	memcpy(nombre, ch->d[3], ch->n[3]);
	nombre[ch->n[3]] = '\0';
	if (nombre_lire_entier(nombre, &s) != NOMBRE_OK || s < -1 || s > COMPTES_SESSIONS_MAX ||
	    (nombre[0] == '0' && nombre[1] != '\0') || nombre[0] == '+') {
		erreur_fixer(err, numero, "sessions : entier de -1 à %d attendu", COMPTES_SESSIONS_MAX);
		OPENSSL_cleanse(&c.empreinte, sizeof c.empreinte);
		return false;
	}
	c.sessions_max = (int32_t)s;

	bool ok = lire_droits(t, ch->d[4], ch->n[4], &c, nullptr, numero, err);
	if (ok && !c.tous && c.nb_montages == 0 && c.nb_groupes == 0 &&
	    !avertissements_ajouter(&t->avertissements, numero, "compte sans aucun droit : toujours refusé")) {
		erreur_fixer(err, numero, "mémoire épuisée");
		ok = false;
	}
	if (ok) {
		c.nom = copier(ch->d[1], ch->n[1]);
		if (c.nom == nullptr) {
			erreur_fixer(err, numero, "mémoire épuisée");
			ok = false;
		}
	}
	if (ok && t->nb == *capacite) {
		size_t nc = *capacite == 0 ? 16 : *capacite * 2;
		struct compte *nv = realloc(t->comptes, nc * sizeof *nv);
		if (nv == nullptr) {
			erreur_fixer(err, numero, "mémoire épuisée");
			ok = false;
		} else {
			t->comptes = nv;
			*capacite = nc;
		}
	}
	if (!ok) {
		liberer_compte(&c);
		return false;
	}
	t->comptes[t->nb++] = c;
	return true;
}

// Empreinte factice : algorithme et tours les plus répandus parmi les comptes (à égalité, ceux
// du premier compte dans l'ordre des noms), sel du premier compte qui les a. Un nom inconnu coûte
// alors autant que la plupart des comptes ; jamais plus que le compte le plus coûteux du fichier
// (borne de SHACRYPT_TOURS_MAX tours).
static void choisir_factice(struct table_comptes *t)
{
	enum { CLASSES = 32 };
	struct {
		enum shacrypt_algo algo;
		uint32_t tours;
		size_t nb;
		size_t premier;
	} classes[CLASSES];
	size_t nb = 0;
	for (size_t k = 0; k < t->nb; k++) {
		const struct shacrypt *e = &t->comptes[k].empreinte;
		size_t j = 0;
		while (j < nb && (classes[j].algo != e->algo || classes[j].tours != e->tours)) {
			j++;
		}
		if (j == nb) {
			if (nb == CLASSES) {
				continue; // au-delà de 32 réglages différents : les suivants ne sont pas comptés
			}
			classes[nb++] = (typeof(classes[0])){.algo = e->algo, .tours = e->tours, .premier = k};
		}
		classes[j].nb++;
	}
	if (nb == 0) {
		return;
	}
	size_t m = 0;
	for (size_t j = 1; j < nb; j++) {
		if (classes[j].nb > classes[m].nb) {
			m = j;
		}
	}
	t->factice = t->comptes[classes[m].premier].empreinte;
	t->factice_present = true;
}

[[nodiscard]] static bool verifier_caracteres(const char *d, size_t n, unsigned long numero, struct erreur *err)
{
	for (size_t i = 0; i < n; i++) {
		unsigned char c = (unsigned char)d[i];
		if (c < 0x20 || c == 0x7F) {
			erreur_fixer_position(err, numero, i + 1, "caractère de contrôle (code %u)", c);
			return false;
		}
		if (c == ' ') {
			erreur_fixer_position(err, numero, i + 1, "espace non admise dans ce fichier");
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool comptes_lire_texte(const char *texte, size_t taille, struct table_comptes *t, struct erreur *err)
{
	*t = (struct table_comptes){};
	erreur_effacer(err);
	if (taille > COMPTES_TAILLE_MAX) {
		erreur_fixer(err, 0, "fichier de comptes trop gros (plus de %d octets)", COMPTES_TAILLE_MAX);
		return false;
	}
	bool ok = true;
	size_t capacite_groupes = 0;
	size_t capacite = 0;
	for (int passe = 0; ok && passe < 2; passe++) {
		struct lignes l;
		const char *d;
		size_t n;
		lignes_debut(&l, texte, taille);
		while (ok && lignes_suivante(&l, &d, &n)) {
			if (n == 0 || d[0] == '#') {
				continue;
			}
			if (n > COMPTES_LIGNE_MAX) {
				erreur_fixer(err, l.numero, "ligne trop longue (plus de %d octets)", COMPTES_LIGNE_MAX);
				ok = false;
				break;
			}
			struct champs ch;
			couper(d, n, &ch);
			bool groupe = est(&ch, 0, "group");
			bool compte = est(&ch, 0, "user");
			bool public = est(&ch, 0, "public");
			if (passe == 0) {
				ok = verifier_caracteres(d, n, l.numero, err);
				if (ok && !groupe && !compte && !public) {
					erreur_fixer(err, l.numero,
						     "ligne d'un type inconnu (« group: », « user: » ou « public: » attendu)");
					ok = false;
				}
				if (ok && groupe) {
					ok = lire_groupe(t, &capacite_groupes, &ch, l.numero, err);
				}
			} else if (compte) {
				ok = lire_compte(t, &capacite, &ch, l.numero, err);
			} else if (public) {
				ok = lire_public(t, &ch, l.numero, err);
			}
		}
		if (ok && passe == 0 && t->nb_groupes > 1) {
			qsort(t->groupes, t->nb_groupes, sizeof *t->groupes, comparer_groupes);
			for (size_t k = 1; ok && k < t->nb_groupes; k++) {
				if (strcmp(t->groupes[k - 1].nom, t->groupes[k].nom) == 0) {
					unsigned long a = t->groupes[k - 1].numero;
					unsigned long b = t->groupes[k].numero;
					erreur_fixer(err, a > b ? a : b, "groupe en double (même nom que ligne %lu)", a < b ? a : b);
					ok = false;
				}
			}
		}
	}
	if (ok && t->nb > 1) {
		qsort(t->comptes, t->nb, sizeof *t->comptes, comparer_comptes);
		for (size_t k = 1; ok && k < t->nb; k++) {
			if (strcmp(t->comptes[k - 1].nom, t->comptes[k].nom) == 0) {
				unsigned long a = t->comptes[k - 1].numero;
				unsigned long b = t->comptes[k].numero;
				erreur_fixer(err, a > b ? a : b, "compte en double (même nom que ligne %lu)", a < b ? a : b);
				ok = false;
			}
		}
	}
	if (ok) {
		choisir_factice(t);
	} else {
		comptes_liberer(t);
	}
	return ok;
}

[[nodiscard]] bool comptes_lire_fichier(const char *chemin, struct table_comptes *t, struct erreur *err)
{
	*t = (struct table_comptes){};
	erreur_effacer(err);
	char *texte;
	size_t n;
	if (!fichier_lire(chemin, COMPTES_TAILLE_MAX, &texte, &n, err)) {
		return false;
	}
	bool ok = comptes_lire_texte(texte, n, t, err);
	fichier_liberer(texte, n);
	return ok;
}

void comptes_liberer(struct table_comptes *t)
{
	for (size_t k = 0; k < t->nb; k++) {
		liberer_compte(&t->comptes[k]);
	}
	free(t->comptes);
	for (size_t k = 0; k < t->nb_groupes; k++) {
		free(t->groupes[k].nom);
		liberer_liste(t->groupes[k].montages, t->groupes[k].nb);
	}
	free(t->groupes);
	liberer_compte(&t->public_oui);
	liberer_compte(&t->public_non);
	avertissements_liberer(&t->avertissements);
	OPENSSL_cleanse(&t->factice, sizeof t->factice);
	*t = (struct table_comptes){};
}

[[nodiscard]] const struct compte *comptes_chercher(const struct table_comptes *t, const char *nom)
{
	struct compte cle = {.nom = (char *)(uintptr_t)nom};
	return t->nb == 0 ? nullptr : bsearch(&cle, t->comptes, t->nb, sizeof cle, comparer_comptes);
}

[[nodiscard]] static bool dans(char *const *liste, size_t nb, const char *montage)
{
	return nb > 0 && bsearch(&montage, liste, nb, sizeof *liste, comparer_chaines) != nullptr;
}

[[nodiscard]] bool comptes_droit(const struct table_comptes *t, const struct compte *c, const char *montage)
{
	if (c->tous) {
		return true;
	}
	if (dans(c->montages, c->nb_montages, montage)) {
		return true;
	}
	for (size_t k = 0; k < c->nb_groupes; k++) {
		const struct groupe_comptes *g = &t->groupes[c->groupes[k]];
		if (dans(g->montages, g->nb, montage)) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] bool comptes_public(const struct table_comptes *t, const char *montage)
{
	return t->public_present && comptes_droit(t, &t->public_oui, montage) &&
	       !comptes_droit(t, &t->public_non, montage);
}

[[nodiscard]] enum comptes_verdict comptes_verifier(const struct table_comptes *t, const char *nom, const char *mdp,
						    size_t longueur, const char *montage, const struct compte **compte)
{
	*compte = nullptr;
	if (t->nb == 0 || !t->factice_present) {
		return COMPTES_REFUSE; // aucun compte : rien à deviner, aucun calcul
	}
	const struct compte *c = comptes_chercher(t, nom);
	// Un seul calcul dans les deux cas : l'empreinte du compte, ou la factice pour un nom inconnu.
	bool juste = shacrypt_verifier(c != nullptr ? &c->empreinte : &t->factice, mdp, longueur);
	if (c == nullptr || !juste) {
		return COMPTES_REFUSE;
	}
	*compte = c;
	if (c->sessions_max == 0) {
		return COMPTES_DESACTIVE;
	}
	return comptes_droit(t, c, montage) ? COMPTES_ACCEPTE : COMPTES_SANS_DROIT;
}
