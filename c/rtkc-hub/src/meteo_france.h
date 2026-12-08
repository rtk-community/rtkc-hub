/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Module Météo-France du socle des sources météo (meteo_sources.h) : observations des stations au sol
 * (API « paquet d'observations »). PROPRE AU HUB C. Note : docs/guides/meteo-france.md.
 *
 * Partie PURE (sans réseau ni base) : lit la réponse qui contient TOUTES les stations, choisit la
 * station voisine d'une cellule dont la pression n'est pas nulle, rend les valeurs. Essais :
 * tests/test_meteo_france.c ; fuzz : fuzz/fuzz_meteo_france.c.
 */
#ifndef MH_METEO_FRANCE_H
#define MH_METEO_FRANCE_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#include "meteo_sources.h"

/* Réglages du choix de la station (valeurs par défaut non mesurées : à fixer par un protocole). */
#define MH_MF_DIST_DEFAUT_KM 30.0
#define MH_MF_DIST_MIN_KM 1.0
#define MH_MF_DIST_MAX_KM 200.0
#define MH_MF_ALT_DEFAUT_M 200.0 /* écart d'altitude station / base, si la hauteur de la base est connue */
#define MH_MF_ALT_MIN_M 1.0
#define MH_MF_ALT_MAX_M 3000.0
#define MH_MF_AGE_DEFAUT_S (3 * 3600)
#define MH_MF_AGE_MIN_S 600
#define MH_MF_AGE_MAX_S 86400
/* Retard de publication supposé (non vérifié) : la date demandée est « maintenant moins 12 minutes »,
 * arrondie à un multiple de 6 minutes (prévu pour l'accolade {date6} du socle). */
#define MH_MF_DATE_RETARD_S 720
#define MH_MF_ENREG_MAX 200000u /* enregistrements lus au plus dans une réponse */

typedef struct {
	double dist_max_km;      /* distance cellule / station au plus */
	double ecart_alt_max_m;  /* écart d'altitude station / base au plus (si les deux sont connues) */
	int64_t age_max_s;       /* âge de l'observation au plus */
} mh_mf_params;

void mh_mf_params_defaut(mh_mf_params *p);
NODISCARD bool mh_mf_params_ok(const mh_mf_params *p);
/* Réglages utilisés par le module quand le socle l'appelle (défaut ci-dessus). Faux : hors bornes,
 * rien n'est changé. Sûr entre fils. */
NODISCARD bool mh_mf_params_poser(const mh_mf_params *p);
void mh_mf_params_lire(mh_mf_params *p);

/* La station choisie et la qualité de ce choix (jamais inscrite dans les valeurs). */
typedef struct {
	char station[16];     /* identifiant lu dans la réponse (chiffres et lettres), vide si absent */
	double dist_km;       /* distance du centre de la cellule */
	bool a_alt;
	double alt_m;         /* altitude de la station, si la réponse la donne */
	double ecart_alt_m;   /* station moins base ; NAN si l'une des deux hauteurs est inconnue */
	int64_t t_valid;
	int64_t age_s;
	unsigned n_enreg;       /* enregistrements lus */
	unsigned n_invalides;   /* enregistrements illisibles ou hors bornes, écartés */
	unsigned n_loin;        /* au-delà de la distance permise */
	unsigned n_sans_pression; /* proches mais sans pression : on passe à la suivante */
	unsigned n_vieilles;    /* proches mais trop anciennes */
	unsigned n_alt;         /* proches mais d'altitude trop différente */
} mh_mf_choix;

/* Analyse la réponse (JSON : tableau d'objets ; ou CSV à en-tête, séparateur « ; » ou « , ») pour la
 * cellule `c`. `h_base_m` : hauteur de la base, NAN si inconnue (aucun contrôle d'altitude alors).
 * OK : `obs` et `ch` remplis. SANS_DONNEE : réponse lisible mais aucune station utilisable (liste
 * vide, aucune station proche avec une pression). REJETEE : illisible. Pression en Pa et température en
 * K à l'entrée (hPa et °C en sortie) ; une valeur nulle ou absente reste absente, rien n'est inventé ni
 * corrigé : une valeur hors bornes écarte la station (pression) ou la grandeur (température, humidité). */
mh_meteo_an mh_mf_analyser(const char *corps, size_t n, int64_t maintenant, const mh_meteo_cellule *c,
			   const mh_mf_params *p, double h_base_m, mh_meteo_obs *obs, mh_mf_choix *ch, char *err,
			   size_t el);

/* Forme que le socle doit appeler (champ `analyser_cellule` à ajouter à mh_meteo_module, voir
 * docs/guides/meteo-france.md) : réglages du module, hauteur de base inconnue. */
mh_meteo_an mh_meteo_france_analyser_cellule(const char *corps, size_t n, int64_t maintenant,
					     const mh_meteo_cellule *c, mh_meteo_obs *obs, char *err, size_t el);

#endif
