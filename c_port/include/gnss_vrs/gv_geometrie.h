/* Plan local du réseau et interpolation : port de crates/gnss-vrs/src/geometrie.rs. */
#ifndef GV_GEOMETRIE_H
#define GV_GEOMETRIE_H

#include <stddef.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_models.h"

/* `Plan` : origine géodésique et barycentre ECEF des repères. */
typedef struct {
    ge_geodetic origin;
    double centroid[3];
} gv_plan;

/* `Plan::du_reseau` : GC_OK, GC_NONE (aucun repère), GC_ERR_NULL. */
[[nodiscard]] int gv_plan_du_reseau(const double (*marqueurs)[3], size_t n, gv_plan *out);
/* `Plan::projeter` (est, nord en m). */
void gv_plan_projeter(const gv_plan *p, const double ecef[3], double *est, double *nord);
/* `Plan::projeter_geo`. */
void gv_plan_projeter_geo(const gv_plan *p, const ge_geodetic *g, double *est, double *nord);
/* `coordonnees` : out[2·i], out[2·i+1] pour chaque repère (out : 2·n doubles). */
void gv_coordonnees(const gv_plan *p, const double (*marqueurs)[3], size_t n, double *out);

/* `poids_barycentriques` : GC_OK (w) ou GC_NONE (sommets alignés, valeurs non finies). Points
 * (est, nord) en tableaux de deux. */
[[nodiscard]] int gv_poids_barycentriques(const double a[2], const double b[2], const double c[2], const double p[2],
                                          double w[3]);
/* `dans_le_triangle`. */
bool gv_dans_le_triangle(const double w[3]);

/* `Ajustement` (plan nul à l'ancrage). */
typedef struct {
    double pente_est, pente_nord, var_ee, var_nn, cov_en;
} gv_ajustement;
/* `Ajustement::predire` : valeur et écart-type. */
void gv_ajustement_predire(const gv_ajustement *a, double d_est, double d_nord, double *valeur, double *sigma);
/* `surface_ancree` : mesures[i] = {est, nord, valeur, écart-type}. GC_OK ou GC_NONE. */
[[nodiscard]] int gv_surface_ancree(const double ancre[2], const double (*mesures)[4], size_t n, gv_ajustement *out);

#endif
