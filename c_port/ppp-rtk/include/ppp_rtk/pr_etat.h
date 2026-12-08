/*
 * PPP-RTK régional : l'état du réseau à une époque, et la station virtuelle fabriquée depuis cet état.
 *
 * Le VBS+ fabrique une station virtuelle en **espace des observations** : il recopie les mesures d'une
 * base d'ancrage et y ajoute la correction interpolée entre les bases voisines. Ici, on passe par un
 * **état** (« SSR ») valable pour toute la région :
 *
 *   - par satellite, un terme d'horloge (combinaison sans ionosphère : horloge, orbite et entiers du
 *     niveau commun confondus), commun à toutes les bases ;
 *   - par satellite et par signal, un terme de phase et un terme de code ;
 *   - le modèle régional d'atmosphère (`pr_modele`) : ionosphère par satellite (plan, résidus par
 *     station, fermeture) et retard humide par station.
 *
 * L'état se tire des mesures de **toutes** les bases utilisables, mises au niveau commun des ambiguïtés
 * (`vp_niveau`) : mesure moins modèle (distance à la position connue de la base, horloge radiodiffusée du
 * satellite, troposphère du modèle), puis séparation de ce qui est propre au satellite, à la base
 * (horloge et biais du récepteur) et à l'atmosphère. Une mesure qui ne s'accorde pas avec les autres bases
 * est écartée pour ce satellite.
 *
 * La station virtuelle d'état, à une position quelconque : modèle à cette position, plus les termes du
 * satellite, plus l'atmosphère du modèle régional à cette position, avec l'incertitude annoncée par le
 * modèle (un satellite trop incertain n'est pas rendu). Elle n'a pas de base d'ancrage : toutes les bases
 * y entrent, et elle existe là où le VBS+ n'a ni triangle ni plan à proposer (au-delà de 50 km, dans un
 * trou, au bord). Ses horloges et ses biais de récepteur sont ceux d'une base **pivot** (la référence du
 * réseau) : la session du rover (`vp_session`) tient alors la continuité de phase quand on passe d'une
 * station virtuelle du VBS+ à celle-ci, comme pour un changement d'ancre.
 *
 * Références (à vérifier) : Geng et al. 2010 ; Hou et Zhang 2023 ; Wang, El-Mowafy, Qin et Yang 2021.
 */
#ifndef PR_ETAT_H
#define PR_ETAT_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_obs.h"
#include "ppp_rtk/pr_modele.h"
#include "vbs_plus/vp_niveau.h"

#define PR_MAX_SIG 4

typedef struct {
    double masque_deg;        /* satellites sous cette élévation non utilisés */
    double sigma_nd_m;        /* bruit au zénith de la combinaison sans ionosphère d'une base */
    double rejet_sigma;       /* mesure d'une base écartée pour un satellite : en écarts-types… */
    double rejet_min_m;       /* …et au moins cela */
    double rejet_phase_m;     /* terme de phase d'un signal : une base qui s'en écarte de plus que cela est écartée pour lui */
    double rejet_code_m;      /* de même pour le code */
    size_t bases_min;         /* un satellite porté par moins de bases n'a pas de terme (pas d'état) */
    size_t sats_min;          /* une base avec moins de satellites n'entre pas dans l'état */
    double iono_max_m;        /* station virtuelle : satellite non rendu si l'incertitude de son ionosphère dépasse cela */
    double zwd_max_m;         /* …ou si celle du retard humide dépasse cela */
} pr_reglages_etat;
void pr_reglages_etat_defaut(pr_reglages_etat *r);

typedef struct {
    gc_sat sat;
    double horloge_m; /* terme sans ionosphère du satellite (m) */
    size_t n_bases;   /* bases qui le portent */
    double ecart_m;   /* dispersion des bases autour de ce terme (moyenne quadratique) */
    size_t n_sig;
    gc_signal sig[PR_MAX_SIG];
    bool has_phase[PR_MAX_SIG], has_code[PR_MAX_SIG];
    double phase_m[PR_MAX_SIG], code_m[PR_MAX_SIG];
    uint32_t serie[PR_MAX_SIG]; /* série du niveau commun de chaque signal (au pivot) : elle change quand la phase n'est plus continue */
} pr_etat_sat;

typedef struct {
    ge_epoch t;
    size_t pivot; /* base dont l'état porte l'horloge et les biais de récepteur */
    double horloge_pivot_s; /* horloge du récepteur pivot (lue sur ses codes) : l'instant vrai des mesures de l'état est t − cela */
    size_t n_bases; /* bases entrées dans l'état */
    size_t n_sats;
    pr_etat_sat sats[PR_MAX_SATS];
    bool has_iono_pivot[8];
    double iono_pivot_m[8]; /* décalage ionosphérique du pivot dans le modèle, par constellation */
    size_t n_rejets;        /* (base, satellite) écartés */
    pr_corrections atmo;
} pr_etat;

/* Le modèle à une position : distance géométrique, moins l'horloge radiodiffusée du satellite, plus la
 * troposphère du modèle ; élévation et fonction de projection humide. `t_vrai` : l'instant vrai de la
 * mesure. GC_OK ou GC_NONE (pas d'éphéméride, satellite sous l'horizon). */
[[nodiscard]] int pr_modele_mesure(const ge_nav_store *nav, gc_sat sat, ge_epoch t_vrai, const double position[3], double *modele_m,
                                   double *el_rad, double *mw);

/* Estime l'état d'une époque. `bases` : mesures propres de chaque base du cœur (nullptr : muette) ;
 * `utiles` (facultatif) : faux pour une base écartée. `pivot` : la base de référence (elle doit parler).
 * GC_OK ; GC_NONE (pivot muet, trop peu de bases ou de satellites) ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int pr_etat_estimer(const pr_reglages_etat *r, const pr_reglages_modele *rm, const ge_net_core *core,
                                  const ge_epoch_obs *const *bases, const bool *utiles, size_t n_bases, const vp_niveau *niveau,
                                  const ge_nav_store *nav, size_t pivot, pr_etat *out);

typedef struct {
    size_t n_sat;             /* satellites rendus */
    size_t n_incertains;      /* satellites non rendus : atmosphère trop incertaine au point */
    size_t n_sans_etat;       /* satellites visibles du point sans terme dans l'état */
    double sigma_iono_max_m;  /* plus grande incertitude ionosphérique parmi les satellites rendus */
    double sigma_iono_med_m;  /* et la médiane */
    double sigma_zwd_m;       /* incertitude du retard humide au point */
    double hors_km;           /* distance du point à l'enveloppe des bases de l'état (0 dedans) */
} pr_station_info;

/* Station virtuelle d'état à `position`. Les phases sont rendues avec l'entier de niveau du pivot
 * (comme une époque fabriquée par le VBS+ sur l'ancre `etat->pivot`) : à passer à `vp_session_emettre`
 * avec cette ancre. `out` est possédé par l'appelant (ge_epoch_obs_free). GC_OK ; GC_NONE (aucun
 * satellite) ; GC_ERR_NULL ; GC_ERR_NOMEM. */
[[nodiscard]] int pr_etat_station(const pr_reglages_etat *r, const pr_reglages_modele *rm, const pr_etat *etat, const ge_nav_store *nav,
                                  const vp_niveau *niveau, const double position[3], ge_epoch_obs *out, pr_station_info *info);

#endif
