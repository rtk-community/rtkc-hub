/* Station témoin : une base réelle hors du réseau reçoit la station virtuelle comme un rover et
 * vérifie sa propre position. Port de crates/gnss-vrs/src/temoin.rs. */
#ifndef GV_TEMOIN_H
#define GV_TEMOIN_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_products.h"
#include "gnss_engine/ge_time.h"

/* `ReglagesTemoin` (+ `Default`). */
typedef struct {
    double seuil_plan_m, seuil_haut_m;
    size_t fenetre, depassements, biais_n;
    double biais_plan_m, biais_haut_m, retour_s;
    size_t justes_retour;
    double relance_s;
    size_t biais_sans_filtre_n;
} gv_reglages_temoin;
void gv_reglages_temoin_default(gv_reglages_temoin *r);

/* `Constat`. */
typedef struct {
    ge_epoch t;
    bool fixe;
    double est_m, nord_m, haut_m;
} gv_constat;
double gv_constat_plan_m(const gv_constat *c);
bool gv_constat_fausse(const gv_constat *c, const gv_reglages_temoin *r);

/* `Evenement` : `raison` possédée pour un retrait (gv_evenement_temoin_free). */
typedef enum { GV_RETRAIT = 0, GV_RETOUR = 1 } gv_evenement_temoin_kind;
typedef struct {
    gv_evenement_temoin_kind kind;
    ge_epoch t;
    size_t zone;
    ge_string raison;
} gv_evenement_temoin;
void gv_evenement_temoin_free(gv_evenement_temoin *e);

/* `Garde` : opaque. */
typedef struct gv_garde gv_garde;
[[nodiscard]] int gv_garde_new(const gv_reglages_temoin *r, gv_garde **out);
void gv_garde_free(gv_garde *g);
const gv_reglages_temoin *gv_garde_reglages(const gv_garde *g);
bool gv_garde_retiree(const gv_garde *g, size_t zone);
bool gv_garde_prendre_relance(gv_garde *g, size_t zone);
/* `noter` : *has vrai si l'état de la zone change (alors *ev à libérer). */
[[nodiscard]] int gv_garde_noter(gv_garde *g, size_t zone, const gv_constat *c, bool *has, gv_evenement_temoin *ev);
/* `noter_sans_filtre` : `mesure` nul = None. */
[[nodiscard]] int gv_garde_noter_sans_filtre(gv_garde *g, size_t zone, const gv_constat *c, const double *mesure, bool *has,
                                             gv_evenement_temoin *ev);

/* `Temoin` : opaque. `arp` et `materiel` publics en Rust : accesseurs ci-dessous. */
typedef struct gv_temoin gv_temoin;
[[nodiscard]] int gv_temoin_new(const char *nom, size_t n, gv_temoin **out);
void gv_temoin_free(gv_temoin *t);
void gv_temoin_set_arp(gv_temoin *t, const double *arp);     /* nul : None */
void gv_temoin_set_materiel(gv_temoin *t, const gc_receiver_info *m); /* nul : None */
void gv_temoin_relancer(gv_temoin *t);
bool gv_temoin_filtre_en_place(const gv_temoin *t);
const ge_epoch_obs *gv_temoin_mesure_a(const gv_temoin *t, ge_epoch at);
size_t gv_temoin_mesures_en_attente(const gv_temoin *t);
/* `mesures_en_attente()` : la i-ème (ordre des clés), nullptr au-delà. */
const ge_epoch_obs *gv_temoin_mesure_en_attente(const gv_temoin *t, size_t i);
/* `mesure(obs)` : l'époque est recopiée. */
[[nodiscard]] int gv_temoin_mesure(gv_temoin *t, const ge_epoch_obs *obs);
/* `virtuelle(t, rtcm, zone)` : `has_zone` faux = None. */
[[nodiscard]] int gv_temoin_virtuelle(gv_temoin *t, ge_epoch at, const uint8_t *rtcm, size_t n, bool has_zone, size_t zone);
/* `calculer(nav, atx)` : constats et zones alloués (free). zones[i] = SIZE_MAX pour None. */
[[nodiscard]] int gv_temoin_calculer(gv_temoin *t, const ge_nav_store *nav, const ge_antex *atx, gv_constat **constats,
                                     size_t **zones, size_t *n);

/* `deplacer_antenne_enu` (essais) et `deplacer_antenne`. */
void gv_deplacer_antenne_enu(ge_epoch_obs *e, const double arp[3], const double d_enu[3], const ge_nav_store *nav);
void gv_deplacer_antenne(ge_epoch_obs *e, const double arp[3], double haut_m, const ge_nav_store *nav);

#endif
