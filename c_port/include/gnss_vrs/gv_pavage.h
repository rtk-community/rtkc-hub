/* Pavage hexagonal du territoire, voisinage, suivi d'un rover avec une marge : port de
 * crates/gnss-vrs/src/tuiles/pavage.rs (mode tuiles, écrit en salle blanche). */
#ifndef GV_PAVAGE_H
#define GV_PAVAGE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_models.h"

/* `Tuile` (coordonnées axiales). */
typedef struct {
    int32_t q, r;
} gv_tuile;

/* Ordre `Ord` dérivé (q puis r) : -1, 0, 1. */
int gv_tuile_cmp(gv_tuile a, gv_tuile b);
/* `voisines` : est, nord-est, nord-ouest, ouest, sud-ouest, sud-est. */
void gv_tuile_voisines(gv_tuile t, gv_tuile out[6]);
/* `pas_vers` (arithmétique à repli de Rust en profil release). */
int32_t gv_tuile_pas_vers(gv_tuile a, gv_tuile b);
/* `identifiant` (1 à 4095). */
uint16_t gv_tuile_identifiant(gv_tuile t);
/* `nom` (« T+3-1 ») : même convention que snprintf (rend la longueur complète). */
size_t gv_tuile_nom(gv_tuile t, char *out, size_t cap);

/* `Pavage`. */
typedef struct {
    ge_geodetic origine;
    double origine_ecef[3];
    double rayon_m;
} gv_pavage;

/* `Pavage::nouveau` : GC_OK, GC_NONE (rayon non positif, origine illisible), GC_ERR_NULL. */
[[nodiscard]] int gv_pavage_nouveau(ge_geodetic origine, double rayon_m, gv_pavage *out);
double gv_pavage_apotheme_m(const gv_pavage *p);
double gv_pavage_surface_m2(const gv_pavage *p);
void gv_pavage_plan(const gv_pavage *p, const double ecef[3], double *est, double *nord);
gv_tuile gv_pavage_tuile_plan(const gv_pavage *p, double est, double nord);
gv_tuile gv_pavage_tuile(const gv_pavage *p, const double ecef[3]);
void gv_pavage_centre_plan(const gv_pavage *p, gv_tuile t, double *est, double *nord);
void gv_pavage_centre(const gv_pavage *p, gv_tuile t, double h_m, double out[3]);
/* `sommets_plan` : out[k] = {est, nord}. */
void gv_pavage_sommets_plan(const gv_pavage *p, gv_tuile t, double out[6][2]);
/* `sommets` : out[k] = {lat, lon} en degrés. */
void gv_pavage_sommets(const gv_pavage *p, gv_tuile t, double out[6][2]);
double gv_pavage_norme_hex(const gv_pavage *p, gv_tuile t, double est, double nord);
bool gv_pavage_dans(const gv_pavage *p, gv_tuile t, double est, double nord, double marge_m);
double gv_pavage_distance_centre_m(const gv_pavage *p, gv_tuile t, const double ecef[3]);

/* `Affectation` (+ `Default`). */
typedef struct {
    bool has_tuile;
    gv_tuile tuile;
    uint32_t changements;
} gv_affectation;
/* `suivre` : vrai (et *ancienne, *nouvelle) si le rover change de tuile. */
bool gv_affectation_suivre(gv_affectation *a, const gv_pavage *p, double est, double nord, double marge_m,
                           gv_tuile *ancienne, gv_tuile *nouvelle);

#endif
