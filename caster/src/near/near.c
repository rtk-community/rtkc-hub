// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Choix de la base la plus proche : voir near.h.

#define _POSIX_C_SOURCE 200809L

#include "near/near.h"

#include <math.h>
#include <stdckdint.h>
#include <stdio.h>
#include <stdlib.h>

// π en double (M_PI n'est pas dans POSIX sans XSI).
#define PI_D 3.14159265358979323846
#define RAYON 6371000
// Marge (corde sur la sphère unité, environ 64 m) : la distance de l'actuel est en simple
// précision, la coupe de l'arbre en double ; aucun candidat ne peut être écarté à tort.
#define MARGE_CORDE 1e-5

[[nodiscard]] bool near_position_gga(const struct gga *g, struct near_position *p)
{
	if (g->qualite < NEAR_QUALITE_MIN || g->qualite > NEAR_QUALITE_MAX) {
		return false;
	}
	float v[2];
	int64_t brut[2] = {g->lat, g->lon};
	for (size_t k = 0; k < 2; k++) {
		int64_t a = brut[k] < 0 ? -brut[k] : brut[k];
		int64_t degres = a / GGA_PAR_DEGRE;
		int64_t reste = a % GGA_PAR_DEGRE; // cent-millionièmes de minute
		// Minutes en simple précision, arrondies juste depuis leur écriture décimale exacte.
		char t[32];
		(void)snprintf(t, sizeof t, "%lld.%08lld", (long long)(reste / 100000000), (long long)(reste % 100000000));
		float minutes = strtof(t, nullptr);
		float d = (float)degres + minutes / 60.0f;
		v[k] = brut[k] < 0 ? -d : d;
	}
	p->lat = v[0];
	p->lon = v[1];
	return true;
}

[[nodiscard]] float near_distance(struct near_position a, struct near_position b)
{
	// Chaque étape est rangée en simple précision, comme chez l'actuel (voir near.h).
	float p1 = (float)((double)a.lat * PI_D / 180);
	float p2 = (float)((double)b.lat * PI_D / 180);
	float dp = (float)((double)(b.lat - a.lat) * PI_D / 180);
	float dl = (float)((double)(b.lon - a.lon) * PI_D / 180);
	float s1 = (float)sin((double)(dp / 2));
	float s2 = (float)sin((double)(dl / 2));
	float h = (float)((double)(s1 * s1) + cos((double)p1) * cos((double)p2) * (double)s2 * (double)s2);
	// Près des antipodes, l'arrondi peut donner h un peu au-dessus de 1 : sqrt(1 − h) vaudrait
	// NaN. On borne h à [0, 1] (demi-tour).
	if (h > 1.0f) {
		h = 1.0f;
	} else if (h < 0.0f) {
		h = 0.0f;
	}
	float c = (float)(2 * atan2(sqrt((double)h), sqrt((double)(1 - h))));
	return (float)RAYON * c;
}

// Vecteur unitaire d'une position.
static void unitaire(struct near_position p, double v[3])
{
	double la = (double)p.lat * PI_D / 180;
	double lo = (double)p.lon * PI_D / 180;
	v[0] = cos(la) * cos(lo);
	v[1] = cos(la) * sin(lo);
	v[2] = sin(la);
}

// Tri partiel (quickselect) de noeuds[debut, fin) : le médian sur `axe` au milieu, plus petits
// avant, plus grands après.
static void selectionner(struct near_noeud *n, size_t debut, size_t fin, size_t milieu, uint8_t axe)
{
	while (fin - debut > 1) {
		// Pivot : médian de trois (ordre de construction déterministe).
		size_t m = debut + (fin - debut) / 2;
		double a = n[debut].v[axe];
		double b = n[m].v[axe];
		double c = n[fin - 1].v[axe];
		size_t ip = (a < b) == (b < c) ? m : ((b < a) == (a < c) ? debut : fin - 1);
		double pivot = n[ip].v[axe];
		// Séparer les valeurs égales au pivot en un seul passage. Les positions
		// répétées ne doivent pas faire avancer la sélection d'un seul noeud.
		size_t bas = debut;
		size_t haut = fin;
		for (size_t k = debut; k < haut;) {
			if (n[k].v[axe] < pivot) {
				struct near_noeud t = n[k];
				n[k++] = n[bas];
				n[bas++] = t;
			} else if (n[k].v[axe] > pivot) {
				struct near_noeud t = n[k];
				n[k] = n[--haut];
				n[haut] = t;
			} else {
				k++;
			}
		}
		if (milieu < bas) {
			fin = bas;
		} else if (milieu >= haut) {
			debut = haut;
		} else {
			return;
		}
	}
}

// Profondeur de l'arbre : chaque tranche est coupée en son milieu, donc au plus 64 niveaux pour un
// size_t ; les piles ci-dessous (construction, recherche) en tiennent deux fois plus.
enum { PILE_MAX = 2 * 64 + 2 };

struct tranche {
	size_t debut;
	size_t fin;
	double ecart2; // recherche : carré de la distance au plan de coupe (0 : côté du point)
};

static void construire(struct near_noeud *n, size_t nb)
{
	struct tranche pile[PILE_MAX];
	size_t np = 0;
	pile[np++] = (struct tranche){0, nb, 0};
	while (np > 0) {
		struct tranche t = pile[--np];
		if (t.fin - t.debut <= 1) {
			if (t.fin > t.debut) {
				n[t.debut].axe = 0;
			}
			continue;
		}
		// Axe de plus grande étendue.
		double bas[3] = {2, 2, 2};
		double haut[3] = {-2, -2, -2};
		for (size_t k = t.debut; k < t.fin; k++) {
			for (size_t a = 0; a < 3; a++) {
				bas[a] = n[k].v[a] < bas[a] ? n[k].v[a] : bas[a];
				haut[a] = n[k].v[a] > haut[a] ? n[k].v[a] : haut[a];
			}
		}
		uint8_t axe = 0;
		for (uint8_t a = 1; a < 3; a++) {
			if (haut[a] - bas[a] > haut[axe] - bas[axe]) {
				axe = a;
			}
		}
		size_t milieu = t.debut + (t.fin - t.debut) / 2;
		selectionner(n, t.debut, t.fin, milieu, axe);
		n[milieu].axe = axe;
		pile[np++] = (struct tranche){t.debut, milieu, 0};
		pile[np++] = (struct tranche){milieu + 1, t.fin, 0};
	}
}

// `indices` nul : tous les candidats, de 0 à n - 1.
[[nodiscard]] static bool indexer(struct near_table *t, const struct near_candidat *c, const size_t *indices, size_t n)
{
	*t = (struct near_table){0};
	if (n == 0) {
		return true;
	}
	size_t octets;
	if (ckd_mul(&octets, n, sizeof *t->noeuds)) {
		return false;
	}
	t->noeuds = malloc(octets);
	if (t->noeuds == nullptr) {
		return false;
	}
	for (size_t k = 0; k < n; k++) {
		size_t i = indices != nullptr ? indices[k] : k;
		unitaire(c[i].pos, t->noeuds[k].v);
		t->noeuds[k].indice = i;
	}
	construire(t->noeuds, n);
	t->candidats = c;
	t->nb = n;
	return true;
}

[[nodiscard]] bool near_table_construire(struct near_table *t, const struct near_candidat *c, size_t n)
{
	return indexer(t, c, nullptr, n);
}

[[nodiscard]] bool near_table_construire_choix(struct near_table *t, const struct near_candidat *c,
					       const size_t *indices, size_t n)
{
	return indexer(t, c, indices, n);
}

void near_table_liberer(struct near_table *t)
{
	free(t->noeuds);
	*t = (struct near_table){0};
}

// Range un candidat parmi les deux meilleurs (distance, puis indice) ; déjà retenu : rien.
static void retenir(struct near_resultat *r, const struct near_candidat *c, float d)
{
	for (size_t k = 0; k < 2; k++) {
		if (k < r->nb && r->c[k] == c) {
			return;
		}
		if (k >= r->nb || d < r->d[k] || (d == r->d[k] && c < r->c[k])) {
			if (k == 0) {
				r->c[1] = r->c[0];
				r->d[1] = r->d[0];
			}
			r->c[k] = c;
			r->d[k] = d;
			if (r->nb < 2) {
				r->nb++;
			}
			return;
		}
	}
}

// Carré de la corde (sphère unité) en deçà de laquelle un candidat peut encore entrer.
[[nodiscard]] static double borne(const struct near_resultat *r)
{
	if (r->nb < 2) {
		return INFINITY;
	}
	double angle = (double)r->d[1] / RAYON;
	double corde = angle >= PI_D ? 2 : 2 * sin(angle / 2);
	corde += MARGE_CORDE;
	return corde * corde;
}

void near_chercher(const struct near_table *t, struct near_position p, struct near_resultat *r)
{
	*r = (struct near_resultat){0};
	near_chercher_aussi(t, p, r);
}

void near_chercher_aussi(const struct near_table *t, struct near_position p, struct near_resultat *r)
{
	if (t->nb == 0) {
		return;
	}
	double q[3];
	unitaire(p, q);
	// Parcours en profondeur : le côté du point d'abord, l'autre seulement si le plan de coupe
	// est plus près que le deuxième candidat retenu (vu quand il sort de la pile).
	struct tranche pile[PILE_MAX];
	size_t np = 0;
	pile[np++] = (struct tranche){0, t->nb, 0};
	while (np > 0) {
		struct tranche x = pile[--np];
		if (x.fin <= x.debut || x.ecart2 > borne(r)) {
			continue;
		}
		size_t milieu = x.debut + (x.fin - x.debut) / 2;
		const struct near_noeud *n = &t->noeuds[milieu];
		const struct near_candidat *c = &t->candidats[n->indice];
		retenir(r, c, near_distance(p, c->pos));
		double ecart = q[n->axe] - n->v[n->axe];
		struct tranche avant = {x.debut, milieu, 0};
		struct tranche apres = {milieu + 1, x.fin, 0};
		struct tranche pres = ecart < 0 ? avant : apres;
		struct tranche loin = ecart < 0 ? apres : avant;
		loin.ecart2 = ecart * ecart;
		pile[np++] = loin;
		pile[np++] = pres;
	}
}

void near_chercher_lineaire(const struct near_candidat *c, size_t n, struct near_position p, struct near_resultat *r)
{
	*r = (struct near_resultat){0};
	for (size_t k = 0; k < n; k++) {
		retenir(r, &c[k], near_distance(p, c[k].pos));
	}
}

[[nodiscard]] void *near_decider(const struct near_resultat *r, void *courante, bool courante_candidate,
				 float d_courante, double hysteresis)
{
	if (r->nb == 0) {
		return courante_candidate ? courante : nullptr;
	}
	void *plus_proche = r->c[0]->base;
	if (courante == nullptr || !courante_candidate || plus_proche == courante) {
		return plus_proche;
	}
	return (double)d_courante - (double)r->d[0] > hysteresis ? plus_proche : courante;
}

[[nodiscard]] bool near_recalcul_du(bool a_base, bool courante_candidate, bool candidates_changees,
				    int64_t maintenant_ms, int64_t precedent_ms, struct near_position precedente,
				    struct near_position nouvelle)
{
	if (!a_base) {
		return maintenant_ms - precedent_ms >= NEAR_RECALCUL_SANS_BASE_MS;
	}
	if (maintenant_ms - precedent_ms < NEAR_RECALCUL_MS) {
		return false;
	}
	return !courante_candidate || candidates_changees ||
	       near_distance(precedente, nouvelle) > (float)NEAR_DEPLACEMENT_M;
}
