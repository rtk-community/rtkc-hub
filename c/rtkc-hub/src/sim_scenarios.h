/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Scénarios de métier des rovers simulés (port de crates/hub/src/sim_scenarios.rs) : géomètre,
 * tracteur, voiture, drone, avion… Aucun calcul RTK : la qualité annoncée est synthétique, tirée
 * des événements du scénario. Tout le hasard vient de SplitMix64 à graine (mh_alea) : deux
 * trajectoires de même graine sont identiques à l'octet près, et identiques à celles du Rust.
 */
#ifndef MH_SIM_SCENARIOS_H
#define MH_SIM_SCENARIOS_H
#include <stddef.h>
#include <stdint.h>

#include "compat.h"

/* Alea : générateur SplitMix64. */
typedef struct {
	uint64_t s;
} mh_alea;

mh_alea mh_alea_new(uint64_t graine);
uint64_t mh_alea_derivee(uint64_t graine, uint64_t i);
uint64_t mh_alea_suivant(mh_alea *a);
double mh_alea_f64(mh_alea *a);
double mh_alea_entre(mh_alea *a, double lo, double hi);
bool mh_alea_chance(mh_alea *a, double p);
bool mh_alea_evenement(mh_alea *a, double par_h, double dt);

typedef enum {
	MH_SC_STATIQUE,
	MH_SC_PIETON,
	MH_SC_GEOMETRE,
	MH_SC_TRACTEUR,
	MH_SC_MOISSONNEUSE,
	MH_SC_PULVERISATEUR,
	MH_SC_VOITURE,
	MH_SC_TRAIN,
	MH_SC_BATEAU,
	MH_SC_DRONE,
	MH_SC_AVION,
	/* Propres au C, après ceux du Rust : l'ordre et les tirages des premiers ne changent pas. */
	MH_SC_NAVIRE,
	MH_SC_DRONE_MARIN,
	MH_SC_DRONE_AGRICOLE,
	MH_SC_HELICOPTERE,
	MH_SC_ENGIN,
	MH_SC_NB
} mh_scenario;

const char *mh_scenario_nom(mh_scenario s);
/* Scenario::parse : -1 si inconnu. */
int mh_scenario_parse(const char *s, size_t n);

/* Intervalle (min, max). */
typedef struct {
	double a, b;
} mh_iv;

typedef struct {
	mh_iv vitesse_m_s, vitesse_verticale_m_s, espacement_m, longueur_m, arret_s, arret_intervalle_s, hauteur_m,
	    session_s, gga_periode_s;
	double masque_par_h;
	mh_iv masque_s;
	double coupure_par_h;
	mh_iv coupure_s;
	double coupure_reseau_proba;
	double reconnexion_par_h;
	bool mavlink;
} mh_sc_parametres;

mh_sc_parametres mh_scenario_parametres(mh_scenario s);

typedef enum { MH_EV_COUPURE_RESEAU, MH_EV_RECONNEXION, MH_EV_FIN_SESSION } mh_sc_ev_kind;
typedef struct {
	mh_sc_ev_kind kind;
	double duree_s; /* CoupureReseau */
} mh_sc_evenement;

/* Évènements rendus par un pas (tableau grandissant, libéré par l'appelant). */
typedef struct {
	mh_sc_evenement *v;
	size_t n, cap;
	bool oom;
} mh_sc_evenements;
void mh_sc_evenements_free(mh_sc_evenements *e);

typedef enum {
	MH_PH_IMMOBILE,
	MH_PH_MARCHE,
	MH_PH_STATION,
	MH_PH_PASSE,
	MH_PH_DEMI_TOUR,
	MH_PH_ARRET,
	MH_PH_ROUTE,
	MH_PH_SOL,
	MH_PH_MONTEE,
	MH_PH_CROISIERE,
	MH_PH_VIRAGE,
	MH_PH_RETOUR,
	MH_PH_DESCENTE,
	MH_PH_ROULAGE,
	MH_PH_FIN
} mh_sc_phase;
/* Nom Debug de la phase (« Immobile », « DemiTour »…). */
const char *mh_sc_phase_nom(mh_sc_phase p);

typedef struct {
	uint32_t masques, coupures, coupures_reseau, reconnexions, arrets, demi_tours, changements_canne;
	double distance_m;
} mh_sc_compteurs;

typedef struct {
	double t_s, est_m, nord_m, alt_m, vitesse_m_s;
	uint8_t qualite, nsats;
	double hdop;
} mh_sc_echantillon;

typedef struct {
	mh_scenario scenario;
	mh_sc_parametres p;
	mh_alea rng;
	double t, e, n, sol, hauteur, agl, cap, vitesse, vit_cible, vit_verticale;
	mh_sc_phase phase;
	double reste;
	double cap_ab, largeur, longueur;
	int32_t passe, nb_passes, sens;
	bool aller;
	double s, phi;
	double cible_e, cible_n, rayon_zone, courbure, segment, travail, prochain_arret;
	double branche, virage;
	double autonome, convergence, masque;
	uint8_t masque_qualite;
	double coupure, session, gga_periode;
	bool fini;
	double en_attente;
	mh_sc_compteurs compteurs;
} mh_trajectoire;

void mh_trajectoire_new(mh_trajectoire *t, mh_scenario s, uint64_t graine, double sol_m);
void mh_trajectoire_avec_parametres(mh_trajectoire *t, mh_scenario s, const mh_sc_parametres *p, uint64_t graine,
				    double sol_m);
void mh_trajectoire_imposer_gga_hz(mh_trajectoire *t, double hz);
double mh_trajectoire_ecart_ab_m(const mh_trajectoire *t);
double mh_trajectoire_hauteur_sol_m(const mh_trajectoire *t);
mh_sc_echantillon mh_trajectoire_echantillon(const mh_trajectoire *t);
void mh_trajectoire_position(const mh_trajectoire *t, double lat0, double lon0, double *lat, double *lon);
/* avancer / avancer_jusqu_a : évènements ajoutés à *ev (ev->oom si la mémoire manque). */
void mh_trajectoire_avancer(mh_trajectoire *t, double dt, mh_sc_evenements *ev);
void mh_trajectoire_avancer_jusqu_a(mh_trajectoire *t, double cible, mh_sc_evenements *ev);

#endif
