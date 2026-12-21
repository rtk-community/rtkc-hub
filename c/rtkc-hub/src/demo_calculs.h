/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * CALCULS GNSS FICTIFS du mode démonstration (demo.h), PROPRES AU HUB C. Quand le mode démonstration
 * se montre, Vigie (Réseau › Calculs GNSS) montre :
 *   - « Sources SSR » : des flux de corrections d'orbites et d'horloges inventés (IGS SSR et RTCM SSR),
 *     leur âge, les satellites couverts par constellation, le débit, l'historique des écarts au
 *     combiné, et des alertes plausibles (trou d'un flux de secours, corrections en retard) ;
 *   - « Ginan, SSR régional » : un Ginan inventé « en marche » et des calculs PPP inventés pour
 *     quelques bases fictives (convergence de la position dans le temps, précision, état des
 *     ambiguïtés, résidus, écart à la position déclarée de la base).
 *
 * Partie pure (ni base de données, ni réseau, ni horloge, ni fichier) : rien n'appelle Ginan ni
 * gnss-ssr, rien n'est téléchargé (IGS, BKG, CNES…), aucun flux réel n'est lu, rien n'est écrit dans
 * la configuration, le caster ou la sourcetable. Les réponses ont la forme de GET /api/v1/ssr,
 * GET /api/v1/ssr/history et GET /api/v1/ppp, pour que les pages les affichent avec le même code ;
 * chaque objet inventé porte « "demo": true ».
 *
 * Déterministe : tout se calcule à partir de l'heure t et d'une graine fixe (MH_DEMO_CALC_GRAINE) ;
 * même graine et même heure donnent toujours le même document, et l'heure qui avance fait vivre la page
 * (âges, compteurs, convergence qui reprend périodiquement, trous et retards qui vont et viennent).
 */
#ifndef MH_DEMO_CALCULS_H
#define MH_DEMO_CALCULS_H

#include <stdint.h>

#include <jansson.h>

#include "compat.h"

#define MH_DEMO_CALC_GRAINE 0xC0FFEE5512D3A0ULL
/* Sources SSR fictives : 4 fournisseurs SSR, Ginan, un flux d'éphémérides. */
#define MH_DEMO_SSR_NB_SOURCES 6
/* Bases fictives suivies en PPP. */
#define MH_DEMO_PPP_NB 8
/* Historique des écarts : 24 h, pas de 10 min. */
#define MH_DEMO_SSR_PAS_S 600
/* Trou du flux de secours (source D) : 25 min toutes les 2 h (assez pour couper la courbe au pas de 10 min). Retard de la source C : 10 min toutes les 90 min. */
#define MH_DEMO_TROU_PERIODE_S 7200
#define MH_DEMO_TROU_DEBUT_S 2700
#define MH_DEMO_TROU_DUREE_S 1500
#define MH_DEMO_RETARD_PERIODE_S 5400
#define MH_DEMO_RETARD_DEBUT_S 1200
#define MH_DEMO_RETARD_DUREE_S 600
/* Âge d'horloge au-delà duquel une correction est dite en retard (s). */
#define MH_DEMO_RETARD_SEUIL_S 15
/* Courbe de convergence : 2 h, un point par minute. */
#define MH_DEMO_CONV_DUREE_S 7200
#define MH_DEMO_CONV_PAS_S 60

/* État PPP fictif d'une base suivie à l'instant t. */
typedef struct {
	int base;                  /* indice dans mh_demo_bases */
	bool flux;                 /* faux : flux de la base absent (base muette) */
	bool reference;            /* position de référence déclarée */
	int64_t debut;             /* début du calcul en cours (s Unix) */
	double ecoule;             /* secondes depuis le début du calcul */
	const char *status;        /* « converging », « float », « fixed », « down » */
	bool fixe;                 /* ambiguïtés fixées */
	double ratio;              /* test du rapport */
	int amb_fixees, amb_total; /* ambiguïtés fixées / estimées */
	double de, dn, du;         /* écart à la position déclarée (m) */
	double sig_e, sig_n, sig_u;
	int n_sat;
	double rms_code, rms_phase; /* résidus (m) */
	double ssr_age_s;
} mh_demo_ppp;

/* Vrai si la source D (secours) est dans un trou à l'instant t ; *debut reçoit le début du trou. */
bool mh_demo_ssr_trou(int64_t t, int64_t *debut);
/* Vrai si la source C est en retard à l'instant t ; *debut reçoit le début du retard. */
bool mh_demo_ssr_retard(int64_t t, int64_t *debut);
/* Écarts au combiné (m : radial, tangentiel, normal, horloge) de la source k au pas qui commence à tau. */
void mh_demo_ssr_ecarts(int k, int64_t tau, double out[4]);
/* État PPP de la base suivie k (0 ≤ k < MH_DEMO_PPP_NB) à l'instant t. */
void mh_demo_ppp_a(int k, int64_t t, mh_demo_ppp *p);

/* Vue de Réseau › Calculs GNSS › Sources SSR (GET /api/v1/demo/ssr) : {active, demo, ssr (forme de
 * GET /api/v1/ssr), history (forme de GET /api/v1/ssr/history?hours=24), streams, alerts}.
 * 0, ou -1 (mémoire). */
NODISCARD int mh_demo_ssr_vue(json_t **out, int64_t t);
/* Vue de Réseau › Calculs GNSS › Ginan (GET /api/v1/demo/ginan) : {active, demo, ssr, ppp (forme de
 * GET /api/v1/ppp), bases, resources, convergence}. 0, ou -1 (mémoire). */
NODISCARD int mh_demo_ginan_vue(json_t **out, int64_t t);

#endif
