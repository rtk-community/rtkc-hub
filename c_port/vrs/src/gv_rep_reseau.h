/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Cœur réseau et station virtuelle en continu (port de crates/gnss-vrs/src/repetition/
 * reseau.rs) : état partagé par le service (gv_rep_reseau.c) et son jumeau hors ligne
 * (gv_rep_jumeau.c). En-tête interne. */
#ifndef GV_REP_RESEAU_H
#define GV_REP_RESEAU_H

#include <stdio.h>

#include "gnss_codec/gc_station.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_vrs/gv_biais_site.h"
#include "gnss_vrs/gv_etat.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_service.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_temoin.h"
#include "gv_repetition.h"

/* `SuiviRover`. */
typedef struct {
    char session[GV_SESSION_MAX];
    int64_t depuis;
    gv_regle regle;
    bool servi;
    bool has_triangle;
    size_t triangle;
    bool has_fixe_annonce, fixe_annonce;
} rs_suivi_rover;

/* `Abonne` : la connexion (bloquante pour la réponse, puis non bloquante). */
typedef struct {
    int fd;
    double lat_deg, lon_deg, alt_m;
    bool ntrip1, exact;
    ge_msm7_encoder enc;
    ge_ds tampon;
    uint64_t servies, refusees;
    bool has_derniere_valide;
    int64_t derniere_valide;
    rs_suivi_rover suivi;
} rs_abonne;

/* `Lot`. */
typedef struct {
    int64_t k;
    ge_epoch_obs *obs; /* n_noms cases */
    bool *has;
    double premier; /* heure monotone d'arrivée */
} rs_lot;

/* `Reseau`. */
typedef struct {
    ge_net_core core;
    double *coords; /* 2 × n */
    size_t n;
    gv_plan plan;
    ge_surveillance_bases *bases; /* nullptr : `--surveillance-bases non` */
} rs_reseau;

/* `Site` (biais connu du témoin). */
typedef struct {
    int64_t k;
    double brut[3], reste[3];
} rs_mesure_site;
typedef struct {
    gv_biais_site *biais;
    char *chemin;
    bool has_verite;
    ge_net_core verite;
    ge_net_station *verite_stations; /* recopiées (le cœur de vérité les recopie aussi) */
    rs_mesure_site *mesures;
    size_t n_mesures, cap_mesures;
} rs_site;

/* `Surveillance` (station témoin). */
typedef struct {
    char *nom;
    gv_temoin *temoin;
    bool has_arp, has_materiel;
    double arp[3];
    gc_receiver_info materiel;
    gv_garde *garde;
    ge_msm7_encoder enc;
    FILE *journal, *alertes;
    uint64_t retraits, retours, relances;
    rs_site *site;
    bool has_ecart_fixe;
    double ecart_fixe_m;
} rs_surveillance;

/* `Declare` (jumeau, en-tête « fichier »). */
typedef struct {
    ge_net_station st; /* bandes, codes de phase, suivi L2 */
} rs_declare;

/* `Reglages`. */
typedef struct {
    gv_horloge horloge;
    double attente_s;
    size_t amorce;
    bool materiel_ancre;
    bool has_sonde;
    double sonde[3];
    const ge_antex *atx;
    bool has_trou_max;
    double trou_max_s;
} rs_reglages;

/* `Publication`. */
typedef struct {
    char *chemin;
    bool has_ecrit;
    ge_ds ecrit; /* noms séparés par '\n' */
} rs_publication;

/* `EtatService`. */
typedef struct {
    gv_suivi *suivi;
    gv_ecrivain *ecrivain;
    gv_mode_etat mode;
    bool has_vue;
    int64_t vue;
} rs_etat_service;

/* `Carnet` (journal du service, reprise). */
typedef struct {
    int64_t s;
    ge_string ligne;
    bool pris;
} rs_deja;
typedef struct {
    FILE *f;
    gv_reprise *reprise;
    rs_deja *deja;
    size_t n_deja;
    bool has_derniere;
    int64_t derniere_ancienne;
    uint64_t rejouees, identiques, differentes;
} rs_carnet;

/* `Etat`. */
typedef struct {
    ge_string *noms;
    size_t n_noms;
    ge_name *noms_c; /* les mêmes, empruntés (cœur, état du moteur) */
    bool *has_position;
    double (*positions)[3];
    bool *has_materiel;
    gc_receiver_info *materiels;
    bool *has_recu;
    int64_t *dernier_recu;
    ge_nav_store nav;
    rs_lot *lots;
    size_t n_lots, cap_lots;
    bool has_traite;
    int64_t dernier_traite;
    int64_t intervalle_s;
    rs_reseau *reseau;
    bool has_dernier;
    ge_net_epoch dernier_ep;
    rs_lot dernier_lot;
    rs_abonne **abonnes;
    size_t n_abonnes, cap_abonnes;
    uint64_t tardives;
    rs_surveillance *surveillance;
    rs_declare *declares; /* jumeau : n_noms cases ; nullptr : ce que l'amorce a vu */
    bool bases_surveillees;
    ge_reglages_bases reglages_bases;
    bool position_auto;
    uint64_t bases_ecartees;
    rs_publication *publication;
    double refus_avant_renvoi_s;
    ge_name_pair *liaisons_surveillance;
    size_t n_liaisons_surveillance;
    ge_name *stations_surveillance;
    size_t n_stations_surveillance;
    rs_etat_service *etat_service;
    int rc; /* première erreur de mémoire vue dans un rappel */
} rs_etat;

/* Fonctions partagées (gv_rep_reseau.c). */
[[nodiscard]] int rs_etat_nouveau(rs_etat *e, const ge_sv *noms, size_t n);
void rs_etat_free(rs_etat *e);
void rs_lot_free(rs_lot *l, size_t n);
int64_t rs_cle(ge_epoch t);
[[nodiscard]] int rs_recevoir_position(rs_etat *e, size_t base, const double xyz[3]);
[[nodiscard]] int rs_recevoir_materiel(rs_etat *e, size_t base, const gc_receiver_info *info);
/* L'époque est prise (libérée par l'état). */
[[nodiscard]] int rs_recevoir_epoque(rs_etat *e, size_t base, ge_epoch_obs *obs);
[[nodiscard]] int rs_recevoir_ephemeride(rs_etat *e, const ge_ephemeris *eph);
[[nodiscard]] int rs_naitre(rs_etat *e, const rs_reglages *r, bool attente_nulle);
/* Retire le premier lot (*lot) ; faux s'il n'y en a pas. */
bool rs_premier_lot(rs_etat *e, rs_lot *lot);
[[nodiscard]] int rs_surveiller_bases(rs_etat *e, const ge_net_epoch *ep, ge_epoch t);
[[nodiscard]] int rs_surveillance_epoque(rs_etat *e, const rs_reglages *r, const ge_net_epoch *ep, const rs_lot *lot,
                                         ge_epoch t);
/* Joint à la synthèse la 1033 de la base d'ancrage : `GV_ANTENNE_NULLE` quand les observations ont été
 * neutralisées de son antenne (voir gv_rep_reseau.c). GC_OK, GC_ERR_NOMEM. */
[[nodiscard]] int rs_ajouter_materiel(const rs_etat *e, const rs_reglages *r, gv_synthese *faite, uint16_t id);
/* `juger_point` : GC_OK (*d), GC_NONE, GC_ERR_NOMEM. */
[[nodiscard]] int rs_juger_point(const rs_etat *e, const ge_net_epoch *ep, const rs_lot *lot, double lat, double lon,
                                 double alt, uint16_t id, gv_decision *d);
bool rs_retiree(const rs_etat *e, bool has_zone, size_t zone);
bool rs_zone_ecartee(const rs_etat *e, bool has_zone, size_t zone);
const char *rs_regle(gv_motif m);
/* Garde le lot et l'époque comme `dernier` (pris). */
void rs_garder_dernier(rs_etat *e, ge_net_epoch *ep, rs_lot *lot);
[[nodiscard]] int rs_publier_etat(rs_etat *e, bool forcer);
[[nodiscard]] int rs_etat_service_lire(const gv_rep_options *o, rs_etat_service **out, ge_ds *err);
[[nodiscard]] int rs_surveillance_nouvelle(const gv_rep_options *o, ge_sv nom, rs_surveillance **out, ge_ds *err);
void rs_surveillance_free(rs_surveillance *s);
void rs_surveillance_terminer(rs_surveillance *s);
[[nodiscard]] int rs_reglages_bases(const gv_rep_options *o, ge_reglages_bases *r, ge_ds *err);
[[nodiscard]] int rs_surveillance_seule(const gv_rep_options *o, rs_etat *e, ge_ds *err);
void rs_dire(ge_ds *d);

#endif
