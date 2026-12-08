/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Mouvement des bases, PROPRE AU HUB C (décision D7 du propriétaire du 16/12/2026, « coder le
 * manque » ; protocole gelé docs/hub-c/mouvement-bases-protocole.md, AGENTS.md § 4 ter).
 *
 * Cœur pur (sans base de données ni réseau, fuzzé par fuzz/fuzz_mouvement.c) :
 *   - vitesse horizontale d'une base d'après ses positions journalières (médianes ECEF du jour),
 *     par moindres carrés avec rejet des valeurs aberrantes (5 × 1,4826 × MAD), et son incertitude
 *     (facteur 3 de bruit corrélé, biais saisonnier exact) ;
 *   - comparaison principale à la médiane d'au moins 3 voisines mesurables à moins de 150 km ;
 *   - comparaison à la plaque (ITRF2014-PMM, Altamimi et al. 2017) faute de voisines, et pour
 *     l'information « comme la plaque ».
 * Les seuils sont ceux du protocole de mesure.
 */
#ifndef MH_MOUVEMENT_H
#define MH_MOUVEMENT_H

#include <stddef.h>

#include "compat.h"

/* Seuils gelés (protocole § 4). */
#define MH_MV_LIGNES_JOUR_MIN 12     /* lignes de base_ppp pour qu'un jour compte */
#define MH_MV_DUREE_MIN_J 120.0      /* durée mesurée minimale (jours) */
#define MH_MV_JOURS_MIN 60           /* jours gardés minimum */
#define MH_MV_VOISINES_KM 150.0      /* rayon des voisines */
#define MH_MV_VOISINES_MIN 3         /* voisines mesurables minimum */
#define MH_MV_K_BRUIT 3.0            /* facteur du bruit corrélé sur σ des moindres carrés */
#define MH_MV_A_PLAQUE_MM 2.0        /* amplitude annuelle horizontale, comparaison à la plaque */
#define MH_MV_A_VOISINES_MM 1.0      /* part non commune, comparaison aux voisines */
#define MH_MV_SIGMA_MODELE 1.0       /* incertitude du modèle de plaque (mm/an, par composante) */
#define MH_MV_SEUIL_SIGMA 3.0        /* « bouge autrement » : Δ > 3 σ … */
#define MH_MV_SEUIL_MM_AN 5.0        /* … et Δ > 5 mm/an */
#define MH_MV_SIGMA_MAX 10.0         /* au-delà, « imprécis » (mm/an) */
#define MH_MV_VOISINE_SIGMA_MAX 10.0 /* 3 σ_MCO maximum d'une voisine (mm/an, par composante) */
#define MH_MV_MAD_K 5.0              /* rejet : 5 × 1,4826 × MAD */
#define MH_MV_MAD_PLANCHER_MM 1.0
#define MH_MV_ITER_MAX 5

/* Point journalier : jour (jours depuis une origine quelconque, fractions permises) et position
 * ECEF médiane du jour (m). */
typedef struct {
	double jour;
	double x, y, z;
} mh_mv_point;

/* Vitesse estimée d'une base. */
typedef struct {
	bool estimee;          /* vrai si la pente a pu être calculée (raison nulle) */
	const char *raison;    /* aucune_position, dates_egales, historique_court, trop_peu_de_jours */
	double pos[3];         /* position médiane ECEF (m) */
	double lat, lon;       /* degrés, de la position médiane */
	double ve, vn;         /* mm/an */
	double sig_e, sig_n;   /* σ des moindres carrés de chaque composante (mm/an), sans facteur */
	double duree_j;        /* premier au dernier jour gardé (jours) */
	double premier, dernier; /* jours du premier et du dernier point gardé */
	int jours;             /* points gardés */
	int ecartes;           /* points écartés comme aberrants */
	double v_ecef[3];      /* vitesse horizontale en ECEF (mm/an) */
} mh_mv_vitesse;

/* Estime la vitesse d'après n points (dans n'importe quel ordre). Points non finis ou hors de
 * 6 300 à 6 400 km du centre : ignorés. Rend 0, -1 si la mémoire manque. `estimee` est vrai dès
 * qu'une pente existe (au moins 3 points, dates différentes) ; `raison` est alors nulle si les
 * seuils de durée et de jours sont tenus, sinon historique_court ou trop_peu_de_jours (la pente
 * reste rendue, pour information). */
NODISCARD int mh_mv_estimer(const mh_mv_point *p, size_t n, mh_mv_vitesse *out);

/* Vrai si la vitesse tient les seuils de durée et de jours (§ 4). */
bool mh_mv_mesurable(const mh_mv_vitesse *v);

/* Biais de pente (mm/an) d'un signal annuel d'amplitude a_mm sur une durée de t_ans années, en
 * moyenne quadratique sur sa phase (pente des moindres carrés d'une sinusoïde d'un an sur [0, T]). */
double mh_mv_biais_saison(double t_ans, double a_mm);

/* Plaques du modèle ITRF2014-PMM. */
enum { MH_MV_PLAQUES = 11 };
extern const char *const mh_mv_plaques[MH_MV_PLAQUES];

/* Plaque d'un pays (code ISO 3166-1 alpha-3 des fonds de carte) au point (lat, lon), d'après la
 * table fermée des pays à l'intérieur stable d'une plaque ; -1 sinon. */
int mh_mv_plaque_pays(const char *iso3, double lat, double lon);

/* Vitesse de la plaque k (V = ω × X, ITRF2014-PMM sans ORB) au point ECEF pos, en Est et Nord
 * (mm/an). Faux si k ou pos est invalide. */
bool mh_mv_vitesse_plaque(int k, const double pos[3], double *ve, double *vn);

typedef enum { MH_MV_NON_MESURE, MH_MV_COMME, MH_MV_AUTREMENT } mh_mv_etat;

/* Verdict d'une comparaison. */
typedef struct {
	mh_mv_etat etat;
	const char *raison; /* si non mesuré : imprecis */
	double de, dn;      /* différence base − référence (mm/an) */
	double ecart;       /* norme horizontale de la différence (mm/an) */
	double sigma;       /* √((σ_E² + σ_N²)/2) (mm/an) */
	double ref_e, ref_n; /* vitesse de référence (mm/an) */
} mh_mv_verdict;

/* Une base pour l'évaluation d'ensemble. */
typedef struct {
	/* entrées */
	bool mobile;     /* situation « mobile » (navire) */
	int plaque;      /* indice de plaque, ou -1 */
	mh_mv_vitesse v; /* rempli par mh_mv_estimer */
	/* sorties de mh_mv_evaluer */
	mh_mv_etat etat;
	const char *raison;      /* si non mesuré */
	const char *comparaison; /* "voisines", "plaque" ou nul */
	int voisines;            /* voisines mesurables à moins de 150 km */
	mh_mv_verdict principal; /* comparaison retenue */
	bool a_plaque;           /* verdict de plaque calculé */
	mh_mv_verdict plaque_v;  /* verdict de plaque, pour l'information */
} mh_mv_base;

/* Compare la vitesse v à une référence (ref_e, ref_n) d'incertitude (sr_e, sr_n), avec le biais
 * saisonnier d'amplitude a_mm (protocole § 3 et § 4). */
void mh_mv_comparer(const mh_mv_vitesse *v, double ref_e, double ref_n, double sr_e, double sr_n, double a_mm,
		    mh_mv_verdict *out);

/* Évalue toutes les bases (voisines, plaque, verdict). Rend 0, -1 si la mémoire manque. */
NODISCARD int mh_mv_evaluer(mh_mv_base *b, size_t n);

/* Texte de l'état : "comme", "autrement", "non_mesure". */
const char *mh_mv_etat_texte(mh_mv_etat e);

#endif
