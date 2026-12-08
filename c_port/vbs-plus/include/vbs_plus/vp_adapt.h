/*
 * VBS+ : veille à seuils adaptatifs. Détecteur de base déplacée dont le seuil n'est pas réglé à la main : il suit
 * le bruit mesuré de chaque base.
 *
 * Entrée : à chaque époque, le déplacement estimé de chaque base (est, nord, hauteur), tel que la veille des
 * liaisons (`vp_veille`) ou la veille de hauteur à troposphère commune (`vp_commune`) le calculent. Rien d'autre.
 *
 * Méthode, par base :
 *   1. confirmation par les voisines : la médiane des autres bases (le mouvement commun du réseau) est retirée,
 *      composante par composante ; une vraie panne ne touche qu'une base ;
 *   2. bruit mesuré : sur une fenêtre glissante, le niveau de la série (médiane) et son bruit (1,4826 fois la
 *      médiane des écarts absolus, estimation robuste de l'écart-type), par composante ; ils suivent donc le
 *      récepteur, l'antenne, le multitrajet, l'heure et le nombre de satellites ;
 *   3. seuil proportionnel : l'écart au niveau est compté en écarts-types de la base (en plan : distance des deux
 *      composantes normalisées) ;
 *   4. accumulation (CUSUM) : ce qui dépasse une marge `kappa` s'accumule dans le temps, ce qui reste dessous se
 *      retranche ; la base est signalée quand le cumul passe le seuil. Un écart bref ne suffit pas, un écart tenu
 *      ou qui grandit suffit ;
 *   5. retard : le niveau et le bruit sont mesurés sur une fenêtre qui s'arrête un certain temps avant l'instant
 *      jugé. Sans cela, une dérive lente déplacerait le niveau avec elle et ne serait jamais vue. Un changement de
 *      niveau qui dure (nouvelle géométrie des satellites) est appris après ce retard : rien ne reste bloqué ;
 *   6. retour : une base signalée reste jugée contre son niveau d'avant ; elle revient quand son écart est resté sous
 *      la marge assez longtemps (une fausse alerte se referme seule ; une antenne qui a vraiment bougé ne revient
 *      pas).
 *
 * Carte de contrôle à somme cumulée : Page 1954 (Biometrika) ; médiane des écarts absolus : Hampel 1974 (références
 * à vérifier).
 */
#ifndef VP_ADAPT_H
#define VP_ADAPT_H

#include <stddef.h>

typedef struct {
    double pas_s;        /* cadence du détecteur : un échantillon par base toutes les … secondes */
    double fenetre_s;    /* fenêtre glissante du niveau et du bruit… */
    double retard_s;     /* …qui s'arrête cette durée avant l'instant jugé */
    double etabli_s;     /* durée d'échantillons qu'il faut dans la fenêtre avant de juger une base */
    double plancher_m;   /* plancher de l'écart-type mesuré (une série trop lisse ne donne pas un seuil nul) */
    double kappa;        /* marge, en écarts-types : au-delà, l'écart s'accumule ; en deçà, le cumul redescend */
    double seuil;        /* cumul (écarts-types × secondes) au-delà duquel la base est signalée */
    double retour_s;     /* une base signalée dont l'écart reste sous la marge pendant cette durée revient (0 : jamais) */
    size_t voisines_min; /* bases voisines lues qu'il faut pour retirer le mouvement commun (moins : rien n'est retiré) */
    bool plan, haut;     /* composantes jugées */
} vp_reglages_adapt;
void vp_reglages_adapt_defaut(vp_reglages_adapt *r);
#define VP_ADAPT_KAPPA_HAUT 8.0 /* marge gelée du détecteur de hauteur (docs/reel/protocole-2-E.md) */

typedef enum { VP_ADAPT_RIEN = 0, VP_ADAPT_PLAN, VP_ADAPT_HAUT } vp_adapt_cause;

typedef struct {
    bool lue;             /* la base avait un déplacement au dernier échantillon */
    bool etablie;         /* sa fenêtre est assez remplie pour la juger */
    bool signalee;        /* le cumul a passé le seuil (elle le reste jusqu'à son retour ou vp_adapt_oublier) ; l'écart d'une base
                           * signalée reste compté contre son niveau et son bruit d'avant, gardés tels quels */
    vp_adapt_cause cause; /* composante qui l'a fait signaler */
    double ecart_m[3];    /* déplacement moins le mouvement commun, moins le niveau de la fenêtre */
    double sigma_m[3];    /* bruit mesuré, par composante */
    double commun_m[3];   /* mouvement commun retiré */
    double r_plan, r_haut;         /* écart en écarts-types */
    double cumul_plan, cumul_haut; /* cumuls */
    size_t echantillons;  /* échantillons de la fenêtre (retard déduit) */
} vp_adapt_base;

typedef struct vp_adapt vp_adapt;

/* `r` nul : réglages par défaut. GC_OK ; GC_ERR_NULL ; GC_ERR_ARG (réglages hors domaine, aucune base, plus de
 * VP_ADAPT_MAX_BASES) ; GC_ERR_NOMEM. */
#define VP_ADAPT_MAX_BASES 16
[[nodiscard]] int vp_adapt_creer(const vp_reglages_adapt *r, size_t n_bases, vp_adapt **out);
void vp_adapt_liberer(vp_adapt *a);
/* Une époque, à l'instant `t_s` (secondes, croissant) : `enu[b]` est le déplacement estimé de la base b, `lue[b]`
 * dit s'il existe. Le détecteur ne prend qu'un échantillon par pas : la moyenne des époques reçues depuis le
 * précédent (le bruit d'une époque à l'autre s'y efface). Rend le
 * nombre de bases qui viennent d'être signalées à cet appel dans *nouvelles (facultatif). GC_OK ; GC_ERR_NULL. */
[[nodiscard]] int vp_adapt_epoque(vp_adapt *a, double t_s, const double (*enu)[3], const bool *lue, size_t *nouvelles);
/* État d'une base au dernier échantillon. Faux si la base n'existe pas. */
bool vp_adapt_etat(const vp_adapt *a, size_t base, vp_adapt_base *out);
/* Vrai si la base a été signalée au dernier appel de vp_adapt_epoque. */
bool vp_adapt_vient_de_signaler(const vp_adapt *a, size_t base);
/* Vrai si la base, signalée, est revenue au dernier appel (son écart est resté sous la marge pendant `retour_s`). */
bool vp_adapt_vient_de_revenir(const vp_adapt *a, size_t base);
/* La base repart de zéro (revenue après avoir été écartée, ou coordonnées refaites). */
void vp_adapt_oublier(vp_adapt *a, size_t base);

#endif
