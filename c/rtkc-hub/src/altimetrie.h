/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Réglages de l'altimétrie et calcul de la hauteur au-dessus du sol, PROPRES AU HUB C (partie
 * pure, sans base ni fichier : fuzzée, fuzz/fuzz_altimetrie.c).
 *
 * Réglages (table `settings`, clé « altimetrie », sans migration), réglés par un administrateur
 * dans le back-office (Système › Serveur › Conservation), chaque changement journalisé :
 *   geoid_enabled      altitude des bases au-dessus de la mer : ÉTEINTE PAR DÉFAUT
 *   geoid_model        « auto » (défaut : RAF20, RAC23 en Corse, grilles d'outre-mer, puis EGM2008),
 *                      ou un modèle de geoide.h (« raf20 », « egm2008 », « custom »…)
 *   geoid_custom_file  nom du fichier de la grille de l'administrateur (.tif, .tiff ou .gtx)
 *   relief_source      « auto » (défaut : IGN, puis GLO-30, GLO-90, SRTM) ou une source de relief.h
 *   rover_geoid        géoïde supposé de l'altitude GGA quand la séparation du géoïde (champ 11)
 *                      manque ou vaut 0 : « relief » (défaut : celui du relief, comportement
 *                      d'origine), « egm96 », « egm2008 », « ellipsoide » (le champ 9 est déjà une
 *                      hauteur au-dessus de l'ellipsoïde)
 *   dirs               dossiers des grilles, RELATIFS au dossier racine MH_ALTI_DIR réglé sur la
 *                      machine : geoid (défaut « geoide »), ign (« ign »), glo30 (« glo30 »),
 *                      glo90 (« glo90 »), srtm (« srtm », seulement si MH_SRTM_DIR n'est pas réglé)
 * Un dossier relatif : 1 à 127 caractères [A-Za-z0-9._-/], ni « .. », ni « . » seul, ni « // »,
 * ni « / » au début ou à la fin : on ne sort jamais de MH_ALTI_DIR.
 *
 * Hauteur au-dessus du sol (relief.h donne H, altitude du sol, et son système d'altitude D) :
 *   - séparation du géoïde présente et non nulle : h = altitude GGA + séparation (hauteur
 *     ellipsoïdale du rover), hauteur = h − (H + N_D), N_D étant l'ondulation du géoïde de D
 *     (EGM96 pour SRTM, EGM2008 pour GLO-30, RAF20 pour l'IGN, RAC23 en Corse) ;
 *   - séparation absente ou nulle, selon rover_geoid :
 *       relief      hauteur = altitude GGA − H (les deux sont supposées sur le même géoïde) ;
 *       egm96/egm2008  hauteur = altitude GGA + N_modèle − (H + N_D) (rien à corriger si le
 *                   modèle est celui du relief) ;
 *       ellipsoide  hauteur = altitude GGA − (H + N_D).
 */
#ifndef MH_ALTIMETRIE_H
#define MH_ALTIMETRIE_H

#include <jansson.h>
#include <stddef.h>

#include "compat.h"
#include "geoide.h"
#include "relief.h"

typedef enum { MH_RG_RELIEF = 0, MH_RG_EGM96, MH_RG_EGM2008, MH_RG_ELLIPSOIDE, MH_RG_N } mh_rover_geoide;

enum { MH_ALT_DOSSIER_MAX = 128, MH_ALT_DOSSIERS = 5 };

/* Dossiers : géoïde, puis les sources de relief.h (ign, glo30, glo90, srtm). */
typedef enum { MH_ALT_D_GEOIDE = 0, MH_ALT_D_IGN, MH_ALT_D_GLO30, MH_ALT_D_GLO90, MH_ALT_D_SRTM } mh_alt_dossier;

typedef struct {
	bool geoide_actif;
	int geoide;  /* MH_GD_AUTO ou mh_gd_id */
	char perso[MH_GD_PERSO_MAX];
	int relief;  /* mh_rel_source */
	int rover;   /* mh_rover_geoide */
	char dossiers[MH_ALT_DOSSIERS][MH_ALT_DOSSIER_MAX];
} mh_alt_reglages;

extern const char *const mh_alt_dossier_cles[MH_ALT_DOSSIERS]; /* « geoid », « ign »… */
extern const char *const mh_rover_geoide_ids[MH_RG_N];         /* « relief », « egm96 »… */

void mh_alt_defaut(mh_alt_reglages *r);

/* Dossier relatif admis (voir l'en-tête). */
bool mh_alt_dossier_ok(const char *s, size_t n);

/* Applique les champs présents de l'objet `o` (corps d'un PUT, ou valeur gardée) sur *r. Clé
 * inconnue, type ou valeur fausse : -1 et le message (français) dans err ; *r n'est alors pas
 * changé. */
NODISCARD int mh_alt_appliquer(const json_t *o, mh_alt_reglages *r, char *err, size_t n);

/* Lit la valeur gardée (texte JSON) : 0, ou -1 (illisible : *r reste aux valeurs par défaut). */
NODISCARD int mh_alt_lire(const char *s, size_t n, mh_alt_reglages *r);

/* Objet JSON des réglages (clés de l'API) ; nul si mémoire. */
json_t *mh_alt_json(const mh_alt_reglages *r);

bool mh_alt_egal(const mh_alt_reglages *a, const mh_alt_reglages *b);

/* ------------------------------------------------------------------ hauteur au-dessus du sol */

typedef struct {
	bool sep;          /* la séparation du champ 11 est utilisée */
	bool geoide_sol;   /* il faut N_D, l'ondulation du géoïde du relief */
	mh_gd_id modele_sol;
	bool geoide_rover; /* il faut l'ondulation du géoïde supposé du récepteur */
	mh_gd_id modele_rover;
	const char *base;  /* « hauteur_ellipsoidale », « altitude_meme_geoide », « geoide_recepteur_egm96 »,
			      « geoide_recepteur_egm2008 », « altitude_ellipsoidale » */
	const char *note;  /* nul, « separation_absente », « separation_nulle » */
} mh_alt_plan;

/* Géoïde qui rattache le système d'altitude d'un relief à l'ellipsoïde. */
mh_gd_id mh_alt_geoide_du_relief(mh_alt_datum d);

/* Ce qu'il faut lire pour la hauteur d'un rover (voir l'en-tête). `a_sep` : champ 11 présent. */
void mh_alt_planifier(int rover, bool a_sep, double sep, mh_alt_datum d, mh_alt_plan *p);

/* Hauteur au-dessus du sol selon le plan ; n_sol et n_rover ne sont lus que si le plan les demande. */
double mh_alt_hauteur(const mh_alt_plan *p, double alt, double sep, double h_sol, double n_sol, double n_rover);

#endif
