/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * IA interne : ce qui doit rester vrai de TOUTE réponse du moteur (src/interne_dossiers.c), quelles que
 * soient les alertes. Commun aux tirages au hasard (tests/test_interne_dossiers.c) et au fuzz
 * (fuzz/fuzz_interne_dossiers.c). Rien n'est repris du moteur : les règles sont réécrites ici, au plus simple.
 */
#ifndef INTERNE_INVARIANTS_H
#define INTERNE_INVARIANTS_H

#include <stdlib.h>
#include <string.h>

#include "interne_dossiers.h"

static bool inv_debut(const char *s, const char *debut)
{
	return !strncmp(s, debut, strlen(debut));
}

/* Un âge impossible est ramené entre 0 et 100 ans, comme le fait le moteur. */
static int64_t inv_age(int64_t s)
{
	const int64_t siecle = (int64_t)36500 * 86400;
	return s < 0 ? 0 : s > siecle ? siecle : s;
}

static bool inv_muette(const mh_interne_alerte *a)
{
	return a->base && *a->base &&
	       (inv_debut(a->cle, "base:silent:") || inv_debut(a->cle, "regle:muette:") ||
		inv_debut(a->cle, "qc:unreachable:") || inv_debut(a->cle, "watch:silent:")) &&
	       strchr(strchr(a->cle, ':') + 1, ':')[1];
}

static int inv_par_nom(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* Bases différentes nommées par les alertes d'un dossier (colonne `mountpoint` seulement). */
static size_t inv_bases(const mh_interne_alerte *a, const mh_interne_dossier *v)
{
	const char **t = calloc(v->n_alertes + 1, sizeof *t);
	size_t k = 0, n = 0;
	if (!t)
		abort();
	for (size_t i = 0; i < v->n_alertes; i++)
		if (a[v->alertes[i]].base && *a[v->alertes[i]].base)
			t[k++] = a[v->alertes[i]].base;
	qsort(t, k, sizeof *t, inv_par_nom);
	for (size_t i = 0; i < k; i++)
		n += !i || strcmp(t[i - 1], t[i]) != 0;
	free(t);
	return n;
}

/* « Déjà vu » à tort : une alerte pas vue qui n'est pas une de plus, ouverte après le dernier « J'ai vu » donné à
 * la même base ou à la même sorte d'adresse, et pas plus grave. En n², pour les seuls dossiers « déjà vus ». */
static bool inv_vu_a_tort(const mh_interne_alerte *a, const mh_interne_dossier *v)
{
	size_t adresses = 0;
	for (size_t k = 0; k < v->n_alertes; k++) {
		const mh_interne_alerte *x = &a[v->alertes[k]];
		bool adresse = inv_debut(x->cle, "securite:connexion:ip:"), securite = inv_debut(x->cle, "securite:"), vue = false;
		if (x->fermee_s != MH_ITN_ABSENT || x->vue)
			continue;
		adresses += adresse;
		mh_interne_niveau haut = MH_ITN_N_INFO;
		for (size_t m = 0; m < v->n_alertes; m++) {
			const mh_interne_alerte *y = &a[v->alertes[m]];
			if (y->fermee_s != MH_ITN_ABSENT || !y->vue)
				continue;
			if (securite ? !adresse || !inv_debut(y->cle, "securite:connexion:ip:")
				     : !x->base || !*x->base || !y->base || strcmp(x->base, y->base) != 0)
				continue;
			if (inv_age(y->vue_s) <= inv_age(x->ouverte_s))
				return true;
			vue = true;
			if (mh_interne_niveau_de(y->niveau) > haut)
				haut = mh_interne_niveau_de(y->niveau);
		}
		if (!vue || mh_interne_niveau_de(x->niveau) > haut)
			return true;
	}
	return adresses > MH_ITN_REPETE_MAX;
}

static const char *inv_dossier(const mh_interne_alerte *a, size_t n, const mh_interne_hub *h, const mh_interne_dossier *v)
{
	size_t ouvertes = 0, non_vues = 0, vues = 0, secu = 0, caster = 0, inconnues = 0, ponts = 0;
	const mh_interne_alerte *premiere = nullptr;
	mh_interne_niveau haut = MH_ITN_N_INFO;
	if (!v->n_alertes || !v->alertes)
		return "dossier vide";
	for (size_t k = 0; k < v->n_alertes; k++) {
		if (v->alertes[k] >= n)
			return "rang hors de l'entrée";
		const mh_interne_alerte *x = &a[v->alertes[k]];
		const mh_interne_regle *r = mh_interne_regle_de(x->cle);
		if (k && inv_age(a[v->alertes[k - 1]].ouverte_s) < inv_age(x->ouverte_s))
			return "alertes pas dans l'ordre du temps";
		bool ouverte = x->fermee_s == MH_ITN_ABSENT;
		ouvertes += ouverte;
		vues += ouverte && x->vue;
		non_vues += ouverte && !x->vue;
		secu += inv_debut(x->cle, "securite:");
		caster += !strcmp(x->cle, "caster:down");
		inconnues += r->famille == MH_ITN_F_AUTRE;
		ponts += inv_debut(x->cle, "qc:duplicate:") || inv_debut(x->cle, "ppp:silent:") ||
			 inv_debut(x->cle, "fleet:") || !strcmp(x->cle, "near:antennes") || r->lien == MH_ITN_L_SERVICE ||
			 r->lien == MH_ITN_L_CORRECTIONS || r->lien == MH_ITN_L_DNS || r->jumelle;
		if ((inv_debut(x->cle, "base:state:") && x->cle[11]) || (inv_debut(x->cle, "network:adopt:") && x->cle[14]))
			return "ligne de journal dans un dossier";
		if (ouverte != v->revenu && !premiere)
			premiere = x;
		if (ouverte != v->revenu && mh_interne_niveau_de(x->niveau) > haut)
			haut = mh_interne_niveau_de(x->niveau);
	}
	if (ouvertes != v->n_ouvertes || non_vues != v->n_non_vues || v->revenu != !ouvertes)
		return "comptes d'alertes faux";
	if (!premiere || mh_interne_regle_de(premiere->cle)->famille != v->famille)
		return "famille : pas celle de la plus ancienne alerte ouverte";
	if (haut != v->niveau)
		return "niveau faux";
	if ((non_vues == 0 && ouvertes && !v->vu) || (!vues && v->vu))
		return "« déjà vu » faux";
	if (non_vues && v->vu && inv_vu_a_tort(a, v))
		return "« déjà vu », avec une alerte que personne n'a vue";
	if (secu && (secu != v->n_alertes || v->sorte != MH_ITN_S_SECURITE))
		return "sécurité mêlée à autre chose";
	if (inconnues && (v->n_alertes != 1 || v->sorte != MH_ITN_S_INCONNUE))
		return "sorte inconnue mêlée à autre chose";
	if ((caster != 0) != (v->sorte == MH_ITN_S_CASTER))
		return "caster : sorte fausse";
	size_t nb = inv_bases(a, v);
	if (v->sorte == MH_ITN_S_ANNONCE && v->n_alertes != 1)
		return "une annonce des seules Stations a réuni des alertes";
	if (v->sorte == MH_ITN_S_GROUPE && (nb < 2 || (double)nb < 0.3 * (double)h->bases_suivies))
		return "panne de groupe trop petite";
	if (v->sorte == MH_ITN_S_DEMARRAGE && (h->demarre_s < 0 || h->demarre_s >= MH_ITN_DEMARRAGE_S))
		return "le hub n'a pas démarré";
	if (v->sorte == MH_ITN_S_SIMPLE && nb > 1 && !ponts)
		return "des bases sans rapport dans un même dossier";
	if (nb && nb != v->n_bases)
		return "bases oubliées, ou qui n'ont aucune alerte ici";
	for (size_t k = 1; k < v->n_bases; k++)
		if (strcmp(v->bases[k - 1], v->bases[k]) >= 0)
			return "bases en double ou en désordre";
	return nullptr;
}

/* Avant ou à égalité, dans l'ordre promis par interne_dossiers.h. */
static bool inv_ordre(const mh_interne_dossier *x, const mh_interne_dossier *y, mh_interne_devant *devant)
{
	*devant = MH_ITN_D_VU;
	if (x->vu != y->vu)
		return y->vu;
	*devant = MH_ITN_D_CLASSE;
	if (x->classe != y->classe)
		return x->classe < y->classe;
	*devant = MH_ITN_D_NIVEAU;
	if (x->niveau != y->niveau)
		return x->niveau > y->niveau;
	*devant = MH_ITN_D_BASES;
	if (x->n_bases != y->n_bases)
		return x->n_bases > y->n_bases;
	*devant = MH_ITN_D_AGE;
	return x->depuis_s >= y->depuis_s;
}

/* nullptr si tout est vrai, sinon ce qui ne l'est pas. */
static const char *inv_controler(const mh_interne_alerte *a, size_t n, const mh_interne_hub *h, const mh_interne_dossiers *d)
{
	const char *faute = nullptr;
	size_t *ou = calloc(n + 1, sizeof *ou), securite = 0, caster = 0, ouverts = 0, montres[MH_ITN_FAMILLES] = {0};
	if (!ou)
		abort();
	for (size_t i = 0; i < d->n && !faute; i++) {
		const mh_interne_dossier *v = &d->v[i];
		faute = inv_dossier(a, n, h, v);
		for (size_t k = 0; k < v->n_alertes && !faute; k++)
			ou[v->alertes[k]]++;
		securite += v->sorte == MH_ITN_S_SECURITE;
		caster += v->sorte == MH_ITN_S_CASTER;
		if (v->revenu) {
			if (v->montre || v->vu)
				faute = "dossier revenu compté comme ouvert";
			continue;
		}
		if (ouverts++ != i)
			faute = "dossier ouvert après un dossier revenu";
		if ((montres[v->famille]++ < MH_ITN_MONTRES) != v->montre)
			faute = "limite par famille";
		mh_interne_devant dv = MH_ITN_D_DERNIER;
		if (i + 1 < d->n && !d->v[i + 1].revenu && !inv_ordre(v, &d->v[i + 1], &dv))
			faute = "ordre des dossiers";
		if (dv != v->devant)
			faute = "raison de l'ordre";
	}
	for (size_t k = 0; k < d->n_rien && !faute; k++) {
		const mh_interne_alerte *x = &a[d->rien[k]];
		const mh_interne_regle *r = mh_interne_regle_de(x->cle);
		ou[d->rien[k]]++;
		if (r->lien != MH_ITN_L_JOURNAL && r->perime == MH_ITN_P_JAMAIS)
			faute = "« rien à faire » pour une alerte qui demande un geste";
	}
	for (size_t i = 0; i < n && !faute; i++)
		if (ou[i] != 1)
			faute = "une alerte sans place, ou à deux places";
	if (!faute && (securite > 1 || caster > 1))
		faute = "sécurité ou caster en deux dossiers";
	for (size_t f = 0; f < MH_ITN_FAMILLES && !faute; f++)
		if (d->autres[f] != (montres[f] > MH_ITN_MONTRES ? montres[f] - MH_ITN_MONTRES : 0))
			faute = "« et N autres » faux";
	if (!faute && (d->n_ouverts != ouverts || d->proches == 1 || d->proches_s < 0 || d->proches_s > MH_ITN_ENSEMBLE_S ||
		       (d->proches && mh_interne_commune(d->proches, h->bases_suivies))))
		faute = "bases tombées ensemble : compte faux";
	free(ou);
	return faute;
}

/* Depuis quand la base est muette, vu de cette alerte ; -1 si l'alerte n'entre pas dans une panne de groupe. */
static int64_t inv_chute(const mh_interne_alerte *a, size_t n, const mh_interne_base *b, size_t nb, size_t i)
{
	const mh_interne_base *f = nullptr;
	int64_t vieille = -1, debut = -1;
	if (!inv_muette(&a[i]) || a[i].fermee_s != MH_ITN_ABSENT)
		return -1;
	for (size_t k = 0; k < nb; k++)
		if (!strcmp(b[k].nom, a[i].base))
			f = &b[k];
	if (f && (f->etat == MH_ITN_E_VALIDATION || f->etat == MH_ITN_E_ARCHIVEE || f->vue_s == MH_ITN_JAMAIS))
		return -1;
	for (size_t k = 0; k < n; k++) {
		if (!inv_muette(&a[k]) || a[k].fermee_s != MH_ITN_ABSENT || strcmp(a[k].base, a[i].base) != 0)
			continue;
		int64_t attente = a[k].cle[0] == 'r' ? 1800 : a[k].cle[0] == 'w' ? 600 : 60;
		int64_t t = inv_age(a[k].ouverte_s);
		vieille = t > vieille ? t : vieille;
		debut = t + attente > debut ? t + attente : debut;
	}
	return f && f->vue_s >= vieille ? inv_age(f->vue_s) : debut;
}

/* Aucune panne de groupe oubliée : parmi les bases muettes laissées dans un dossier à elles, jamais assez
 * dans les mêmes 10 minutes. En n², pour de petites entrées. */
static bool inv_groupe_oublie(const mh_interne_alerte *a, size_t n, const mh_interne_base *b, size_t nb, const mh_interne_hub *h,
			      const mh_interne_dossiers *d)
{
	int64_t *t = calloc(n + 1, sizeof *t);
	if (!t)
		abort();
	for (size_t i = 0; i < n; i++)
		t[i] = -1;
	for (size_t i = 0; i < d->n; i++)
		for (size_t k = 0; k < d->v[i].n_alertes && d->v[i].sorte < MH_ITN_S_COMMUNE; k++)
			t[d->v[i].alertes[k]] = inv_chute(a, n, b, nb, d->v[i].alertes[k]);
	size_t mieux = 0;
	for (size_t i = 0; i < n; i++) {
		size_t bases = 0;
		for (size_t k = 0; k < n && t[i] >= 0; k++) {
			bool neuve = t[k] >= t[i] && t[k] - t[i] <= MH_ITN_ENSEMBLE_S;
			for (size_t m = 0; m < k && neuve; m++)
				neuve = t[m] < t[i] || t[m] - t[i] > MH_ITN_ENSEMBLE_S || strcmp(a[m].base, a[k].base) != 0;
			bases += neuve;
		}
		mieux = bases > mieux ? bases : mieux;
	}
	free(t);
	return mh_interne_commune(mieux, h->bases_suivies);
}

/* Même réponse, les alertes étant désignées par leur numéro. */
static bool inv_pareil(const mh_interne_alerte *a, const mh_interne_dossiers *x, const mh_interne_alerte *b,
		       const mh_interne_dossiers *y)
{
	bool ok = x->n == y->n && x->n_ouverts == y->n_ouverts && x->n_rien == y->n_rien && x->proches == y->proches &&
		  x->proches_s == y->proches_s && !memcmp(x->autres, y->autres, sizeof x->autres);
	for (size_t i = 0; ok && i < x->n_rien; i++)
		ok = a[x->rien[i]].id == b[y->rien[i]].id;
	for (size_t i = 0; ok && i < x->n; i++) {
		const mh_interne_dossier *p = &x->v[i], *q = &y->v[i];
		ok = p->sorte == q->sorte && p->famille == q->famille && p->classe == q->classe && p->niveau == q->niveau &&
		     p->devant == q->devant && p->revenu == q->revenu && p->vu == q->vu && p->montre == q->montre &&
		     p->proche == q->proche && p->n_alertes == q->n_alertes && p->n_bases == q->n_bases &&
		     p->depuis_s == q->depuis_s;
		for (size_t k = 0; ok && k < p->n_alertes; k++)
			ok = a[p->alertes[k]].id == b[q->alertes[k]].id;
		for (size_t k = 0; ok && k < p->n_bases; k++)
			ok = !strcmp(p->bases[k], q->bases[k]);
	}
	return ok;
}

#endif
