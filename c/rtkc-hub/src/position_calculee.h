/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Position calculée par la Station, PROPRE AU HUB C (contrat
 * docs/contrat-api/24-position-calculee.md) : lecture du corps envoyé, seuils de la surveillance,
 * jugement des écarts avec les voisines. Fonctions pures (essayées, fuzzées) ; les routes et la
 * base de données sont dans routes_position_calculee.c.
 */
#ifndef MH_POSITION_CALCULEE_H
#define MH_POSITION_CALCULEE_H

#include <stddef.h>

#include <jansson.h>

#include "compat.h"

enum {
	MH_PC_CORPS_MAX = 16384, /* corps de la Station (octets) */
	MH_PC_PAR_JOUR = 6,      /* envois par jour et par base */
	MH_PC_JOURS_GARDES = 400,
	MH_PC_VOISINES_MAX = 32
};

typedef enum {
	MH_PC_OK = 0,
	MH_PC_E_TROP_GROS, /* 413 payload_too_large */
	MH_PC_E_JSON,      /* 400 invalid_json */
	MH_PC_E_CHAMPS,    /* 422 payload_fields : champ inconnu ou absent */
	MH_PC_E_VALEUR,    /* 422 invalid_value */
	MH_PC_E_IDENTITE,  /* 403 payload_identity */
} mh_pc_err;

/* Lit le corps envoyé par la Station dont le jeton vaut pour la base `mp`. En cas de succès, *v
 * reçoit l'objet vérifié (à rendre avec json_decref) ; `champ` reçoit le nom du champ en cause
 * (64 octets au plus). */
NODISCARD mh_pc_err mh_pc_lire(const char *corps, size_t n, const char *mp, json_t **v, char champ[65]);
const char *mh_pc_code(mh_pc_err e);
int mh_pc_statut(mh_pc_err e);

/* Seuils (fichier de la surveillance). Rien n'est éprouvé tant que le fichier ne le dit pas. */
typedef struct {
	bool eprouve;           /* contrôle par les voisines : « agrees » et « disagrees » permis */
	bool mouvement_eprouve; /* « moved_suspected » de la Station peut ouvrir une alerte */
	double jusqu_a_km;      /* au-delà, une voisine ne juge pas */
	double plan_m, haut_m;  /* écart admis */
	int voisines_min;       /* voisines d'accord entre elles pour un verdict */
} mh_pc_seuils;

/* Fichier absent (v nul), illisible ou incomplet : valeurs par défaut, rien d'éprouvé. */
mh_pc_seuils mh_pc_seuils_lire(const json_t *v);

typedef enum { MH_PC_MESURE, MH_PC_ACCORD, MH_PC_DESACCORD } mh_pc_verdict;

/* Juge `n` écarts (n ≥ 1, MH_PC_VOISINES_MAX au plus), un par voisine : plan et hauteur en mètres.
 * `plan` et `haut` reçoivent les médianes. Accord ou désaccord seulement si les seuils sont
 * éprouvés et qu'au moins voisines_min voisines le disent chacune. */
mh_pc_verdict mh_pc_juger(const mh_pc_seuils *s, const double ecart_plan[], const double ecart_haut[], size_t n,
			  double *plan, double *haut);

#endif
