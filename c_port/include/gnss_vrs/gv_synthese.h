/* Observations virtuelles et trames RTCM 3 d'une station virtuelle : port de
 * crates/gnss-vrs/src/synthese.rs (synthetiser, juger, servir). */
#ifndef GV_SYNTHESE_H
#define GV_SYNTHESE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_products.h"
#include "gnss_vrs/gv_champ.h"

/* `Demande` (tout est emprunté). `coords` : 2 × n_coords ; `bases` : une case par station,
 * nullptr = pas de mesure. */
typedef struct {
    const ge_nav_store *nav;
    const double *coords;
    size_t n_coords;
    double est_m, nord_m;
    double position[3];
    const ge_epoch_obs *const *bases;
    size_t n_bases;
    uint16_t station_id;
    bool has_hauteur;
    double hauteur_antenne_m;
    gv_methode methode;
} gv_demande;

/* `Synthese` : époque et trames possédées (gv_synthese_free). */
typedef struct {
    ge_epoch_obs epoch;
    size_t ancrage;
    bool has_triangle;
    size_t triangle;
    bool interieur;
    size_t n_sat, fermes_min;
    double sigma_iono_m, sigma_nondisp_m, sigma_tropo_m;
    /* Écart voulu avec le Rust (16/12/2026) : vrai si les observations ont été ramenées à une antenne
     * neutre (la correction d'antenne de la base d'ancrage, trouvée dans l'ANTEX, est retirée) ; la 1033
     * jointe doit alors annoncer GV_ANTENNE_NULLE (voir rs_ajouter_materiel). */
    bool antenne_neutralisee;
    uint8_t *rtcm;
    size_t rtcm_len;
} gv_synthese;
void gv_synthese_free(gv_synthese *s);

/* `synthetiser` : GC_OK, GC_NONE (pas de base d'ancrage, pas de correction, pas de géométrie,
 * ou 1005 impossible), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_synthetiser(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d,
                                 ge_msm7_encoder *enc, gv_synthese *out);

/* `Motif`. */
typedef enum { GV_HORS_DU_RESEAU = 0, GV_TRIANGLE_OUVERT = 1, GV_TROP_PEU_DE_SATELLITES = 2 } gv_motif;

/* `Qualite` : `raison` possédée (gv_qualite_free). */
typedef struct {
    bool interieur, ferme;
    size_t n_sat, fermes_min;
    double sigma_iono_m, sigma_nondisp_m, sigma_tropo_m;
    ge_string raison;
    bool has_ancrage, has_triangle;
    size_t ancrage, triangle;
} gv_qualite;
void gv_qualite_free(gv_qualite *q);

/* `Decision` : `sert` vrai → `synthese`, sinon `motif` et `qualite`. */
typedef struct {
    bool sert;
    gv_synthese synthese;
    gv_motif motif;
    gv_qualite qualite;
} gv_decision;
void gv_decision_free(gv_decision *d);
/* `Decision::qualite()` : copie allouée. */
[[nodiscard]] int gv_decision_qualite(const gv_decision *d, gv_qualite *out);

/* `juger` : GC_OK, GC_NONE (demande mal formée), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_juger(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, gv_decision *out);
/* `servir` : comme juger, puis les trames si l'on sert ; un refus n'avance pas l'encodeur. */
[[nodiscard]] int gv_servir(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d,
                            ge_msm7_encoder *enc, gv_decision *out);

/* `visee` (pub(crate)) : distance géométrique et position du satellite. GC_OK ou GC_NONE. */
[[nodiscard]] int gv_visee(const ge_nav_store *nav, gc_sat sat, ge_epoch t_rx, const double rcv[3], double portee0,
                           double *range, double pos[3]);
/* `horloge_virtuelle` (pub(crate)). */
double gv_horloge_virtuelle(const gv_erreur_point *s, size_t n);

#endif
