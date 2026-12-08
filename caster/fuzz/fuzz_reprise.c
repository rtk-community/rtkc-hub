// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Cible libFuzzer : caster-reprise (docs/reprise.md). Le premier octet choisit le fichier lu :
// caster.yaml (plan, correctifs, comparaison), blocklist (règles de l'ancien, conversion),
// source.auth, sourcetable. Invariants : ce que la reprise écrit est relu par le nouveau caster
// au même sens que l'ancien (aucun écart DIFFÉRENT, ABSENT ou EN-PLUS quand le nouveau accepte le
// fichier), et le rapport ne recopie jamais un mot de passe.

#define _POSIX_C_SOURCE 200809L

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "acces/auth.h"
#include "acces/blocklist.h"
#include "config/yaml.h"
#include "reprise/ancien.h"
#include "reprise/plan.h"
#include "reprise/rapport.h"
#include "table/sourcetable.h"

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille);

[[nodiscard]] static size_t ecarts_reels(const struct reprise_rapport *r)
{
	return r->compte[REPRISE_DIFFERENT] + r->compte[REPRISE_ABSENT] + r->compte[REPRISE_EN_PLUS];
}

static void yaml(const char *t, size_t n)
{
	struct plan p;
	struct erreur err;
	if (!plan_lire(t, n, &p, &err)) {
		return;
	}
	for (size_t k = 0; k < p.nb_fichiers; k++) {
		char nom[32];
		snprintf(nom, sizeof nom, k % 2 == 0 ? "f-%zu" : "f #%zu", k);
		if (!plan_nommer(&p, k, nom)) {
			abort();
		}
	}
	size_t m = 0;
	char *c = plan_appliquer(&p, t, n, &m, &err);
	if (c != nullptr) {
		// Le texte corrigé est toujours relu, et au même sens.
		struct yaml_noeud *nv = yaml_lire(c, m, &err);
		if (nv == nullptr) {
			abort();
		}
		struct reprise_rapport r = {};
		plan_comparer(&p, nv, &r);
		if (ecarts_reels(&r) != 0 || r.compte[REPRISE_REFUSE] != 0) {
			abort();
		}
		rapport_liberer(&r);
		yaml_liberer(nv);
		free(c);
	}
	plan_liberer(&p);
}

static void blocklist(const char *t, size_t n)
{
	struct ancienne_blocklist a;
	if (!ancienne_blocklist_lire(t, n, &a)) {
		return;
	}
	size_t m = 0;
	char *c = ancienne_blocklist_convertir(t, n, &a, &m);
	if (c == nullptr) {
		abort();
	}
	// Relu avec les règles de l'ancien : plus rien de sans effet ni de relu.
	struct ancienne_blocklist b;
	if (ancienne_blocklist_lire(c, m, &b)) {
		for (size_t k = 0; k < b.nb; k++) {
			if (b.r[k].effet != REGLE_APPLIQUEE) {
				abort();
			}
		}
		ancienne_blocklist_liberer(&b);
	}
	struct blocklist nb;
	struct erreur err;
	if (blocklist_lire_texte(c, m, &nb, &err)) {
		struct reprise_rapport r = {};
		comparer_blocklist(&a, &nb, &r);
		if (ecarts_reels(&r) != 0) {
			abort();
		}
		rapport_liberer(&r);
		blocklist_liberer(&nb);
	}
	free(c);
	ancienne_blocklist_liberer(&a);
}

// Nombre de fois où `motif` (`l` octets, sans octet nul) se trouve dans `texte` (`n` octets).
[[nodiscard]] static size_t occurrences(const char *texte, size_t n, const char *motif, size_t l)
{
	size_t nb = 0;
	for (size_t k = 0; l > 0 && k + l <= n;) {
		const char *p = memchr(texte + k, motif[0], n - l + 1 - k);
		if (p == nullptr) {
			break;
		}
		k = (size_t)(p - texte);
		if (memcmp(texte + k, motif, l) == 0) {
			nb++;
			k += l;
		} else {
			k++;
		}
	}
	return nb;
}

// Les deux rapports ont-ils la même forme : même nombre de lignes, et chaque ligne le même statut ?
// Sinon le fichier modifié ne se lit plus comme l'original (deux clés devenues identiques après le
// masquage, par exemple : une ligne « identique » devient « doublon ») et la comparaison rang par
// rang ne prouve rien. (La rubrique est toujours « compte » : rien à comparer.)
[[nodiscard]] static bool meme_forme(const struct reprise_rapport *r, const struct reprise_rapport *r2)
{
	if (r2->nb != r->nb || r2->memoire_epuisee != r->memoire_epuisee) {
		return false;
	}
	for (size_t j = 0; j < r->nb; j++) {
		if (r2->elements[j].statut != r->elements[j].statut) {
			return false;
		}
	}
	return true;
}

// Le fichier modifié se lit-il comme l'original par l'ancien lecteur : mêmes comptes aux mêmes
// lignes, même ligne gagnante pour chaque clé (aucune collision de clés créée par le masquage),
// mêmes lignes refusées ? Contrôle presque gratuit, fait avant le second rapport, qui coûte cher
// (un fichier de 16 ko fait pour forcer des collisions à chaque caractère essayé dépassait le
// délai de libFuzzer : seconde relecture de la PR 92).
[[nodiscard]] static bool meme_lecture(const struct anciens_comptes *a, const struct anciens_comptes *a2)
{
	if (a2->nb != a->nb || a2->nb_refusees != a->nb_refusees) {
		return false;
	}
	for (size_t j = 0; j < a->nb; j++) {
		if (a2->c[j].ligne != a->c[j].ligne || a2->c[j].ligne_gagnante != a->c[j].ligne_gagnante) {
			return false;
		}
	}
	for (size_t j = 0; j < a->nb_refusees; j++) {
		if (a2->lignes_refusees[j] != a->lignes_refusees[j]) {
			return false;
		}
	}
	return true;
}

// Seconds rapports complets au plus, par appel de `controler` : borne
// le temps quand le contrôle presque gratuit (`meme_lecture`) passe mais que la forme change quand
// même. Au-delà, le contrôle ne conclut pas.
enum { RAPPORTS_MAX = 4 };

// Refait le rapport pour le fichier modifié `t2` (`n` octets), comme le premier : avec le nouveau
// fichier s'il était accepté, sans lui sinon (un remplacement peut rendre lisible une empreinte qui
// ne l'était pas). Rend vrai si `r2` a la même forme que `r` (`meme_forme`). Faux sans refaire le
// rapport si l'ancien lecteur ne lit plus le fichier de la même façon (`meme_lecture`), si le
// fichier modifié n'est plus accepté alors que l'original l'était, ou si `*restants` (seconds
// rapports encore permis) est à zéro. `r2` est à libérer dans tous les cas.
[[nodiscard]] static bool second_rapport(const char *t2, size_t n, const struct anciens_comptes *a, bool lu,
					 const struct reprise_rapport *r, struct reprise_rapport *r2, size_t *restants)
{
	if (*restants == 0) {
		return false;
	}
	struct anciens_comptes a2;
	if (!ancien_auth_lire(t2, n, &a2)) {
		abort();
	}
	bool forme = false;
	if (meme_lecture(a, &a2)) {
		struct table_auth nt2;
		struct erreur err;
		bool lu2 = auth_lire_texte(t2, n, &nt2, &err);
		if (lu2 || !lu) {
			(*restants)--;
			comparer_comptes(&a2, lu ? &nt2 : nullptr, "compte", r2);
			forme = meme_forme(r, r2);
		}
		if (lu2) {
			auth_liberer(&nt2);
		}
	}
	anciens_comptes_liberer(&a2);
	return forme;
}

// Caractères de remplacement possibles : lettres et chiffres.
static const char CANDIDATS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
enum { NB_CANDIDATS = sizeof CANDIDATS - 1 };

// Marque dans `masque` (`n` cases) chaque octet de `t` couvert par une occurrence d'un des mots de
// passe `a->c[suspects[s]]`, occurrences qui se chevauchent comprises.
static void marquer(const char *t, size_t n, const struct anciens_comptes *a, const size_t *suspects, size_t nb,
		    bool *masque)
{
	for (size_t k = 0; k < n; k++) {
		masque[k] = false;
	}
	for (size_t s = 0; s < nb; s++) {
		const struct ancien_compte *c = &a->c[suspects[s]];
		size_t l = c->longueur_mdp;
		for (size_t k = 0; l > 0 && k + l <= n;) {
			const char *p = memchr(t + k, c->mdp[0], n - l + 1 - k);
			if (p == nullptr) {
				break;
			}
			k = (size_t)(p - t);
			if (memcmp(t + k, c->mdp, l) == 0) {
				for (size_t m = 0; m < l; m++) {
					masque[k + m] = true;
				}
			}
			k++;
		}
	}
}

static int comparer_textes(const void *x, const void *y) // nodiscard: non, appelée par qsort
{
	return strcmp(*(const char *const *)x, *(const char *const *)y);
}

// Trie `textes` (`nb`) sur place et en garde un de chaque ; rend leur nombre.
[[nodiscard]] static size_t trier_distincts(const char **textes, size_t nb)
{
	if (nb == 0) {
		return 0;
	}
	qsort(textes, nb, sizeof *textes, comparer_textes);
	size_t d = 1;
	for (size_t j = 1; j < nb; j++) {
		if (strcmp(textes[d - 1], textes[j]) != 0) {
			textes[d++] = textes[j];
		}
	}
	return d;
}

// Les mots de passe `a->c[suspects[s]]` se lisent dans un détail du rapport `r` : fuite, ou
// coïncidence avec un mot que le rapport écrit de toute façon (« exactement », « différent »… :
// issue 91) ? On refait le rapport pour le même fichier où toute occurrence d'un suspect est
// recouverte par un même caractère `x` (lettre ou chiffre) absent de TOUS les suspects. Aucune
// occurrence d'un suspect ne peut alors toucher un endroit recouvert, ni dans le fichier modifié
// ni dans le second rapport (elle contiendrait `x`) : le second rapport ne contient un suspect
// que là où il vient d'ailleurs que du fichier, c'est-à-dire du texte fixe. Sans fuite, chaque
// détail le garde autant de fois ; avec une fuite, le détail fautif le perd. `fuites[s]` reçoit
// vrai si le suspect `s` est plus souvent dans un détail du premier rapport que dans le détail de
// même rang du second.
//
// Le contrôle ne vaut que si le fichier modifié se lit comme l'original. Pour chaque `x` essayé
// (d'abord ceux absents du fichier, puis les autres) : 1) contrôle direct, presque gratuit : les
// clés recouvertes ont autant de valeurs distinctes que les clés d'origine (le recouvrement ne
// fait que réunir des clés : sinon deux clés sont devenues identiques, et une ligne « identique »
// deviendrait « doublon ») ; 2) lecture du fichier modifié par l'ancien lecteur (`meme_lecture`) ;
// 3) second rapport de même forme (`meme_forme`). Les étapes 2 et 3 ne se font que pour un `x`
// qui passe l'étape 1, et le second rapport (le plus cher) au plus RAPPORTS_MAX fois. Rend faux
// si le contrôle ne conclut pas (aucun `x` ne convient) : seconde relecture de la PR 92, où un
// fichier de 16 ko qui forçait un second rapport pour chaque `x` dépassait le délai de libFuzzer.
[[nodiscard]] static bool controler(const char *t, size_t n, const struct anciens_comptes *a, const size_t *suspects,
				    size_t nb, bool lu, const struct reprise_rapport *r, bool *fuites)
{
	bool pris[256] = {};
	bool dans_fichier[256] = {};
	for (size_t s = 0; s < nb; s++) {
		const struct ancien_compte *c = &a->c[suspects[s]];
		for (size_t k = 0; k < c->longueur_mdp; k++) {
			pris[(unsigned char)c->mdp[k]] = true;
		}
	}
	for (size_t k = 0; k < n; k++) {
		dans_fichier[(unsigned char)t[k]] = true;
	}
	// Clés : longueurs, endroits recouverts (ils ne dépendent pas de `x`), nombre de distinctes.
	size_t *longueur = malloc((a->nb + 1) * sizeof *longueur);
	if (longueur == nullptr) {
		abort();
	}
	size_t total = 0;
	for (size_t j = 0; j < a->nb; j++) {
		longueur[j] = strlen(a->c[j].cle);
		total += longueur[j] + 1;
	}
	bool *masque = calloc(n + 1, sizeof *masque);
	bool *masque_cles = calloc(total + 1, sizeof *masque_cles);
	char *cles2 = malloc(total + 1);
	const char **tri = malloc((a->nb + 1) * sizeof *tri);
	char *t2 = malloc(n + 1);
	if (masque == nullptr || masque_cles == nullptr || cles2 == nullptr || tri == nullptr || t2 == nullptr) {
		abort();
	}
	// Clés touchées par le recouvrement (leur début dans `cles2`) ; les autres, triées une fois.
	const char **intactes = malloc((a->nb + 1) * sizeof *intactes);
	size_t *debut = malloc((a->nb + 1) * sizeof *debut);
	size_t *touchee = malloc((a->nb + 1) * sizeof *touchee);
	if (intactes == nullptr || debut == nullptr || touchee == nullptr) {
		abort();
	}
	size_t nb_intactes = 0;
	size_t nb_touchees = 0;
	for (size_t j = 0, o = 0; j < a->nb; j++) {
		size_t lj = longueur[j];
		marquer(a->c[j].cle, lj, a, suspects, nb, masque_cles + o);
		bool touche = false;
		for (size_t m = 0; m < lj && !touche; m++) {
			touche = masque_cles[o + m];
		}
		tri[j] = a->c[j].cle;
		if (touche) {
			debut[nb_touchees] = o;
			touchee[nb_touchees++] = j;
		} else {
			intactes[nb_intactes++] = a->c[j].cle;
		}
		o += lj + 1;
	}
	size_t distinctes = trier_distincts(tri, a->nb);
	nb_intactes = trier_distincts(intactes, nb_intactes);
	marquer(t, n, a, suspects, nb, masque);
	bool conclu = false;
	size_t restants = RAPPORTS_MAX;
	for (int tour = 0; tour < 2 && !conclu && restants > 0; tour++) {
		for (size_t c = 0; c < NB_CANDIDATS && !conclu && restants > 0; c++) {
			char x = CANDIDATS[c];
			if (pris[(unsigned char)x] || dans_fichier[(unsigned char)x] != (tour == 1)) {
				continue;
			}
			// 1) Collision de clés ? Seules les clés touchées changent : distinctes entre elles,
			// moins celles qui retombent sur une clé intacte, plus les intactes.
			for (size_t q = 0; q < nb_touchees; q++) {
				const char *k = a->c[touchee[q]].cle;
				size_t o = debut[q];
				size_t lj = longueur[touchee[q]];
				for (size_t m = 0; m <= lj; m++) {
					if (m < lj && masque_cles[o + m]) {
						cles2[o + m] = x;
					} else {
						cles2[o + m] = k[m];
					}
				}
				tri[q] = cles2 + o;
			}
			size_t dt = trier_distincts(tri, nb_touchees);
			size_t communes = 0;
			for (size_t q = 0; q < dt; q++) {
				communes += bsearch(&tri[q], intactes, nb_intactes, sizeof *intactes, comparer_textes) != nullptr;
			}
			if (dt - communes + nb_intactes != distinctes) {
				continue;
			}
			// 2) et 3) Lecture du fichier modifié, puis second rapport.
			for (size_t k = 0; k < n; k++) {
				if (masque[k]) {
					t2[k] = x;
				} else {
					t2[k] = t[k];
				}
			}
			struct reprise_rapport r2 = {};
			if (second_rapport(t2, n, a, lu, r, &r2, &restants)) {
				conclu = true;
				for (size_t s = 0; s < nb; s++) {
					const struct ancien_compte *cs = &a->c[suspects[s]];
					fuites[s] = false;
					for (size_t j = 0; j < r->nb && !fuites[s]; j++) {
						const char *d = r->elements[j].detail;
						const char *d2 = r2.elements[j].detail;
						fuites[s] = occurrences(d, strlen(d), cs->mdp, cs->longueur_mdp) >
							    occurrences(d2, strlen(d2), cs->mdp, cs->longueur_mdp);
					}
				}
			}
			rapport_liberer(&r2);
		}
	}
	free(masque);
	free(masque_cles);
	free(cles2);
	free(tri);
	free(longueur);
	free(intactes);
	free(debut);
	free(touchee);
	free(t2);
	return conclu;
}

static void comptes(const char *t, size_t n)
{
	struct anciens_comptes a;
	if (!ancien_auth_lire(t, n, &a)) {
		return;
	}
	struct table_auth nt;
	struct erreur err;
	struct reprise_rapport r = {};
	bool lu = auth_lire_texte(t, n, &nt, &err);
	comparer_comptes(&a, lu ? &nt : nullptr, "compte", &r);
	if (lu && ecarts_reels(&r) != 0) {
		abort();
	}
	// Aucun mot de passe de six octets ou plus dans le rapport, sauf s'il n'est fait que de texte
	// que le rapport écrit de toute façon : une clé ou un utilisateur (ci-dessous), ou un mot du
	// texte fixe du rapport (`controler`). Les mots de passe avec une
	// espace ne sont pas contrôlés (comme avant).
	char **ec = calloc(a.nb + 1, sizeof *ec);
	char **eu = calloc(a.nb + 1, sizeof *eu);
	size_t *suspects = calloc(a.nb + 1, sizeof *suspects);
	bool *fuites = calloc(a.nb + 1, sizeof *fuites);
	if (ec == nullptr || eu == nullptr || suspects == nullptr || fuites == nullptr) {
		abort();
	}
	for (size_t j = 0; j < a.nb; j++) {
		// Clé et utilisateur tels que le rapport les écrit (échappés).
		ec[j] = reprise_echapper(a.c[j].cle, strlen(a.c[j].cle));
		eu[j] = reprise_echapper(a.c[j].utilisateur, strlen(a.c[j].utilisateur));
		if (ec[j] == nullptr || eu[j] == nullptr) {
			abort();
		}
	}
	size_t nb_suspects = 0;
	for (size_t k = 0; k < a.nb; k++) {
		const char *m = a.c[k].mdp;
		size_t l = a.c[k].longueur_mdp;
		if (l < 6 || strlen(m) != l || strchr(m, ' ') != nullptr) {
			continue;
		}
		// Un même mot de passe n'est contrôlé qu'une fois.
		bool nouveau_mdp = true;
		for (size_t s = 0; s < nb_suspects && nouveau_mdp; s++) {
			const struct ancien_compte *c = &a.c[suspects[s]];
			nouveau_mdp = c->longueur_mdp != l || memcmp(c->mdp, m, l) != 0;
		}
		bool vu = false;
		for (size_t j = 0; j < r.nb && nouveau_mdp && !vu; j++) {
			vu = strstr(r.elements[j].detail, m) != nullptr;
		}
		bool deja_ecrit = false;
		for (size_t j = 0; j < a.nb && vu && !deja_ecrit; j++) {
			deja_ecrit = strstr(ec[j], m) != nullptr || strstr(eu[j], m) != nullptr;
		}
		if (vu && !deja_ecrit) {
			suspects[nb_suspects++] = k;
		}
	}
	// Un seul contrôle pour tous les suspects (`controler`) ; s'il ne conclut pas, ou pour un
	// suspect qu'il désigne, le même contrôle pour ce suspect seul décide. Règle stricte (fuite)
	// si ce dernier ne conclut pas.
	bool conclu = nb_suspects == 0 || controler(t, n, &a, suspects, nb_suspects, lu, &r, fuites);
	for (size_t s = 0; s < nb_suspects; s++) {
		bool fuite_seul = true;
		if ((!conclu || fuites[s]) &&
		    (!controler(t, n, &a, &suspects[s], 1, lu, &r, &fuite_seul) || fuite_seul)) {
			abort();
		}
	}
	for (size_t j = 0; j < a.nb; j++) {
		free(ec[j]);
		free(eu[j]);
	}
	free(ec);
	free(eu);
	free(suspects);
	free(fuites);
	rapport_liberer(&r);
	if (lu) {
		auth_liberer(&nt);
	}
	anciens_comptes_liberer(&a);
}

static void table(const char *t, size_t n)
{
	struct ancienne_table a;
	if (!ancienne_table_lire(t, n, &a)) {
		return;
	}
	struct sourcetable st;
	struct erreur err;
	if (sourcetable_lire_texte(t, n, &st, &err)) {
		struct reprise_rapport r = {};
		comparer_table(&a, &st, &r);
		if (ecarts_reels(&r) != 0) {
			abort();
		}
		rapport_liberer(&r);
		sourcetable_liberer(&st);
	}
	ancienne_table_liberer(&a);
}

int LLVMFuzzerTestOneInput(const uint8_t *donnees, size_t taille) // nodiscard: non, appelée par libFuzzer
{
	if (taille == 0) {
		return 0;
	}
	const char *t = (const char *)donnees + 1;
	size_t n = taille - 1;
	switch (donnees[0] % 4) {
	case 0:
		yaml(t, n);
		break;
	case 1:
		blocklist(t, n);
		break;
	case 2:
		comptes(t, n);
		break;
	default:
		table(t, n);
		break;
	}
	return 0;
}
