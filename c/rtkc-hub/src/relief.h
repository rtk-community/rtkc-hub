/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altitude du sol d'après plusieurs modèles de relief, PROPRE AU HUB C : sert à la hauteur des
 * rovers au-dessus du sol (`agl_m` de GET /api/v1/rovers/motion). Étend srtm.h.
 *
 * Sources (chacune dans son dossier, installée à la main par l'administrateur) :
 *   - « ign »   : IGN RGE ALTI (1 m, 5 m) ou BD ALTI (25 m), dalles ESRI ASCII Grid (.asc) en
 *                 Lambert-93 (EPSG:2154), altitudes NGF-IGN69 (NGF-IGN78 en Corse). Vrai modèle
 *                 du sol nu (MNT). France métropolitaine seulement (les dalles d'outre-mer sont dans
 *                 d'autres projections : non prises en charge).
 *   - « glo30 » : Copernicus DEM GLO-30, dalles COG (GeoTIFF) de 1° × 1°
 *                 « Copernicus_DSM_COG_10_N45_00_E006_00_DEM.tif », altitudes EGM2008, pixel-is-point.
 *                 Le pas en longitude grandit au-dessus de 50° (1,5″ de 50 à 60°, 2″ de 60 à 70°…) :
 *                 chaque dalle donne le sien. Modèle de SURFACE (arbres, toits).
 *   - « glo90 » : Copernicus DEM GLO-90, mêmes dalles en « COG_30 », pas de 3″.
 *   - « srtm »  : tuiles .hgt (srtm.h), altitudes EGM96, modèle de surface de l'an 2000.
 *
 * Les dalles d'une source forment une mosaïque de nœuds : le centre d'un pixel est un nœud,
 * l'interpolation bilinéaire prend les quatre nœuds qui entourent le point, quitte à les chercher
 * dans les dalles voisines (bords nord, sud, est, ouest, et changement de pas en longitude d'une
 * rangée de dalles à l'autre : chaque ligne de nœuds est interpolée avec le pas de sa dalle).
 *
 * Mode automatique : l'IGN là où une dalle couvre le point, sinon GLO-30, sinon GLO-90, sinon SRTM.
 * Chaque altitude rendue dit sa source et son système d'altitude (son géoïde) : la hauteur
 * au-dessus du sol se calcule dans la même référence (altimetrie.h).
 *
 * Mémoire bornée : MH_REL_CACHE dalles ouvertes au plus (un .asc de 1000 × 1000 points : 4 Mo ; une
 * dalle GLO-30 : deux tuiles décompressées de 4 Mo au plus) ; index des dalles IGN (en-têtes lus une
 * fois, MH_REL_IGN_MAX dalles au plus), refait après MH_REL_INDEX_S secondes.
 */
#ifndef MH_RELIEF_H
#define MH_RELIEF_H

#include <stdint.h>

#include "compat.h"
#include "raster.h"
#include "srtm.h"

typedef enum { MH_REL_AUTO = 0, MH_REL_IGN, MH_REL_GLO30, MH_REL_GLO90, MH_REL_SRTM, MH_REL_N } mh_rel_source;

/* Système d'altitude d'un relief : le géoïde qui le rattache à l'ellipsoïde. */
typedef enum { MH_ALT_EGM96 = 0, MH_ALT_EGM2008, MH_ALT_NGF_IGN69, MH_ALT_NGF_IGN78 } mh_alt_datum;

enum {
	MH_REL_DOSSIER_MAX = 512,
	MH_REL_CACHE = 6,
	MH_REL_CACHE_S = 300,
	MH_REL_ABSENT_S = 60,
	MH_REL_INDEX_S = 600,
	MH_REL_IGN_MAX = 200000,
	MH_REL_IGN_PROFONDEUR = 4,
};

typedef struct {
	const char *id;     /* « ign », « glo30 »… : valeur du réglage et de l'API */
	const char *nom;
	const char *modele; /* « MNT (sol nu) » ou « MNS (surface : arbres, toits) » */
	const char *licence;
	const char *credit;
} mh_rel_info;

extern const mh_rel_info mh_rel_infos[MH_REL_N];

/* Source d'après son identifiant ; -1 si inconnu (« auto » : MH_REL_AUTO). */
int mh_rel_lire(const char *s, size_t n);

/* « EGM96 », « EGM2008 », « NGF-IGN69 », « NGF-IGN78 ». */
const char *mh_alt_datum_str(mh_alt_datum d);

typedef enum {
	MH_REL_OK = 0,
	MH_REL_E_POSITION,
	MH_REL_E_DOSSIER,     /* aucune source n'a de dossier */
	MH_REL_E_ABSENTE,     /* aucune dalle ne couvre le point */
	MH_REL_E_ILLISIBLE,   /* dalle illisible */
	MH_REL_E_VIDE,        /* valeur absente en un nœud voisin */
	MH_REL_E_HORS_BORNES, /* valeur hors de [-12000, 9000] m */
} mh_rel_etat;

/* « position », « dossier_absent », « tuile_absente », « tuile_illisible », « point_vide »,
 * « valeur_hors_bornes » (mêmes raisons que srtm.h). */
const char *mh_rel_raison(mh_rel_etat e);

/* Lambert-93 (EPSG:2154, conique conforme sécante de Lambert sur l'ellipsoïde GRS80 : parallèles
 * 44° et 49°, origine 46,5° N 3° E, 700 000 m et 6 600 000 m), écrit d'après la formule publique
 * (note NT/G 71 de l'IGN, et Snyder, « Map Projections — A Working Manual », 1987, § 15). Faux si
 * la latitude ou la longitude ne conviennent pas. */
NODISCARD bool mh_lambert93(double lat, double lon, double *x, double *y);

typedef struct {
	double pas;           /* m */
	int64_t ti, tj;       /* rang de la dalle dans la mosaïque */
	uint32_t chemin;      /* décalage du chemin dans `noms` */
	int32_t nc, nr;       /* colonnes, lignes */
} mh_rel_dalle;

typedef struct {
	int source;
	int64_t ti, tj;
	double pas;
	mh_rst *r;
	mh_rst_etat etat;
	int64_t ouverte_s, servie_s;
	bool pris;
} mh_rel_ouverte;

/* Le cache n'est pas protégé : l'appelant le tient sous son verrou. */
typedef struct {
	char dossier[MH_REL_N][MH_REL_DOSSIER_MAX];
	bool a_dossier[MH_REL_N];
	mh_srtm_cache srtm;
	mh_rel_ouverte o[MH_REL_CACHE];
	/* Index des dalles IGN, trié par (pas, ti, tj). */
	mh_rel_dalle *ign;
	size_t nign;
	char *noms;
	size_t nnoms;
	bool ign_lu;
	int64_t ign_lu_s;
	size_t ign_ecartees; /* .asc illisibles ou hors de la mosaïque de leur pas */
	uint64_t ouvertures;
} mh_rel_cache;

/* Dossiers absolus (nuls ou relatifs : pas de source) ; l'indice MH_REL_AUTO est ignoré. */
void mh_rel_init(mh_rel_cache *c, const char *const dossiers[MH_REL_N]);
void mh_rel_vider(mh_rel_cache *c);

typedef struct {
	double h;            /* altitude du sol (m) */
	mh_rel_source source;
	mh_alt_datum datum;
	bool negatif;        /* un nœud voisin sous le niveau de la mer */
	double pas_m;        /* pas de la grille (m, approché pour les grilles en degrés) */
} mh_rel_sol;

/* Altitude du sol en (lat, lon). `choix` : MH_REL_AUTO ou une source. `mer` : SRTM seulement,
 * un nœud négatif compte pour 0 (fond de la mer des tuiles Terrain Tiles). */
NODISCARD mh_rel_etat mh_rel_altitude(mh_rel_cache *c, mh_rel_source choix, double lat, double lon, bool mer,
				      int64_t maintenant_s, mh_rel_sol *out);

/* Dalles connues d'une source (IGN : index ; GLO : fichiers au nom attendu ; SRTM :
 * mh_srtm_compter) ; -1 sans dossier ou dossier illisible. */
NODISCARD long mh_rel_compter(mh_rel_cache *c, mh_rel_source s, int64_t maintenant_s);

/* Nom de la dalle Copernicus qui contient (lat, lon) : « Copernicus_DSM_COG_10_N45_00_E006_00_DEM.tif »
 * (`res` : 10 pour GLO-30, 30 pour GLO-90). Faux si la position ne convient pas. */
NODISCARD bool mh_rel_nom_glo(int res, int lat0, int lon0, char *out, size_t n);

#endif
