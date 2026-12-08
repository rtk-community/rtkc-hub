/*
 * Banc VBS+ : réseaux réels. Lecture des positions de bases d'un réseau existant, mesure de la
 * part du territoire selon la distance à la base la plus proche, et choix de trois sites types
 * (centre dense, bord côtier, trou entre bases) que le banc rejoue ensuite en simulation.
 *
 * Deux sources :
 *   - une sourcetable NTRIP (réseau Centipède) : lignes STR. Les positions sont arrondies à 0,01°
 *     (environ 1 km) **dès la lecture** ; les flux sans observations sont écartés (corrections
 *     SSR, points de montage en « _C », flux marqués « no-near »). Ce fichier n'est jamais dans
 *     Git (bases de particuliers) ;
 *   - le fichier des stations permanentes officielles M³G (CSV, CC BY 4.0, Observatoire royal de
 *     Belgique, https://gnss-metadata.eu, doi:10.24414/ROB-GNSS-M3G) : les stations sans
 *     équipement sont écartées.
 *
 * Le territoire est la France métropolitaine continentale, par un contour approché de 50 sommets
 * écrit ici à la main (aucune donnée téléchargée) : les parts sont justes à quelques points près.
 */
#ifndef VP_RESEAU_H
#define VP_RESEAU_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"

typedef struct {
    char pays[4];        /* code à trois lettres, ou vide */
    double lat_deg, lon_deg;
} vp_station;

typedef struct {
    vp_station *s;
    size_t n;
    size_t lues, ecartees; /* lignes de station lues ; écartées (sans observations, sans position, sans équipement) */
} vp_reseau;
void vp_reseau_liberer(vp_reseau *r);

/* Lecture d'une sourcetable NTRIP. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. Une ligne mal formée est
 * comptée comme écartée. */
[[nodiscard]] int vp_reseau_lire_sourcetable(const uint8_t *b, size_t n, vp_reseau *out);
/* Lecture du CSV M³G (id, pays, latitude, longitude, hauteur, récepteur, antenne). */
[[nodiscard]] int vp_reseau_lire_m3g(const uint8_t *b, size_t n, vp_reseau *out);

/* Distance sur la sphère (km). */
double vp_reseau_distance_km(double lat1_deg, double lon1_deg, double lat2_deg, double lon2_deg);
/* Vrai si le point est dans le contour approché de la France métropolitaine continentale. */
bool vp_reseau_en_france(double lat_deg, double lon_deg);
/* Distance (km) du point à la côte du contour (Méditerranée, Atlantique, Manche). */
double vp_reseau_distance_cote_km(double lat_deg, double lon_deg);

/* Couverture du territoire : parts de la surface à moins de 15 km, de 15 à 50 km et à plus de
 * 50 km de la base la plus proche (grille de 0,05°), et distance de chaque base du pays à sa
 * voisine la plus proche. */
typedef struct {
    size_t cellules;
    double part_proche, part_moyenne, part_loin; /* < 15 km, 15–50 km, > 50 km */
    double distance_mediane_km, distance_p90_km, distance_max_km; /* du territoire à la base la plus proche */
    size_t bases_du_pays;
    double voisine_mediane_km, voisine_p90_km, voisine_max_km;
} vp_couverture;
/* GC_OK, GC_NONE (réseau vide), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_reseau_couverture(const vp_reseau *r, vp_couverture *out);

/* Un site type : le point, et ses sept bases les plus proches (est, nord en km depuis le point,
 * de la plus proche à la plus lointaine). */
#define VP_SITE_BASES 7
typedef enum { VP_SITE_CENTRE = 0, VP_SITE_BORD, VP_SITE_TROU, VP_N_SITES } vp_site_kind;
extern const char *const VP_SITES[VP_N_SITES];
typedef struct {
    bool trouve;
    double lat_deg, lon_deg;
    double proche_km;             /* distance à la base la plus proche */
    size_t bases_30km;            /* bases à moins de 30 km */
    double secteur_vide_deg;      /* plus grand secteur d'azimut sans base à moins de 100 km */
    double est_km[VP_SITE_BASES], nord_km[VP_SITE_BASES], distance_km[VP_SITE_BASES];
} vp_site;
/* Choisit les trois sites :
 *   centre dense : le point du territoire qui a le plus de bases à moins de 30 km ;
 *   bord côtier  : un point à moins de 10 km de la côte, sans base sur plus de 180° d'azimut,
 *                  dont la base la plus proche est à la distance la plus courante (médiane) ;
 *   trou         : le point du territoire le plus loin de toute base, entouré de bases (moins de
 *                  120° d'azimut vide).
 * GC_OK, GC_NONE (réseau vide), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_reseau_sites(const vp_reseau *r, vp_site out[VP_N_SITES]);

/* Stations témoins. Une station témoin est une base laissée hors du réseau, qui reçoit la station
 * virtuelle de sa zone et vérifie sa propre position. Une base est « libre » pour ce rôle si une
 * autre base, gardée dans le réseau, est à moins de `rayon_km` d'elle : la retirer du maillage ne
 * change presque rien à la couverture. Choix glouton, des bases les plus serrées aux plus
 * espacées ; la voisine qui justifie un témoin reste dans le réseau. Les zones sont les triangles
 * de Delaunay (ceux du cœur réseau, `ge_delaunay`) des bases gardées, dont le centre est sur le
 * territoire et dont aucun côté ne dépasse 100 km (la plus longue liaison du cœur). */
typedef struct {
    double rayon_km;
    size_t bases;              /* bases du voisinage du territoire (doublons de position retirés du maillage) */
    size_t temoins;            /* bases libres retenues comme témoins */
    size_t zones;              /* triangles du réseau restant, sur le territoire */
    size_t zones_avec_temoin;  /* …qui contiennent au moins un témoin */
    double part_zones;         /* part du territoire dans une zone */
    double part_avec_temoin;   /* part du territoire dans une zone qui a un témoin */
    size_t bases_gardees;      /* bases du maillage, témoins retirés */
    size_t bases_surveillees;  /* …qui sont un sommet d'une zone à témoin : leur dérive se voit sur le témoin */
    size_t zones_voisines;     /* zones dont un sommet au moins est une base surveillée (zones à témoin comprises) */
    double part_voisines;      /* part du territoire dans ces zones */
    double part_proche_avant, part_proche_apres; /* part à moins de 15 km d'une base du réseau, avant et après le retrait des témoins */
} vp_temoins;
/* GC_OK, GC_NONE (trop peu de bases), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_reseau_temoins(const vp_reseau *r, double rayon_km, vp_temoins *out);

#endif
