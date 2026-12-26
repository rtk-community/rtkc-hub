/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Météo GNSS, fonction 3 (décision du propriétaire du 14/12/2026) : surveillance de l'ionosphère,
 * PROPRE AU HUB C. Partie pure (essais : tests/test_iono.c, fuzz/fuzz_iono.c).
 *
 * ROTI (Rate Of TEC change Index, Pi et al. 1997) calculé par nous à partir des phases bi-fréquence
 * que les bases envoient déjà :
 *   - TEC oblique relatif (STEC, TECU) par la combinaison sans géométrie des phases :
 *       STEC = (L1 − L2) / (40,3·10¹⁶ · (1/f2² − 1/f1²)), L en mètres (phase × c / f) ;
 *     l'ambiguïté inconnue est constante sur un arc continu et disparaît dans la dérivée ;
 *   - échantillons pris sur la grille de 30 s (à ± 0,5 s), un arc se rompt sur un saut de cycle,
 *     un verrou repris, un changement de signal ou un trou ;
 *   - ROT = ΔSTEC / Δt en TECU/min entre deux échantillons consécutifs (Δt = 30 s ± 1 s) ;
 *   - ROTI = √(⟨ROT²⟩ − ⟨ROT⟩²) par satellite sur des blocs de 5 min alignés (au moins
 *     MH_ROTI_MIN_ROT valeurs) ; résumé du bloc : nombre de satellites, médiane, maximum.
 *   - masque d'élévation réglable (0 : tous les satellites, même sans élévation connue).
 * AUCUN SEUIL INVENTÉ : le ROTI est rendu brut (TECU/min).
 *
 * Indice Kp planétaire (NOAA SWPC, produit public JSON, adresse réglable) : lecture bornée des
 * deux formes publiées (tableau de tableaux avec ligne d'en-tête, ou tableau d'objets), et échelle
 * G1 à G5 publiée par la NOAA (G1 : Kp 5, G2 : 6, G3 : 7, G4 : 8 y compris 9−, G5 : 9).
 */
#ifndef MH_IONO_H
#define MH_IONO_H

#include <stddef.h>
#include <stdint.h>

#include "buf.h"
#include "compat.h"

#include "gnss_codec/gc_sat.h"

#define MH_ROTI_PAS_S 30
#define MH_ROTI_BLOC_S 300
#define MH_ROTI_MIN_ROT 5
#define MH_ROTI_SATS_MAX 160

typedef struct {
	gc_sat sat;
	bool a_prec;       /* échantillon précédent sur l'arc */
	double t_prec, stec_prec;
	uint32_t n;        /* ROT du bloc en cours */
	double somme, carres;
} mh_roti_sat;

typedef struct {
	gc_sat sat;
	double roti;       /* TECU/min */
	uint32_t n;        /* ROT utilisés */
} mh_roti_val;

typedef struct {
	int64_t debut;     /* début du bloc (secondes Unix UTC, multiple de 300) */
	size_t n;          /* satellites avec un ROTI */
	mh_roti_val v[MH_ROTI_SATS_MAX];
	double mediane, max; /* NAN si n = 0 */
	gc_sat sat_max;
} mh_roti_bloc;

typedef struct {
	double masque_deg;
	double phase_s; /* position de la grille de mesure dans la demi-minute UTC */
	bool a_bloc;
	int64_t bloc;      /* début du bloc en cours */
	mh_roti_sat s[MH_ROTI_SATS_MAX];
	size_t ns;
	bool pret;         /* un bloc fermé attend dans `ferme` */
	mh_roti_bloc ferme;
	uint64_t ecartes_elev, ruptures, hors_grille;
} mh_roti;

void mh_roti_init(mh_roti *r, double masque_deg);
/* Une observation : satellite, instant (secondes Unix UTC), STEC (TECU), rupture d'arc,
 * élévation (degrés, NAN si inconnue). Un bloc qui se termine est fermé (mh_roti_pret). */
void mh_roti_obs(mh_roti *r, gc_sat sat, double t, double stec, bool rupture, double elev_deg);
/* Bloc fermé disponible ? Le prend (copie) et le retire. */
NODISCARD bool mh_roti_prendre(mh_roti *r, mh_roti_bloc *out);
/* Bloc en JSON compact (rangé par mh-qc, relu par le hub) :
 * {"t":"AAAA-MM-JJTHH:MM:SSZ","n":N,"median":x|null,"max":x|null,"max_sat":"G05"|null,
 *  "sats":{"G05":x,…}} ; ROTI en TECU/min au millième. 0, ou -1 (mémoire). */
NODISCARD int mh_roti_bloc_json(const mh_roti_bloc *b, mh_buf *out);
/* STEC (TECU) des phases (cycles) de deux fréquences (Hz) : faux si les fréquences sont égales,
 * nulles ou non finies. */
NODISCARD bool mh_roti_stec(double phase1, double f1, double phase2, double f2, double *stec);

/* ---- Indice Kp ----------------------------------------------------------------------------- */

#define MH_KP_ENTREE_MAX ((size_t)8 * 1024 * 1024)
#define MH_KP_POINTS_MAX 100000

typedef struct {
	int64_t t;  /* secondes Unix UTC */
	double kp;  /* 0 à 9 */
} mh_kp_point;

typedef struct {
	mh_kp_point *p; /* triés par t, sans doublon */
	size_t n;
	size_t rejetes; /* lignes illisibles ignorées */
} mh_kp_serie;

/* Lit un produit JSON de la NOAA : 0, ou -1 et le motif dans err. À libérer par mh_kp_liberer. */
NODISCARD int mh_kp_lire(const char *s, size_t n, mh_kp_serie *out, char *err, size_t el);
void mh_kp_liberer(mh_kp_serie *s);
/* Échelle G de la NOAA : 0 (sous G1) à 5. */
int mh_kp_echelle_g(double kp);
/* « AAAA-MM-JJ HH:MM:SS[.fff] » ou « …THH:MM:SS[Z] » → secondes Unix ; faux si illisible. */
NODISCARD bool mh_kp_temps(const char *s, size_t n, int64_t *t);

#endif
