/* Le service par tuiles : un flux par tuile occupée, partagé par tous les rovers de la tuile.
 * Port de crates/gnss-vrs/src/tuiles/service.rs (mode tuiles, écrit en salle blanche).
 *
 * Écarts d'API : les octets partagés par `Arc` en Rust sont recopiés dans chaque envoi
 * (gv_envois_free) ; les ensembles et tables ordonnés sont des tableaux triés. */
#ifndef GV_TUILES_H
#define GV_TUILES_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_vrs/gv_champ.h"
#include "gnss_vrs/gv_pavage.h"
#include "gnss_vrs/gv_temoin.h"

#define GV_ANTENNE_NULLE "ADVNULLANTENNA  NONE"
#define GV_RECEPTEUR_TUILES "RTKC VBS TUILES"
#define GV_ECART_MAX_M 0.02
#define GV_ID_PERSONNELLE 0

/* `Refus` (ordre `Ord`). */
typedef enum { GV_REFUS_HORS = 0, GV_REFUS_OUVERT, GV_REFUS_PEU, GV_REFUS_BASE, GV_REFUS_TEMOIN, GV_REFUS_PENTE } gv_refus;
#define GV_N_REFUS 6
/* `Refus::regle` (« HORS »…), nullptr pour une valeur inconnue. */
const char *gv_refus_regle(gv_refus r);

/* `Gardes` (facultatives, empruntées). */
typedef struct {
    const ge_surveillance_bases *bases;
    const gv_garde *temoin;
} gv_gardes;
/* `Gardes::zone` : vrai (et *refus) si la zone est retirée. */
bool gv_gardes_zone(const gv_gardes *g, const ge_net_core *core, bool has_triangle, size_t triangle, gv_refus *refus);

/* `Hauteur`. */
typedef struct {
    bool fixe;
    double h_m;
} gv_hauteur;

/* `Reglages` (+ `Default`). */
typedef struct {
    double marge_m, periode_station_s;
    gv_methode methode;
    gv_hauteur hauteur;
    bool has_ecart_max;
    double ecart_max_m, retour_s, suivi_perso_m;
} gv_reglages_tuiles;
void gv_reglages_tuiles_default(gv_reglages_tuiles *r);

/* `Pentes` : `par_satellite` trié par satellite (gv_pentes_free). */
typedef struct {
    gc_sat sat;
    double pente;
} gv_pente_sat;
typedef struct {
    double iono, nondisp;
    size_t n;
    gv_pente_sat *par_satellite;
    size_t n_par;
} gv_pentes;
void gv_pentes_free(gv_pentes *p);
/* `pentes(core, epoch, coords, t)` : coords 2 × n_coords. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_pentes_calc(const ge_net_core *core, const ge_net_epoch *ep, const double *coords, size_t n_coords,
                                 size_t t, gv_pentes *out);
/* `triees` : out alloué (n_par valeurs, de la plus forte à la plus faible). */
[[nodiscard]] int gv_pentes_triees(const gv_pentes *p, double **out);
/* `pire(autre)` : *out alloué. */
[[nodiscard]] int gv_pentes_pire(const gv_pentes *a, const gv_pentes *b, gv_pentes *out);
double gv_pentes_ecart_m(const gv_pentes *p, double d_m);

/* `trames_station(station_id, position)` et `encode_1008` : tampon fourni (convention
 * gnss-codec : GC_ERR_BUF et *out_len = taille nécessaire). */
#define GV_TRAMES_STATION_MAX 512
[[nodiscard]] int gv_trames_station(uint16_t station_id, const double position[3], uint8_t *out, size_t cap,
                                    size_t *out_len);
#define GV_1008_MAX 40
[[nodiscard]] int gv_encode_1008(uint16_t station_id, const char *antenne, size_t n, uint8_t *out, size_t cap,
                                 size_t *out_len);

/* `Reseau` (emprunté). */
typedef struct {
    const ge_net_core *core;
    const ge_net_epoch *epoch;
    const ge_nav_store *nav;
    const ge_epoch_obs *const *bases;
    size_t n_bases;
    ge_epoch t;
} gv_reseau_tuiles;

/* Octets possédés. */
typedef struct {
    uint8_t *p;
    size_t n;
} gv_octets;

/* `Flux` (lecture seule). */
typedef struct gv_flux gv_flux;
gv_tuile gv_flux_tuile(const gv_flux *f);
uint16_t gv_flux_station_id(const gv_flux *f);
void gv_flux_centre(const gv_flux *f, double out[3]);
size_t gv_flux_abonnes(const gv_flux *f);
gv_octets gv_flux_entete(const gv_flux *f);
/* Dernière décision : vrai (et *refus) si refusée. */
bool gv_flux_refus(const gv_flux *f, gv_refus *refus);
/* Dernière époque fabriquée (nullptr : aucune) et ses trames (n = 0, p nul : aucune). */
const ge_epoch_obs *gv_flux_derniere(const gv_flux *f);
bool gv_flux_octets(const gv_flux *f, gv_octets *out);
uint64_t gv_flux_servies(const gv_flux *f);
/* `refusees[refus]` (0 si absent). */
uint64_t gv_flux_refusees(const gv_flux *f, gv_refus r);

/* `Abonne` (lecture seule). */
typedef struct {
    double position[3];
    gv_affectation affectation;
    bool has_triangle;
    size_t triangle;
    bool has_personnelle;
    double position_personnelle[3];
    const ge_epoch_obs *derniere_personnelle; /* nullptr : aucune */
} gv_abonne_vue;

/* `Envoi`. */
typedef enum { GV_ENVOI_TUILE = 0, GV_ENVOI_PERSONNELLE, GV_ENVOI_REPLI } gv_envoi_kind;
typedef struct {
    uint64_t id;
    gv_envoi_kind kind;
    gv_tuile tuile;        /* Tuile */
    uint16_t station_id;   /* Tuile */
    bool has_entete;       /* Tuile, Personnelle */
    gv_octets entete;
    gv_octets octets;      /* Tuile, Personnelle */
    double ecart_m;        /* Personnelle */
    bool has_base;         /* Repli */
    size_t base;
    gv_refus refus;        /* Repli */
} gv_envoi;
void gv_envois_free(gv_envoi *e, size_t n);

/* `ServiceTuiles` : opaque. */
typedef struct gv_service_tuiles gv_service_tuiles;
/* `nouveau` : GC_OK, GC_NONE (aucune station), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_service_tuiles_nouveau(const gv_pavage *pavage, const gv_reglages_tuiles *r, const ge_net_core *core,
                                            gv_service_tuiles **out);
void gv_service_tuiles_free(gv_service_tuiles *s);
const gv_pavage *gv_service_tuiles_pavage(const gv_service_tuiles *s);
const gv_reglages_tuiles *gv_service_tuiles_reglages(const gv_service_tuiles *s);
uint64_t gv_service_tuiles_syntheses(const gv_service_tuiles *s);
uint64_t gv_service_tuiles_personnelles(const gv_service_tuiles *s);
/* `position(id, ecef)` : GC_OK et *change (avec *ancienne, *nouvelle) ; GC_ERR_NOMEM. */
[[nodiscard]] int gv_service_tuiles_position(gv_service_tuiles *s, uint64_t id, const double ecef[3], bool *change,
                                             gv_tuile *ancienne, gv_tuile *nouvelle);
void gv_service_tuiles_retirer(gv_service_tuiles *s, uint64_t id);
/* `pentes_au` : GC_OK (*out), GC_NONE (hors du maillage), GC_ERR_NOMEM. */
[[nodiscard]] int gv_service_tuiles_pentes_au(const gv_service_tuiles *s, const gv_reseau_tuiles *r, const double point[3],
                                              gv_pentes *out);
[[nodiscard]] int gv_service_tuiles_epingler(gv_service_tuiles *s, gv_tuile t);
/* `abonne(id)` : vrai et *out si inscrit. */
bool gv_service_tuiles_abonne(const gv_service_tuiles *s, uint64_t id, gv_abonne_vue *out);
/* `flux(t)` : nullptr si la tuile n'est pas tenue. */
const gv_flux *gv_service_tuiles_flux(const gv_service_tuiles *s, gv_tuile t);
/* `tuiles()` : nombre de flux et flux de rang k (ordre des tuiles). */
size_t gv_service_tuiles_n_flux(const gv_service_tuiles *s);
const gv_flux *gv_service_tuiles_flux_rang(const gv_service_tuiles *s, size_t k);
/* `epoque(r, gardes)` : envois alloués, par identifiant croissant (gv_envois_free). */
[[nodiscard]] int gv_service_tuiles_epoque(gv_service_tuiles *s, const gv_reseau_tuiles *r, const gv_gardes *g,
                                           gv_envoi **out, size_t *n);

#endif
