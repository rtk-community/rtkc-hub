/* Lecture des jeux publics du catalogue (SINEX, RINEX/CRINEX, ANTEX) et réglages du banc
 * « une station retirée » : port des parties de crates/gnss-vrs/src/preuve.rs partagées par
 * les commandes `ligne`, `humide` et `preuve` (pub(crate) en Rust : en-tête interne du port).
 *
 * Erreurs : GC_ERR_DOMAIN avec le texte exact du Rust (`Err(String)`) dans *err (ge_ds) ;
 * GC_ERR_NOMEM, GC_ERR_NULL propres au C. */
#ifndef GV_PREUVE_H
#define GV_PREUVE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_products.h"
#include "gv_outils.h"

/* Seuils du moteur (fixation fausse au-delà), corrélation des mesures du banc. */
#define GV_SEUIL_PLAN_M 0.05
#define GV_SEUIL_HAUT_M 0.10
#define GV_CORRELATION_MESURES_S 30.0
#define GV_TOLERANCE_HAUTEUR_M 0.01
#define GV_DECALAGE_SET1_M (-0.5)

/* `Reseau`, `RESEAUX`. */
typedef struct {
    const char *nom;
    const char *sinex;
    const char *const *stations;
    size_t n_stations;
} gv_reseau;
extern const gv_reseau GV_RESEAUX[];
extern const size_t GV_N_RESEAUX;
/* nullptr si inconnu. */
const gv_reseau *gv_reseau_de(const char *nom, size_t n);

/* `Publie` et la table `BTreeMap<String, Publie>` (codes triés, distincts). */
typedef struct {
    ge_string code;
    double xyz[3];
    ge_string epoque;
    bool has_exc;
    double exc_haut_m;
} gv_publie;
typedef struct {
    gv_publie *v;
    size_t n, cap;
} gv_publies;
void gv_publies_free(gv_publies *p);
const gv_publie *gv_publies_get(const gv_publies *p, const char *code, size_t n);
/* `insert` (remplace). Prend possession de `x` (ses chaînes). */
[[nodiscard]] int gv_publies_mettre(gv_publies *p, gv_publie *x);
void gv_publie_free(gv_publie *x);

/* `lire_sinex`. */
[[nodiscard]] int gv_lire_sinex(const char *texte, size_t n, gv_publies *out, ge_ds *err);

/* `Points` de `placer`. */
typedef struct {
    double marqueur[3], arp[3];
    ge_string note;
} gv_points;
/* `decalage_inscrit` : vrai et *decalage s'il faut déplacer le point publié. */
bool gv_decalage_inscrit(const char *nom, size_t n, bool has_exc, double exc_m, double h_rinex_m, double *decalage);
/* `placer`. */
[[nodiscard]] int gv_placer(const gv_publie *publi, const double hen[3], bool has_decalage, double decalage_m,
                            gv_points *out, ge_ds *err);

/* `charger_atx`, `lire_obs`. */
[[nodiscard]] int gv_charger_atx(const char *chemin, ge_antex *out, ge_ds *err);
[[nodiscard]] int gv_lire_obs(const char *chemin, ge_rinex_obs *out, ge_ds *err);
/* `calibration_de` : *modele emprunté à l'ANTEX (nullptr : aucune), texte alloué. */
[[nodiscard]] int gv_calibration_de(const ge_antex *atx, const ge_rinex_obs_header *h, const ge_antenna_model **modele,
                                    ge_string *texte);

/* `bandes_de`, `codes_de` : posés sur une station du cœur. */
void gv_bandes_codes(const ge_rinex_obs_header *h, ge_net_station *st);

/* `Station`. Possède ses mesures et ses chaînes ; l'antenne est empruntée à l'ANTEX (le Rust
 * la clone, journal des replis partagé : même effet), qui doit survivre à la station. */
typedef struct {
    int64_t sec;
    size_t i;
} gv_index;
typedef struct {
    ge_string nom;
    double marqueur[3], arp[3];
    const ge_antenna_model *antenne; /* nullptr : aucune calibration */
    ge_string antenne_nom, recepteur;
    ge_rinex_obs obs; /* en-tête et époques */
    ge_net_station coeur; /* bandes et codes de phase de l'en-tête (le reste est posé par gv_coeur_de) */
    ge_string note, epoque_sinex;
    gv_index *index; /* triés par seconde, la dernière époque d'une seconde l'emporte */
    size_t n_index;
} gv_station;
void gv_station_free(gv_station *s);
/* `Station::a` : nullptr si aucune mesure à cette seconde. */
const ge_epoch_obs *gv_station_a(const gv_station *s, int64_t cle);
/* `charger_station(jour, nom, publies, atx)`. */
[[nodiscard]] int gv_charger_station(const char *jour, const char *nom, size_t nom_len, const gv_publies *publies,
                                     const ge_antex *atx, gv_station *out, ge_ds *err);

/* `reglage(reference, mobile)` : antennes empruntées aux stations ; *applique facultatif. */
void gv_reglage(const gv_station *reference, const gv_station *mobile, ge_baseline_config *cfg, bool *applique);
/* `reglage_virtuelle(ancre, mobile)`. */
void gv_reglage_virtuelle(const gv_station *ancre, const gv_station *mobile, ge_baseline_config *cfg);

/* `coeur_de(stations)` : le cœur emprunte noms, récepteurs et antennes aux stations. */
[[nodiscard]] int gv_coeur_de(const gv_station *const *stations, size_t n, ge_net_core *out);

/* `{e:?}` d'un événement de la surveillance des bases (`EvenementBase`, `Debug` dérivé). */
void gv_ds_evenement(ge_ds *d, const ge_evenement_base *e);

#endif
