/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Ondulation du géoïde (hauteur de la surface d'altitude au-dessus de l'ellipsoïde), PROPRE AU
 * HUB C : sert à l'altitude des bases au-dessus de la mer (`orthometric_height_m` de
 * GET /api/v1/bases-extras) et à la hauteur des rovers au-dessus du sol (relief.h).
 *
 * Grilles lues (raster.h) : celles que diffuse PROJ (GeoTIFF, mêmes noms de fichiers que
 * cdn.proj.org et le dépôt PROJ-data), ou un .gtx, toutes dans le dossier des grilles du géoïde,
 * installées par l'administrateur (deploy/altimetrie/installer-grilles.py). Interpolation
 * bilinéaire, comme `proj vgridshift` et Circé. Altitude = hauteur ellipsoïdale − ondulation.
 *
 * Mode automatique : le modèle se choisit d'après la GÉOGRAPHIE (emprise de chaque grille
 * française, table mh_gd_modeles, et pays donné par les fonds de carte s'ils sont installés), pas
 * d'après les fichiers présents : RAC23 en Corse, RAF20 en France continentale, la grille du
 * département d'outre-mer, sinon EGM2008. Si la grille choisie manque, pas de chiffre : une raison
 * (« grille_absente »), jamais un autre modèle en silence. Un point en mer d'une grille d'outre-mer
 * (valeur absente) passe au modèle suivant.
 *
 * Aucune valeur inventée : grille absente, illisible, point hors de la grille ou valeur absente →
 * pas de chiffre, une raison.
 */
#ifndef MH_GEOIDE_H
#define MH_GEOIDE_H

#include <stdint.h>

#include "compat.h"
#include "raster.h"

typedef enum {
	MH_GD_RAF20 = 0,
	MH_GD_RAC23,
	MH_GD_RAF18B,
	MH_GD_RAGTBT2016,
	MH_GD_RAMART2016,
	MH_GD_RAR07,
	MH_GD_GGGUY15,
	MH_GD_GGM23V2,
	MH_GD_RASPM2018,
	MH_GD_EGM2008,
	MH_GD_EGM96,
	MH_GD_PERSO, /* grille fournie par l'administrateur */
	MH_GD_N
} mh_gd_id;

enum {
	MH_GD_AUTO = -1,
	MH_GD_DOSSIER_MAX = 512,
	MH_GD_PERSO_MAX = 128,
	MH_GD_CACHE_S = 300,  /* une grille ouverte est rouverte après ce délai (remplacée ?) */
	MH_GD_ABSENT_S = 60,  /* une grille absente est recherchée de nouveau après ce délai */
};

typedef struct {
	const char *id;      /* « raf20 » : valeur du réglage et de l'API */
	const char *nom;     /* « RAF20 » */
	const char *fichier; /* nom du fichier PROJ ; nul pour la grille de l'administrateur */
	const char *zone;    /* « France continentale » */
	const char *altitude; /* système d'altitude obtenu : « NGF-IGN69 », « EGM2008 »… */
	const char *licence;
	const char *credit;
	/* Emprise (degrés) pour le mode automatique ; lat_min > lat_max : pas dans le mode automatique. */
	double lat_min, lat_max, lon_min, lon_max;
	bool france; /* écarté du mode automatique si le pays du point est connu et n'est pas la France */
} mh_gd_modele;

extern const mh_gd_modele mh_gd_modeles[MH_GD_N];

/* Modèle d'après son identifiant (« raf20 »…) ; MH_GD_AUTO pour « auto » ; -2 si inconnu. */
int mh_gd_id_lire(const char *s, size_t n);

typedef enum {
	MH_GD_OK = 0,
	MH_GD_E_POSITION,  /* latitude ou longitude non finie ou hors bornes */
	MH_GD_E_DOSSIER,   /* pas de dossier des grilles (MH_ALTI_DIR) */
	MH_GD_E_ABSENTE,   /* grille absente du dossier */
	MH_GD_E_ILLISIBLE, /* grille illisible (format, lecture) */
	MH_GD_E_HORS,      /* point hors de la grille */
	MH_GD_E_VIDE,      /* valeur absente en un des quatre nœuds voisins */
} mh_gd_etat;

/* « position », « dossier_absent », « grille_absente », « grille_illisible », « hors_grille »,
 * « point_vide » ; « » pour MH_GD_OK. */
const char *mh_gd_raison(mh_gd_etat e);

/* Grilles ouvertes (une par modèle au plus). Le cache n'est pas protégé : l'appelant le tient sous
 * son verrou. */
typedef struct {
	char dossier[MH_GD_DOSSIER_MAX];
	bool a_dossier;
	char perso[MH_GD_PERSO_MAX];
	mh_rst *g[MH_GD_N];
	mh_rst_etat etat[MH_GD_N];
	bool vu[MH_GD_N];
	int64_t ouverte_s[MH_GD_N];
	uint64_t ouvertures; /* pour les essais */
} mh_gd_cache;

/* `dossier` : chemin absolu (sinon aucun dossier) ; `perso` : nom de fichier de la grille de
 * l'administrateur dans ce dossier (mh_gd_nom_ok), ou nul. */
void mh_gd_init(mh_gd_cache *c, const char *dossier, const char *perso);
void mh_gd_vider(mh_gd_cache *c);

/* Nom de fichier admis pour la grille de l'administrateur : 1 à 127 caractères parmi
 * [A-Za-z0-9._-], ne commençant pas par un point, finissant par .tif, .tiff ou .gtx. */
bool mh_gd_nom_ok(const char *s, size_t n);

/* Ondulation (m) du modèle `id` en (lat, lon) degrés. */
NODISCARD mh_gd_etat mh_gd_ondulation(mh_gd_cache *c, mh_gd_id id, double lat, double lon, int64_t maintenant_s,
				      double *n);

/* Pays (code ISO à trois lettres, « FRA ») du point, ou nul s'il est inconnu (fonds de carte absents,
 * mer, frontière incertaine). */
typedef const char *(*mh_gd_pays_fn)(double lat, double lon, void *arg);

/* k-ième modèle (k = 0, 1…) que le mode automatique propose pour (lat, lon), d'après la géographie
 * seule (emprises, pays) ; -1 quand il n'y en a plus. Le dernier proposé est toujours EGM2008. */
int mh_gd_auto_choix(double lat, double lon, mh_gd_pays_fn pays, void *arg, int k);

/* Mode automatique : *utilise reçoit le modèle retenu (même en cas d'échec : celui qui manque). */
NODISCARD mh_gd_etat mh_gd_auto(mh_gd_cache *c, double lat, double lon, mh_gd_pays_fn pays, void *arg,
				int64_t maintenant_s, double *n, mh_gd_id *utilise);

/* Vrai si le fichier du modèle est présent dans le dossier (fichier ordinaire). */
bool mh_gd_present(const mh_gd_cache *c, mh_gd_id id, int64_t *taille);

#endif
