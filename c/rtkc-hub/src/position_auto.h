/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Correction automatique de la position de référence d'une base : le moteur de décision
 * (docs/station/position-automatique.md).
 *
 * Fonction pure : l'historique des écarts d'une base (un point par heure, écart est, nord, haut en
 * mètres entre la position mesurée par le réseau des voisines et la référence courante) → une
 * décision (ne rien faire, observer, corriger), la cause probable et l'écart à appliquer. Ni base
 * de données, ni horloge, ni allocation. Batterie de séries simulées :
 * tests/donnees/position_auto_cas.json (tests/test_position_auto.c). Historique : parité au bit
 * près avec le moteur Rust prouvée sur 20 005 et 100 005 séries aléatoires, 0 écart (commit
 * 3948dc24), puis le Rust retiré (décision du propriétaire du 07/12/2026).
 * Ce moteur n'existe qu'en C : il ne peut être branché que dans le hub C.
 */
#ifndef MH_POSITION_AUTO_H
#define MH_POSITION_AUTO_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"

/* Jours glissants regardés (jour 0 : les 24 dernières heures). */
#define MH_PA_JOURS 14
#define MH_PA_HEURES (MH_PA_JOURS * 24)

/* Point horaire : écart (m) à la référence courante ; h = secondes Unix / 3600. */
typedef struct {
	int64_t h;
	double e, n, u;
} mh_pa_point;

/* Seuils (Reglages) : mh_pa_reglages_defaut donne ceux de la note de conception. */
typedef struct {
	double seuil_plan_m, seuil_haut_m, seuil_saut_m;
	double niveau_plan_m, niveau_haut_m;
	double dispersion_plan_m, dispersion_haut_m;
	double glissement_plan_m, glissement_haut_m;
	double accord_plan_m, accord_haut_m;
	double plafond_m, plafond_depart_m;
	uint32_t points_jour0, points_jour, trou_max_h;
	uint32_t jours_saut, jours_depart, jours_derive;
	int64_t delai_h;
	uint32_t max_corrections_90j, points_controle;
} mh_pa_reglages;

/* Ce que l'appelant sait de la base (Contexte). */
typedef struct {
	int64_t maintenant_h;
	bool a_derniere_correction;
	int64_t derniere_correction_h;
	uint32_t corrections_90j;
	/* Position d'avant la dernière correction automatique, en écart à la référence courante. */
	bool a_precedent;
	double precedent[3];
	bool suspendu, changement_declare, antenne_changee, repere_douteux, qualite_degradee, base_isolee,
		mode_commun, mise_en_service;
} mh_pa_contexte;

typedef enum { MH_PA_RIEN, MH_PA_OBSERVER, MH_PA_CORRIGER } mh_pa_action;
typedef enum { MH_PA_C_AUCUNE, MH_PA_C_SAUT, MH_PA_C_DERIVE, MH_PA_C_DEPART, MH_PA_C_RETOUR, MH_PA_C_INDETERMINEE } mh_pa_cause;
typedef enum {
	MH_PA_M_VERIFIEE,
	MH_PA_M_STABLE,
	MH_PA_M_REGLAGES_INVALIDES,
	MH_PA_M_DONNEES_INSUFFISANTES,
	MH_PA_M_CHANGEMENT_RECENT,
	MH_PA_M_MESURE_BRUITEE,
	MH_PA_M_PAS_ENCORE_STABLE,
	MH_PA_M_DERIVE_EN_COURS,
	MH_PA_M_BASE_ISOLEE,
	MH_PA_M_METHODES_EN_DESACCORD,
	MH_PA_M_MODE_COMMUN,
	MH_PA_M_QUALITE_DEGRADEE,
	MH_PA_M_PLAFOND,
	MH_PA_M_REPERE_DOUTEUX,
	MH_PA_M_ANTENNE_CHANGEE,
	MH_PA_M_CHANGEMENT_DECLARE,
	MH_PA_M_DELAI,
	MH_PA_M_TROP_DE_CORRECTIONS,
	MH_PA_M_SUSPENDU,
} mh_pa_motif;
typedef enum { MH_PA_K_ABSENT, MH_PA_K_ACCORD, MH_PA_K_DESACCORD } mh_pa_controle;

typedef struct {
	mh_pa_action action;
	mh_pa_cause cause;
	mh_pa_motif motif;
	double ecart[3]; /* médiane des dernières 24 h */
	bool a_correction;
	double correction[3]; /* écart à ajouter à la référence (action « corriger ») */
	uint32_t n_points, trou_h;
	double dispersion[2]; /* plan, haut */
	uint32_t palier_j, jours_requis;
	double pas[3]; /* différence entre les deux paliers (saut), sinon zéro */
	mh_pa_controle controle;
	double ecart_controle[3]; /* contrôle moins réseau */
} mh_pa_decision;

const char *mh_pa_action_str(mh_pa_action a);
const char *mh_pa_cause_str(mh_pa_cause c);
const char *mh_pa_motif_str(mh_pa_motif m);
const char *mh_pa_controle_str(mh_pa_controle k);
/* Motif::demande_une_personne : l'attente ne suffira pas. */
bool mh_pa_motif_demande_une_personne(mh_pa_motif m);

void mh_pa_reglages_defaut(mh_pa_reglages *r);
/* Reglages::valides : avec des réglages invalides, le moteur ne corrige jamais. */
bool mh_pa_reglages_valides(const mh_pa_reglages *r);

/* Décision. `reseau` et `controle` peuvent être nullptr si leur nombre est 0. */
void mh_pa_decider(const mh_pa_point *reseau, size_t n_reseau, const mh_pa_point *controle, size_t n_controle,
		   const mh_pa_contexte *ctx, const mh_pa_reglages *r, mh_pa_decision *d);
/* Nouvelle position (même calcul que ppp::shift_enu du hub) : référence ECEF déplacée de la correction. */
void mh_pa_nouvelle_position(const double reference[3], const double correction[3], double out[3]);
/* Cause et ligne d'état en français : écrits à la suite de `out`. */
void mh_pa_cause_texte(const mh_pa_decision *d, mh_buf *out);
void mh_pa_resume(const mh_pa_decision *d, const mh_pa_contexte *ctx, const mh_pa_reglages *r, mh_buf *out);

#endif
