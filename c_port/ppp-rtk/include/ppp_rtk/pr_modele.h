/*
 * PPP-RTK régional : le modèle d'atmosphère d'une époque, ce que le flux diffuse pour toute la région.
 *
 * Spécification : `docs/ssr/modele-regional.md` et `crates/gnss-ssr-regional/src/modele.rs` de la branche
 * `travail/ssr-regional-integrite` (lue comme spécification, réécrite ici en C23 ; pas de portage ligne à
 * ligne, donc pas d'oracle Rust).
 *
 *  - Ionosphère, par satellite : le retard oblique vu des stations qui ont fixé ce satellite est un plan en
 *    fonction de la position (valeur au centre du réseau, pente nord, pente est). Chaque station garde un
 *    décalage inconnu par constellation (biais de son récepteur), estimé avec les plans : un décalage
 *    commun à tous les satellites ne gêne pas l'utilisateur, qui ne se sert que de différences entre
 *    satellites. Ce que le plan n'explique pas à chaque station (son résidu) est diffusé avec lui, et
 *    interpolé entre les stations voisines.
 *  - Troposphère : le retard humide au zénith de chaque station, ramené à une hauteur commune ;
 *    l'utilisateur y ajuste un plan local, les stations proches pesant le plus.
 *  - Fermeture : avec quatre stations ou plus, chaque station est retirée tour à tour et prédite par les
 *    autres, exactement comme le fera l'utilisateur ; l'écart quadratique est la mesure directe de ce que
 *    vaut la correction. C'est lui qui sert d'incertitude, plafonné près d'une station par une loi de
 *    distance, et augmenté hors de l'enveloppe des stations.
 *
 * Unités : mètres partout (l'ionosphère est le retard oblique sur la première fréquence ; 1 TECU = 16,2 cm
 * sur L1), kilomètres pour les coordonnées planes du réseau.
 */
#ifndef PR_MODELE_H
#define PR_MODELE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_time.h"

#define PR_MAX_STATIONS 64
#define PR_MAX_SATS 96
/* Un TECU sur L1 (m). */
#define PR_TECU_L1_M 0.1624

typedef struct {
    double sigma_iono_m;          /* écart-type au zénith du retard oblique d'un satellite fixé */
    double sigma_pente_iono_m_km; /* a priori d'une pente ionosphérique */
    double sigma_zwd_m;           /* écart-type plancher du retard humide d'une station */
    double sigma_pente_zwd_m_km;  /* a priori d'une pente du retard humide */
    double portee_zwd_km;         /* portée du plan local de la troposphère : poids exp(−d²/2L²) */
    double rayon_residus_km;      /* adoucit l'interpolation des résidus ionosphériques : poids 1/(d² + r²) */
    /* Incertitude selon la distance d à la station la plus proche : √(base² + (pente·d)²). Sert seule sans
     * fermeture, et plafonne la fermeture près d'une station. */
    double iono_base_m, iono_par_km;
    double zwd_base_m, zwd_par_km;
    /* Incertitude ajoutée par kilomètre hors de l'enveloppe des stations. */
    double iono_hors_par_km, zwd_hors_par_km;
    double zwd_station_max_m;     /* incertitude maximale du retard humide d'une station pour entrer dans le modèle */
    double rejet_sigma;           /* rejet d'une station pour un satellite : en écarts-types… */
    double rejet_min_m;           /* …et au moins cela */
    double masque_deg;
} pr_reglages_modele;
/* Les réglages de la spécification, convertis en mètres. */
void pr_reglages_modele_defaut(pr_reglages_modele *r);

/* Plan d'une grandeur autour du centre du réseau : valeur, pentes par km, covariance (vv, vn, ve, nn, ne, ee). */
typedef struct {
    double valeur, nord, est;
    double cov[6];
} pr_plan;
double pr_plan_en(const pr_plan *p, double nord_km, double est_km);
double pr_plan_variance(const pr_plan *p, double nord_km, double est_km);

typedef struct {
    gc_sat sat;
    pr_plan plan;
    size_t n;                          /* stations qui portent ce satellite */
    uint16_t station[PR_MAX_STATIONS]; /* leur rang dans le message */
    double residu_m[PR_MAX_STATIONS];  /* ce que le plan n'explique pas à chacune */
    bool has_fermeture;
    double fermeture_m;
} pr_iono_sat;

typedef struct {
    size_t n;
    uint16_t station[PR_MAX_STATIONS];
    double zwd_m[PR_MAX_STATIONS]; /* retard humide au zénith, ramené à la hauteur h0 */
    double h0_m, h_min_m, h_max_m;
    bool has_fermeture;
    double fermeture_m;
} pr_tropo;

/* Les corrections d'une époque : un message du flux. */
typedef struct {
    ge_epoch t;
    double lat0, lon0; /* centre du réseau (radians) */
    size_t n_stations;
    double nord_km[PR_MAX_STATIONS], est_km[PR_MAX_STATIONS];
    size_t n_iono;
    pr_iono_sat iono[PR_MAX_SATS];
    bool has_tropo;
    pr_tropo tropo;
    size_t n_ecartes; /* (station, satellite) écartés par le contrôle des résidus */
} pr_corrections;

/* Ce qu'une station a mesuré à cette époque. */
typedef struct {
    gc_sat sat;
    double el_rad;
    double iono_m; /* retard oblique sur la première fréquence, à un décalage par station et par constellation près */
} pr_oblique;
typedef struct {
    double lat, lon, h_m; /* radians, mètres */
    const pr_oblique *obliques;
    size_t n_obliques;
    bool has_zwd;
    double zwd_m, sigma_zwd_m;
} pr_station;

/* Coordonnées planes (nord, est en km) d'un point autour du centre. */
void pr_plan_local(double lat0, double lon0, double lat, double lon, double *nord_km, double *est_km);
/* Distance (km) d'un point à l'enveloppe convexe des stations : 0 dedans. */
double pr_hors_du_reseau_km(const double *nord_km, const double *est_km, size_t n, double nord, double est);

/* Ajuste le modèle d'une époque. GC_OK ; GC_NONE (aucune station, ou rien d'ajustable) ; GC_ERR_NULL ;
 * GC_ERR_ARG (trop de stations) ; GC_ERR_NOMEM. */
[[nodiscard]] int pr_modele_ajuster(const pr_station *stations, size_t n, const pr_reglages_modele *r, ge_epoch t,
                                    pr_corrections *out);

/* Côté utilisateur : retard ionosphérique oblique d'un satellite au point (lat, lon), et son incertitude.
 * GC_OK ou GC_NONE (satellite absent du message). */
[[nodiscard]] int pr_modele_iono(const pr_corrections *c, const pr_reglages_modele *r, gc_sat sat, double lat, double lon,
                                 double *iono_m, double *sigma_m);
/* Retard humide au zénith au point (lat, lon, h), et son incertitude. GC_OK ou GC_NONE. */
[[nodiscard]] int pr_modele_tropo(const pr_corrections *c, const pr_reglages_modele *r, double lat, double lon, double h_m,
                                  double *zwd_m, double *sigma_m);

#endif
