/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altimétrie dans le hub, PROPRE AU HUB C : réglages lus en base, grilles ouvertes (géoïde, relief)
 * gardées pour tout le programme sous un seul verrou, et les deux calculs servis par les routes :
 *   - altitude d'une base au-dessus de la mer (routes_bases_extras.c) ;
 *   - hauteur d'un rover au-dessus du sol (routes_rovers_mouvement.c).
 * Dossiers : MH_ALTI_DIR (racine, réglée sur la machine) et les sous-dossiers du réglage ;
 * MH_SRTM_DIR, s'il est réglé, reste le dossier des tuiles SRTM. Rien n'est gardé en base hors du
 * réglage ; aucune grille n'est téléchargée par le hub.
 */
#ifndef MH_ALTI_HUB_H
#define MH_ALTI_HUB_H

#include <jansson.h>

#include "altimetrie.h"
#include "app.h"
#include "db.h"
#include "meteo_alt.h"

#define MH_ALTI_CLE "altimetrie"

/* Réglages en vigueur : 1 réglé dans le back-office, 0 jamais réglé (défaut), -3 illisible (défaut
 * appliqué), -2 base en échec (défaut dans *r). */
int mh_alti_reglages(mh_db *db, mh_alt_reglages *r);

typedef struct {
	bool ok;
	double h;      /* altitude au-dessus de la mer (m, au millimètre) */
	double n;      /* ondulation du géoïde (m) */
	int modele;    /* mh_gd_id retenu (ou celui qui manque) ; -1 si aucun */
	const char *raison; /* nul si ok : « eteint », « position », « grille_absente »… */
} mh_alti_base;

/* Altitude de la base de hauteur ellipsoïdale `h` en (lat, lon). */
void mh_alti_base_calc(const mh_app *app, const mh_alt_reglages *r, double lat, double lon, double h,
		       mh_alti_base *out);

typedef struct {
	bool ok;
	double agl, sol;      /* hauteur au-dessus du sol, altitude du sol (m) */
	bool a_n_sol;
	double n_sol;         /* ondulation du géoïde du relief, si elle a servi */
	bool negatif;         /* un nœud du relief sous le niveau de la mer */
	mh_rel_source source; /* source du relief retenue */
	mh_alt_datum datum;
	const char *raison;   /* nul si ok */
	const char *base, *note;
	int manque;           /* mh_gd_id de la grille qui manque, ou -1 */
} mh_alti_agl;

/* Hauteur au-dessus du sol d'un rover à l'altitude GGA `alt` ; `a_sep`, `sep` : champ 11. */
void mh_alti_agl_calc(const mh_app *app, const mh_alt_reglages *r, double lat, double lon, bool mer, double alt,
		      bool a_sep, double sep, mh_alti_agl *out);

/* Correction d'altitude d'une valeur météo (src/meteo_alt.h) : altitude de l'antenne = hauteur ellipsoïdale
 * de la base moins l'ondulation du géoïde ; altitude de la source = celle que la source donne, sinon le sol IGN
 * au centre de la cellule. Géoïde éteint ou grille absente : refus (raison dans qp et qt). `out` : valeurs à
 * l'altitude de l'antenne, grandeur refusée retirée. Sous le verrou des grilles. */
void mh_alti_meteo(const mh_app *app, const mh_alt_reglages *r, const mh_malt_reglage *g, const mh_meteo_obs *in,
		   double lat_cell, double lon_cell, double lat, double lon, double h_ell, mh_meteo_obs *out,
		   mh_malt_corr *qp, mh_malt_corr *qt);

/* Ferme toutes les grilles (réglage changé, calcul éteint). */
void mh_alti_vider(void);

/* État pour le back-office : modèles, sources, fichiers présents, crédits des modèles actifs.
 * `agl` : hauteur des rovers allumée. Chemins montrés aux administrateurs seulement. */
json_t *mh_alti_etat(const mh_app *app, const mh_alt_reglages *r, bool agl, bool admin);

#endif
