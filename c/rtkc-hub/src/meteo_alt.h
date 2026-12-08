/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS : CORRECTION D'ALTITUDE des valeurs météo, PROPRE AU HUB C. Guide :
 * docs/guides/meteo-altitude-ign.md. Essais : tests/test_meteo_alt.c ; fuzz : fuzz/fuzz_meteo_alt.c.
 *
 * Pourquoi : une pression (ou une température) donnée par une source se rapporte à l'altitude de
 * SA station ou du terrain de SON modèle, pas à celle de l'antenne de la base. Pour le retard sec
 * (ZHD), 1 hPa d'erreur vaut environ 2,3 mm ; or la pression change d'environ 1 hPa tous les 8 m
 * près du niveau de la mer. L'écart d'altitude est donc l'erreur dominante, bien avant la source.
 *
 * Ce n'est PAS un module de MH_METEO_MODULES : il ne fait aucun appel réseau, il n'a pas de réponse à
 * analyser. C'est une bibliothèque, appelée par les modules (ou par le socle) APRÈS l'analyse d'une
 * réponse, qui transforme une `mh_meteo_obs` (altitude de la source) en une autre (altitude de
 * l'antenne) et dit comment. Le réglage (plafond d'écart, méthode) a sa propre forme JSON : le socle
 * le range sous une clé de son réglage, l'écran d'administration l'affiche (guide, § « Pour
 * l'administration »).
 *
 * Deux méthodes barométriques (voir le guide pour les formules et les chiffres) :
 *   - « standard » : atmosphère standard internationale (gradient 6,5 K/km, 288,15 K au niveau de la
 *     mer), la température réelle n'entre pas ;
 *   - « température » : même gradient, mais parti de la température RÉELLE de la source (T2m, en
 *     kelvins). Demande une température ; sans elle, REFUS (jamais de repli en silence quand ce
 *     mode est demandé).
 *   - « auto » (défaut) : « température » si la température est présente, sinon « standard » ; la
 *     méthode réellement employée est toujours rendue.
 *
 * Aucune altitude devinée : l'altitude de la source est celle que la source donne, sinon celle du
 * relief IGN installé (relief.h), sinon REFUS « relief non installé ». L'altitude de l'antenne est la
 * hauteur ellipsoïdale de la base moins l'ondulation du géoïde (geoide.h). Au-delà du plafond
 * d'écart d'altitude, REFUS. Le plafond est un réglage de l'administrateur, à 0 par défaut (aucune
 * correction d'un écart non nul tant qu'il n'a pas choisi).
 *
 * L'humidité relative ne se corrige pas par ce calcul : une valeur corrigée n'en porte plus.
 */
#ifndef MH_METEO_ALT_H
#define MH_METEO_ALT_H

#include <stdint.h>

#include <jansson.h>

#include "compat.h"
#include "geoide.h"
#include "meteo_sources.h"
#include "relief.h"

/* ---- Constantes physiques (valeurs de la norme ISO 2533 / atmosphère standard) -------------- */

#define MH_MALT_G 9.80665        /* m/s² */
#define MH_MALT_R_AIR 287.0531   /* J/(kg·K) : 8,314462618 / 0,0289644 */
#define MH_MALT_T0_K 288.15      /* K au niveau de la mer */
#define MH_MALT_GRADIENT 0.0065  /* K/m */
#define MH_MALT_GRADIENT_MAX 0.0098 /* K/m : adiabatique sec, borne physique haute */
#define MH_MALT_ZERO_C 273.15

/* Altitudes acceptées (m) : la troposphère de l'atmosphère standard ; au-delà, refus. */
#define MH_MALT_H_MIN (-500.0)
#define MH_MALT_H_MAX 9000.0
/* Borne du réglage « plafond d'écart d'altitude » (m). */
#define MH_MALT_PLAFOND_MAX 5000.0

typedef enum { MH_MALT_AUTO = 0, MH_MALT_STANDARD, MH_MALT_TEMPERATURE, MH_MALT_METHODES } mh_malt_methode;

typedef enum {
	MH_MALT_OK = 0,
	MH_MALT_E_ENTREE,      /* valeur non finie ou hors bornes de la grandeur */
	MH_MALT_E_ALTITUDE,    /* altitude aberrante (hors de MH_MALT_H_MIN..MAX) */
	MH_MALT_E_TEMPERATURE, /* méthode « température » sans température, ou température aberrante */
	MH_MALT_E_ECART,       /* écart d'altitude au-dessus du plafond réglé */
	MH_MALT_E_RESULTAT,    /* valeur corrigée hors des bornes de la grandeur */
	MH_MALT_E_RELIEF_NON_INSTALLE, /* aucun dossier de relief IGN */
	MH_MALT_E_RELIEF_HORS, /* aucune dalle IGN ne couvre le point */
	MH_MALT_E_RELIEF,      /* relief illisible ou valeur absente */
	MH_MALT_E_GEOIDE,      /* ondulation du géoïde indisponible (grille absente, hors grille…) */
	MH_MALT_ETATS
} mh_malt_etat;

/* Texte court et stable : « ok », « entree », « altitude », « temperature », « ecart_trop_grand »,
 * « resultat », « relief_non_installe », « relief_hors_couverture », « relief », « geoide ». */
const char *mh_malt_raison(mh_malt_etat e);
/* « auto », « standard », « temperature ». */
const char *mh_malt_methode_str(mh_malt_methode m);

/* ---- Réglage ---------------------------------------------------------------------------------- */

typedef struct {
	double ecart_max_m; /* plafond de |altitude antenne − altitude source| ; 0 = aucun écart non nul */
	mh_malt_methode methode;
} mh_malt_reglage;

void mh_malt_reglage_defaut(mh_malt_reglage *g);
/* Bornes : plafond fini dans [0, MH_MALT_PLAFOND_MAX], méthode connue. */
NODISCARD bool mh_malt_reglage_ok(const mh_malt_reglage *g, char *err, size_t el);
/* Lecture STRICTE (champ inconnu, type faux, hors bornes : faux, *g remis au défaut). `j` nul : défaut. */
NODISCARD bool mh_malt_reglage_de_json(const json_t *j, mh_malt_reglage *g);
NODISCARD json_t *mh_malt_reglage_vers_json(const mh_malt_reglage *g);

/* ---- Formules pures ------------------------------------------------------------------------------ */

/* Pression à l'altitude h_a d'après celle à l'altitude h_s, atmosphère standard seule :
 * p_a = p_s × (T(h_a) / T(h_s))^n, T(h) = 288,15 − 0,0065 h, n = g / (R × 0,0065) ≈ 5,2559. Faux si une
 * entrée n'est pas finie ou si une altitude sort de la troposphère admise. */
NODISCARD bool mh_malt_p_standard(double p_s, double h_s, double h_a, double *p_a);
/* Même formule, partie de la température réelle t_s_c (°C) à l'altitude de la source :
 * T(h_a) = T_s − 0,0065 (h_a − h_s). Faux si une entrée est aberrante. */
NODISCARD bool mh_malt_p_temperature(double p_s, double t_s_c, double h_s, double h_a, double *p_a);
/* Pression avec un gradient donné (K/m, 0 permis = couche isotherme), pour borner l'incertitude. */
NODISCARD bool mh_malt_p_gradient(double p_s, double t_s_c, double h_s, double h_a, double gradient, double *p_a);
/* Température à l'altitude h_a : t_s − 0,0065 (h_a − h_s). */
NODISCARD bool mh_malt_t_gradient(double t_s_c, double h_s, double h_a, double gradient, double *t_a);
/* Incertitude de la pression corrigée (hPa) : plus grand écart entre la valeur corrigée (6,5 K/km) et
 * celle qu'on aurait avec un gradient de 0 ou de 9,8 K/km (bornes physiques d'une couche stable ou
 * neutre). Vaut faux si une entrée est aberrante. Ne contient NI l'erreur de la pression source, NI
 * l'écart de la température réelle à la standard pour la méthode « standard ». */
NODISCARD bool mh_malt_incertitude_p(double p_s, double t_s_c, double h_s, double h_a, double *u_hpa);

/* ---- Valeur corrigée et sa qualité ------------------------------------------------------------------ */

typedef enum { MH_MALT_ORIG_SOURCE = 0, MH_MALT_ORIG_RELIEF_IGN, MH_MALT_ORIG_N } mh_malt_origine;
/* « source » (donnée par la source de la mesure), « relief_ign » (relief IGN installé). */
const char *mh_malt_origine_str(mh_malt_origine o);

/* Ce que l'administration affiche pour chaque valeur corrigée. */
typedef struct {
	bool corrigee;            /* faux : refus, voir `etat` ; les autres champs sont alors à 0 */
	mh_malt_etat etat;
	double avant, apres;      /* valeur de la source, valeur à l'altitude de l'antenne */
	double h_source_m, h_antenne_m;
	double ecart_m;           /* h_antenne − h_source : < 0 si l'antenne est plus basse */
	double plafond_m;         /* plafond réglé à ce moment */
	mh_malt_methode methode;  /* méthode réellement employée (jamais « auto ») */
	mh_malt_origine origine_h_source;
	char geoide[16];          /* identifiant du géoïde de l'altitude de l'antenne (« raf20 »), ou vide */
	double incertitude;       /* hPa (pression) ou K (température) ; voir `incertitude_complete` */
	bool incertitude_complete; /* faux pour la méthode « standard » : la température réelle n'y entre pas */
} mh_malt_corr;

/* Pression (hPa). `t_c` n'est lue que si a_t. */
NODISCARD mh_malt_etat mh_malt_corriger_p(const mh_malt_reglage *g, double p_hpa, bool a_t, double t_c,
					  double h_source, mh_malt_origine orig, double h_antenne, mh_malt_corr *q);
/* Température (°C), toujours au gradient standard (indicatif : la température n'entre pas dans le
 * retard sec). */
NODISCARD mh_malt_etat mh_malt_corriger_t(const mh_malt_reglage *g, double t_c, double h_source,
					  mh_malt_origine orig, double h_antenne, mh_malt_corr *q);

/* Une observation entière : `out` reçoit p et t corrigées (si présentes dans `in` ET corrigeables),
 * h_ref_m = h_antenne, a_h vrai ; l'humidité relative est RETIRÉE (a_rh faux) dès qu'une valeur est
 * corrigée. Une grandeur refusée est RETIRÉE de `out` (jamais gardée à l'altitude de la source sous
 * l'étiquette de l'antenne) et sa qualité dit pourquoi. Rend OK si au moins une grandeur est
 * corrigée, sinon la raison du refus de la pression (ou de la température à défaut). */
NODISCARD mh_malt_etat mh_malt_corriger_obs(const mh_malt_reglage *g, const mh_meteo_obs *in, double h_source,
					    mh_malt_origine orig, double h_antenne, mh_meteo_obs *out,
					    mh_malt_corr *qp, mh_malt_corr *qt);

/* JSON de qualité pour l'écran d'administration (voir le guide) ; nul si mémoire. */
json_t *mh_malt_corr_json(const mh_malt_corr *q);

/* ---- Altitudes (géoïde, relief IGN) --------------------------------------------------------------------- */

/* Altitude de l'antenne : hauteur ellipsoïdale − ondulation du géoïde. `modele` : MH_GD_AUTO ou un
 * mh_gd_id (le géoïde du relief s'obtient par mh_alt_geoide_du_relief). Rend le géoïde employé dans
 * *utilise (même en cas d'échec : celui qui manque) et, si `detail` n'est pas nul, la raison de
 * geoide.h. Aucune valeur sans grille. */
NODISCARD mh_malt_etat mh_malt_antenne(mh_gd_cache *gd, int modele, mh_gd_pays_fn pays, void *arg, double lat,
				       double lon, double h_ellipsoidale, int64_t maintenant_s, double *h_antenne,
				       mh_gd_id *utilise, const char **detail);

/* Altitude du sol IGN en (lat, lon) : relief IGN SEUL (jamais un autre modèle en silence). Refus
 * « relief_non_installe » sans dossier IGN ; `detail` donne la raison de relief.h. */
NODISCARD mh_malt_etat mh_malt_terrain(mh_rel_cache *c, double lat, double lon, int64_t maintenant_s, double *h,
				       mh_alt_datum *datum, const char **detail);

/* Altitude à laquelle l'observation se rapporte : `in->h_ref_m` si la source la donne (origine
 * « source »), sinon le sol IGN à (lat, lon) (origine « relief_ign »). Jamais d'altitude devinée. */
NODISCARD mh_malt_etat mh_malt_h_source(const mh_meteo_obs *in, mh_rel_cache *c, double lat, double lon,
					int64_t maintenant_s, double *h, mh_malt_origine *orig, const char **detail);

#endif
