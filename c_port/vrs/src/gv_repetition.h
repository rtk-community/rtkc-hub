/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Répétition du temps réel (port de crates/gnss-vrs/src/repetition/) : en-tête interne.
 *
 * mod.rs : options `--cle valeur`, horloge simulée, jeu de fichiers d'un jour (ou d'un réseau
 * simulé), fenêtre, éphémérides diffusées, connexions NTRIP 1 au caster (bloquantes, comme
 * `TcpStream` en Rust), centile. reprise.rs : générations, journaux et points de reprise.
 *
 * Erreurs : GC_ERR_DOMAIN avec le texte exact du Rust (`Err(String)`) dans *err ; GC_ERR_NOMEM. */
#ifndef GV_REPETITION_H
#define GV_REPETITION_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_engine/ge_products.h"
#include "gv_outils.h"
#include "gv_preuve.h"

#define GV_REP_AGENT "NTRIP gnss-vrs-repetition/0.1"

/* ---- Options (`Options`) -------------------------------------------------------------------- */
typedef struct {
    gv_options o; /* clés sans « -- », dernière valeur gardée */
} gv_rep_options;
/* `Options::lire`. */
[[nodiscard]] int gv_rep_options_lire(gv_rep_options *o, size_t argc, char *const *argv, ge_ds *err);
void gv_rep_options_free(gv_rep_options *o);
/* `texte` : nullptr si absente. */
const ge_sv *gv_rep_texte(const gv_rep_options *o, const char *cle);
/* `texte(cle) == Some(lit)`. */
bool gv_rep_texte_est(const gv_rep_options *o, const char *cle, const char *lit);
/* `requis` : « --cle manquant ». */
[[nodiscard]] int gv_rep_requis(const gv_rep_options *o, const char *cle, ge_sv *out, ge_ds *err);
/* `requis` rendu en chaîne C allouée (chemins). */
[[nodiscard]] int gv_rep_requis_c(const gv_rep_options *o, const char *cle, char **out, ge_ds *err);
/* `nombre(cle, defaut)` : nombre fini. */
[[nodiscard]] int gv_rep_nombre(const gv_rep_options *o, const char *cle, double defaut, double *out, ge_ds *err);
/* `liste(cle)` : morceaux entre virgules, sans espaces autour, non vides (tranches de la valeur). */
typedef struct {
    ge_sv *v;
    size_t n;
} gv_rep_liste;
[[nodiscard]] int gv_rep_liste_lire(const gv_rep_options *o, const char *cle, gv_rep_liste *out);
void gv_rep_liste_free(gv_rep_liste *l);
/* Chaîne C allouée d'une tranche (nullptr : mémoire). */
char *gv_rep_cstr(ge_sv s);

/* ---- Horloge (`Horloge`) --------------------------------------------------------------------- */
typedef struct {
    double decalage_s, vitesse, depart_mur, rattrapage, fin_rattrapage;
} gv_horloge;
double gv_heure_du_pc(void);
[[nodiscard]] int gv_horloge_nouvelle(const gv_rep_options *o, gv_horloge *out, ge_ds *err);
double gv_horloge_debut_simule(const gv_horloge *h);
gv_horloge gv_horloge_relancee(const gv_horloge *h, double depart_mur, double rattrapage, double fin_rattrapage);
double gv_horloge_simule(const gv_horloge *h, double unix_s);
ge_epoch gv_horloge_maintenant(const gv_horloge *h);
double gv_horloge_cadence(const gv_horloge *h);
double gv_horloge_retard_s(const gv_horloge *h, ge_epoch t);
/* `duree_mur(secondes)` en secondes du PC (>= 0). */
double gv_horloge_duree_mur(const gv_horloge *h, double secondes);
/* `attendre(t)` : dort par tranches d'au plus 0,5 s ; `veille` (facultatif) est appelée à chaque
 * réveil (surveillance de la génération suivante, boucle d'événements…). */
void gv_horloge_attendre(const gv_horloge *h, ge_epoch t, void (*veille)(void *), void *ctx);
/* Dort `s` secondes du PC (nanosleep, reprend après un signal). */
void gv_dormir(double s);

/* ---- Jeu de fichiers (`Fichier`, `Jeu`) ------------------------------------------------------ */
typedef struct {
    ge_string nom;
    double arp[3];
    ge_rinex_obs obs; /* en-tête (`entete`) et époques */
    const ge_antenna_model *antenne; /* empruntée à l'ANTEX du jeu ; nullptr : aucune */
} gv_rep_fichier;
void gv_rep_fichier_free(gv_rep_fichier *f);
/* `court()` : les quatre premiers octets s'ils forment un préfixe valide, sinon le nom. */
ge_sv gv_rep_court(const gv_rep_fichier *f);
ge_sv gv_rep_court_nom(ge_sv nom);

typedef struct {
    ge_ds jour;          /* dossier du jour (ou du réseau simulé) */
    ge_string *stations; /* noms complets, dans l'ordre */
    size_t n_stations;
    gv_publies publies;
    ge_antex atx;
    ge_nav_store nav;
} gv_rep_jeu;
/* `Jeu::ouvrir` (`--simule`, ou `--donnees`, `--jour`, `--reseau`). */
[[nodiscard]] int gv_rep_jeu_ouvrir(const gv_rep_options *o, gv_rep_jeu *out, ge_ds *err);
void gv_rep_jeu_free(gv_rep_jeu *j);
/* `nom_complet` : *rang dans j->stations. */
[[nodiscard]] int gv_rep_nom_complet(const gv_rep_jeu *j, ge_sv nom, size_t *rang, ge_ds *err);
/* `charger(nom)`. */
[[nodiscard]] int gv_rep_charger(const gv_rep_jeu *j, ge_sv nom, gv_rep_fichier *out, ge_ds *err);
/* `lire_coordonnees(texte)` : noms (dans l'ordre) et points publiés. */
[[nodiscard]] int gv_rep_lire_coordonnees(const char *texte, size_t n, ge_string **noms, size_t *n_noms,
                                          gv_publies *publies, ge_ds *err);

/* `fenetre(o)` : début et fin, secondes du jour GPS. */
[[nodiscard]] int gv_rep_fenetre(const gv_rep_options *o, int64_t *debut, int64_t *fin, ge_ds *err);
int64_t gv_rep_sod(ge_epoch t);
/* `diffusee_a(e)`. */
ge_epoch gv_rep_diffusee_a(const ge_ephemeris *e);
/* `diffusees(nav, t)` : copies allouées. */
[[nodiscard]] int gv_rep_diffusees(const ge_nav_store *nav, ge_epoch t, ge_ephemeris **out, size_t *n);
/* `gps_galileo(e)` : copie (ge_epoch_obs_free). */
[[nodiscard]] int gv_rep_gps_galileo(const ge_epoch_obs *e, ge_epoch_obs *out);
/* Copie profonde d'une époque. */
[[nodiscard]] int gv_rep_epoque_clone(const ge_epoch_obs *e, ge_epoch_obs *out);
/* `centile(valeurs, p)` : faux si aucune valeur finie. */
bool gv_rep_centile(const double *v, size_t n, double p, double *out);

/* ---- Connexions NTRIP 1 (bloquantes) --------------------------------------------------------- */
/* `ouvrir_client(caster, mountpoint, gga)` : *fd connecté, *reste (octets déjà lus après
 * l'en-tête, alloués). Erreur : GC_ERR_DOMAIN, *err = texte de l'`io::Error` Rust. gga nul : None. */
[[nodiscard]] int gv_rep_ouvrir_client(const char *caster, ge_sv mountpoint, const char *gga, size_t gga_len, int *fd,
                                       ge_string *reste, ge_ds *err);
/* `ouvrir_source(caster, mountpoint, mdp)`. */
[[nodiscard]] int gv_rep_ouvrir_source(const char *caster, ge_sv mountpoint, ge_sv mdp, int *fd, ge_ds *err);
/* Fin de l'en-tête d'une réponse du caster (`lire_entete`) : GC_OK (*ligne : première ligne,
 * *debut : premier octet de données), GC_NONE (il faut plus d'octets), GC_ERR_NOMEM. */
[[nodiscard]] int gv_rep_entete(const uint8_t *buf, size_t n, ge_ds *ligne, size_t *debut);
/* `write_all` : 0 ou errno. */
int gv_rep_ecrire_tout(int fd, const uint8_t *p, size_t n);

/* Ajoute à *out les trames (en-tête RTCM, CRC) de charges utiles. */
void gv_rep_trames(ge_ds *out, const ge_payloads *p);
void gv_rep_trame(ge_ds *out, const uint8_t *charge, size_t n);

/* ---- Reprise (`Reprise`) -------------------------------------------------------------------- */
typedef struct {
    char *role;
    char *points; /* nullptr : pas de points */
    uint32_t generation;
    double depart_mur;
    bool has_dernier_point;
    double dernier_point; /* heure monotone (s) */
    char *suivante;       /* fichier de la génération suivante (veille) ; nullptr : aucune */
    double derniere_veille;
} gv_reprise;
/* `Reprise::rejoindre` : la veille de la génération suivante se fait par gv_reprise_veiller,
 * appelée régulièrement par le programme (au plus une fois par seconde). */
[[nodiscard]] int gv_reprise_rejoindre(const gv_rep_options *o, gv_horloge *h, gv_reprise *out, ge_ds *err);
void gv_reprise_free(gv_reprise *r);
/* Sort du programme (code 75) si la génération suivante est arrivée. */
void gv_reprise_veiller(gv_reprise *r);
/* `journal(chemin, entete)` : *f ouvert ; *anciennes : lignes complètes gardées (sans l'en-tête). */
[[nodiscard]] int gv_reprise_journal(const gv_reprise *r, const char *chemin, const char *entete, FILE **f,
                                     ge_string **anciennes, size_t *n, ge_ds *err);
/* `point(t, journal)`. */
void gv_reprise_point(gv_reprise *r, ge_epoch t, FILE *journal);
/* `rattrape(rejouees, identiques, differentes)`. */
void gv_reprise_rattrape(const gv_reprise *r, uint64_t rejouees, uint64_t identiques, uint64_t differentes);
/* `memes_colonnes(a, b, ignorees)`. */
bool gv_memes_colonnes(ge_sv a, ge_sv b, const size_t *ignorees, size_t n);
/* `iso(unix)`. */
void gv_rep_iso(ge_ds *d, double unix_s);

/* ---- Partagé entre les commandes --------------------------------------------------------------- */
/* `fabrique::station_du_coeur(f)` : la station emprunte nom (court), récepteur (sans espaces
 * autour) et antenne au fichier. */
void gv_rep_station_du_coeur(const gv_rep_fichier *f, ge_net_station *st);
/* `fabrique::types_vus(epoques)` : en-tête rempli. */
[[nodiscard]] int gv_rep_types_vus(const ge_epoch_obs *e, size_t n, ge_rinex_obs_header *h);
/* rejeu.rs : `triplets(o, cle, forme)`. */
typedef struct {
    ge_sv station;
    double a, b;
} gv_triplet;
[[nodiscard]] int gv_rep_triplets(const gv_rep_options *o, const char *cle, const char *forme, gv_triplet **out,
                                  size_t *n, ge_ds *err);
/* `montee(deplacements, debut, station, seconde)`. */
double gv_rep_montee(const gv_triplet *d, size_t n, int64_t debut, ge_sv station, int64_t seconde);
/* `Verrous`. */
typedef struct gv_verrous gv_verrous;
[[nodiscard]] int gv_verrous_new(gv_verrous **out);
void gv_verrous_free(gv_verrous *v);
[[nodiscard]] int gv_verrous_dater(gv_verrous *v, ge_epoch_obs *e, double pas_s);
/* `trames_ephemerides(nav, t)`. */
[[nodiscard]] int gv_rep_trames_ephemerides(const ge_nav_store *nav, ge_epoch t, ge_ds *out);

/* Commandes. */
int gv_rep_position(const gv_rep_options *o, ge_ds *err);
int gv_rep_fusionner(const gv_rep_options *o, ge_ds *err);
int gv_rep_fabrique(const gv_rep_options *o, ge_ds *err);
int gv_rep_rejeu(const gv_rep_options *o, ge_ds *err);
int gv_rep_reseau(const gv_rep_options *o, ge_ds *err);
int gv_rep_jumeau(const gv_rep_options *o, ge_ds *err);
int gv_rep_mobile(const gv_rep_options *o, ge_ds *err);

#endif
