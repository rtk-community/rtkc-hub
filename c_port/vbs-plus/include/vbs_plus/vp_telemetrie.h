/*
 * VBS+ : journal des métriques et fichier d'état lu par le hub (étape 4, complément E).
 *
 * Le service lui dit, époque après époque, ce qu'il a fait : état des bases, événements de la veille
 * (sauts marqués, signaux en quarantaine, bases écartées), état du réseau (liaisons, triangles), verdict
 * de la station témoin, et pour chaque rover le régime servi, l'ancre, la qualité de l'interpolation,
 * ce que la sortie a émis et le « fix » que le rover annonce. Il en tire :
 *
 *   - un journal, une ligne JSON par événement (changement de régime ou d'ancre, rupture, trou du flux,
 *     rejet d'un signal, base écartée, verdict du témoin) et un bilan par rover toutes les 60 s ;
 *   - le fichier d'état du contrat 22 (`docs/contrat-api/22-etat-moteur-reseau.md`, schéma
 *     `rtkc.reseau.etat/1`), avec tous ses champs d'origine et, **en plus**, les champs du VBS+
 *     (objets `vbs_plus`, à la racine, par base et par rover). Aucun champ existant n'est retiré ni
 *     renommé : un lecteur qui ignore les champs inconnus lit le fichier comme avant.
 *
 * Aucune donnée personnelle n'y entre : le module ne reçoit jamais ni adresse ni position de rover ;
 * une session est un jeton opaque fourni par l'appelant.
 */
#ifndef VP_TELEMETRIE_H
#define VP_TELEMETRIE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "gnss_engine/ge_netrtk.h"
#include "vbs_plus/vp_sortie.h"
#include "vbs_plus/vp_veille.h"

#define VP_TELE_SCHEMA "rtkc.reseau.etat/1"
#define VP_TELE_VERSION "0.4.0"
/* Taille du fichier d'état : 4 Mio au plus (contrat 22) ; au-delà, la liste des rovers est tronquée. */
#define VP_TELE_MAX_OCTETS ((size_t)4 << 20)
/* Rejets de signaux listés dans l'état : les plus récents. */
#define VP_TELE_REJETS 64
/* Bilan par rover dans le journal, toutes les … secondes du temps des données. */
#define VP_TELE_BILAN_S 60.0

/* Ce qui sert un rover. */
typedef enum {
    VP_REGIME_RIEN = 0,  /* aucune correction */
    VP_REGIME_TRIANGLE,  /* station virtuelle, interpolation dans le triangle du rover */
    VP_REGIME_PLAN,      /* station virtuelle, plan des bases restantes (une base muette ou écartée, trou du réseau) */
    VP_REGIME_BORD,      /* station virtuelle, plan en extrapolation (rover hors des bases) */
    VP_REGIME_PROXIMITE, /* base la plus proche portée au point du rover, sans correction du réseau */
    VP_REGIME_BASE,      /* base la plus proche, telle quelle */
    VP_REGIME_CODE,      /* base lointaine sans sa phase : mode dégradé annoncé, le rover ne peut pas fixer */
    VP_REGIME_ETAT,      /* station virtuelle d'état (PPP-RTK) : fabriquée depuis l'état de tout le réseau */
    VP_N_REGIMES
} vp_regime;
const char *vp_regime_nom(vp_regime r);

/* Pourquoi le rover n'a pas (ou a) la station virtuelle de son triangle. */
typedef enum {
    VP_MOTIF_OK = 0,
    VP_MOTIF_BASE,     /* une base du triangle est écartée ou muette */
    VP_MOTIF_TEMOIN,   /* zone retirée par la station témoin */
    VP_MOTIF_PEU,      /* trop peu de satellites ou de bases fixées (réseau pas prêt, triangle ouvert) */
    VP_MOTIF_HORS,     /* hors du réseau */
    VP_MOTIF_COURBURE, /* atmosphère trop courbe pour l'interpolation (garde de courbure) */
    VP_MOTIF_LOIN,     /* à plus de 50 km de la seule base utilisable (troisième régime) */
    VP_N_MOTIFS
} vp_motif;
const char *vp_motif_nom(vp_motif m);
/* La valeur de `regle` du contrat 22 qui s'en approche le plus (liste fermée du contrat). */
const char *vp_motif_regle(vp_motif m);

typedef struct {
    const char *nom;
    double lat_deg, lon_deg;
} vp_tele_base;

/* Ce que le service a fait pour un rover à une époque. */
typedef struct {
    vp_regime regime;
    vp_motif motif;
    bool has_ancre;
    size_t ancre;     /* base d'ancrage, ou base servie seule */
    double ancre_km;
    size_t n_sat;
    bool has_sigma;   /* station virtuelle : écart-type de l'interpolation (ionosphère, part non dispersive) */
    double sigma_iono_m, sigma_nondisp_m;
    bool repartir;    /* le service a demandé au rover d'oublier ses entiers */
} vp_tele_service;

typedef struct vp_telemetrie vp_telemetrie;
/* `journal` (facultatif) reçoit les lignes d'événements. Les noms des bases sont recopiés. */
[[nodiscard]] int vp_telemetrie_creer(const vp_tele_base *bases, size_t n_bases, double cadence_s, FILE *journal,
                                      vp_telemetrie **out);
void vp_telemetrie_liberer(vp_telemetrie *t);
/* Lignes du journal qui n'ont pas pu être écrites. Les écritures peuvent être mises en attente par `journal` :
 * son propriétaire contrôle aussi ferror et fclose. */
uint64_t vp_telemetrie_echecs_journal(const vp_telemetrie *t);

/* Une session de rover : `session` est un jeton opaque (le contrat demande « r- » et 8 chiffres
 * hexadécimaux tirés au hasard). GC_OK (*index), GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_telemetrie_rover(vp_telemetrie *t, const char *session, size_t *index);
/* Fin de session : le rover sort de l'état (rien n'en est gardé). */
void vp_telemetrie_rover_fin(vp_telemetrie *t, size_t index);

/* Début d'une époque du réseau (temps des données). */
void vp_telemetrie_epoque(vp_telemetrie *t, ge_epoch e);
/* État d'une base à cette époque. `cause` : pourquoi la veille l'écarte. */
void vp_telemetrie_base(vp_telemetrie *t, size_t base, bool parle, bool ecartee, vp_cause cause);
/* Événements de la veille à cette époque. GC_OK, GC_ERR_NULL. */
[[nodiscard]] int vp_telemetrie_veille(vp_telemetrie *t, const vp_evenement *ev, size_t n);
/* Liaisons et triangles du cœur réseau à cette époque. GC_OK, GC_ERR_NULL, GC_ERR_NOMEM. */
[[nodiscard]] int vp_telemetrie_reseau(vp_telemetrie *t, const ge_net_core *core, const ge_net_epoch *ep);
/* Accord des entiers entre liaisons (niveau commun) : cumuls depuis le démarrage. */
void vp_telemetrie_fermeture(vp_telemetrie *t, uint64_t mesures, double ecart_rms_cycles, double ecart_max_cycles,
                             uint64_t desaccords);
/* Verdict de la station témoin à cette époque. */
void vp_telemetrie_temoin(vp_telemetrie *t, bool fixe, double ecart_m, bool zone_retiree);
/* Service d'un rover à cette époque, et ce que la sortie a émis (`sortie` nul : sortie non branchée). */
void vp_telemetrie_service(vp_telemetrie *t, size_t rover, const vp_tele_service *s, const vp_sortie_bilan *sortie);
/* Ce que le rover annonce (qualité de sa dernière GGA : 4 = fixé). */
void vp_telemetrie_fix(vp_telemetrie *t, size_t rover, bool fixe);

/* L'état, en JSON compact (UTF-8), alloué (free). `ecrit_le_unix` : l'heure du PC (secondes Unix, UTC). */
[[nodiscard]] int vp_telemetrie_json(const vp_telemetrie *t, double ecrit_le_unix, char **out, size_t *len);
/* Écrit l'état par remplacement atomique (fichier caché du même dossier, fsync, droits 0640, rename,
 * fsync du dossier). GC_OK, GC_ERR_NULL, GC_ERR_NOMEM, GC_ERR_DOMAIN (écriture impossible). */
[[nodiscard]] int vp_telemetrie_ecrire(const vp_telemetrie *t, const char *chemin, double ecrit_le_unix);

#endif
