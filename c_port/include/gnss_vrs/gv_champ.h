/* Champ d'erreurs du réseau, par satellite : port de crates/gnss-vrs/src/champ.rs. */
#ifndef GV_CHAMP_H
#define GV_CHAMP_H

#include <stddef.h>

#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_netrtk.h"

/* `Methode`. */
typedef enum { GV_LINEAIRE = 0, GV_MOINDRES_CARRES = 1 } gv_methode;

/* `ErreurPoint`. */
typedef struct {
    gc_sat sat;
    double iono_m, nondisp_m, sigma_iono_m, sigma_nondisp_m;
} gv_erreur_point;

/* `ErreurSommet`. */
typedef struct {
    size_t station;
    double iono_m, nondisp_m, sigma_iono_m, sigma_nondisp_m;
} gv_erreur_sommet;

/* `ErreurTriangle`. */
typedef struct {
    gc_sat sat;
    gv_erreur_sommet sommets[3];
    double fermeture_iono_m, fermeture_nondisp_m;
} gv_erreur_triangle;

/* `Resultat` : `satellites` alloué (gv_resultat_free). */
typedef struct {
    gv_methode methode;
    bool has_ancrage, has_triangle;
    size_t ancrage, triangle;
    double poids[3];
    bool interieur;
    gv_erreur_point *satellites;
    size_t n_satellites;
} gv_resultat;
void gv_resultat_free(gv_resultat *r);

/* `erreurs_triangle` : tableau alloué (free). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_erreurs_triangle(const ge_net_core *core, const ge_net_epoch *epoch, size_t triangle,
                                      gv_erreur_triangle **out, size_t *n);
/* `interpoler` : `coords` (2 × n_coords : est, nord par station). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_interpoler(const ge_net_core *core, const ge_net_epoch *epoch, double est_m, double nord_m,
                                const double *coords, size_t n_coords, gv_methode methode, gv_resultat *out);

#endif
