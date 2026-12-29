/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Port de crates/hub/src/sim_scenarios.rs (voir sim_scenarios.h). Mêmes tirages, dans le même
 * ordre, mêmes opérations en virgule flottante (sin, cos, atan2, exp, sqrt de la libm, comme le
 * Rust sous Linux) : mêmes trajectoires au bit près.
 */
#include "sim_scenarios.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "text.h"

#include "mh_common.h"

#define PI 3.14159265358979323846264338327950288
#define RADS_PER_DEG (PI / 180.0)

/* ------------------------------------------------------------------ Alea */

mh_alea mh_alea_new(uint64_t graine)
{
	return (mh_alea){graine ^ 0x9E3779B97F4A7C15ULL};
}

uint64_t mh_alea_suivant(mh_alea *a)
{
	a->s += 0x9E3779B97F4A7C15ULL;
	uint64_t z = a->s;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

uint64_t mh_alea_derivee(uint64_t graine, uint64_t i)
{
	mh_alea a = mh_alea_new(graine + i * 0xD1B54A32D192ED03ULL);
	return mh_alea_suivant(&a);
}

double mh_alea_f64(mh_alea *a)
{
	return (double)(mh_alea_suivant(a) >> 11) / (double)(1ULL << 53);
}

double mh_alea_entre(mh_alea *a, double lo, double hi)
{
	return lo + (hi - lo) * mh_alea_f64(a);
}

bool mh_alea_chance(mh_alea *a, double p)
{
	return mh_alea_f64(a) < p;
}

bool mh_alea_evenement(mh_alea *a, double par_h, double dt)
{
	return par_h > 0.0 && mh_alea_chance(a, 1.0 - exp(-par_h * dt / 3600.0));
}

static double entre(mh_alea *a, mh_iv iv)
{
	return mh_alea_entre(a, iv.a, iv.b);
}

/* f64::clamp (bornes ordonnées ici ; NaN inchangé). */
static double clampd(double x, double lo, double hi)
{
	if (x < lo)
		x = lo;
	if (x > hi)
		x = hi;
	return x;
}

/* `x as i32` : saturant, NaN → 0. */
static int32_t as_i32(double x)
{
	if (isnan(x))
		return 0;
	if (x >= 2147483647.0)
		return INT32_MAX;
	if (x <= -2147483648.0)
		return INT32_MIN;
	return (int32_t)x;
}

/* ------------------------------------------------------------------ Scenario */

static const char *const NOMS[MH_SC_NB] = {"statique", "pieton",  "geometre", "tracteur", "moissonneuse", "pulverisateur",
					   "voiture",  "train",   "bateau",   "drone",    "avion",
					   "navire",   "drone_marin", "drone_agricole", "helicoptere", "engin"};

const char *mh_scenario_nom(mh_scenario s)
{
	return (unsigned)s < MH_SC_NB ? NOMS[s] : "";
}

int mh_scenario_parse(const char *s, size_t n)
{
	/* trim (Unicode) puis to_ascii_lowercase */
	size_t ts, tl;
	mh_trim_unicode(s, n, &ts, &tl);
	char buf[64];
	if (tl >= sizeof buf || memchr(s + ts, 0, tl))
		return -1;
	for (size_t i = 0; i < tl; i++) {
		char c = s[ts + i];
		buf[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
	}
	buf[tl] = '\0';
	const char *x = buf;
	if (!strcmp(x, "g\xc3\xa9om\xc3\xa8tre"))
		x = "geometre";
	else if (!strcmp(x, "pi\xc3\xa9ton"))
		x = "pieton";
	else if (!strcmp(x, "pulv\xc3\xa9risateur"))
		x = "pulverisateur";
	else if (!strcmp(x, "h\xc3\xa9licopt\xc3\xa8re"))
		x = "helicoptere";
	for (int i = 0; i < MH_SC_NB; i++)
		if (!strcmp(NOMS[i], x))
			return i;
	return -1;
}

#define AUCUN ((mh_iv){0.0, 0.0})

mh_sc_parametres mh_scenario_parametres(mh_scenario s)
{
	mh_sc_parametres p = {.hauteur_m = {2.0, 2.0}, .session_s = {3600.0, 7200.0}, .gga_periode_s = {1.0, 1.0}};
	switch (s) {
	case MH_SC_STATIQUE:
		p.session_s = (mh_iv){3600.0, 14400.0};
		p.masque_par_h = 0.5;
		p.masque_s = (mh_iv){10.0, 60.0};
		p.reconnexion_par_h = 0.2;
		break;
	case MH_SC_PIETON:
		p.vitesse_m_s = (mh_iv){1.0, 1.5};
		p.longueur_m = (mh_iv){300.0, 800.0};
		p.session_s = (mh_iv){1800.0, 7200.0};
		p.masque_par_h = 2.0;
		p.masque_s = (mh_iv){10.0, 60.0};
		p.reconnexion_par_h = 0.3;
		break;
	case MH_SC_GEOMETRE:
		p.vitesse_m_s = (mh_iv){1.0, 1.5};
		p.espacement_m = (mh_iv){15.0, 150.0};
		p.longueur_m = (mh_iv){150.0, 400.0};
		p.arret_s = (mh_iv){30.0, 180.0};
		p.hauteur_m = (mh_iv){1.5, 2.5};
		p.session_s = (mh_iv){3600.0, 14400.0};
		p.masque_par_h = 4.0;
		p.masque_s = (mh_iv){20.0, 120.0};
		p.reconnexion_par_h = 0.5;
		break;
	case MH_SC_TRACTEUR:
		p.vitesse_m_s = (mh_iv){2.2, 3.5};
		p.espacement_m = (mh_iv){3.0, 6.0};
		p.longueur_m = (mh_iv){300.0, 800.0};
		p.hauteur_m = (mh_iv){2.5, 3.5};
		p.session_s = (mh_iv){14400.0, 36000.0};
		p.masque_par_h = 3.0;
		p.masque_s = (mh_iv){2.0, 10.0};
		p.coupure_par_h = 0.1;
		p.coupure_s = (mh_iv){5.0, 20.0};
		p.coupure_reseau_proba = 0.5;
		p.reconnexion_par_h = 0.1;
		break;
	case MH_SC_MOISSONNEUSE:
		p.vitesse_m_s = (mh_iv){1.0, 2.0};
		p.espacement_m = (mh_iv){9.0, 12.0};
		p.longueur_m = (mh_iv){300.0, 800.0};
		p.arret_s = (mh_iv){60.0, 180.0};
		p.arret_intervalle_s = (mh_iv){480.0, 720.0};
		p.hauteur_m = (mh_iv){3.5, 4.0};
		p.session_s = (mh_iv){21600.0, 43200.0};
		p.masque_par_h = 2.0;
		p.masque_s = (mh_iv){2.0, 10.0};
		break;
	case MH_SC_PULVERISATEUR:
		p.vitesse_m_s = (mh_iv){3.0, 5.0};
		p.espacement_m = (mh_iv){24.0, 36.0};
		p.longueur_m = (mh_iv){300.0, 800.0};
		p.arret_s = (mh_iv){600.0, 1200.0};
		p.arret_intervalle_s = (mh_iv){2700.0, 5400.0};
		p.hauteur_m = (mh_iv){3.0, 3.5};
		p.session_s = (mh_iv){7200.0, 21600.0};
		p.masque_par_h = 3.0;
		p.masque_s = (mh_iv){2.0, 10.0};
		break;
	case MH_SC_VOITURE:
		p.vitesse_m_s = (mh_iv){13.0, 36.0};
		p.arret_s = (mh_iv){10.0, 60.0};
		p.arret_intervalle_s = (mh_iv){300.0, 1200.0};
		p.hauteur_m = (mh_iv){1.5, 1.8};
		p.session_s = (mh_iv){1800.0, 7200.0};
		p.gga_periode_s = (mh_iv){1.0, 5.0};
		p.masque_par_h = 6.0;
		p.masque_s = (mh_iv){2.0, 8.0};
		p.coupure_par_h = 3.0;
		p.coupure_s = (mh_iv){5.0, 60.0};
		p.coupure_reseau_proba = 0.5;
		p.reconnexion_par_h = 0.2;
		break;
	case MH_SC_TRAIN:
		p.vitesse_m_s = (mh_iv){22.0, 45.0};
		p.arret_s = (mh_iv){60.0, 180.0};
		p.arret_intervalle_s = (mh_iv){600.0, 1500.0};
		p.hauteur_m = (mh_iv){4.0, 4.5};
		p.session_s = (mh_iv){3600.0, 10800.0};
		p.gga_periode_s = (mh_iv){1.0, 2.0};
		p.masque_par_h = 4.0;
		p.masque_s = (mh_iv){2.0, 10.0};
		p.coupure_par_h = 4.0;
		p.coupure_s = (mh_iv){10.0, 90.0};
		p.coupure_reseau_proba = 0.6;
		break;
	case MH_SC_BATEAU:
		p.vitesse_m_s = (mh_iv){3.0, 12.0};
		p.hauteur_m = (mh_iv){3.0, 6.0};
		p.session_s = (mh_iv){7200.0, 28800.0};
		p.gga_periode_s = (mh_iv){1.0, 2.0};
		p.masque_par_h = 0.5;
		p.masque_s = (mh_iv){2.0, 10.0};
		p.coupure_par_h = 0.2;
		p.coupure_s = (mh_iv){30.0, 300.0};
		p.coupure_reseau_proba = 0.8;
		break;
	case MH_SC_DRONE:
		p.vitesse_m_s = (mh_iv){8.0, 15.0};
		p.vitesse_verticale_m_s = (mh_iv){2.0, 4.0};
		p.espacement_m = (mh_iv){30.0, 60.0};
		p.longueur_m = (mh_iv){200.0, 600.0};
		p.hauteur_m = (mh_iv){100.0, 120.0};
		p.session_s = (mh_iv){900.0, 1800.0};
		p.gga_periode_s = (mh_iv){0.2, 0.2};
		p.masque_par_h = 0.5;
		p.masque_s = (mh_iv){2.0, 5.0};
		p.mavlink = true;
		break;
	case MH_SC_AVION:
		p.vitesse_m_s = (mh_iv){40.0, 70.0};
		p.vitesse_verticale_m_s = (mh_iv){2.5, 5.0};
		p.longueur_m = (mh_iv){100000.0, 200000.0};
		p.hauteur_m = (mh_iv){300.0, 3000.0};
		p.session_s = (mh_iv){3600.0, 7200.0};
		p.masque_par_h = 1.0;
		p.masque_s = (mh_iv){2.0, 10.0};
		p.coupure_par_h = 1.0;
		p.coupure_s = (mh_iv){10.0, 60.0};
		p.coupure_reseau_proba = 0.7;
		break;
	case MH_SC_NAVIRE: /* cargo, ferry : route droite, antenne haute, réseau mobile perdu au large */
		p.vitesse_m_s = (mh_iv){5.0, 12.0};
		p.hauteur_m = (mh_iv){15.0, 40.0};
		p.session_s = (mh_iv){14400.0, 43200.0};
		p.masque_par_h = 0.2;
		p.masque_s = (mh_iv){2.0, 10.0};
		p.coupure_par_h = 0.5;
		p.coupure_s = (mh_iv){60.0, 900.0};
		p.coupure_reseau_proba = 0.9;
		break;
	case MH_SC_DRONE_MARIN: /* bateau sans équipage : lignes de sonde, antenne au ras de l'eau */
		p.vitesse_m_s = (mh_iv){1.5, 3.0};
		p.espacement_m = (mh_iv){10.0, 50.0};
		p.longueur_m = (mh_iv){200.0, 1000.0};
		p.hauteur_m = (mh_iv){0.5, 1.5};
		p.session_s = (mh_iv){7200.0, 21600.0};
		p.masque_par_h = 6.0;
		p.masque_s = (mh_iv){2.0, 8.0};
		p.coupure_par_h = 0.3;
		p.coupure_s = (mh_iv){20.0, 180.0};
		p.coupure_reseau_proba = 0.8;
		p.mavlink = true;
		break;
	case MH_SC_DRONE_AGRICOLE: /* épandage : très bas, passes serrées, vols courts */
		p.vitesse_m_s = (mh_iv){3.0, 8.0};
		p.vitesse_verticale_m_s = (mh_iv){1.0, 3.0};
		p.espacement_m = (mh_iv){4.0, 9.0};
		p.longueur_m = (mh_iv){100.0, 400.0};
		p.hauteur_m = (mh_iv){2.0, 5.0};
		p.session_s = (mh_iv){480.0, 1200.0};
		p.gga_periode_s = (mh_iv){0.2, 0.2};
		p.masque_par_h = 3.0;
		p.masque_s = (mh_iv){2.0, 6.0};
		p.mavlink = true;
		break;
	case MH_SC_HELICOPTERE: /* inspection de lignes, relevé laser : lignes longues à basse hauteur */
		p.vitesse_m_s = (mh_iv){20.0, 45.0};
		p.vitesse_verticale_m_s = (mh_iv){2.5, 6.0};
		p.espacement_m = (mh_iv){100.0, 300.0};
		p.longueur_m = (mh_iv){2000.0, 8000.0};
		p.hauteur_m = (mh_iv){50.0, 300.0};
		p.session_s = (mh_iv){3600.0, 7200.0};
		p.masque_par_h = 2.0;
		p.masque_s = (mh_iv){2.0, 8.0};
		p.coupure_par_h = 0.5;
		p.coupure_s = (mh_iv){10.0, 60.0};
		p.coupure_reseau_proba = 0.7;
		break;
	case MH_SC_ENGIN: /* bulldozer, niveleuse : va-et-vient court, bâtiments et grues autour */
		p.vitesse_m_s = (mh_iv){0.8, 2.5};
		p.espacement_m = (mh_iv){2.5, 4.0};
		p.longueur_m = (mh_iv){30.0, 120.0};
		p.arret_s = (mh_iv){30.0, 300.0};
		p.arret_intervalle_s = (mh_iv){300.0, 1200.0};
		p.hauteur_m = (mh_iv){3.0, 5.0};
		p.session_s = (mh_iv){14400.0, 32400.0};
		p.masque_par_h = 6.0;
		p.masque_s = (mh_iv){5.0, 40.0};
		p.reconnexion_par_h = 0.2;
		break;
	default:
		break;
	}
	return p;
}

static double pas_max(mh_scenario s)
{
	return s == MH_SC_DRONE || s == MH_SC_DRONE_AGRICOLE ? 0.2 : 0.5;
}

static const char *const PHASES[] = {"Immobile", "Marche",    "Station", "Passe",  "DemiTour",
				     "Arret",    "Route",     "Sol",     "Montee", "Croisiere",
				     "Virage",   "Retour",    "Descente", "Roulage", "Fin"};

const char *mh_sc_phase_nom(mh_sc_phase p)
{
	return (unsigned)p < sizeof PHASES / sizeof *PHASES ? PHASES[p] : "";
}

void mh_sc_evenements_free(mh_sc_evenements *e)
{
	free(e->v);
	*e = (mh_sc_evenements){0};
}

static void push_ev(mh_sc_evenements *ev, mh_sc_ev_kind k, double d)
{
	if (ev->n == ev->cap) {
		size_t c = ev->cap ? ev->cap * 2 : 8;
		mh_sc_evenement *p = realloc(ev->v, c * sizeof *p);
		if (!p) {
			ev->oom = true;
			return;
		}
		ev->v = p;
		ev->cap = c;
	}
	ev->v[ev->n++] = (mh_sc_evenement){k, d};
}

/* ------------------------------------------------------------------ Trajectoire */

static double tirer_intervalle_arret(mh_trajectoire *t)
{
	if (t->p.arret_intervalle_s.b <= 0.0)
		return INFINITY;
	return entre(&t->rng, t->p.arret_intervalle_s);
}

static bool is_route(mh_scenario s)
{
	return s == MH_SC_PIETON || s == MH_SC_VOITURE || s == MH_SC_TRAIN || s == MH_SC_BATEAU ||
	       s == MH_SC_NAVIRE;
}

static bool is_champ(mh_scenario s)
{
	return s == MH_SC_TRACTEUR || s == MH_SC_MOISSONNEUSE || s == MH_SC_PULVERISATEUR;
}

/* Passes parallèles au sol ou sur l'eau. */
static bool is_passes(mh_scenario s)
{
	return is_champ(s) || s == MH_SC_DRONE_MARIN || s == MH_SC_ENGIN;
}

/* Décollage vertical, passes, retour au point de départ. */
static bool is_drone(mh_scenario s)
{
	return s == MH_SC_DRONE || s == MH_SC_DRONE_AGRICOLE || s == MH_SC_HELICOPTERE;
}

static bool is_aerien(mh_scenario s)
{
	return is_drone(s) || s == MH_SC_AVION;
}

static void nouveau_segment(mh_trajectoire *t)
{
	mh_iv r, duree;
	double droit;
	switch (t->scenario) {
	case MH_SC_PIETON:
		r = (mh_iv){10.0, 60.0};
		duree = (mh_iv){10.0, 60.0};
		droit = 0.3;
		break;
	case MH_SC_VOITURE:
		r = (mh_iv){200.0, 1500.0};
		duree = (mh_iv){20.0, 120.0};
		droit = 0.6;
		break;
	case MH_SC_TRAIN:
		r = (mh_iv){1000.0, 5000.0};
		duree = (mh_iv){30.0, 180.0};
		droit = 0.7;
		break;
	case MH_SC_NAVIRE:
		r = (mh_iv){1000.0, 5000.0};
		duree = (mh_iv){300.0, 1800.0};
		droit = 0.8;
		break;
	default:
		r = (mh_iv){100.0, 1000.0};
		duree = (mh_iv){30.0, 300.0};
		droit = 0.5;
		break;
	}
	t->segment = entre(&t->rng, duree);
	if (mh_alea_chance(&t->rng, droit)) {
		t->courbure = 0.0;
	} else {
		double k = 1.0 / entre(&t->rng, r);
		t->courbure = mh_alea_chance(&t->rng, 0.5) ? k : -k;
	}
	if (t->phase != MH_PH_ARRET)
		t->vit_cible = entre(&t->rng, t->p.vitesse_m_s);
}

void mh_trajectoire_avec_parametres(mh_trajectoire *t, mh_scenario s, const mh_sc_parametres *pp, uint64_t graine,
				    double sol_m)
{
	mh_sc_parametres p = *pp;
	memset(t, 0, sizeof *t);
	mh_alea rng = mh_alea_new(graine);
	double session = entre(&rng, p.session_s);
	double gga = entre(&rng, p.gga_periode_s);
	double gga_periode = gga >= 1.0 ? round(gga) : fmax(gga, 0.05);
	double largeur = entre(&rng, p.espacement_m);
	double longueur = entre(&rng, p.longueur_m);
	t->scenario = s;
	t->p = p;
	t->sol = sol_m;
	t->hauteur = entre(&rng, p.hauteur_m);
	t->cap = mh_alea_f64(&rng) * 2.0 * PI;
	t->vit_cible = entre(&rng, p.vitesse_m_s);
	t->vit_verticale = entre(&rng, p.vitesse_verticale_m_s);
	t->phase = MH_PH_IMMOBILE;
	t->cap_ab = mh_alea_f64(&rng) * 2.0 * PI;
	t->largeur = largeur;
	t->longueur = longueur;
	t->nb_passes = 1;
	t->sens = 1;
	t->aller = true;
	t->rayon_zone = longueur;
	t->autonome = mh_alea_entre(&rng, 3.0, 10.0);
	t->convergence = mh_alea_entre(&rng, 10.0, 40.0);
	t->masque_qualite = 5;
	t->session = session;
	t->gga_periode = gga_periode;
	t->rng = rng;
	t->prochain_arret = tirer_intervalle_arret(t);
	switch (s) {
	case MH_SC_STATIQUE:
		t->phase = MH_PH_IMMOBILE;
		break;
	case MH_SC_PIETON:
	case MH_SC_VOITURE:
	case MH_SC_TRAIN:
	case MH_SC_BATEAU:
	case MH_SC_NAVIRE:
		t->phase = MH_PH_ROUTE;
		t->vitesse = t->vit_cible;
		nouveau_segment(t);
		break;
	case MH_SC_GEOMETRE:
		t->phase = MH_PH_STATION;
		t->reste = entre(&t->rng, p.arret_s);
		break;
	case MH_SC_TRACTEUR:
	case MH_SC_MOISSONNEUSE:
	case MH_SC_PULVERISATEUR:
	case MH_SC_DRONE_MARIN:
	case MH_SC_ENGIN: {
		double largeur_champ = s == MH_SC_ENGIN ? mh_alea_entre(&t->rng, 15.0, 60.0) : mh_alea_entre(&t->rng, 200.0, 600.0);
		int32_t np = as_i32(largeur_champ / t->largeur);
		t->nb_passes = np > 2 ? np : 2;
		t->phase = MH_PH_PASSE;
		t->vitesse = t->vit_cible;
		break;
	}
	case MH_SC_DRONE:
	case MH_SC_DRONE_AGRICOLE:
	case MH_SC_HELICOPTERE:
		t->nb_passes = as_i32(mh_alea_entre(&t->rng, 4.0, 12.0));
		t->phase = MH_PH_SOL;
		t->reste = mh_alea_entre(&t->rng, 10.0, 30.0);
		break;
	case MH_SC_AVION:
		t->phase = MH_PH_ROULAGE;
		t->reste = mh_alea_entre(&t->rng, 60.0, 180.0);
		t->virage = 0.0;
		break;
	default:
		break;
	}
}

void mh_trajectoire_new(mh_trajectoire *t, mh_scenario s, uint64_t graine, double sol_m)
{
	mh_sc_parametres p = mh_scenario_parametres(s);
	mh_trajectoire_avec_parametres(t, s, &p, graine, sol_m);
}

void mh_trajectoire_imposer_gga_hz(mh_trajectoire *t, double hz)
{
	if (hz > 0.0 && isfinite(hz))
		t->gga_periode = fmax(1.0 / hz, 0.05);
}

double mh_trajectoire_ecart_ab_m(const mh_trajectoire *t)
{
	return t->e * cos(t->cap_ab) - t->n * sin(t->cap_ab);
}

double mh_trajectoire_hauteur_sol_m(const mh_trajectoire *t)
{
	return is_aerien(t->scenario) ? t->agl : t->hauteur;
}

static uint8_t qualite(const mh_trajectoire *t)
{
	if (t->coupure > 0.0)
		return 0;
	if (t->autonome > 0.0)
		return 1;
	if (t->masque > 0.0)
		return t->masque_qualite;
	if (t->convergence > 0.0)
		return 5;
	return 4;
}

mh_sc_echantillon mh_trajectoire_echantillon(const mh_trajectoire *t)
{
	uint8_t q = qualite(t);
	uint8_t nsats;
	double hdop;
	switch (q) {
	case 0:
		nsats = 0;
		hdop = 99.9;
		break;
	case 1:
		nsats = 8;
		hdop = 1.6;
		break;
	case 5:
		nsats = 12;
		hdop = 1.0;
		break;
	default:
		nsats = 18;
		hdop = 0.7;
		break;
	}
	double alt;
	if (t->scenario == MH_SC_BATEAU)
		alt = t->sol + t->hauteur + 0.8 * sin(2.0 * PI * t->t / 7.0);
	else if (t->scenario == MH_SC_NAVIRE)
		alt = t->sol + t->hauteur + 1.0 * sin(2.0 * PI * t->t / 11.0);
	else if (t->scenario == MH_SC_DRONE_MARIN)
		alt = t->sol + t->hauteur + 0.4 * sin(2.0 * PI * t->t / 4.0);
	else if (is_aerien(t->scenario))
		alt = t->sol + t->agl;
	else
		alt = t->sol + t->hauteur;
	return (mh_sc_echantillon){.t_s = t->t,
				   .est_m = t->e,
				   .nord_m = t->n,
				   .alt_m = alt,
				   .vitesse_m_s = t->vitesse,
				   .qualite = q,
				   .nsats = nsats,
				   .hdop = hdop};
}

void mh_trajectoire_position(const mh_trajectoire *t, double lat0, double lon0, double *lat, double *lon)
{
	double la = lat0 + t->n / 111195.0;
	double c = fmax(fabs(cos(lat0 * RADS_PER_DEG)), 0.01);
	double lo = lon0 + t->e / (111195.0 * c);
	la = clampd(la, -89.9, 89.9);
	double r = fmod(lo + 180.0, 360.0);
	if (r < 0.0)
		r += 360.0;
	*lat = la;
	*lon = r - 180.0;
}

/* ----- Géomètre */

static void choisir_point(mh_trajectoire *t)
{
	double dist = entre(&t->rng, t->p.espacement_m);
	double a = mh_alea_f64(&t->rng) * 2.0 * PI;
	double ce = t->e + dist * sin(a), cn = t->n + dist * cos(a);
	if (sqrt(ce * ce + cn * cn) > t->rayon_zone) {
		double r = fmax(sqrt(t->e * t->e + t->n * t->n), 1e-9);
		double d = fmin(dist, r);
		ce = t->e - t->e / r * d;
		cn = t->n - t->n / r * d;
	}
	t->cible_e = ce;
	t->cible_n = cn;
}

static void mouvement_geometre(mh_trajectoire *t, double dt)
{
	if (t->phase == MH_PH_STATION) {
		t->vitesse = 0.0;
		t->reste -= dt;
		if (t->reste <= 0.0) {
			choisir_point(t);
			t->phase = MH_PH_MARCHE;
		}
		return;
	}
	t->vitesse = t->vit_cible;
	double de = t->cible_e - t->e, dn = t->cible_n - t->n;
	double d = sqrt(de * de + dn * dn);
	double pas = t->vitesse * dt;
	if (d <= pas) {
		t->e = t->cible_e;
		t->n = t->cible_n;
		t->phase = MH_PH_STATION;
		t->reste = entre(&t->rng, t->p.arret_s);
		t->compteurs.arrets++;
		if (mh_alea_chance(&t->rng, 0.3)) {
			static const double CANNES[4] = {1.5, 1.8, 2.0, 2.5};
			double x = mh_alea_f64(&t->rng) * 4.0;
			size_t i = x >= 4.0 ? 3 : (size_t)x;
			t->hauteur = CANNES[i > 3 ? 3 : i];
			t->compteurs.changements_canne++;
		}
	} else {
		t->e += de / d * pas;
		t->n += dn / d * pas;
		t->cap = atan2(de, dn);
	}
}

/* ----- Route */

static void mouvement_route(mh_trajectoire *t, double dt)
{
	if (t->phase == MH_PH_ARRET) {
		t->vitesse = 0.0;
		t->reste -= dt;
		if (t->reste <= 0.0) {
			t->phase = MH_PH_ROUTE;
			t->prochain_arret = tirer_intervalle_arret(t);
		}
		return;
	}
	double accel = t->scenario == MH_SC_PIETON ? 10.0
		       : t->scenario == MH_SC_VOITURE ? 1.5
		       : t->scenario == MH_SC_TRAIN   ? 0.5
		       : t->scenario == MH_SC_NAVIRE  ? 0.05
						      : 0.3;
	double dv = clampd(t->vit_cible - t->vitesse, -accel * dt, accel * dt);
	t->vitesse = clampd(t->vitesse + dv, 0.0, t->p.vitesse_m_s.b);
	t->cap += t->courbure * t->vitesse * dt;
	if (t->scenario == MH_SC_PIETON) {
		double r = sqrt(t->e * t->e + t->n * t->n);
		if (r > t->rayon_zone)
			t->cap = atan2(-t->e, -t->n);
	}
	t->e += t->vitesse * dt * sin(t->cap);
	t->n += t->vitesse * dt * cos(t->cap);
	t->segment -= dt;
	if (t->segment <= 0.0)
		nouveau_segment(t);
	t->travail += dt;
	if (t->travail >= t->prochain_arret) {
		t->travail = 0.0;
		t->phase = MH_PH_ARRET;
		t->reste = entre(&t->rng, t->p.arret_s);
		t->compteurs.arrets++;
	}
}

/* ----- Champ */

static void point_champ(const mh_trajectoire *t, double *u, double *v)
{
	double v_k = (double)t->passe * t->largeur;
	if (t->phase == MH_PH_DEMI_TOUR) {
		double r = t->largeur / 2.0;
		double u_fin = t->aller ? t->longueur : 0.0, du = t->aller ? 1.0 : -1.0;
		double sens = (double)t->sens;
		*u = u_fin + du * r * sin(t->phi);
		*v = v_k + sens * r - sens * r * cos(t->phi);
	} else {
		*u = t->aller ? t->s : t->longueur - t->s;
		*v = v_k;
	}
}

static void placer_champ(mh_trajectoire *t)
{
	double u, v;
	point_champ(t, &u, &v);
	double s = sin(t->cap_ab), c = cos(t->cap_ab);
	t->e = u * s + v * c;
	t->n = u * c - v * s;
}

static bool avancer_passes(mh_trajectoire *t, double dt, double vitesse_virage)
{
	bool fin_passe = false;
	if (t->phase == MH_PH_DEMI_TOUR) {
		t->vitesse = vitesse_virage;
		double r = fmax(t->largeur / 2.0, 0.1);
		t->phi += t->vitesse * dt / r;
		if (t->phi >= PI) {
			t->phi = 0.0;
			t->passe += t->sens;
			t->aller = !t->aller;
			t->s = 0.0;
			t->phase = MH_PH_PASSE;
		}
	} else {
		t->vitesse = t->vit_cible;
		t->s += t->vitesse * dt;
		if (t->s >= t->longueur) {
			t->s = t->longueur;
			fin_passe = true;
			int32_t suivante = t->passe + t->sens;
			if (suivante < 0 || suivante >= t->nb_passes)
				t->sens = -t->sens;
			t->phase = MH_PH_DEMI_TOUR;
			t->phi = 0.0;
			t->compteurs.demi_tours++;
		}
	}
	placer_champ(t);
	return fin_passe;
}

static void mouvement_champ(mh_trajectoire *t, double dt)
{
	if (t->phase == MH_PH_ARRET) {
		t->vitesse = 0.0;
		t->reste -= dt;
		if (t->reste <= 0.0) {
			t->phase = MH_PH_PASSE;
			t->prochain_arret = tirer_intervalle_arret(t);
		}
		return;
	}
	double v_virage = fmin(t->vit_cible, 1.5);
	(void)avancer_passes(t, dt, v_virage);
	if (t->phase == MH_PH_PASSE) {
		t->travail += dt;
		if (t->travail >= t->prochain_arret) {
			t->travail = 0.0;
			t->phase = MH_PH_ARRET;
			t->vitesse = 0.0;
			t->reste = entre(&t->rng, t->p.arret_s);
			t->compteurs.arrets++;
		}
	}
}

/* ----- Drone */

static void mouvement_drone(mh_trajectoire *t, double dt)
{
	double cible_agl = t->hauteur;
	switch (t->phase) {
	case MH_PH_SOL:
		t->vitesse = 0.0;
		t->reste -= dt;
		if (t->reste <= 0.0)
			t->phase = MH_PH_MONTEE;
		break;
	case MH_PH_MONTEE:
		t->vitesse = 0.0;
		t->agl = fmin(t->agl + t->vit_verticale * dt, cible_agl);
		if (t->agl >= cible_agl) {
			t->phase = MH_PH_PASSE;
			t->s = 0.0;
		}
		break;
	case MH_PH_PASSE:
	case MH_PH_DEMI_TOUR: {
		double retour = sqrt(t->e * t->e + t->n * t->n) / t->vit_cible + t->agl / fmax(t->vit_verticale, 0.5) + 60.0;
		if (t->t + retour >= t->session) {
			t->phase = MH_PH_RETOUR;
			return;
		}
		double v = t->vit_cible * 0.5;
		(void)avancer_passes(t, dt, v);
		break;
	}
	case MH_PH_RETOUR: {
		t->vitesse = t->vit_cible;
		double d = sqrt(t->e * t->e + t->n * t->n);
		double pas = t->vitesse * dt;
		if (d <= pas) {
			t->e = 0.0;
			t->n = 0.0;
			t->vitesse = 0.0;
			t->phase = MH_PH_DESCENTE;
		} else {
			t->e -= t->e / d * pas;
			t->n -= t->n / d * pas;
		}
		break;
	}
	case MH_PH_DESCENTE:
		t->vitesse = 0.0;
		t->agl = fmax(t->agl - fmin(t->vit_verticale, 3.0) * dt, 0.0);
		if (t->agl <= 0.0)
			t->phase = MH_PH_FIN;
		break;
	default:
		t->vitesse = 0.0;
		break;
	}
}

/* ----- Avion */

static void mouvement_avion(mh_trajectoire *t, double dt)
{
	double descente = t->agl / fmax(t->vit_verticale, 0.5) + 300.0;
	if ((t->phase == MH_PH_MONTEE || t->phase == MH_PH_CROISIERE || t->phase == MH_PH_VIRAGE) &&
	    t->t + descente >= t->session)
		t->phase = MH_PH_DESCENTE;
	switch (t->phase) {
	case MH_PH_ROULAGE:
		t->vitesse = 5.0;
		t->reste -= dt;
		if (t->reste <= 0.0) {
			t->phase = MH_PH_MONTEE;
			t->vitesse = 30.0;
		}
		break;
	case MH_PH_MONTEE:
		t->vitesse = fmin(t->vitesse + 2.0 * dt, t->vit_cible);
		t->agl = fmin(t->agl + t->vit_verticale * dt, t->hauteur);
		if (t->agl >= t->hauteur)
			t->phase = MH_PH_CROISIERE;
		break;
	case MH_PH_CROISIERE:
		t->vitesse = fmin(t->vitesse + 2.0 * dt, t->vit_cible);
		if (t->branche >= t->longueur) {
			t->branche = 0.0;
			t->longueur = entre(&t->rng, t->p.longueur_m);
			double a = mh_alea_entre(&t->rng, 60.0 * RADS_PER_DEG, 150.0 * RADS_PER_DEG);
			t->virage = mh_alea_chance(&t->rng, 0.5) ? a : -a;
			t->phase = MH_PH_VIRAGE;
		}
		break;
	case MH_PH_VIRAGE: {
		double taux = 3.0 * RADS_PER_DEG * dt;
		double d = clampd(t->virage, -taux, taux);
		t->cap += d;
		t->virage -= d;
		if (fabs(t->virage) < 1e-9)
			t->phase = MH_PH_CROISIERE;
		break;
	}
	case MH_PH_DESCENTE:
		t->agl = fmax(t->agl - t->vit_verticale * dt, 0.0);
		if (t->agl <= 0.0) {
			t->vitesse = fmax(t->vitesse - 3.0 * dt, 0.0);
			if (t->vitesse <= 0.0)
				t->phase = MH_PH_FIN;
		}
		break;
	default:
		t->vitesse = 0.0;
		break;
	}
	double pas = t->vitesse * dt;
	t->e += pas * sin(t->cap);
	t->n += pas * cos(t->cap);
	t->branche += pas;
}

static void mouvement(mh_trajectoire *t, double dt)
{
	if (t->scenario == MH_SC_STATIQUE)
		return;
	if (t->scenario == MH_SC_GEOMETRE)
		mouvement_geometre(t, dt);
	else if (is_route(t->scenario))
		mouvement_route(t, dt);
	else if (is_passes(t->scenario))
		mouvement_champ(t, dt);
	else if (is_drone(t->scenario))
		mouvement_drone(t, dt);
	else if (t->scenario == MH_SC_AVION)
		mouvement_avion(t, dt);
}

static void qualite_pas(mh_trajectoire *t, double dt, mh_sc_evenements *ev)
{
	bool au_sol = t->phase == MH_PH_SOL || t->phase == MH_PH_FIN;
	if (t->coupure > 0.0) {
		t->coupure -= dt;
		if (t->coupure <= 0.0) {
			t->coupure = 0.0;
			t->autonome = mh_alea_entre(&t->rng, 1.0, 3.0);
			t->convergence = mh_alea_entre(&t->rng, 5.0, 20.0);
		}
		return;
	}
	t->autonome = fmax(t->autonome - dt, 0.0);
	if (t->autonome <= 0.0 && t->masque <= 0.0)
		t->convergence = fmax(t->convergence - dt, 0.0);
	if (t->masque > 0.0) {
		t->masque -= dt;
		if (t->masque <= 0.0) {
			t->masque = 0.0;
			t->convergence = mh_alea_entre(&t->rng, 5.0, 30.0);
		}
	}
	if (au_sol)
		return;
	if (mh_alea_evenement(&t->rng, t->p.coupure_par_h, dt)) {
		t->coupure = fmax(entre(&t->rng, t->p.coupure_s), dt);
		t->masque = 0.0;
		t->compteurs.coupures++;
		if (mh_alea_chance(&t->rng, t->p.coupure_reseau_proba)) {
			t->compteurs.coupures_reseau++;
			push_ev(ev, MH_EV_COUPURE_RESEAU, t->coupure);
		}
		return;
	}
	double taux;
	if (t->phase == MH_PH_PASSE && is_champ(t->scenario)) {
		bool pres_haie = t->s < 30.0 || t->s > t->longueur - 30.0;
		taux = pres_haie ? t->p.masque_par_h * fmax(t->longueur / 60.0, 1.0) : 0.0;
	} else {
		taux = t->p.masque_par_h;
	}
	if (t->masque <= 0.0 && mh_alea_evenement(&t->rng, taux, dt)) {
		t->masque = fmax(entre(&t->rng, t->p.masque_s), dt);
		t->masque_qualite = mh_alea_chance(&t->rng, 0.3) ? 1 : 5;
		t->compteurs.masques++;
	}
}

static void pas(mh_trajectoire *t, double dt, mh_sc_evenements *ev)
{
	t->t += dt;
	double e0 = t->e, n0 = t->n;
	mouvement(t, dt);
	double de = t->e - e0, dn = t->n - n0;
	t->compteurs.distance_m += sqrt(de * de + dn * dn);
	qualite_pas(t, dt, ev);
	if (mh_alea_evenement(&t->rng, t->p.reconnexion_par_h, dt) && t->coupure <= 0.0) {
		t->compteurs.reconnexions++;
		push_ev(ev, MH_EV_RECONNEXION, 0.0);
	}
	bool fin = is_aerien(t->scenario)
			   ? t->phase == MH_PH_FIN || t->t >= t->session + 1800.0
			   : t->t >= t->session;
	if (fin) {
		t->fini = true;
		t->phase = MH_PH_FIN;
		t->vitesse = 0.0;
		push_ev(ev, MH_EV_FIN_SESSION, 0.0);
	}
}

void mh_trajectoire_avancer(mh_trajectoire *t, double dt, mh_sc_evenements *ev)
{
	if (!isfinite(dt) || dt <= 0.0)
		return;
	double h = pas_max(t->scenario);
	t->en_attente += dt;
	while (t->en_attente >= h - 1e-9) {
		t->en_attente -= h;
		if (t->fini)
			t->t += h;
		else
			pas(t, h, ev);
	}
}

void mh_trajectoire_avancer_jusqu_a(mh_trajectoire *t, double cible, mh_sc_evenements *ev)
{
	mh_trajectoire_avancer(t, cible - t->t - t->en_attente, ev);
}
