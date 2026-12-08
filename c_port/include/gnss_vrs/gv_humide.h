/* Sonde du retard humide par station : port de crates/gnss-vrs/src/humide.rs (fonctions
 * publiques ; la commande est gv_humide_lancer, gv_commandes.h). */
#ifndef GV_HUMIDE_H
#define GV_HUMIDE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_vrs/gv_champ.h"

/* `EcartLiaison`. */
typedef struct {
    size_t a, b;
    double dz_m, poids;
} gv_ecart_liaison;

/* Une mesure de `ecart_zenithal` : (système, résidu, projection humide). */
typedef struct {
    uint8_t sys;
    double r, m;
} gv_mesure_zenith;

/* `ecart_zenithal` : GC_OK (*dz, *poids), GC_NONE, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_ecart_zenithal(const gv_mesure_zenith *mesures, size_t n, double *dz, double *poids);
/* `ecarts(core, epoch, doy)` : tableau alloué (free). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_ecarts(const ge_net_core *core, const ge_net_epoch *ep, double doy, gv_ecart_liaison **out,
                            size_t *n);
/* `ajuster(n, liaisons, jauge)` : has[i], z[i] pour i < n. Une liaison dont un bout dépasse n
 * (le Rust panique) est ignorée. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_ajuster(size_t n, const gv_ecart_liaison *liaisons, size_t nl, size_t jauge, bool *has, double *z);

/* Visée de `decalage` (pub(crate)) : système, erreur (m), projection humide, direction ENU. */
typedef struct {
    uint8_t sys;
    double e, mw, u[3];
} gv_visee_humide;
/* `decalage` : GC_OK (out[0..3] : est, nord, haut ; out[3] : ku ; *n_pos), GC_NONE. */
[[nodiscard]] int gv_decalage(const gv_visee_humide *lignes, size_t n, double out[4], size_t *n_pos);

/* `Vue` (pub(crate)) : satellite, azimut et élévation (degrés), erreur (m), visée. */
typedef struct {
    gc_sat sat;
    double az_deg, el_deg, e_m;
    gv_visee_humide visee;
} gv_vue_humide;
/* `erreur_position(Reseaux { coeur, verite, ep_v, nav }, champ, arp, cible, t, vues)` (pub(crate)) :
 * GC_OK (*has_pos : `Some`, pos[0..3] et *n_pos comme gv_decalage). `vues` (facultatif) :
 * tableau alloué (free). */
[[nodiscard]] int gv_erreur_position(const ge_net_core *coeur, const ge_net_core *verite, const ge_net_epoch *ep_v,
                                     const ge_nav_store *nav, const gv_resultat *champ, const double arp[3], size_t cible,
                                     ge_epoch t, gv_vue_humide **vues, size_t *n_vues, bool *has_pos, double pos[4],
                                     size_t *n_pos);

#endif

