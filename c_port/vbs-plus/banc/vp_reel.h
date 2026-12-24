/*
 * Banc VBS+ : scène réelle. Les mesures de vraies stations permanentes publiques (fichiers RINEX
 * 3 ou 4, compressés Hatanaka et gzip) remplacent le simulateur ; tout le reste du banc (voies,
 * rover d'évaluation, compteurs) est le même.
 *
 * Lecture : gzip (vp_gz, écrit ici), Hatanaka et RINEX (modules portés de c_port, `ge_crinex` et
 * `ge_products`, non modifiés), coordonnées publiées (fichier « CRD » des solutions du RGP),
 * éphémérides radiodiffusées (RINEX de navigation), antennes (ANTEX).
 *
 * Ce que la scène réelle fait de plus que la simulée, parce que le monde réel l'exige :
 *   - les mesures de chaque station sont ramenées à une **antenne nulle au repère** : hauteur
 *     d'antenne, décalage et variation du centre de phase (ANTEX) retirés du code et de la phase.
 *     Un service de station virtuelle fait ce travail avant d'interpoler (sa station virtuelle
 *     annonce une antenne nulle) ;
 *   - seuls les signaux communs au simulateur sont gardés (GPS L1 C/A, L2 P(Y), L5 ; Galileo E1,
 *     E5a, E5b ; sur demande BeiDou B1I, B3I, B2I et GLONASS L1 et L2 C/A), les variantes d'un
 *     même signal (voie pilote, voie combinée) étant ramenées à un seul nom ;
 *   - les époques sont alignées sur la grille d'une seconde : une station sans mesure à une
 *     époque est muette à cette époque.
 * La vérité est la coordonnée publiée du repère de la station « rover ».
 */
#ifndef VP_REEL_H
#define VP_REEL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "gnss_engine/ge_products.h"
#include "vp_scene.h"

/* ---- Fichiers ------------------------------------------------------------------------------ */

/* Taille maximale d'un fichier lu et d'un fichier décompressé (une entrée abîmée ne fait pas
 * allouer plus). */
#define VP_REEL_MAX_FICHIER ((size_t)512 << 20)

/* Lit un fichier entier ; s'il est en gzip ou en « .Z », le décompresse. *out alloué (free), terminé par un
 * octet nul hors de *n. GC_OK ; GC_NONE (fichier absent) ; GC_ERR_DOMAIN (gzip faux) ;
 * GC_ERR_BUF (trop gros) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_lire_fichier(const char *chemin, uint8_t **out, size_t *n);
/* Vrai si le texte est un fichier d'observations RINEX 2.x, en clair ou compressé Hatanaka 1.0. */
bool vp_reel_est_rinex2(const char *texte, size_t n);
/* Lecture d'un RINEX 2.x d'observations (en clair ou Hatanaka 1.0), écrite ici (vp_rinex2.c) : GPS et
 * Galileo, sous les noms de signaux RINEX 3. Mêmes codes que vp_reel_lire_obs. */
[[nodiscard]] int vp_reel_lire_rinex2(const char *texte, size_t n, ge_rinex_obs *out, char *err, size_t cap);
/* Mesures d'un fichier d'observations déjà en mémoire : gzip, « .Z » ou non, Hatanaka ou non, RINEX 2, 3 ou 4.
 * GC_OK (*out à libérer par ge_rinex_obs_free) ; GC_ERR_DOMAIN (fichier refusé : le texte de
 * l'erreur est dans `err`, tronqué à `cap`) ; GC_ERR_BUF ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_lire_obs(const uint8_t *octets, size_t n, ge_rinex_obs *out, char *err, size_t cap);
/* La même, avec une autre borne pour chaque étape de décompression (essais et fuzz). */
[[nodiscard]] int vp_reel_lire_obs_borne(const uint8_t *octets, size_t n, size_t limite, ge_rinex_obs *out, char *err, size_t cap);

/* ---- Coordonnées publiées ----------------------------------------------------------------- */

typedef struct {
    char nom[5];    /* quatre caractères, majuscules */
    char domes[12]; /* numéro DOMES, ou vide */
    double xyz[3];  /* repère, mètres */
} vp_reel_coord;

typedef struct {
    vp_reel_coord *c;
    size_t n;
    char repere[24]; /* « IGS14 »… (ligne LOCAL GEODETIC DATUM) */
    char epoque[24]; /* « 2026-11-17 12:00:00 » */
} vp_reel_coords;
void vp_reel_coords_liberer(vp_reel_coords *c);
/* Lecture d'un fichier de coordonnées au format « CRD » (logiciel Bernese) des solutions du RGP.
 * Une ligne mal formée est ignorée. GC_OK ; GC_NONE (aucune station) ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_lire_crd(const uint8_t *b, size_t n, vp_reel_coords *out);
/* Coordonnée d'une station par son nom (insensible à la casse) : nullptr si absente. */
const vp_reel_coord *vp_reel_coord_de(const vp_reel_coords *c, const char *nom);

/* ---- Indice d'agitation de l'ionosphère ---------------------------------------------------- */

/* Indice tiré d'un fichier d'observations d'une station (GPS, phases L1 et L2) : variation du
 * contenu électronique d'une époque à la suivante (« ROT », en TECU par minute) et son écart-type
 * sur cinq minutes par satellite (« ROTI »). Sans éphémérides : la médiane entre satellites écarte
 * les satellites bas. */
typedef struct {
    size_t epoques;      /* époques lues */
    double pas_s;        /* cadence trouvée */
    size_t fenetres;     /* fenêtres de cinq minutes × satellites retenues */
    double roti_median, roti_p95, roti_max; /* TECU/min */
    double rot_moyen;    /* moyenne sur les époques de la médiane entre satellites de |ROT| */
} vp_reel_iono;
/* GC_OK ; GC_NONE (pas assez de mesures) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_indice_iono(const ge_rinex_obs *o, vp_reel_iono *out);

/* ---- Scène ---------------------------------------------------------------------------------- */

#define VP_REEL_MAX_STATIONS 40

/* Ce qu'on demande : un dossier de données, un instant de début, sept bases et des rovers. */
typedef struct {
    const char *dossier;  /* dossier des données (voir README : obs/, nav/, coord/, antennes/) */
    int annee, mois, jour, heure, minute; /* début de la chauffe, temps GPS */
    double chauffe_s, duree_s;
    const char *bases[VP_N_BASES]; /* noms des sept bases (quatre caractères) */
    const char *rovers[VP_MAX_ROVERS];
    size_t n_rovers;
    bool rover_complet;   /* le rover garde ses trois fréquences (sinon deux, comme dans la scène simulée) */
    bool temoin;          /* le dernier rover de la liste est une station témoin (une base hors du réseau : toutes ses
                           * fréquences) ; il faut au moins deux rovers */
    bool sans_antennes;   /* ne ramène pas les mesures à une antenne nulle (pour mesurer ce que cela coûte) */
    bool horloges_ramenees; /* récepteurs à horloge libre : à la lecture, les mesures de chaque station sont ramenées
                             * à l'instant nominal de l'époque (écart d'horloge estimé par le code, époque par
                             * époque). Outil de diagnostic du banc : il agit sur les quatre voies à la fois. */
    FILE *horloges;         /* si non nul : une ligne CSV « station,t_s,ecart_s » par station et par époque (diagnostic) ;
                             * t_s se compte du début de la scène, même lue par tranches */
    unsigned systemes;    /* constellations de la scène (masque VP_SYS_… ; 0 : GPS et Galileo, comme avant). BeiDou (B1I,
                           * B3I, B2I) et GLONASS (L1 et L2, code C/A) sont lus dans les fichiers des stations qui les
                           * enregistrent */
    unsigned profils[VP_MAX_ROVERS]; /* constellations que chaque rover garde (0 : celles de la scène). Une même station
                           * peut être rover plusieurs fois, sous des profils différents : mêmes mesures, constellations
                           * en trop retirées */
    bool gps_seul;        /* retire Galileo de toutes les stations (pour mesurer ce que vaut la seconde constellation) */
    bool galileo_seul;    /* retire le GPS de toutes les stations (diagnostic) */
    vp_scenario scenario; /* rangée du tableau où compter, et panne à injecter */
    const vp_reglages_scene *pannes; /* réglages des pannes (facteur, direction, base visée, silence…), facultatif */
    const char *pannes_noms[VP_MAX_PANNES]; /* pannes libres de `pannes` : nom de la base visée (sinon son rang) */
    const char *sans_hauteur[4]; /* stations dont la hauteur d'antenne de l'en-tête est ignorée (la coordonnée publiée est
                                  * alors tenue pour celle du point de référence de l'antenne) ; nul : fin de liste */
} vp_reel_demande;

/* Bilan de la lecture, pour le journal. */
typedef struct {
    char repere[24], epoque[24];
    struct {
        char nom[5];
        char recepteur[24], antenne[24];
        bool antenne_trouvee, sans_radome;
        bool coordonnee_de_complement; /* la coordonnée ne vient pas de la semaine du jour, mais de coord/complement.CRD */
        double hauteur_antenne_m;
        size_t epoques, manquantes; /* époques avec mesures, sans mesure */
        double ecart_entete_m;      /* distance entre la position approchée de l'en-tête et la coordonnée publiée */
        double horloge_max_s;       /* plus grand écart d'horloge vu (toujours mesuré ; ramené seulement avec l'option) */
    } st[VP_N_BASES + VP_MAX_ROVERS];
    size_t n_st;
    size_t ephemerides;
} vp_reel_bilan;

/* Construit la scène. `journal` (facultatif) reçoit ce qui a été lu. GC_OK ; GC_NONE (un fichier
 * manque : son nom est dans `err`) ; GC_ERR_ARG ; GC_ERR_DOMAIN (fichier refusé) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_creer(const vp_reel_demande *d, vp_scene *out, vp_reel_bilan *bilan, char *err, size_t cap);

/* Rang, dans la scène, de la station de ce nom (quatre caractères, casse indifférente). La scène range les bases par
 * distance au premier rover : ce n'est pas l'ordre de la demande. SIZE_MAX si la station n'y est pas. */
size_t vp_reel_rang(const vp_scene *s, const char *nom);

/* Scène lue au fil de l'eau, pour une journée entière : seule une tranche de `tranche_s` secondes est en mémoire
 * (vp_scene.k0, n_stock). `vp_reel_flux_ouvrir` crée la scène avec sa première tranche ; `vp_reel_flux_avancer`
 * charge la tranche qui commence à l'époque `k` (la suivante, pas une autre : les temps de verrouillage se suivent).
 * Les temps de verrouillage et les pannes libres se suivent d'une tranche à l'autre ; la panne d'un scénario, les
 * sauts semés, le silence d'une base, le réseau sans centre et la voisine faible ne valent que pour une scène
 * entière : demandés avec une tranche plus courte que la scène, ils sont **refusés** (GC_ERR_ARG, raison dans
 * `err`), jamais ignorés. Un rover sans fichier sur une tranche y est sans mesure.
 * Les chaînes de la demande doivent rester valides jusqu'à la fermeture. Codes de vp_reel_creer ; GC_ERR_ARG si
 * `k` n'est pas le début de la tranche suivante. */
typedef struct vp_reel_flux vp_reel_flux;
[[nodiscard]] int vp_reel_flux_ouvrir(const vp_reel_demande *d, size_t tranche_s, vp_scene *out, vp_reel_bilan *bilan, vp_reel_flux **flux, char *err, size_t cap);
[[nodiscard]] int vp_reel_flux_avancer(vp_reel_flux *f, vp_scene *s, size_t k, char *err, size_t cap);
void vp_reel_flux_fermer(vp_reel_flux *f);

/* Écrit une scène (simulée ou réelle) comme un dossier de données : mesures en RINEX 3 par quarts d'heure
 * (obs/AAAA/JJJ/), éphémérides (nav/), coordonnées (coord/, format CRD) et une antenne nulle (antennes/).
 * Sert à prouver que le banc rend le même résultat par le chemin des fichiers, et à donner une scène à un
 * autre logiciel. Les noms des récepteurs doivent faire quatre caractères, et la scène doit être
 * entière en mémoire (pas lue par tranches). GC_OK ; GC_ERR_ARG ; GC_ERR_DOMAIN
 * (écriture impossible : chemin dans err) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_reel_exporter(const vp_scene *s, const char *dossier, char *err, size_t cap);

/* Une station seule sur la fenêtre de la demande (`d->rovers[0]`, de `d->annee…minute` pendant `d->duree_s`
 * secondes, 86 400 au plus ; les bases de la demande ne sont pas lues) : ses mesures préparées comme pour le banc
 * (signaux gardés, antenne ramenée à une antenne nulle, satellites sous le masque retirés), l'azimut et
 * l'élévation de ses satellites, sa coordonnée publiée et les éphémérides. Sert aux outils qui regardent un
 * récepteur à la fois (détection d'interférences). */
typedef struct {
    size_t n;               /* époques de la fenêtre, une par seconde */
    ge_epoch_obs *obs;      /* une époque sans satellite : rien n'a été reçu */
    ge_epoch_truth *verite; /* `verite[k].sats` : azimut et élévation des satellites de l'époque k */
    double pos[3];          /* coordonnée publiée (ECEF, m) */
    char recepteur[24], antenne[24];
    size_t epoques;         /* époques avec mesures */
    ge_nav_store nav;
} vp_reel_station_seule;
/* GC_OK (à libérer par vp_reel_station_liberer) ; GC_NONE (fichier ou coordonnée manquants : raison dans `err`) ;
 * GC_ERR_NULL ; GC_ERR_ARG ; GC_ERR_DOMAIN (fichier refusé) ; GC_ERR_NOMEM.
 * `suite` (facultatif) : pour lire une journée par fenêtres qui se suivent, l'appelant passe l'adresse d'un pointeur
 * nul au premier appel, le même aux suivants, et le libère par free à la fin ; les temps de verrouillage se suivent
 * alors d'une fenêtre à l'autre (sans cela, chaque fenêtre commence par un saut de cycle sur tous les signaux). */
[[nodiscard]] int vp_reel_station(const vp_reel_demande *d, void **suite, vp_reel_station_seule *out, char *err, size_t cap);
void vp_reel_station_liberer(vp_reel_station_seule *s);

/* Écart entre la phase mesurée d'un signal (m) et la distance calculée depuis `pos` (éphémérides radiodiffusées,
 * instant d'émission tiré de la pseudo-distance, troposphère du modèle) : il reste l'horloge du récepteur, celle du
 * satellite, l'ambiguïté et les erreurs. *el reçoit l'élévation du satellite (radians). Faux si le calcul est
 * impossible (pas d'éphéméride, pas de code, pas de phase). */
bool vp_reel_reste_phase(const ge_nav_store *nav, const double pos[3], ge_epoch t, const ge_sat_obs *so, const ge_obs_signal *x, double *reste_m, double *el);

/* Contrôle des phases entre deux stations proches (`d->rovers[0]` et `d->rovers[1]`, sur la fenêtre de la
 * demande ; les bases de la demande ne sont pas lues). Avec les coordonnées publiées et les éphémérides, la
 * phase de chaque satellite, différenciée entre les deux stations puis par rapport à un satellite de
 * référence, doit retomber sur un nombre entier de cycles. Écrit dans `out`, par système, bande et satellite :
 * le nombre d'époques (élévation de plus de 20°), la part fractionnaire moyenne (cycle) et sa concentration
 * (1 : toujours la même ; près de 0 : dispersée). Un quart ou une moitié de cycle sur certains satellites
 * seulement trahit une phase suivie sur une autre voie. GC_OK ou les codes de vp_reel_creer. */
[[nodiscard]] int vp_reel_phases(const vp_reel_demande *d, FILE *out, char *err, size_t cap);

#endif
