/*
 * VBS+ : veille de la hauteur des bases par le mode commun du réseau.
 *
 * Une antenne qui monte ou descend lentement échappe à la veille des liaisons (`vp_veille`) : avec des
 * ambiguïtés flottantes, un déplacement vertical se range dans l'écart troposphérique (résultats
 * § 2.11 a). Ici on part de ce que le cœur réseau a de plus précis : pour chaque liaison dont les
 * ambiguïtés sont **fixées**, la part non dispersive de chaque satellite (`nondisp_m`, quelques
 * millimètres). À chaque époque et pour chaque liaison, un ajustement sépare ce qui dépend de la hauteur
 * du satellite comme une hauteur d'antenne (sinus de l'élévation) de ce qui en dépend comme un écart
 * troposphérique (fonction de projection), une horloge par constellation en plus.
 *
 * Chaque liaison a sa référence : le niveau de sa hauteur apparente pendant ses premières minutes (il
 * porte l'écart troposphérique moyen et les hauteurs d'antenne), suivi ensuite très lentement. Seul
 * l'écart à cette référence compte.
 *
 * Puis le mode commun : les écarts des liaisons sont répartis sur les bases par un ajustement du
 * réseau, et chaque base est comparée à la médiane des autres. La troposphère régionale, qui bouge de
 * la même façon sur les bases voisines, s'en va ; un vrai déplacement ne touche qu'une base. Une base
 * dont l'écart lissé dépasse le seuil, de façon tenue, est écartée (elle le reste : une antenne qui a
 * bougé demande de nouvelles coordonnées).
 *
 * Idée du filtrage en mode commun entre stations voisines : Wdowinski et al. 1997 ; séparation de la
 * hauteur et de la troposphère : Bar-Sever et al. 1998 (références à vérifier).
 */
#ifndef VP_HAUTEUR_H
#define VP_HAUTEUR_H

#include <stddef.h>
#include <stdio.h>

#include "gnss_engine/ge_netrtk.h"

typedef struct {
    double masque_deg;   /* satellites sous cette élévation non utilisés */
    size_t sats_min;     /* une liaison est lue à partir de ce nombre de satellites fixés */
    bool tropo_libre;    /* l'écart troposphérique de la liaison est une inconnue de chaque époque ; faux : il est tenu
                          * pour constant (moins de bruit, mais une variation de troposphère passe pour de la hauteur) */
    double lissage_s;    /* lissage de l'écart de chaque base (constante de temps) */
    double reference_s;  /* durée de la moyenne qui pose la référence de chaque liaison */
    double memoire_s;    /* ensuite la référence suit la liaison avec cette constante de temps (0 : figée) */
    double seuil_m;      /* écart lissé au-delà duquel la base est suspecte */
    double duree_s;      /* …tenu pendant cette durée : la base est écartée */
} vp_reglages_hauteur;
void vp_reglages_hauteur_defaut(vp_reglages_hauteur *r);

typedef struct {
    bool lue;          /* la base a un écart à cette époque (au moins une de ses liaisons a sa référence) */
    bool etablie;      /* elle a déjà été lue */
    bool ecartee;
    double brut_m;     /* écart de l'époque : hauteur apparente moins sa référence, moins la médiane des autres bases */
    double lisse_m;    /* lissé */
    double ecart_m;    /* ce qui est comparé au seuil (l'écart lissé) */
    double commun_m;   /* médiane des autres bases (le mode commun retiré) */
    double sigma_m;    /* écart-type de l'écart de l'époque (ajustement du réseau) */
    size_t liaisons;   /* liaisons lues de cette base, référence posée */
} vp_hauteur_base;

typedef struct vp_hauteur vp_hauteur;
/* `r` nul : réglages par défaut. `diag` (facultatif) : une ligne CSV par base et par époque. */
[[nodiscard]] int vp_hauteur_creer(const vp_reglages_hauteur *r, size_t n_bases, FILE *diag, vp_hauteur **out);
void vp_hauteur_liberer(vp_hauteur *h);
/* Une époque du cœur réseau, à l'instant `t_s` (secondes, croissant). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_hauteur_epoque(vp_hauteur *h, const ge_net_core *core, const ge_net_epoch *ep, double t_s);
bool vp_hauteur_ecartee(const vp_hauteur *h, size_t base);
/* État d'une base à la dernière époque. Faux si la base n'existe pas. */
bool vp_hauteur_etat(const vp_hauteur *h, size_t base, vp_hauteur_base *out);
/* Vrai si la base vient d'être écartée à la dernière époque. */
bool vp_hauteur_vient_d_ecarter(const vp_hauteur *h, size_t base);

#endif
