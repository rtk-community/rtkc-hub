/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Lecture de grilles régulières (géoïde, relief), PROPRE AU HUB C : sert à l'altimétrie
 * (altimetrie.h, geoide.h, relief.h). Écrit pour le hub, sans code repris d'un autre projet ;
 * les formats suivent leurs descriptions publiques.
 *
 * Trois formats, une seule bande de valeurs :
 *   - GeoTIFF « classique » (TIFF 6.0, pas BigTIFF), comme les grilles verticales de PROJ
 *     (fr_ign_RAF20.tif, us_nga_egm08_25.tif…) et les dalles Copernicus DEM GLO-30 (COG) :
 *     un échantillon par pixel, entiers de 16 ou 32 bits ou réels de 32 ou 64 bits, en bandes
 *     (strips) ou en tuiles, sans compression, DEFLATE (8, 32946) ou LZW (5), prédicteur 1, 2
 *     (entiers) ou 3 (réels). Seule la première image (IFD 0, pleine résolution) est lue : les
 *     aperçus d'un COG sont ignorés. Géoréférence : ModelPixelScale (33550) et ModelTiepoint
 *     (33922), sans rotation ; GTRasterTypeGeoKey (1025) : 1 « pixel-is-area » (défaut de la norme :
 *     le point d'attache est le COIN du pixel), 2 « pixel-is-point » (le point d'attache est le
 *     CENTRE du pixel). Valeur absente : GDAL_NODATA (42113). Échelle et décalage : éléments
 *     SCALE / OFFSET de GDAL_METADATA (42112), s'il y en a.
 *   - GTX (NOAA VDatum) : en-tête de 40 octets gros-boutistes (latitude et longitude du nœud
 *     sud-ouest, pas en latitude et en longitude : 4 réels de 64 bits ; lignes, colonnes : 2
 *     entiers de 32 bits), puis lignes × colonnes réels de 32 bits gros-boutistes, ligne 0 au SUD ;
 *     -88,8888 = absent. Les valeurs sont aux nœuds (centres).
 *   - ESRI ASCII Grid (.asc, RGE ALTI et BD ALTI de l'IGN) : en-tête ncols, nrows,
 *     xllcorner|xllcenter, yllcorner|yllcenter, cellsize, NODATA_value (facultatif), puis les
 *     valeurs en texte, ligne 0 au NORD. « corner » : coin sud-ouest de la grille (le centre du
 *     premier pixel est un demi-pas plus loin) ; « center » : centre du pixel sud-ouest.
 *
 * Une grille est une ENTRÉE EXTÉRIEURE : toute taille lue est bornée et vérifiée (débordements
 * comptés par ckd_*), la lecture se fait par pread() (jamais de mmap : un fichier tronqué pendant
 * la lecture donne une erreur, pas un SIGBUS), un morceau compressé n'est décompressé que dans un
 * tampon de taille exacte. Mémoire : un .asc est lu en entier (MH_RST_ASC_MAX octets au plus) ;
 * un GeoTIFF garde MH_RST_MORCEAUX morceaux décompressés au plus (MH_RST_MORCEAU_MAX octets
 * chacun) ; un GTX ne garde rien (4 octets lus par valeur).
 *
 * Repère : x croît vers l'est avec la colonne, y décroît avec la ligne (ligne 0 au nord). Le
 * centre du pixel (ligne r, colonne c) est en (x0 + c × dx, y0 − r × dy), dx et dy > 0.
 */
#ifndef MH_RASTER_H
#define MH_RASTER_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum {
	MH_RST_DIM_MAX = 1 << 20,           /* lignes ou colonnes */
	MH_RST_IFD_MAX = 512,               /* entrées d'un IFD */
	MH_RST_MORCEAUX_MAX = 1 << 20,      /* tuiles ou bandes */
	MH_RST_MORCEAU_MAX = 32 << 20,      /* octets d'un morceau décompressé */
	MH_RST_COMPRESSE_MAX = 64 << 20,    /* octets d'un morceau compressé */
	MH_RST_ASC_MAX = 128 << 20,         /* octets d'un .asc */
	MH_RST_ASC_POINTS_MAX = 25000000,   /* valeurs d'un .asc */
	MH_RST_MORCEAUX = 2,                /* morceaux décompressés gardés par grille */
	MH_RST_TEXTE_MAX = 8192,            /* étiquette ASCII lue (GDAL_METADATA…) */
};

typedef enum {
	MH_RST_OK = 0,
	MH_RST_E_ABSENT,    /* fichier absent */
	MH_RST_E_ILLISIBLE, /* pas un fichier ordinaire, lecture courte ou en erreur */
	MH_RST_E_FORMAT,    /* format inconnu, non pris en charge ou incohérent */
	MH_RST_E_MEMOIRE,
	MH_RST_E_HORS,      /* point ou nœud hors de la grille */
	MH_RST_E_VIDE,      /* valeur absente (« nodata ») ou non finie */
} mh_rst_etat;

typedef enum { MH_RST_GTIFF = 1, MH_RST_GTX, MH_RST_ASC } mh_rst_format;

typedef struct {
	mh_rst_format format;
	int64_t lignes, colonnes;
	double x0, y0, dx, dy;
	bool point;      /* GeoTIFF : pixel-is-point déclaré ; GTX : vrai ; ASC : « center » */
	bool a_vide;
	double vide;     /* valeur absente (après échelle et décalage : non) */
	double echelle, decalage;
} mh_rst_geo;

typedef struct mh_rst mh_rst;

/* Texte court d'un état (« absent », « illisible », « format », « memoire », « hors », « vide »). */
const char *mh_rst_etat_str(mh_rst_etat e);

/* Ouvre une grille : le format se reconnaît à son contenu (TIFF, GTX par sa taille exacte) ou à
 * l'extension « .asc ». Fichier ordinaire seulement (O_NONBLOCK : un tube ne bloque pas). */
NODISCARD mh_rst_etat mh_rst_ouvrir(const char *chemin, mh_rst **out);

/* Même chose depuis un tampon (essais, fuzz) ; `asc` : lire comme un .asc. Le tampon doit vivre
 * aussi longtemps que la grille (il n'est pas recopié, sauf pour un .asc). */
NODISCARD mh_rst_etat mh_rst_tampon(const uint8_t *b, size_t n, bool asc, mh_rst **out);

void mh_rst_fermer(mh_rst *r);

const mh_rst_geo *mh_rst_geo_de(const mh_rst *r);

/* Valeur du nœud (ligne, colonne), échelle et décalage appliqués. E_HORS, E_VIDE, E_ILLISIBLE
 * (lecture), E_FORMAT (morceau impossible à décompresser), E_MEMOIRE. */
NODISCARD mh_rst_etat mh_rst_valeur(mh_rst *r, int64_t ligne, int64_t colonne, double *v);

/* Interpolation bilinéaire en (x, y) sur les quatre nœuds voisins. `global` : la grille fait le
 * tour de la Terre en longitude (x en degrés) : x est ramené dans [x0, x0 + 360[ et la dernière
 * colonne a pour voisine la première si colonnes × dx = 360. Un voisin absent donne E_VIDE (même
 * de poids nul : jamais de valeur à moitié inventée). Point hors de la grille : E_HORS. */
NODISCARD mh_rst_etat mh_rst_bilineaire(mh_rst *r, double x, double y, bool global, double *v);

/* En-tête seul d'un .asc (les `n` premiers octets du fichier suffisent) : géoréférence dans *g. */
NODISCARD mh_rst_etat mh_rst_asc_entete(const char *s, size_t n, mh_rst_geo *g);

/* Vrai si la grille couvre 360° en longitude (colonnes × dx ≥ 360 à 1e-6 près). */
bool mh_rst_global(const mh_rst *r);

/* Décodage LZW de TIFF (exposé pour les essais et le fuzz) : exactement `n` octets écrits dans
 * `out`, sinon faux. */
NODISCARD bool mh_rst_lzw(const uint8_t *in, size_t nin, uint8_t *out, size_t n);

/* Compteurs pour les essais : morceaux décompressés depuis le début. */
uint64_t mh_rst_decompressions(const mh_rst *r);

#endif
