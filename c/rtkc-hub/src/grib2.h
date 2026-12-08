/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Décodeur GRIB2 (édition 2 du format de l'OMM, FM 92), PROPRE AU HUB C, écrit de zéro d'après la
 * spécification publique seulement (décision du propriétaire du 16/12/2026). Aucun code d'ecCodes,
 * wgrib2, g2clib, libaec ni libbzip2 n'est repris. Documentation : docs/hub-c/grib2.md.
 *
 * But : lire PAR POINT (latitude, longitude) la pression de surface, la température et le point de
 * rosée à 2 m, l'humidité et la vapeur d'eau intégrée dans les fichiers publics du DWD (ICON-D2,
 * ICON-EU, grille « regular-lat-lon ») et d'ECMWF open data, pour les futurs modules météo du hub
 * (retard troposphérique GNSS).
 *
 * Bibliothèque AUTONOME et PURE : ni réseau, ni base, ni horloge, ni fichier, ni état global.
 * Rien ne l'appelle encore dans le hub (aucun réglage, aucune route). Le fichier vient d'Internet :
 * c'est une entrée hostile. Toute longueur, tout compteur et toute taille est vérifié AVANT
 * allocation ; les plafonds (points, mémoire, champs) sont réglables ; une erreur est un code, jamais
 * un abandon ni une valeur par défaut.
 *
 * Pris en charge : grille 3.0 ; produits 4.0 et 4.8 ; données 5.0, 5.2, 5.3, 5.42 ; bitmap
 * 0/254/255. Refusés avec un message clair : grille 3.101 (ICON native) et toute autre grille,
 * données 5.40 (JPEG 2000), 5.41 (PNG) et les autres. Enveloppe « .bz2 » : fonction séparée.
 *
 * Essais : tests/test_grib2.c (encodeur d'essai : tests/grib2_encodeur.c) ; fuzz :
 * fuzz/fuzz_grib2.c et fuzz/fuzz_grib2_flux.c.
 */
#ifndef MH_GRIB2_H
#define MH_GRIB2_H

#include <stddef.h>
#include <stdint.h>

/* ---- Codes d'erreur ------------------------------------------------------------------------ */

typedef enum {
	MH_GRIB2_OK = 0,
	MH_GRIB2_E_ARGUMENT,	/* argument invalide (pointeur nul, rang hors liste) */
	MH_GRIB2_E_TRONQUE,	/* il manque des octets */
	MH_GRIB2_E_FORMAT,	/* structure invalide : longueur mensongère, section inattendue, incohérence */
	MH_GRIB2_E_EDITION,	/* GRIB d'une autre édition que la 2 */
	MH_GRIB2_E_LIMITE,	/* plafond dépassé : points, mémoire, champs, taille décompressée */
	MH_GRIB2_E_MEMOIRE,	/* allocation refusée par le système */
	MH_GRIB2_E_GRILLE,	/* grille non prise en charge (3.101 ICON native, tournée, réduite…) */
	MH_GRIB2_E_PRODUIT,	/* définition de produit non prise en charge */
	MH_GRIB2_E_DONNEES,	/* représentation des données non prise en charge (5.40, 5.41…) */
	MH_GRIB2_E_BITMAP,	/* bitmap prédéfini (indicateur 1 à 253) non pris en charge */
	MH_GRIB2_E_HORS_GRILLE, /* point demandé hors de la grille */
	MH_GRIB2_E_MANQUANT,	/* valeur manquante au point demandé (jamais remplacée) */
	MH_GRIB2_E_INTROUVABLE, /* aucun champ ne correspond à l'identifiant */
	MH_GRIB2_E_VALEUR,	/* valeur non finie ou hors du domaine d'une conversion */
	MH_GRIB2_E_BZ2,		/* enveloppe bzip2 invalide */
} mh_grib2_code;

/* Nom court et stable du code (français simple), jamais nul. */
const char *mh_grib2_code_texte(int code);

/* ---- Plafonds ------------------------------------------------------------------------------ */

#define MH_GRIB2_POINTS_DEFAUT 8000000u /* une grille mondiale à 0,1° en compte 6,5 millions */
#define MH_GRIB2_MEMOIRE_DEFAUT ((size_t)256 << 20)
#define MH_GRIB2_CHAMPS_DEFAUT 4096u

/* 0 = valeur par défaut ci-dessus. La mémoire comptée est celle d'UN décodage de champ. */
typedef struct {
	size_t points_max;  /* points de grille d'un champ */
	size_t memoire_max; /* octets alloués pour décoder un champ */
	size_t champs_max;  /* champs d'un fichier */
} mh_grib2_limites;

/* ---- Description d'un champ ---------------------------------------------------------------- */

/* Bits du mode de balayage (table 3.4), octet 72 de la grille 3.0. */
#define MH_GRIB2_BAL_I_NEGATIF 0x80u   /* les points vont d'est en ouest */
#define MH_GRIB2_BAL_J_POSITIF 0x40u   /* les lignes vont du sud au nord */
#define MH_GRIB2_BAL_J_CONSECUTIF 0x20u /* les points voisins dans le flux sont en colonne */
#define MH_GRIB2_BAL_ALTERNE 0x10u     /* une ligne sur deux est parcourue à l'envers */
#define MH_GRIB2_BAL_DECAL_I_IMPAIR 0x08u
#define MH_GRIB2_BAL_DECAL_I_PAIR 0x04u
#define MH_GRIB2_BAL_DECAL_J 0x02u
#define MH_GRIB2_BAL_NI_REDUIT 0x01u

typedef struct {
	int etat;	 /* MH_GRIB2_OK, ou MH_GRIB2_E_GRILLE si la grille est refusée */
	uint16_t modele; /* numéro du template 3.x */
	uint32_t ni, nj; /* points par ligne, nombre de lignes */
	uint32_t points; /* ni × nj */
	uint8_t balayage;
	/* Premier point du flux (décalages d'un demi-pas compris) et pas SIGNÉS, en degrés :
	 * pas_i > 0 vers l'est, pas_j > 0 vers le nord. lon0 est ramenée dans [0, 360[. */
	double lat0, lon0, pas_i, pas_j;
	int periodique; /* 1 si la grille fait le tour de la Terre en longitude */
} mh_grib2_grille;

typedef struct {
	/* message */
	size_t message;	 /* rang du message dans le fichier, à partir de 0 */
	size_t decalage; /* position du message dans le tampon */
	uint8_t discipline;
	uint16_t centre, sous_centre;
	uint8_t tables, tables_locales;
	uint8_t sens_reference; /* table 1.2 : 0 analyse, 1 début de prévision… */
	int64_t reference;	/* temps de référence, secondes Unix UTC */
	/* produit (section 4) */
	int etat_produit; /* MH_GRIB2_OK, ou MH_GRIB2_E_PRODUIT : catégorie et numéro seuls sont lus */
	uint16_t modele_produit;
	uint8_t categorie, numero;
	uint8_t unite_temps;  /* table 4.4 */
	int32_t echeance;     /* dans cette unité */
	int echeance_connue;  /* 1 si l'unité se convertit en secondes */
	int64_t echeance_s;
	int64_t validite;     /* reference + échéance ; fin de l'intervalle pour un produit 4.8 */
	int validite_connue;
	uint8_t niveau_type;  /* table 4.5 : 1 sol, 100 isobare, 103 hauteur au-dessus du sol… */
	int niveau_connu;
	double niveau;	      /* dans l'unité de la table 4.5 (m pour 103, Pa pour 100) */
	uint8_t niveau2_type; /* 255 = absent */
	int niveau2_connu;
	double niveau2;
	int intervalle;		/* 1 pour un produit 4.8 */
	uint8_t statistique;	/* table 4.10 : 0 moyenne, 1 cumul, 2 maximum, 3 minimum… */
	uint32_t duree;		/* longueur de l'intervalle, dans l'unité duree_unite */
	uint8_t duree_unite;
	/* grille (section 3) */
	mh_grib2_grille grille;
	/* données (sections 5 à 7) */
	int etat_donnees; /* MH_GRIB2_OK, MH_GRIB2_E_DONNEES ou MH_GRIB2_E_BITMAP */
	uint16_t modele_donnees;
	uint8_t bits;	    /* bits par valeur */
	uint32_t valeurs;   /* valeurs codées dans la section 7 */
	uint8_t bitmap;	    /* indicateur de la section 6 : 0, 254 ou 255 */
} mh_grib2_champ;

/* ---- Lecture d'un fichier ------------------------------------------------------------------ */

typedef struct mh_grib2 mh_grib2;

/*
 * Ouvre un tampon GRIB2 (un ou plusieurs messages collés, rien entre eux). Le tampon N'EST PAS
 * copié : il doit rester en place jusqu'à mh_grib2_fermer. Seuls les en-têtes sont lus ; aucune
 * valeur n'est décodée. Un champ dont la grille, le produit ou les données ne sont pas pris en
 * charge est listé avec son état de refus ; une structure invalide refuse tout le fichier.
 * `err` (facultatif) reçoit une phrase en français. Rend un mh_grib2_code.
 */
[[nodiscard]] int mh_grib2_ouvrir(const uint8_t *donnees, size_t taille, const mh_grib2_limites *limites,
				  mh_grib2 **fichier, char *err, size_t err_taille);
void mh_grib2_fermer(mh_grib2 *fichier);

size_t mh_grib2_nombre(const mh_grib2 *fichier);
/* Nul si le rang est hors liste. */
const mh_grib2_champ *mh_grib2_champ_n(const mh_grib2 *fichier, size_t rang);

/* ---- Recherche d'un champ ------------------------------------------------------------------ */

/* -1 dans un champ entier = n'importe lequel. Le niveau n'est comparé que si avec_niveau != 0. */
typedef struct {
	int discipline, categorie, numero;
	int niveau_type;
	int avec_niveau;
	double niveau;
} mh_grib2_id;

/* Identifiants des grandeurs utiles au retard troposphérique (tables 4.1 et 4.2 de l'OMM).
 * NON VÉRIFIÉS sur de vrais fichiers du DWD ou d'ECMWF : voir docs/hub-c/grib2.md. */
extern const mh_grib2_id MH_GRIB2_PRESSION_SOL;	  /* 0/3/0 au sol (PS, sp), Pa */
extern const mh_grib2_id MH_GRIB2_TEMPERATURE_2M; /* 0/0/0 à 2 m (T_2M, 2t), K */
extern const mh_grib2_id MH_GRIB2_ROSEE_2M;	  /* 0/0/6 à 2 m (TD_2M, 2d), K */
extern const mh_grib2_id MH_GRIB2_HUMIDITE_2M;	  /* 0/1/1 à 2 m (RELHUM_2M), % */
extern const mh_grib2_id MH_GRIB2_VAPEUR_INTEGREE; /* 0/1/64, tout niveau (TQV, tcwv), kg/m² */
extern const mh_grib2_id MH_GRIB2_ALTITUDE_SOL;	  /* 0/3/6 au sol (HSURF), m */

/* Premier champ de rang >= depuis qui correspond. MH_GRIB2_E_INTROUVABLE s'il n'y en a pas. */
[[nodiscard]] int mh_grib2_trouver(const mh_grib2 *fichier, const mh_grib2_id *id, size_t depuis, size_t *rang);

/* ---- Valeurs d'un champ -------------------------------------------------------------------- */

/* Valeurs dans l'ordre du flux (mode de balayage du fichier), une par point de grille. Une valeur
 * manquante (bitmap, ou valeur manquante du codage complexe) vaut NaN ici ; mh_grib2_point ne rend
 * JAMAIS un NaN : il rend MH_GRIB2_E_MANQUANT. */
typedef struct {
	double *v;
	size_t n;
	size_t manquants;
} mh_grib2_valeurs;

[[nodiscard]] int mh_grib2_decoder(const mh_grib2 *fichier, size_t rang, mh_grib2_valeurs *valeurs, char *err,
				   size_t err_taille);
void mh_grib2_valeurs_liberer(mh_grib2_valeurs *valeurs);

/* ---- Lecture en un point ------------------------------------------------------------------- */

typedef enum {
	MH_GRIB2_BILINEAIRE = 0, /* les quatre nœuds voisins */
	MH_GRIB2_PLUS_PROCHE = 1,
} mh_grib2_interpolation;

/* Position du nœud (i, j) dans l'ordre de balayage (i le long d'une ligne, j d'une ligne à
 * l'autre), et son rang dans le flux des valeurs. */
[[nodiscard]] int mh_grib2_noeud(const mh_grib2_grille *grille, uint32_t i, uint32_t j, double *lat, double *lon,
				 size_t *rang);

/*
 * Valeur au point (lat, lon) en degrés (longitude quelconque, ramenée modulo 360). Hors de la
 * grille : MH_GRIB2_E_HORS_GRILLE. Une valeur manquante parmi les nœuds utiles :
 * MH_GRIB2_E_MANQUANT. Un point exactement sur un nœud ou sur un bord ne lit que les nœuds de
 * poids non nul. `valeur` n'est écrite qu'en cas de succès.
 */
[[nodiscard]] int mh_grib2_point(const mh_grib2_grille *grille, const mh_grib2_valeurs *valeurs, double lat,
				 double lon, mh_grib2_interpolation mode, double *valeur);

/* ---- Unités -------------------------------------------------------------------------------- */

/* Chaque conversion vérifie son domaine et rend MH_GRIB2_E_VALEUR sinon ; rien n'est écrit alors. */
[[nodiscard]] int mh_grib2_pa_vers_hpa(double pa, double *hpa);
[[nodiscard]] int mh_grib2_k_vers_c(double k, double *c);
/* Humidité relative (%) d'après la température et le point de rosée (K), formule de Magnus sur
 * l'eau liquide (coefficients d'Alduchov et Eskridge, 1996). */
[[nodiscard]] int mh_grib2_humidite_relative(double t_k, double td_k, double *pourcent);
/* Point de rosée (K) d'après la température (K) et l'humidité relative (%), même formule. */
[[nodiscard]] int mh_grib2_point_de_rosee(double t_k, double pourcent, double *td_k);

/* ---- Enveloppe bzip2 (fichiers « .grib2.bz2 » du DWD) -------------------------------------- */

/* Vrai si le tampon commence par la signature bzip2 (« BZh1 » à « BZh9 »). */
[[nodiscard]] int mh_grib2_bz2_reconnu(const uint8_t *donnees, size_t taille);
/*
 * Décompresse un flux bzip2 complet (plusieurs flux collés acceptés) dans un tampon alloué, à
 * libérer par free(). `sortie_max` est obligatoire (> 0) : au-delà, MH_GRIB2_E_LIMITE (bombe de
 * décompression). Sommes de contrôle de chaque bloc et du flux vérifiées. Les blocs « mélangés »
 * (format d'avant bzip2 0.9.5) sont refusés.
 */
[[nodiscard]] int mh_grib2_bz2_decompresser(const uint8_t *donnees, size_t taille, size_t sortie_max,
					    uint8_t **sortie, size_t *sortie_taille, char *err, size_t err_taille);

#endif
