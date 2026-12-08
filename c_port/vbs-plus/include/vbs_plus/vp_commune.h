/*
 * VBS+ : hauteur des bases avec une troposphère commune au réseau.
 *
 * Une antenne qui monte ou descend lentement échappe à la veille des liaisons : son déplacement vertical se range
 * dans l'écart troposphérique de la liaison. Ici la troposphère n'a plus une inconnue par liaison, mais une seule
 * description pour tout le réseau : le retard zénithal est un plan (une pente vers l'est, une pente vers le nord,
 * et un terme selon l'altitude). Il reste alors assez de mesures pour lire la hauteur de chaque base : la
 * troposphère régionale est commune à toutes les bases, un vrai déplacement n'en touche qu'une.
 *
 * Entrée : pour chaque liaison du cœur réseau dont les ambiguïtés sont fixées, la part non dispersive de chaque
 * satellite (`nondisp_m`). Modèle d'une mesure de la liaison (a, b), satellite d'élévation e :
 *
 *     horloge(liaison, constellation) − (h_b − h_a) · sin e + [pente · (position_b − position_a)] / sin e
 *
 * (une antenne qui monte se rapproche des satellites : la distance mesurée diminue).
 *
 * Inconnues de l'époque : la hauteur apparente de chaque base (leur moyenne est posée à zéro : seules les
 * différences se lisent), les trois termes de la troposphère, une horloge par liaison et par constellation
 * (éliminée). Moindres carrés pondérés par le carré du sinus de l'élévation.
 *
 * Avec l'azimut de chaque satellite (donné par l'appelant), le même ajustement lit aussi le **déplacement en plan**
 * de chaque base : la hauteur fois le sinus de l'élévation devient le déplacement (est, nord, hauteur) projeté sur
 * la direction du satellite. Comme il part d'ambiguïtés fixées, ce déplacement n'a pas l'errance lente de celui de
 * la veille des liaisons (ambiguïtés flottantes) : c'est lui que la veille à seuils adaptatifs suit.
 *
 * La hauteur apparente porte des écarts constants (antenne, coordonnées, multitrajet moyen) et ce que la
 * troposphère réelle a de non plan : c'est son **évolution** qui compte. La veille à seuils adaptatifs
 * (`vp_adapt`, hauteur seule) la suit.
 *
 * Idée du mode commun entre stations voisines : Wdowinski et al. 1997 ; hauteur et troposphère estimées ensemble :
 * Bar-Sever et al. 1998 ; effet de la troposphère sur la hauteur : Tregoning et Herring 2006 (références à
 * vérifier).
 */
#ifndef VP_COMMUNE_H
#define VP_COMMUNE_H

#include <stddef.h>

#include "gnss_engine/ge_netrtk.h"

typedef struct {
    double masque_deg;   /* satellites sous cette élévation non utilisés */
    size_t sats_min;     /* une liaison est lue à partir de ce nombre de satellites fixés (par constellation : deux au moins) */
    size_t liaisons_min; /* liaisons lues qu'il faut pour résoudre l'époque */
    bool altitude;       /* terme de troposphère selon l'altitude des bases (sinon : pentes est et nord seulement) */
    bool sans_tropo;     /* aucune troposphère estimée (pour mesurer ce qu'elle apporte) */
} vp_reglages_commune;
void vp_reglages_commune_defaut(vp_reglages_commune *r);

#define VP_COMMUNE_MAX_BASES 16

typedef struct vp_commune vp_commune;
/* `enh_km[b]` : position de la base b dans le plan du réseau (est, nord) et son altitude, en kilomètres. `r` nul :
 * réglages par défaut. GC_OK ; GC_ERR_NULL ; GC_ERR_ARG (aucune base, plus de VP_COMMUNE_MAX_BASES, position non
 * finie) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_commune_creer(const vp_reglages_commune *r, size_t n_bases, const double (*enh_km)[3], vp_commune **out);
void vp_commune_liberer(vp_commune *c);
/* Azimut (radians, du nord vers l'est) d'un satellite vu d'une base, rendu par l'appelant ; faux s'il est inconnu
 * (le satellite n'est alors pas utilisé). */
typedef bool (*vp_commune_azimut)(void *ctx, size_t base, gc_sat sat, double *az_rad);
/* Une époque du cœur réseau. `azimut` nul : la hauteur seule est lue ; sinon le déplacement en plan aussi.
 * GC_OK (résolue ou non : voir vp_commune_resolue) ; GC_ERR_NULL. */
[[nodiscard]] int vp_commune_epoque(vp_commune *c, const ge_net_core *core, const ge_net_epoch *ep, vp_commune_azimut azimut, void *ctx);
/* Vrai si la dernière époque a été résolue (assez de liaisons lues, système inversible). */
bool vp_commune_resolue(const vp_commune *c);
/* Hauteur apparente de la base à la dernière époque (m, vers le haut, moyenne des bases lues à zéro) et son écart-type. Faux si
 * l'époque n'est pas résolue ou si la base n'a aucune liaison lue. */
bool vp_commune_hauteur(const vp_commune *c, size_t base, double *h_m, double *sigma_m);
/* Déplacement apparent de la base à la dernière époque (est, nord, hauteur ; m ; moyenne des bases lues à zéro sur
 * chaque composante) et ses écarts-types. Faux si l'époque n'est pas résolue, si la base n'a aucune liaison lue ou
 * si l'époque a été lue sans azimuts (hauteur seule). */
bool vp_commune_deplacement(const vp_commune *c, size_t base, double enu_m[3], double sigma_m[3]);
/* Troposphère commune de la dernière époque : pentes est et nord et terme d'altitude (mètres de retard zénithal par
 * kilomètre), nombre de mesures et écart quadratique moyen des résidus (m). Faux si l'époque n'est pas résolue. */
bool vp_commune_tropo(const vp_commune *c, double pente[3], size_t *mesures, double *rms_m);

#endif
