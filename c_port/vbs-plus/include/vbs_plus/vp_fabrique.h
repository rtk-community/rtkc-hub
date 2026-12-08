/*
 * VBS+ : fabrication de la station virtuelle avec une base d'ancrage **choisie**.
 *
 * La fabrication portée (`gv_synthetiser`) ancre toujours la station virtuelle sur le sommet le
 * plus proche du triangle du rover, et ne rend rien si cette base se tait. Le VBS+ a besoin de
 * deux choses de plus :
 *   - fabriquer la même station virtuelle à partir d'un **autre** sommet (pour passer d'une ancre à
 *     l'autre sans saut de phase, et pour mesurer l'écart entier entre deux ancres) ;
 *   - fabriquer une station virtuelle **sans** une base muette ou écartée (plan des moindres
 *     carrés sur les bases qui restent, ancré sur une base qui parle).
 *
 * La composition (déplacement géométrique, ionosphère par fréquence, part non dispersive, horloge
 * virtuelle, enroulement de phase, antenne de l'ancre) reprend exactement celle du module porté :
 * avec l'ancre par défaut, l'époque fabriquée ici est **identique bit à bit** à celle de
 * `gv_synthetiser` (essai `la_fabrication_vbs_plus_est_identique_a_la_fabrication_portee`).
 *
 * Aucun drapeau de saut ni temps de verrouillage n'est décidé ici : l'époque recopie ceux de
 * l'ancre. La continuité se règle dans `vp_niveau` et dans la session.
 */
#ifndef VP_FABRIQUE_H
#define VP_FABRIQUE_H

#include <stddef.h>

#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "gnss_vrs/gv_synthese.h"

typedef enum {
    VP_APPUI_TRIANGLE = 0, /* interpolation plane dans le triangle du point (celle du module porté) */
    VP_APPUI_PLAN,         /* plan des moindres carrés sur les bases utilisables, nul à l'ancre */
    VP_APPUI_DIRECT,       /* correction du réseau entre deux bases, sans interpolation */
    VP_APPUI_PROCHE,       /* mesures de l'ancre portées au point, sans aucune correction du réseau (proximité) */
    VP_APPUI_ETAT          /* station virtuelle fabriquée depuis l'état du réseau (PPP-RTK, c_port/ppp-rtk) : toutes les bases, pas d'ancre */
} vp_appui;

typedef struct {
    vp_appui appui;
    size_t ancrage;
    bool has_triangle;     /* triangle géométrique du point (pour la troposphère d'altitude) */
    size_t triangle;
    double poids[3];
    bool interieur;
    size_t n_sat;
    size_t n_bases;        /* VP_APPUI_PLAN : bases entrées dans le plan, ancre comprise (au moins) */
    double sigma_iono_m, sigma_nondisp_m;
    double ecart_plan_iono_m; /* VP_APPUI_PLAN : plus grand écart d'une base au plan (ionosphère, satellites gardés) : le champ n'est pas plan */
    size_t n_ecartes;         /* VP_APPUI_PLAN : satellites écartés parce qu'une base s'éloigne trop du plan */
    double ecart_brut_iono_m; /* VP_APPUI_PLAN : plus grand écart d'une base au plan, ionosphère, tous satellites, avant tout retrait
                               * (médiane sur les satellites : ecart_median_iono_m) : mesure de la courbure du champ */
    double ecart_median_iono_m;
    size_t n_courbes;           /* VP_APPUI_PLAN : satellites écartés par le contrôle de courbure au point */
    double courbure_point_m;    /* VP_APPUI_PLAN : plus grand écart surface − plan au point, satellites rendus */
    double gain_point;          /* VP_APPUI_PLAN : gain de bruit du plan au point (racine de la somme des carrés des poids des bases,
                                 * ancre à part), médiane des satellites. Ne dépend que de la géométrie : 0,2 à 0,3 à l'intérieur
                                 * d'un réseau régulier, il grandit quand le point sort des bases (extrapolation). */
    size_t n_kriges;            /* VP_APPUI_PLAN : satellites dont la valeur au point vient du krigeage */
    size_t n_lointains;         /* VP_APPUI_PLAN : satellites écartés parce que leur gain au point dépasse la limite */
} vp_fabrique_info;

/* Modèle d'atmosphère des fabrications (septième piste). Nul, ou tout à zéro : comme avant. */
typedef struct {
    /* Reste troposphérique zénithal par mètre d'altitude (vp_tropo_altitude) ; 0 : pas de terme
     * d'altitude. La part d'altitude est retirée des bases avant l'interpolation horizontale et
     * remise au point, à son altitude. */
    double pente_altitude;
    /* VP_APPUI_PLAN : valeur au point par krigeage à dérive plane (vp_krigeage) au lieu du plan des
     * moindres carrés. Les contrôles (écart des bases au plan, courbure, gain) restent ceux du plan. */
    bool krigeage;
    double krigeage_expo; /* 0 : VP_KRIGEAGE_EXPO */
    /* GLONASS. Le cœur réseau du dépôt ne le traite pas : aucune correction de réseau n'existe pour ses satellites.
     * Si `glonass_ancre` est vrai, les fabrications en triangle et en plan ajoutent quand même les satellites
     * GLONASS de l'ancre, **portés au point sans correction de réseau** (géométrie, troposphère du modèle,
     * enroulement, antenne : comme la proximité), tant que le point est à moins de `glonass_ancre_max_m` de l'ancre
     * (0 : sans limite). Faux : comme avant, GLONASS n'est servi qu'en proximité. */
    bool glonass_ancre;
    double glonass_ancre_max_m;
} vp_modele;

/* Triangle du point, ancre `ancrage` (un sommet de ce triangle ; SIZE_MAX : le plus proche, comme
 * le module porté). `out` est possédé par l'appelant (ge_epoch_obs_free). GC_OK ; GC_NONE (pas de
 * triangle, ancre muette ou qui n'est pas un sommet, aucun satellite) ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_fabriquer_triangle(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage,
                                        ge_epoch_obs *out, vp_fabrique_info *info);
/* La même, avec un modèle d'atmosphère. */
[[nodiscard]] int vp_fabriquer_triangle_m(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage,
                                          const vp_modele *modele, ge_epoch_obs *out, vp_fabrique_info *info);

/* Plan des moindres carrés sur les bases `utiles[k]` (n_bases cases ; l'ancre doit en être), ancré
 * sur `ancrage`. Il faut au moins deux bases utiles en plus de l'ancre pour chaque satellite.
 *
 * `fermes_seulement` : ne prendre que les entiers que le cœur a fermés sur un triangle. Quand une
 * base vient de revenir sans être encore raccordée, plus aucun triangle ne ferme (dans un réseau
 * en étoile, tous passent par elle) : on prend alors les entiers fixés non fermés, et c'est le
 * plan lui-même qui contrôle : `ecart_sat_max_m` (0 : pas de contrôle) écarte tout satellite dont
 * une base s'éloigne du plan de plus que cela, en ionosphère ou en part non dispersive (un entier
 * faux d'un cycle y pèse une dizaine de centimètres). Mêmes codes de retour.
 *
 * `courbure_point_max_m` (0 : pas de contrôle) sert quand le point est **hors** des bases (bord du
 * réseau, extrapolation) : l'écart des bases au plan ne dit plus l'erreur au point, qui grandit
 * comme le carré de la distance. Pour chaque satellite, une surface « plan plus courbure » est
 * ajustée sur les mêmes bases ; si elle s'écarte du plan, **au point**, de plus que ce seuil (en
 * ionosphère ou en part non dispersive), ou si elle ne peut pas être ajustée (moins de quatre bases
 * en plus de l'ancre, bases alignées), le satellite n'est pas rendu.
 *
 * `gain_point_max` (0 : pas de limite) : un satellite dont le plan a, au point, un gain de bruit
 * plus grand que cela n'est pas rendu (extrapolation trop lointaine pour les bases qui le voient).
 *
 * Quand aucun satellite ne reste, le code est GC_NONE, et `info` (s'il est fourni) dit quand même
 * combien de satellites chaque contrôle a écartés. */
[[nodiscard]] int vp_fabriquer_plan(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage,
                                    const bool *utiles, bool fermes_seulement, double ecart_sat_max_m, double courbure_point_max_m,
                                    double gain_point_max, ge_epoch_obs *out, vp_fabrique_info *info);
[[nodiscard]] int vp_fabriquer_plan_m(const ge_net_core *core, const ge_net_epoch *epoch, const gv_demande *d, size_t ancrage,
                                      const bool *utiles, bool fermes_seulement, double ecart_sat_max_m, double courbure_point_max_m,
                                      double gain_point_max, const vp_modele *modele, ge_epoch_obs *out, vp_fabrique_info *info);

/* Proximité : les mesures de la base `ancrage` portées à la position demandée, **sans aucune
 * correction du réseau** (déplacement géométrique, enroulement et antenne seulement). C'est la
 * base seule, mais vue à la position du rover : passer de la station virtuelle à la proximité ne
 * change pas la position annoncée, donc ne fait pas repartir le rover. Ne dépend pas de l'état du
 * réseau. Tous les satellites de l'ancre sont rendus. Mêmes codes de retour. */
[[nodiscard]] int vp_fabriquer_proche(const ge_net_core *core, const gv_demande *d, size_t ancrage, ge_epoch_obs *out,
                                      vp_fabrique_info *info);
[[nodiscard]] int vp_fabriquer_proche_m(const ge_net_core *core, const gv_demande *d, size_t ancrage, const vp_modele *modele,
                                        ge_epoch_obs *out, vp_fabrique_info *info);

/* Mesures de la base `ancrage` portées à la position de la base `cible` avec la correction du
 * réseau entre les deux (`fermes_seulement` : entiers fermés sur un triangle seulement ; sinon tous
 * les entiers fixés, pour un réseau sans triangle). Avec `cible == ancrage` : les mesures
 * de la base elle-même, antenne retirée, pour les satellites de `liste` (n_liste). Sert à mesurer
 * l'écart entier entre deux bases (vp_niveau). `bases` : une case par station, nullptr = muette. */
[[nodiscard]] int vp_fabriquer_direct(const ge_net_core *core, const ge_net_epoch *epoch, const ge_nav_store *nav,
                                      const ge_epoch_obs *const *bases, size_t n_bases, size_t ancrage, size_t cible,
                                      const gc_sat *liste, size_t n_liste, bool fermes_seulement, ge_epoch_obs *out);

#endif
