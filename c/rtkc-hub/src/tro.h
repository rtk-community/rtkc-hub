/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Délais troposphériques au format SINEX-TRO 2.00 de l'IGS (R. Pacione, J. Douša, décembre 2020),
 * PROPRE AU HUB C (décision du propriétaire du 14/12/2026). Code écrit d'après la notice publique
 * du format seulement.
 *
 * Ce que le hub sait déjà : le PPP temps réel des bases (gnss-ppp) estime le retard zénithal humide
 * (état ZWD du filtre, colonne base_ppp.ztd_wet) au-dessus du modèle hydrostatique de Saastamoinen
 * en atmosphère standard (models::saastamoinen_zenith, porté dans c_port : ge_saastamoinen_zenith).
 * Le retard zénithal total est leur somme : ZTD = ZHD(position) + ZWD estimé. La part hydrostatique
 * vient du modèle (aucune pression mesurée) : seul le total TROTOT est publié, jamais TRODRY ni
 * TROWET, qui feraient croire à une mesure de la vapeur d'eau. Le PPP n'estime ni gradients ni
 * écart-type gardé : aucune colonne TGNTOT, TGETOT ni STDDEV n'est écrite.
 *
 * Tout est pur (ni base, ni réseau, ni horloge) : écriture d'un fichier par base et par jour UTC,
 * lecture bornée d'un fichier SINEX-TRO 2.00 (essais de relecture, et produits publics de
 * référence pour le contrôle croisé). Essais : tests/test_tro.c ; fuzz : fuzz/fuzz_tro.c.
 */
#ifndef MH_TRO_H
#define MH_TRO_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

/* Valeur indéfinie du format (« -999 » entier, « -999.000 » réel, sans facteur d'échelle). */
#define MH_TRO_INDEFINI (-999.0)
/* Bornes de la lecture (fichier lu en entier par l'appelant, borné par lui). */
#define MH_TRO_LIGNE_MAX 4096
#define MH_TRO_COLONNES_MAX 64
#define MH_TRO_SITES_MAX 10000
#define MH_TRO_LIGNES_SOL_MAX 2000000

/* ---- Temps --------------------------------------------------------------------------------- */

/* Secondes Unix (UTC) → année, jour de l'année (1 à 366), seconde du jour. */
void mh_tro_jour(int64_t t, int32_t *annee, int32_t *jour, int32_t *seconde);
/* Année, jour de l'année, seconde du jour → secondes Unix ; faux si hors bornes. */
NODISCARD bool mh_tro_unix(int32_t annee, int32_t jour, int32_t seconde, int64_t *t);
/* « AAAA-MM-JJ » → secondes Unix de 00:00 UTC ; faux si la date n'existe pas (1980 à 2099). */
NODISCARD bool mh_tro_date(const char *s, size_t n, int64_t *t);

/* ---- Calcul du délai total ----------------------------------------------------------------- */

/* ZHD de Saastamoinen en atmosphère standard à la position ECEF (m), comme le filtre PPP
 * (Geodetic::from_ecef puis saastamoinen_zenith) ; faux si la position n'est pas finie. */
NODISCARD bool mh_tro_zhd(const double xyz[3], double *zhd);

/* ---- Écriture ------------------------------------------------------------------------------ */

typedef struct {
	int64_t t;  /* secondes Unix UTC (instant écrit par gnss-ppp) */
	double ztd; /* m */
	int32_t nsat; /* < 0 : inconnu */
} mh_tro_point;

typedef struct {
	char agence[4];          /* 3 lettres ou chiffres en capitales (« MLP » par défaut) */
	char site[10];           /* code de 4 à 9 caractères (mh_tro_code_site) */
	char description[23];    /* texte libre, ASCII imprimable (point de montage) */
	int64_t jour;            /* 00:00 UTC du jour du fichier (secondes Unix) */
	int64_t cree;            /* instant de création du fichier (secondes Unix) */
	int32_t echantillon_s;   /* intervalle d'écriture des solutions (s), > 0 */
	bool a_position;         /* position de la base (SITE/ID, SITE/COORDINATES) */
	double xyz[3];
	char repere[7];          /* repère de la position (« ITRF20 »…), « - » si inconnu */
	char antenne[21];        /* type d'antenne, « - » si inconnu */
	char recepteur[21];      /* type de récepteur, « - » si inconnu */
	char logiciel[41];       /* « RTK Community hub C x.y.z » */
} mh_tro_meta;

/* Code de site SINEX-TRO d'un point de montage : le point de montage en capitales s'il a déjà la
 * forme d'un nom long RINEX 3 (9 lettres ou chiffres), sinon ses 4 premières lettres ou chiffres
 * (complétés par « 0 »), « 00 », puis le pays (3 lettres de bases.country, « XXX » sinon). */
void mh_tro_code_site(const char *mp, const char *pays, char out[10]);
/* Nom de fichier conseillé par la notice (§ 4.1), en capitales :
 * AAA1DEMRTS_AAAAJJJ0000_01D_<échantillon>_<SITE>_TRO.TRO */
void mh_tro_nom_fichier(const mh_tro_meta *m, char out[80]);
/* Écrit le fichier entier dans `out` (points triés par l'appelant, tous dans le jour) : 0, ou -1
 * (mémoire, ou méta invalide). */
NODISCARD int mh_tro_ecrire(const mh_tro_meta *m, const mh_tro_point *p, size_t n, mh_buf *out);

/* ---- Lecture ------------------------------------------------------------------------------- */

typedef struct {
	char code[10];
	bool a_xyz;
	double xyz[3]; /* SITE/COORDINATES */
} mh_tro_site;

typedef struct {
	uint32_t site;   /* rang dans sites */
	int64_t t;       /* secondes Unix UTC (temps GNSS ramené à l'UTC) */
	bool a_ztd, a_sigma, a_gn, a_ge;
	double ztd, sigma, gn, ge; /* m */
} mh_tro_ligne;

typedef struct {
	char agence[4];
	char version[8];
	bool temps_gnss;        /* TIME SYSTEM G : temps GPS, ramené à l'UTC (-18 s) */
	int32_t echantillon_s;  /* TROPO SAMPLING INTERVAL, 0 si absent */
	mh_tro_site *sites;
	size_t nsites;
	mh_tro_ligne *lignes;
	size_t nlignes;
	size_t rejetees;        /* lignes de TROP/SOLUTION illisibles (ignorées) */
} mh_tro_fichier;

/* Lit un fichier SINEX-TRO 2.00. `site` non nul : ne garde que les lignes de ce site (code
 * complet, ou ses 4 premiers caractères). 0, ou -1 et le motif dans err (le fichier est alors
 * vide). À libérer par mh_tro_liberer dans les deux cas. */
NODISCARD int mh_tro_lire(const char *s, size_t n, const char *site, mh_tro_fichier *f, char *err, size_t el);
void mh_tro_liberer(mh_tro_fichier *f);

#endif
