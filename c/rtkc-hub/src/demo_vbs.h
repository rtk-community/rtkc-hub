/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * VBS FICTIF du mode démonstration (demo.h), PROPRE AU HUB C. Quand le mode démonstration se montre,
 * Vigie (Réseau › VBS) montre un VBS inventé, « allumé », autour des bases fictives : couverture en
 * tuiles hexagonales, quelques sondes, les bases retenues, quelques rovers servis, et une décision
 * inventée pour une position.
 *
 * Partie pure (ni base de données, ni réseau, ni horloge, ni fichier) : le VBS fictif n'appelle
 * JAMAIS vbsd, n'écrit rien dans ses fichiers (/etc/vbs), ni dans la configuration du caster, ni dans
 * la sourcetable. Tout est déterministe : une même position donne toujours la même décision.
 *
 * Règle inventée, à l'image de celle de vbsd (trois classes, comme le caster les sert) :
 *   - aucune base à moins de MH_DEMO_VBS_HORS_KM : hors couverture (R0, « no bases ») ;
 *   - base la plus proche à moins de MH_DEMO_VBS_DIRECT_KM : le RTK direct gagne (R1, base la plus proche) ;
 *   - moins de 3 bases utilisables à moins de MH_DEMO_VBS_GRAPPE_KM : densité insuffisante (R0) ;
 *   - position hors de l'enveloppe de ces bases : R5 (base la plus proche) ;
 *   - sinon station virtuelle : R2 (grappe homogène), R3 (tout-F9P) ou R4 (mixte) selon les récepteurs.
 * Bases utilisables : celles qui diffusent (une base muette n'entre dans aucune grappe) et dont les
 * coordonnées sont « de confiance » (la base dégradée DEMO04 ne l'est pas).
 */
#ifndef MH_DEMO_VBS_H
#define MH_DEMO_VBS_H

#include <stdint.h>

#include <jansson.h>

#include "compat.h"

/* Plus grand que le rayon d'une tuile : la tuile qui contient une base est toujours « RTK direct ». */
#define MH_DEMO_VBS_DIRECT_KM 12.0
#define MH_DEMO_VBS_HORS_KM 120.0
/* Tuiles calculées jusqu'à cette distance de la base la plus proche (au-delà de MH_DEMO_VBS_HORS_KM :
 * une bande « hors couverture », comme le bord de la zone d'un vrai VBS). */
#define MH_DEMO_VBS_BORD_KM 140.0
#define MH_DEMO_VBS_GRAPPE_KM 380.0
#define MH_DEMO_VBS_GRAPPE_MAX 5
/* Rayon circonscrit d'une tuile hexagonale : même surface qu'un carré de 15 km (vbs.js le dessine ainsi). */
#define MH_DEMO_VBS_R_KM 10.606601717798213
#define MH_DEMO_VBS_TUILES_MAX 6000
#define MH_DEMO_VBS_NB_ROVERS 5
#define MH_DEMO_VBS_NB_SONDES 4

/* Décision fictive pour une tuile. */
typedef struct {
	char tile[24];       /* « H+rrrr+cccc » */
	int row, col;        /* rang et colonne de la tuile (grille hexagonale décalée) */
	double clat, clon;   /* centre de la tuile */
	double h;            /* hauteur ellipsoïdale du centre (m), interpolée des bases */
	int staid;           /* numéro de station de la tuile */
	bool served;         /* vrai : station virtuelle */
	const char *rule;    /* « R0 » … « R5 » */
	char reason[96];     /* motif (anglais, comme vbsd) */
	double nearest_km;   /* 0 si aucune base autour (hors couverture) */
	int nb;              /* bases de la grappe (ou la base la plus proche seule, R1) */
	int bases[MH_DEMO_VBS_GRAPPE_MAX];
	double longest_km;   /* plus longue ligne de base de la grappe (station virtuelle) */
	int hull;            /* -1 inconnu, 0 hors de l'enveloppe, 1 dedans */
	const char *family;  /* famille du récepteur maître (station virtuelle), sinon nullptr */
} mh_demo_vbs_dec;

/* Tuile qui contient la position. */
void mh_demo_vbs_tuile(double lat, double lon, int *row, int *col);
/* Centre de la tuile. */
void mh_demo_vbs_centre(int row, int col, double *lat, double *lon);
/* Décision pour la tuile qui contient la position (lat, lon). */
void mh_demo_vbs_decider(double lat, double lon, mh_demo_vbs_dec *d);
/* Récepteur fictif de la base i (« SEPT MOSAIC-X5 »…) et sa famille (« mosaic », « f9p », « um980 »). */
const char *mh_demo_vbs_recepteur(int i);
const char *mh_demo_vbs_famille(int i);
/* Vrai si la base i entre dans les grappes (elle diffuse et ses coordonnées sont de confiance). */
bool mh_demo_vbs_utilisable(int i);
/* Position du rover fictif k servi par le VBS (0 ≤ k < MH_DEMO_VBS_NB_ROVERS) à l'instant t. */
void mh_demo_vbs_rover_a(int k, int64_t t, double *lat, double *lon);

/* Vue complète de Réseau › VBS (GET /api/v1/demo/vbs) : état, couverture, sondes, bases, rovers ;
 * chaque objet porte « "demo": true ». Sans `tuiles`, la couverture n'a que son heure de calcul
 * (« tiles »: null) : Vigie relit la vue toutes les 30 s, et les tuiles (quelques centaines de ko)
 * seulement quand l'heure de calcul change. 0, ou -1 (mémoire). */
NODISCARD int mh_demo_vbs_vue(json_t **out, int64_t t, bool tuiles);
/* Décision inventée pour une position (GET /api/v1/demo/vbs/decide), à la forme de celle de
 * vbsd --decide, marquée « "demo": true ». 0, ou -1 (mémoire). */
NODISCARD int mh_demo_vbs_decision(json_t **out, double lat, double lon);

#endif
