/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* État du moteur réseau, lu par le back-office du hub (contrat 22,
 * docs/contrat-api/22-etat-moteur-reseau.md, schéma « rtkc.reseau.etat/1 ») : port de
 * crates/gnss-vrs/src/etat_service.rs.
 *
 * Le moteur écrit un fichier, le hub le lit. Ce module ne décide rien : il recopie ce que le
 * cœur réseau, la surveillance des bases, la station témoin et le service ont déjà décidé.
 * Le JSON est celui de serde_json (ordre des champs, nombres, échappements), octet pour octet.
 *
 * Écarts d'API : les `String` sont des ge_string (longueur comprise : un nom peut contenir un
 * octet nul ; libérées par gv_etat_free) ; `Option<T>` est un
 * booléen `has_*` ou un pointeur nul ; les `BTreeMap` du suivi sont des tableaux. */
#ifndef GV_ETAT_H
#define GV_ETAT_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_products.h" /* ge_string */
#include "gnss_vrs/gv_ecoute.h"
#include "gnss_vrs/gv_service.h"
#include "gnss_vrs/gv_tuiles.h"

#define GV_ETAT_SCHEMA "rtkc.reseau.etat/1"
#define GV_ETAT_TAILLE_MAX_OCTETS ((size_t)4 * 1024 * 1024)
#define GV_ETAT_CADENCE_DEFAUT_S 10
#define GV_ETAT_CADENCE_MIN_S 2
#define GV_ETAT_CADENCE_MAX_S 60
#define GV_SATELLITES_LIAISON_FIXEE 4
/* `AAAA-MM-JJTHH:MM:SSZ` : au plus 20 chiffres d'année signés + 15, NUL compris. */
#define GV_ISO_MAX 40

typedef enum { GV_MODE_VRS = 0, GV_MODE_TUILES, GV_MODE_VRS_TUILES } gv_mode_etat;
typedef enum { GV_FORME_HEXAGONE = 0, GV_FORME_CARRE } gv_forme_tuile;
typedef enum {
    GV_ETAT_EN_SERVICE = 0,
    GV_ETAT_MISE_DE_COTE,
    GV_ETAT_SUIVI_PERDU,
    GV_ETAT_HORS_RESEAU,
    GV_ETAT_MUETTE
} gv_etat_base;
typedef enum {
    GV_RAISON_DEPLACEMENT_VU = 0,
    GV_RAISON_POSITION_PROPOSEE,
    GV_RAISON_POSITION_APPLIQUEE,
    GV_RAISON_REVENUE,
    GV_RAISON_MISE_DE_COTE,
    GV_RAISON_SUIVI_PERDU,
    GV_RAISON_STATION_SURVEILLANCE,
    GV_RAISON_LIAISON_SURVEILLANCE,
    GV_RAISON_HORS_MAILLAGE,
    GV_RAISON_MUETTE
} gv_raison_base;
typedef enum { GV_POINT_ARP = 0, GV_POINT_CENTRE_PHASE_L1 } gv_point_antenne;
/* `Regle` : ordre `Ord` dérivé. */
typedef enum {
    GV_REGLE_OK = 0,
    GV_REGLE_BASE,
    GV_REGLE_TEMOIN,
    GV_REGLE_PEU,
    GV_REGLE_HORS,
    GV_REGLE_PENTE,
    GV_REGLE_OUVERT
} gv_regle;
typedef enum { GV_ROVER_VRS = 0, GV_ROVER_VBS } gv_mode_rover;
typedef enum { GV_SERVI_TUILE = 0, GV_SERVI_PERSONNELLE, GV_SERVI_BASE_PROCHE } gv_servi_par;

/* `Regle::de_texte` : faux pour une règle sans place dans l'état (VIDE, CHEMIN…). */
bool gv_regle_de_texte(const char *s, size_t n, gv_regle *out);
gv_regle gv_regle_de_refus(gv_refus r);

typedef struct {
    gv_forme_tuile forme;
    bool has_taille_km, has_taille_deg;
    double taille_km, taille_deg, orientation_deg;
} gv_geometrie_tuiles;
void gv_geometrie_grille_degres(gv_geometrie_tuiles *out);
/* `sommets_grille_degres` : 4 sommets [lat, lon]. */
void gv_sommets_grille_degres(double lat, double lon, double out[4][2]);

typedef struct {
    gv_mode_etat mode;
    bool has_tuile_km, has_pente_max_cm, has_refus_avant_renvoi_s, has_tuiles;
    double tuile_km, pente_max_cm, refus_avant_renvoi_s;
    gv_geometrie_tuiles tuiles;
} gv_reglages_etat;

typedef struct {
    double lat, lon, h, ecart_cm;
    bool has_repere; /* seule valeur : « declare » */
    bool has_point;
    gv_point_antenne point;
    bool has_ecart_plan_cm, has_ecart_h_cm;
    double ecart_plan_cm, ecart_h_cm;
} gv_position_proposee;

typedef struct {
    ge_string nom;
    double lat, lon;
    bool dans_le_reseau;
    gv_etat_base etat;
    bool has_raison;
    ge_string raison;
    bool has_raison_code;
    gv_raison_base raison_code;
    char depuis[GV_ISO_MAX];
    size_t liaisons, liaisons_fixees;
    bool has_position_proposee;
    gv_position_proposee position_proposee;
} gv_base_etat;

typedef struct {
    ge_string a, b;
    double km;
    bool fixee;
    size_t satellites_fixes;
    char depuis[GV_ISO_MAX];
} gv_liaison_etat;

typedef struct {
    ge_string bases[3];
    size_t n_bases;
    bool ferme;
    bool has_ecart;
    double ecart_max_cycles;
} gv_triangle_etat;

typedef struct {
    ge_string nom;
    bool has_lat, has_lon, zone_retiree, has_ecart_cm;
    double lat, lon, ecart_cm;
    char depuis[GV_ISO_MAX];
} gv_temoin_etat;

typedef struct {
    uint16_t id;
    double lat, lon;
    bool servie;
    gv_regle regle;
    ge_string bases[3];
    size_t n_bases;
    bool has_pente_cm;
    double pente_cm;
    size_t abonnes;
    double sommets[6][2];
    size_t n_sommets;
} gv_tuile_etat;

#define GV_SESSION_MAX 16
typedef struct {
    char session[GV_SESSION_MAX];
    gv_mode_rover mode;
    bool has_tuile;
    uint16_t tuile;
    gv_regle regle;
    gv_servi_par servi_par;
    char depuis[GV_ISO_MAX];
    bool has_fixe_annonce, fixe_annonce;
} gv_rover_etat;

typedef struct {
    size_t rovers, flux_tuiles, flux_personnels;
    bool has_cpu_ms_par_s, has_memoire_mio;
    double cpu_ms_par_s, memoire_mio;
} gv_charge;

typedef struct {
    char moteur_nom[16], moteur_version[32];
    char demarre_le[GV_ISO_MAX], ecrit_le[GV_ISO_MAX];
    bool has_epoque, has_cadence_s;
    char epoque[GV_ISO_MAX];
    uint64_t cadence_s;
    gv_reglages_etat reglages;
    gv_base_etat *bases;
    size_t n_bases;
    gv_liaison_etat *liaisons;
    size_t n_liaisons;
    gv_triangle_etat *triangles;
    size_t n_triangles;
    gv_temoin_etat *temoins;
    size_t n_temoins, cap_temoins;
    gv_tuile_etat *tuiles;
    size_t n_tuiles;
    gv_rover_etat *rovers;
    size_t n_rovers;
    uint64_t rovers_tronques;
    gv_charge charge;
} gv_etat_reseau;
void gv_etat_free(gv_etat_reseau *e);
/* Ajoute un témoin (recopié ; son nom passe à l'état). GC_OK, GC_ERR_NOMEM. */
[[nodiscard]] int gv_etat_ajouter_temoin(gv_etat_reseau *e, gv_temoin_etat *t);

/* JSON compact de serde_json : de l'état entier, d'un rover. */
[[nodiscard]] int gv_etat_json(const gv_etat_reseau *e, ge_string *out);
[[nodiscard]] int gv_rover_etat_json(const gv_rover_etat *r, ge_string *out);

/* Heures. */
void gv_iso_utc(int64_t unix_s, char out[GV_ISO_MAX]);
int64_t gv_maintenant_unix(void);
int64_t gv_unix_de(ge_epoch t);
/* `session_au_hasard`, `session_nouvelle` (prises : n chaînes). */
void gv_session_au_hasard(char out[GV_SESSION_MAX]);
void gv_session_nouvelle(const char *const *prises, size_t n, char out[GV_SESSION_MAX]);

/* `Suivi` : opaque. */
typedef struct gv_suivi gv_suivi;
[[nodiscard]] int gv_suivi_nouveau(gv_suivi **out);
void gv_suivi_free(gv_suivi *s);
/* Heure de démarrage (s Unix, heure du PC) : lecture et réglage (essais). */
int64_t gv_suivi_demarre_le(const gv_suivi *s);
void gv_suivi_set_demarre_le(gv_suivi *s, int64_t t);
/* `noter_base(e, noms, auto)` (noms : n_noms chaînes de longueur donnée). */
[[nodiscard]] int gv_suivi_noter_base(gv_suivi *s, const ge_evenement_base *e, const ge_name *noms, size_t n_noms,
                                      bool aut);

/* `EntreeReseau` (emprunté). */
typedef struct {
    const ge_net_core *core;
    const ge_net_epoch *epoch; /* nullptr : None */
    const ge_surveillance_bases *surveillance;
    const bool *muettes;
    size_t n_muettes;
    int64_t t;
} gv_entree_reseau;

/* `EtatMaillage` (possédé ; gv_maillage_free). */
typedef struct {
    gv_base_etat *bases;
    size_t n_bases;
    gv_liaison_etat *liaisons;
    size_t n_liaisons;
    gv_triangle_etat *triangles;
    size_t n_triangles;
} gv_maillage;
void gv_maillage_free(gv_maillage *m);
[[nodiscard]] int gv_suivi_maillage(gv_suivi *s, const gv_entree_reseau *e, gv_maillage *out);
[[nodiscard]] int gv_suivi_observer(gv_suivi *s, const gv_entree_reseau *e);
/* `temoin(nom, position, zone_retiree, ecart_m, t)` : position nul = None ; has_ecart faux = None. */
[[nodiscard]] int gv_suivi_temoin(gv_suivi *s, const char *nom, size_t n, const double *position, bool zone_retiree,
                                  bool has_ecart, double ecart_m, int64_t t, gv_temoin_etat *out);
void gv_temoin_etat_free(gv_temoin_etat *t);
/* `charge` (lit /proc). */
void gv_suivi_charge(gv_suivi *s, size_t rovers, size_t flux_tuiles, size_t flux_personnels, gv_charge *out);
/* `etat(epoque, reglages, maillage)` : le maillage passe à l'état (vidé). has_epoque faux = None. */
void gv_suivi_etat(const gv_suivi *s, bool has_epoque, int64_t epoque, const gv_reglages_etat *r, gv_maillage *m,
                   gv_etat_reseau *out);

/* `RoverVu`. */
typedef struct {
    char session[GV_SESSION_MAX];
    gv_mode_rover mode;
    bool has_tuile;
    uint16_t tuile_id;
    double tuile_lat, tuile_lon;
    gv_regle regle;
    gv_servi_par servi_par;
    bool servi;
    int64_t depuis;
    bool has_fixe_annonce, fixe_annonce;
    bool has_triangle;
    size_t triangle;
} gv_rover_vu;
/* `rovers_etat` : *out alloué (n rovers, triés par session). */
[[nodiscard]] int gv_rovers_etat(const gv_rover_vu *r, size_t n, gv_rover_etat **out);
/* `tuiles_des_rovers` (core nul : None) : *out alloué, *n_out tuiles. */
[[nodiscard]] int gv_tuiles_des_rovers(const gv_rover_vu *r, size_t n, const ge_net_core *core, gv_tuile_etat **out,
                                       size_t *n_out);
void gv_tuiles_etat_free(gv_tuile_etat *t, size_t n);

/* `Sessions`. */
typedef struct {
    uint64_t id;
    char session[GV_SESSION_MAX];
    int64_t t;
} gv_session_id;
typedef struct {
    gv_session_id *v; /* triés par identifiant */
    size_t n, cap;
} gv_sessions;
void gv_sessions_free(gv_sessions *s);
[[nodiscard]] int gv_sessions_session(gv_sessions *s, uint64_t id, int64_t t, char session[GV_SESSION_MAX],
                                      int64_t *depuis);
/* Ne garde que les identifiants de `presents` (n, quelconque ordre). */
void gv_sessions_garder(gv_sessions *s, const uint64_t *presents, size_t n);

/* `EtatTuiles`. */
typedef struct {
    gv_reglages_etat reglages;
    gv_tuile_etat *tuiles;
    size_t n_tuiles;
    gv_rover_vu *rovers;
    size_t n_rovers;
    size_t flux_tuiles, flux_personnels;
} gv_etat_tuiles;
void gv_etat_tuiles_free(gv_etat_tuiles *e);
/* `depuis_service_tuiles` (envois : par identifiant croissant). */
[[nodiscard]] int gv_depuis_service_tuiles(const gv_service_tuiles *svc, const gv_reseau_tuiles *r, const gv_envoi *envois,
                                           size_t n_envois, gv_sessions *sessions, gv_etat_tuiles *out);
/* `etat_tuiles`. */
[[nodiscard]] int gv_etat_de_tuiles(gv_suivi *suivi, gv_sessions *sessions, const gv_service_tuiles *svc,
                                    const gv_reseau_tuiles *r, const gv_envoi *envois, size_t n_envois,
                                    const ge_surveillance_bases *surveillance, gv_etat_reseau *out);

/* `borner(etat, max)` : GC_OK (*out), GC_ERR_DOMAIN (*err : « état de N octets sans rover, plus
 * que M »), GC_ERR_NOMEM. Les rovers coupés sont libérés et comptés. */
[[nodiscard]] int gv_etat_borner(gv_etat_reseau *e, size_t max, ge_string *out, ge_string *err);
/* `ecrire_atomique(chemin, octets)` : 0 ou errno (l'ancien fichier reste tel quel). */
[[nodiscard]] int gv_ecrire_atomique(const char *chemin, const uint8_t *octets, size_t n);

/* `Ecrivain`. */
typedef struct gv_ecrivain gv_ecrivain;
/* `Ecrivain::lire(chemin, cadence)` : GC_OK (*out), GC_NONE (pas d'état), GC_ERR_DOMAIN (*err),
 * GC_ERR_NOMEM. Arguments nuls : None. */
[[nodiscard]] int gv_ecrivain_lire(const char *chemin, const char *cadence, gv_ecrivain **out, ge_string *err);
/* `Ecrivain::lire_ligne(args)`. */
[[nodiscard]] int gv_ecrivain_lire_ligne(size_t argc, char *const *argv, gv_ecrivain **out, ge_string *err);
void gv_ecrivain_free(gv_ecrivain *w);
void gv_ecrivain_set_taille_max(gv_ecrivain *w, size_t octets);
const char *gv_ecrivain_chemin(const gv_ecrivain *w);
uint64_t gv_ecrivain_cadence_s(const gv_ecrivain *w);
uint64_t gv_ecrivain_ecritures(const gv_ecrivain *w);
bool gv_ecrivain_du(const gv_ecrivain *w, const char *signature);
/* `ecrire(etat, signature)` : l'état est consommé (libéré). Vrai si le fichier est écrit. */
bool gv_ecrivain_ecrire(gv_ecrivain *w, gv_etat_reseau *etat, const char *signature);

/* ---- Service au contrat du caster (`gnss-vrs ecoute|simule --etat-service`) ---------------- */
/* `etat_de_la_memoire(mem, rovers, suivi)` : mem nul = aucune époque. */
[[nodiscard]] int gv_etat_de_la_memoire(const gv_memoire *mem, const gv_rover_vu *rovers, size_t n, gv_suivi *suivi,
                                        gv_etat_reseau *out);
/* `Registre` : rovers servis en ce moment, inscrits par les rappels de gv_serveur. */
typedef struct gv_registre gv_registre;
[[nodiscard]] int gv_registre_nouveau(const gv_memoire *mem, gv_registre **out);
void gv_registre_free(gv_registre *r);
gv_serveur_rappels gv_registre_rappels(gv_registre *r);
/* Les rovers inscrits, par session (ordre du `BTreeMap`) : *out alloué. */
[[nodiscard]] int gv_registre_rovers(const gv_registre *r, gv_rover_vu **out, size_t *n);

#endif
