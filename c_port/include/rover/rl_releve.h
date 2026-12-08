/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Port C23 d'`espace-rover/releve` (lot D). Géodésie (Lambert-93, CC42 à CC50), altitudes NGF
 * (RAF20, RAC23), implantation, point moyenné, repères (ITRF2020 → RGF93 v2b, centre de phase),
 * bloc `fr` de la position, opérations JSON de l'application ; couches GeoPackage (SQLite) dans
 * rl_couches.h. */
#ifndef RL_RELEVE_H
#define RL_RELEVE_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "rover/rv_json.h"

/* ---- geodesie ---- */
#define RL_A 6378137.0
#define RL_F (1.0 / 298.257222101)
#define RL_REPERE "RGF93 v2b"

/* `Projection` : Lambert-93 (l93), ou `Cc(cc)` (42 à 50 ; `cc_for(NaN)` rend `Cc(0)`). */
typedef struct {
    bool l93;
    uint8_t cc;
} rl_projection;

#define RL_L93 ((rl_projection){true, 0})

typedef struct {
    double e, n, k, convergence_deg;
} rl_plan;

/* `Projection::parse` (faux : None). */
[[nodiscard]] bool rl_projection_parse(const char *s, size_t n, rl_projection *out);
/* `name()` dans out (au moins 16 octets). */
void rl_projection_name(rl_projection p, char out[16]);
uint16_t rl_projection_epsg(rl_projection p);
rl_projection rl_projection_cc_for(double lat);
rl_plan rl_projection_forward(rl_projection p, double lat, double lon);
void rl_projection_inverse(rl_projection p, double e, double n, double *lat, double *lon);

/* ---- geoide ---- */
typedef struct {
    double lon0, lat0, dlon, dlat;
    size_t cols, rows;
    float *vals;
} rl_grid;

/* `Grid::parse` : faux et message (« grille : … ») si l'en-tête ou la taille ne vont pas. */
[[nodiscard]] bool rl_grid_parse(const uint8_t *b, size_t n, rl_grid *g, const char **why);
void rl_grid_free(rl_grid *g);
/* `Grid::value` : faux hors de la grille. */
[[nodiscard]] bool rl_grid_value(const rl_grid *g, double lat, double lon, double *out);
/* Grilles embarquées (data/raf20.bin, data/rac23.bin). */
const rl_grid *rl_raf20(void);
const rl_grid *rl_rac23(void);
/* Libère les grilles chargées à la demande (arrêt du rover : valgrind, LeakSanitizer). */
void rl_grids_release(void);

typedef struct {
    bool has_h;
    double h, n;
    const char *grille, *systeme;
} rl_altitude;

/* `altitude_ngf` : faux hors des deux grilles. */
[[nodiscard]] bool rl_altitude_ngf(double lat, double lon, bool has_h, double h_ell, rl_altitude *out);

/* `position_fr` : bloc `fr` (objet, ou null hors de la France métropolitaine). */
rj rl_position_fr(double lat, double lon, bool has_h, double h_ell);

/* ---- implantation ---- */
typedef struct {
    double e, n;
    bool has_alt;
    double alt;
} rl_pt;

typedef struct {
    double distance_m, gisement_deg, de_m, dn_m;
    bool has_dalt;
    double dalt_m;
} rl_vers_point;

typedef struct {
    double abscisse_m, ecart_m, longueur_m, distance_segment_m;
    bool has_alt_projet;
    double alt_projet;
} rl_vers_ligne;

typedef struct {
    rl_pt point;
    double angle_deg, t, s;
} rl_croisement;

rl_vers_point rl_vers_point_de(rl_pt pos, rl_pt cible);
[[nodiscard]] bool rl_vers_ligne_de(rl_pt pos, rl_pt a, rl_pt b, rl_vers_ligne *out);
[[nodiscard]] bool rl_intersection(rl_pt a1, rl_pt a2, rl_pt b1, rl_pt b2, rl_croisement *out);
/* Sérialisations (`serde_json::to_value`). */
rj rl_vers_point_json(const rl_vers_point *v);
rj rl_vers_ligne_json(const rl_vers_ligne *v);

/* ---- moyenne ---- */
typedef struct {
    double lat, lon;
    bool has_h;
    double h;
    char *qualite; /* possédée */
    size_t qualite_n;
    bool has_sigma_lat, has_sigma_lon, has_sigma_h, has_age, has_satellites;
    double sigma_lat, sigma_lon, sigma_h, age;
    uint32_t satellites;
} rl_epoque;

typedef struct {
    bool fixe_seulement;
    uint64_t epoques_min;
    bool has_dispersion_max_m, has_age_max_s;
    double dispersion_max_m, age_max_s;
} rl_regles;

typedef struct {
    double lat, lon;
    bool has_h;
    double h, hauteur_instrument;
    size_t epoques_recues, epoques;
    double part_fixe;
    char *qualite;
    size_t qualite_n;
    bool has_ecart_e, has_ecart_n, has_ecart_u, has_sigma_h, has_sigma_v, has_age_max_s, has_satellites;
    double ecart_e, ecart_n, ecart_u, sigma_h, sigma_v, age_max_s, satellites;
    char **refus;
    size_t n_refus;
} rl_moyenne;

rl_regles rl_regles_default(void);
/* `moyenne` : faux si aucune époque. */
[[nodiscard]] bool rl_moyenne_de(const rl_epoque *ep, size_t n, double hi, const rl_regles *r, rl_moyenne *out);
void rl_moyenne_free(rl_moyenne *m);
rj rl_moyenne_json(const rl_moyenne *m);
/* `serde_json::from_value::<Vec<Epoque>>` et `::<Regles>` : faux et message serde sinon. */
[[nodiscard]] bool rl_epoques_from_json(const rj *v, rl_epoque **out, size_t *n, ge_ds *err);
void rl_epoques_free(rl_epoque *ep, size_t n);
[[nodiscard]] bool rl_regles_from_json(const rj *v, rl_regles *out, ge_ds *err);

/* ---- repere ---- */
#define RL_TOLERANCE_PROJ_M 1e-4
#define RL_RESIDU_PLAQUE_M_PAR_AN 0.001

typedef enum { RL_ITRF2020, RL_ETRF2000 } rl_repere;

[[nodiscard]] bool rl_repere_parse(const char *s, size_t n, rl_repere *out);
void rl_geodesique_vers_xyz(double lat, double lon, double h, double out[3]);
void rl_xyz_vers_geodesique(const double p[3], double *lat, double *lon, double *h);
void rl_itrf2020_vers_rgf93(const double p[3], double year, double out[3]);
void rl_rgf93_vers_itrf2020(const double p[3], double year, double out[3]);
void rl_deplacer(double lat, double lon, double h, double year, rl_repere depuis, double *lat2, double *lon2,
                 double *h2, double *ecart);

typedef struct {
    double nord_m, est_m, haut_m;
} rl_pco;

[[nodiscard]] bool rl_pco_antex(const char *texte, size_t tn, const char *antenne, size_t an, const char *radome,
                                size_t rn, const char *frequence, size_t fn, rl_pco *out);
void rl_au_sol(double lat, double lon, double h_centre, double hauteur_arp, rl_pco pco, double *lat2, double *lon2,
               double *h2);

/* ---- api ---- */
/* `Session` : projet GeoPackage ouvert (couches.rs, voir rl_couches.h). */
typedef struct rl_session rl_session;
rl_session *rl_session_new(void);
void rl_session_free(rl_session *s);
/* `Session::call` : réponse JSON allouée (à libérer). */
char *rl_session_call(rl_session *s, const char *req, size_t n, size_t *out_len);
/* `Session::new().call(req)` : une session neuve le temps d'une requête. */
char *rl_call(const char *req, size_t n, size_t *out_len);

#endif
