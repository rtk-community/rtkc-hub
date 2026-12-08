/* Service au contrat que le caster attend de vbsd, sans le remplacer : port de
 * crates/gnss-vrs/src/service.rs. La logique (lecture de la requête, décision, réponse) est
 * ici ; l'écoute réseau (libevent) est gv_ecouter. */
#ifndef GV_SERVICE_H
#define GV_SERVICE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_synthese.h"

#define GV_TUILE_DEG 0.05

/* `Memoire` : une époque du réseau, prête à répondre (tout est possédé ; gv_memoire_free). */
typedef struct {
    ge_net_core core;
    ge_net_epoch epoch;
    ge_nav_store nav;
    double *coords; /* 2 × n_coords */
    size_t n_coords;
    gv_plan plan;
    ge_epoch_obs *bases; /* n_bases cases ; has_base[k] faux = None */
    bool *has_base;
    size_t n_bases;
} gv_memoire;
void gv_memoire_free(gv_memoire *m);

/* `Exemple`, `reseau_triangle()` : GC_OK, GC_NONE (rien de servable), GC_ERR_NOMEM. */
typedef struct {
    gv_memoire memoire;
    ge_net_epoch debut;
    double lat_deg, lon_deg, alt_m;
} gv_exemple;
[[nodiscard]] int gv_reseau_triangle(gv_exemple *out);
void gv_exemple_free(gv_exemple *e);

/* `Position`, `Lecture`. */
typedef struct {
    double lat_deg, lon_deg, alt_m;
    bool ntrip1, depuis_gga;
} gv_position;
typedef enum { GV_LECTURE_TABLE = 0, GV_LECTURE_POINT, GV_LECTURE_CHEMIN } gv_lecture_kind;
typedef struct {
    gv_lecture_kind kind;
    bool ntrip1;      /* Table, Chemin */
    gv_position pos;  /* Point */
} gv_lecture;
/* `lire(requete)` : texte UTF-8 (après `from_utf8_lossy`). */
gv_lecture gv_lire_requete(const char *s, size_t n);
/* `tuile`, `identifiant_tuile`. */
void gv_tuile_deg(double lat_deg, double lon_deg, double *tlat, double *tlon);
uint16_t gv_identifiant_tuile(double lat_deg, double lon_deg);

/* `Reponse` (règle : chaîne statique ; raison, qualité, trames possédées). */
typedef struct {
    uint16_t statut;
    bool ntrip1;
    const char *regle;
    ge_string raison;
    bool has_qualite;
    gv_qualite qualite;
    uint8_t *rtcm;
    size_t rtcm_len;
    uint16_t station_id;
    double tuile_lat_deg, tuile_lon_deg;
} gv_reponse;
void gv_reponse_free(gv_reponse *r);
/* `repondre(mem, pos, encodeur)` : mem nul = aucune époque. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int gv_repondre(const gv_memoire *mem, const gv_position *pos, ge_msm7_encoder *enc, gv_reponse *out);
/* Réponse « CHEMIN » d'un chemin qui n'est pas /LAT/LON/ALT. */
[[nodiscard]] int gv_reponse_chemin(bool ntrip1, gv_reponse *out);
/* `Reponse::octets` : *out alloué (peut contenir des octets nuls). */
[[nodiscard]] int gv_reponse_octets(const gv_reponse *r, ge_string *out);
/* `sourcetable()`. */
extern const char GV_SOURCETABLE[];
extern const size_t GV_SOURCETABLE_LEN;

/* Heure des mesures en mémoire (s Unix UTC) : vrai et *out si une base a une mesure. */
bool gv_heure_memoire(const gv_memoire *m, int64_t *out);

#endif
