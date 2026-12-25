// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 RTK Community
//
// Choix de la base la plus proche pour un point de montage virtuel (NEAR) : distance, index des
// bases candidates, règle de changement (docs/contrats/ntrip.md § 2.3). Fonctions pures : le
// branchement au service est dans ntrip/near.c.
//
// Distance : formule de haversine sur une sphère de 6 371 000 m, positions et résultat en
// simple précision (float), fonctions trigonométriques en double : c'est le calcul qui redonne,
// au centimètre près et à l'écriture « %.2f », les 22 distances écrites par l'actuel dans les
// transcriptions du banc (03, 10, 11) et des sondes p3 et p13 (ntrip.md § 2.3, « Distance »).
//
// Index : arbre k-d sur les vecteurs unitaires des bases (x, y, z) : la recherche des deux bases
// les plus proches coûte de l'ordre de log(n) au lieu d'un parcours de toute la table ; il traite
// sans cas à part les pôles et le méridien 180°. L'ordre final suit la distance de l'actuel
// (float), puis l'ordre des candidats (égalités).

#ifndef CASTER_NEAR_NEAR_H
#define CASTER_NEAR_NEAR_H

#include <stddef.h>
#include <stdint.h>

#include "commun/gga.h"

enum {
	NEAR_RECALCUL_MS = 10000,  // recalcul 10 s au moins après le précédent (banc 03, 11)
	NEAR_RECALCUL_SANS_BASE_MS = 1000, // sans base servie : un calcul par seconde au plus
	NEAR_DEPLACEMENT_M = 10,   // ... et après un déplacement de plus de 10 m
	NEAR_HYSTERESIS_M = 500,   // hysteresis_m absent ou 0 (defauts.md, p13)
	NEAR_QUALITE_MIN = 1,      // qualité de GGA admise : 1 à 8 (0 : pas de position)
	NEAR_QUALITE_MAX = 8,
};

// Position en degrés décimaux, comme l'actuel la garde (simple précision).
struct near_position {
	float lat;
	float lon;
};

// Position d'une GGA lue (gga_lire) : degrés + minutes / 60, en simple précision ; faux si la
// qualité n'est pas admise pour NEAR.
[[nodiscard]] bool near_position_gga(const struct gga *g, struct near_position *p);

// Distance (m) entre deux positions (formule ci-dessus) ; 0 pour deux positions égales.
[[nodiscard]] float near_distance(struct near_position a, struct near_position b);

// Une base candidate : vivante, réelle, ni SSR ni no-near, avec sa position de la sourcetable.
struct near_candidat {
	struct near_position pos;
	const char *nom;  // pour le journal
	void *base;       // donnée de l'appelant (base vivante)
};

struct near_noeud {
	double v[3];      // vecteur unitaire
	size_t indice;    // dans le tableau des candidats
	uint8_t axe;      // axe de coupe (0, 1, 2)
};

struct near_table {
	const struct near_candidat *candidats; // à l'appelant, vivant tant que la table sert
	size_t nb;
	struct near_noeud *noeuds;             // arbre implicite : racine au milieu de chaque tranche
};

// Construit l'index de `n` candidats (tableau gardé par l'appelant). Faux si la mémoire manque
// (table vide).
[[nodiscard]] bool near_table_construire(struct near_table *t, const struct near_candidat *c, size_t n);
// Index d'une partie seulement du même tableau : les `n` candidats dont les indices sont donnés
// (indices lus ici seulement). Deux index sur un même tableau rendent les mêmes adresses : leurs
// résultats se cumulent (near_chercher_aussi).
[[nodiscard]] bool near_table_construire_choix(struct near_table *t, const struct near_candidat *c,
					       const size_t *indices, size_t n);
void near_table_liberer(struct near_table *t);

struct near_resultat {
	size_t nb;                         // 0, 1 ou 2
	const struct near_candidat *c[2];  // la plus proche, puis la suivante
	float d[2];
};

// Les deux candidats les plus proches de `p`.
void near_chercher(const struct near_table *t, struct near_position p, struct near_resultat *r);

// Les deux plus proches de `p` parmi ceux de `t` et ceux déjà dans `r` (d'un autre index du même
// tableau de candidats, même position ; vide au départ). Un candidat des deux n'est gardé qu'une fois.
void near_chercher_aussi(const struct near_table *t, struct near_position p, struct near_resultat *r);

// Les mêmes par parcours de toute la table (essais et mesure de charge).
void near_chercher_lineaire(const struct near_candidat *c, size_t n, struct near_position p,
			    struct near_resultat *r);

// Règle de changement. `courante` : base servie (nullptr : aucune) ; `courante_candidate` : elle
// est encore candidate (sinon elle est quittée malgré l'hystérésis : no-near ou retirée au
// rechargement) ; `d_courante` : sa distance (si candidate). Rend la base à servir : la plus
// proche quand il n'y en a pas, ou que la courante n'est plus candidate, ou qu'une autre est
// plus proche de plus de `hysteresis` m ; sinon la courante. Aucun candidat : la courante si elle
// est encore candidate (index vide faute de mémoire), sinon nullptr (plus rien à servir).
[[nodiscard]] void *near_decider(const struct near_resultat *r, void *courante, bool courante_candidate,
				 float d_courante, double hysteresis);

// Faut-il recalculer à cette GGA (le premier calcul est toujours fait par l'appelant) ? Sans
// base servie : 1 s au moins après le calcul précédent (un client qui envoie ses GGA en rafale
// n'écrit pas une ligne de journal par GGA) ; sinon 10 s au moins après le
// calcul précédent, et un déplacement de plus de 10 m depuis lui, une base courante qui n'est
// plus candidate, ou des candidates qui ont changé depuis (`candidates_changees` : une base est
// arrivée, partie ou a été rechargée ; sans cela un rover immobile resterait sur une base
// lointaine après le retour de la plus proche).
[[nodiscard]] bool near_recalcul_du(bool a_base, bool courante_candidate, bool candidates_changees,
				    int64_t maintenant_ms, int64_t precedent_ms, struct near_position precedente,
				    struct near_position nouvelle);

#endif
