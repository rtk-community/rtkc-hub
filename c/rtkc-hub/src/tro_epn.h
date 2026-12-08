/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS, fonction 2 (décision du propriétaire du 14/12/2026) : contrôle croisé des délais
 * troposphériques d'une base avec une station de référence voisine de l'EPN (produits publics
 * SINEX-TRO). Partie pure (essais : tests/test_tro_epn.c, fuzz/fuzz_tro_epn.c) :
 *   - adresse du produit à partir d'un modèle réglable ({YYYY}, {YY}, {DOY}, {WWWW}, {D}, {SITE},
 *     {SITE4}, {site4}) ;
 *   - décompression gzip bornée (produits « .gz ») ;
 *   - comparaison époque par époque : moyenne des ZTD de la base sur l'intervalle de chaque époque
 *     de référence (± la moitié de TROPO SAMPLING INTERVAL, ± 30 min s'il manque), écart brut
 *     (base − référence), et écart après réduction hydrostatique de hauteur (différence des ZHD de
 *     Saastamoinen en atmosphère standard aux deux positions ; la part humide n'est pas réduite).
 * AUCUN VERDICT : aucun seuil n'est fixé (AGENTS.md § 4 ter : un seuil se fixe par un protocole
 * commité avant la mesure) ; les écarts sont rendus bruts, avec leurs statistiques.
 */
#ifndef MH_TRO_EPN_H
#define MH_TRO_EPN_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"
#include "tro.h"

/* Bornes : fichier téléchargé (compressé ou non) et fichier décompressé. */
#define MH_EPN_BRUT_MAX ((size_t)32 * 1024 * 1024)
#define MH_EPN_TEXTE_MAX ((size_t)128 * 1024 * 1024)
#define MH_EPN_MODELE_MAX 512
/* Époques de référence gardées pour un jour (une par 30 s au plus). */
#define MH_EPN_LIGNES_MAX 2880

/* Modèle d'adresse valide (accolades connues seulement, 512 caractères au plus) ? */
NODISCARD bool mh_epn_modele_ok(const char *modele);
/* Adresse du produit du jour `jour` (00:00 UTC, secondes Unix) pour la station `site` (4 à 9
 * lettres ou chiffres) : vrai, ou faux (modèle invalide, sortie trop courte). */
NODISCARD bool mh_epn_url(const char *modele, int64_t jour, const char *site, char *out, size_t n);
/* Code de station acceptable (4 ou 9 lettres ou chiffres, capitales) ? */
NODISCARD bool mh_epn_station_ok(const char *s);

/* Décompression : 1 (gzip décompressé dans out), 0 (pas gzip : copié tel quel), -1 (gzip abîmé
 * ou plus grand que la borne de out), -2 (format « .Z » de compress : non pris en charge). */
NODISCARD int mh_epn_gunzip(const unsigned char *in, size_t n, mh_buf *out);

typedef struct {
	int64_t t;        /* époque de référence (secondes Unix UTC) */
	double ref;       /* ZTD de référence (m) */
	bool a_sigma;
	double sigma;     /* écart-type annoncé par le produit (m) */
	double base;      /* moyenne des ZTD de la base sur l'intervalle (m) */
	uint32_t nbase;   /* solutions de la base dans l'intervalle */
	double ecart;     /* base − référence (m) */
	double ecart_reduit; /* base − (référence + réduction) (m), NAN sans réduction */
} mh_epn_ligne;

typedef struct {
	size_t n;
	double moyenne, ecart_type, min, max, rms; /* m ; écart-type d'échantillon (n − 1) */
} mh_epn_stats;

typedef struct {
	mh_epn_ligne *lignes;
	size_t n;
	size_t sans_base;      /* époques de référence sans aucune solution de la base */
	size_t tronquees;      /* époques au-delà de MH_EPN_LIGNES_MAX */
	int32_t demi_fenetre_s;
	bool a_reduction;      /* les deux positions sont connues */
	double reduction;      /* ZHD(base) − ZHD(référence) (m) */
	double distance_km;    /* distance en ligne droite entre les deux positions */
	double dh_m;           /* hauteur ellipsoïdale base − référence */
	mh_epn_stats brut, reduit;
} mh_epn_comparaison;

/* Compare les points de la base (triés par t) aux lignes du site `isite` de `f` dont l'époque est
 * dans [debut, fin). base_xyz : position de la base (NAN si inconnue). 0, ou -1 (mémoire). */
NODISCARD int mh_epn_comparer(const mh_tro_point *b, size_t nb, const double base_xyz[3], const mh_tro_fichier *f,
			      size_t isite, int64_t debut, int64_t fin, mh_epn_comparaison *c);
void mh_epn_liberer(mh_epn_comparaison *c);

#endif
