/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Altitude du sol d'après des tuiles SRTM (.hgt), PROPRE AU HUB C : sert à la hauteur d'un rover
 * au-dessus du sol (`agl_m` de GET /api/v1/rovers/motion, routes_rovers_mouvement.c).
 *
 * Format (NASA SRTM v3, « SRTMGL1 » et « SRTMGL3 » ; même disposition pour les tuiles « skadi »
 * du jeu public Terrain Tiles d'AWS) : une tuile couvre 1° × 1°, nommée d'après son coin
 * sud-ouest (N45E006.hgt : latitudes 45 à 46, longitudes 6 à 7) ; 3601 × 3601 points (1 seconde
 * d'arc, 25 934 402 octets) ou 1201 × 1201 (3 secondes, 2 884 802 octets) ; entiers signés de
 * 16 bits gros-boutistes, ligne 0 au nord, colonne 0 à l'ouest, bords communs aux tuiles voisines ;
 * -32768 = vide. Altitudes en mètres au-dessus du géoïde EGM96.
 *
 * Les tuiles sont une ENTRÉE EXTÉRIEURE (installées par l'administrateur, deploy/srtm-installer.sh) :
 * nom vérifié caractère par caractère, fichier ordinaire de taille exacte, lecture bornée par
 * pread() (4 octets par ligne, deux lignes par point ; jamais de mmap : une tuile tronquée pendant
 * la lecture donne une erreur, pas un SIGBUS), toute lecture courte refusée, valeurs hors bornes
 * refusées. Cache borné : MH_SRTM_CACHE descripteurs ouverts au plus (le plus ancien est fermé),
 * aucune donnée de tuile gardée en mémoire ; une entrée se rouvre après MH_SRTM_CACHE_S secondes
 * (une tuile remplacée est relue), une tuile absente se recherche après MH_SRTM_ABSENT_S secondes.
 *
 * Aucune valeur inventée : point vide, tuile absente ou illisible → pas de chiffre, une raison.
 */
#ifndef MH_SRTM_H
#define MH_SRTM_H

#include <stddef.h>
#include <stdint.h>

#include "compat.h"

enum {
	MH_SRTM_N1 = 3601, /* 1 seconde d'arc */
	MH_SRTM_N3 = 1201, /* 3 secondes d'arc */
	MH_SRTM_VIDE = -32768,
	/* Bornes plausibles (m) : fosse des Mariannes, Everest, avec de la marge. */
	MH_SRTM_MIN = -12000,
	MH_SRTM_MAX = 9000,
	MH_SRTM_CACHE = 16,
	MH_SRTM_CACHE_S = 300,
	MH_SRTM_ABSENT_S = 60,
	MH_SRTM_DOSSIER_MAX = 512,
	/* Fichiers examinés au plus par mh_srtm_compter. */
	MH_SRTM_COMPTE_MAX = 100000,
};

typedef enum {
	MH_SRTM_OK = 0,
	MH_SRTM_E_POSITION,   /* latitude ou longitude non finie ou hors bornes */
	MH_SRTM_E_DOSSIER,    /* pas de dossier de tuiles (MH_SRTM_DIR) */
	MH_SRTM_E_ABSENTE,    /* tuile absente du dossier */
	MH_SRTM_E_ILLISIBLE,  /* tuile de mauvaise taille, pas un fichier ordinaire, lecture courte */
	MH_SRTM_E_VIDE,       /* un des quatre points voisins est vide (-32768) */
	MH_SRTM_E_HORS_BORNES /* un des quatre points voisins est hors de [MIN, MAX] */
} mh_srtm_etat;

/* Raison écrite dans l'API : « position », « dossier_absent », « tuile_absente », « tuile_illisible »,
 * « point_vide », « valeur_hors_bornes » ; « » pour MH_SRTM_OK. */
const char *mh_srtm_raison(mh_srtm_etat e);

/* Côté (1201 ou 3601) d'une tuile d'après sa taille en octets ; 0 si la taille ne convient pas. */
int mh_srtm_cote(int64_t taille);

/* Tuile qui contient (lat, lon) : coin sud-ouest (*lat0, *lon0) et nom (« N45E006.hgt »,
 * « S01W001.hgt » pour -0,5 / -0,5). Latitude dans [-90, 90[, longitude dans [-180, 180] (180 tombe
 * dans la tuile E179, sur son bord est). Faux si la position ne convient pas. */
NODISCARD bool mh_srtm_tuile(double lat, double lon, int *lat0, int *lon0, char nom[static 12]);

/* Nom de fichier d'une tuile : exactement « [NS]dd[EW]ddd.hgt » (majuscules), latitude 0 à 89 (N)
 * ou 1 à 90 (S), longitude 0 à 179 (E) ou 1 à 180 (W). Faux sinon. */
NODISCARD bool mh_srtm_nom_lire(const char *nom, size_t n, int *lat0, int *lon0);

/* Lecture de `n` octets à l'octet `off` de la tuile : 0 si tout est lu, -1 sinon. */
typedef int (*mh_srtm_lire_fn)(void *arg, uint64_t off, uint8_t *buf, size_t n);

/* Les quatre points voisins de (lat, lon) dans la tuile (lat0, lon0) de côté `cote`, et les poids. */
typedef struct {
	int16_t v[4]; /* nord-ouest, nord-est, sud-ouest, sud-est */
	double fx, fy; /* 0 à 1 : vers l'est, vers le sud */
} mh_srtm_voisins;

/* Lit les quatre voisins (deux lectures de 4 octets) ; MH_SRTM_OK, E_POSITION (point hors de la
 * tuile), E_ILLISIBLE (côté inconnu, lecture refusée). Les valeurs ne sont pas encore vérifiées. */
NODISCARD mh_srtm_etat mh_srtm_voisins_lire(int cote, mh_srtm_lire_fn lire, void *arg, int lat0, int lon0, double lat,
					    double lon, mh_srtm_voisins *out);

/* Interpolation bilinéaire. `mer` : un point négatif compte pour 0 (surface de la mer : les tuiles
 * du jeu Terrain Tiles portent la profondeur du fond en mer). MH_SRTM_OK et *h ; E_VIDE ;
 * E_HORS_BORNES. Un point de poids nul compte aussi : un voisin vide rend toujours E_VIDE. */
NODISCARD mh_srtm_etat mh_srtm_bilineaire(const mh_srtm_voisins *v, bool mer, double *h);

/* Vrai si un des quatre voisins (valides) est sous le niveau de la mer. */
bool mh_srtm_negatif(const mh_srtm_voisins *v);

/* Tuile entière en mémoire (essais, fuzz) : `len` doit valoir 2 × côté². */
NODISCARD mh_srtm_etat mh_srtm_tampon(const uint8_t *t, size_t len, int lat0, int lon0, double lat, double lon,
				      bool mer, double *h);

/* ------------------------------------------------------------------ tuiles sur disque */

typedef struct {
	int lat0, lon0;
	int fd;   /* -1 : tuile absente ou illisible (etat) */
	int cote; /* 1201 ou 3601 */
	mh_srtm_etat etat;
	int64_t ouverte_s, servie_s;
	bool pris;
} mh_srtm_entree;

/* Le cache n'est pas protégé : l'appelant le tient sous son verrou. */
typedef struct {
	char dossier[MH_SRTM_DOSSIER_MAX];
	bool a_dossier;
	mh_srtm_entree e[MH_SRTM_CACHE];
	uint64_t ouvertures; /* compteur pour les essais */
} mh_srtm_cache;

/* `dossier` nul ou vide : aucun dossier (E_DOSSIER partout). Chemin absolu attendu, plus court que
 * MH_SRTM_DOSSIER_MAX - 13 ; sinon aucun dossier. */
void mh_srtm_cache_init(mh_srtm_cache *c, const char *dossier);
/* Ferme tout ; le dossier reste. */
void mh_srtm_cache_vider(mh_srtm_cache *c);

/* Altitude du sol (m, EGM96) en (lat, lon) au temps `maintenant_s` (secondes, horloge monotone ou
 * non) ; `mer` comme pour mh_srtm_bilineaire ; *cote reçoit 1201 ou 3601 et *negatif vrai si un
 * des quatre voisins est sous le niveau de la mer (mh_srtm_negatif), pour ceux qui ne sont pas nuls. */
NODISCARD mh_srtm_etat mh_srtm_sol(mh_srtm_cache *c, double lat, double lon, bool mer, int64_t maintenant_s,
				   double *h, int *cote, bool *negatif);

/* Tuiles du dossier : fichiers au nom valide, ordinaires et de bonne taille (MH_SRTM_COMPTE_MAX
 * entrées examinées au plus). -1 si le dossier ne s'ouvre pas. */
NODISCARD long mh_srtm_compter(const char *dossier);

#endif
