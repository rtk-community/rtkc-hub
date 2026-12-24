/*
 * VBS+ : la sortie vers un rover (étape 4). Une session par rover : elle reçoit, époque après époque,
 * ce que le service a décidé de lui servir (des mesures et la référence qui les porte), et rend les
 * trames RTCM 3 à lui envoyer. Elle garantit, quoi que décide le service :
 *
 *   - des messages cohérents : 1005 et 1006 (même point), 1033 et 1008 (même antenne), MSM7, tous sous
 *     le même numéro de station ; les messages de station précèdent toujours les mesures qui s'y
 *     rapportent, sont redits à cadence fixe et tout de suite quand la référence change ;
 *   - une convention d'antenne unique : la station virtuelle est un point sans antenne
 *     (« ADVNULLANTENNA  NONE », hauteur 0, station non physique) ; une base réelle servie telle quelle
 *     annonce son antenne et sa hauteur à elle ;
 *   - un horodatage régulier : une époque n'est émise que sur la grille de la cadence, jamais deux fois,
 *     jamais en arrière ; une époque hors grille n'est pas recalée (rien n'est inventé), elle est omise et
 *     comptée ; les époques manquantes sont comptées (trous) ;
 *   - des temps de verrouillage (DF407) qui disent exactement les sauts de cycle : un signal continu a
 *     un temps qui croît avec l'horloge du flux ; un signal marqué d'un saut, un nouveau départ demandé
 *     par le service ou une nouvelle référence remettent le temps à zéro. Le rover n'a que ce champ pour
 *     savoir qu'il doit oublier un entier : les drapeaux de saut ne voyagent pas dans un MSM ;
 *   - un dernier message MSM de l'époque qui ferme l'époque (bit « d'autres messages suivent » à 0).
 *
 * Rien n'est modifié dans les modules portés : l'encodage est celui de `ge_msm7_encode`.
 */
#ifndef VP_SORTIE_H
#define VP_SORTIE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_codec/gc_frame.h"
#include "gnss_engine/ge_obs.h"

#define VP_SORTIE_CADENCE_S 1.0
/* Messages de station redits toutes les 10 s (comme les tuiles du VBS). */
#define VP_SORTIE_STATION_S 10.0
/* Une époque à plus d'une demi-milliseconde de la grille ne peut pas être écrite dans un MSM
 * (horodatage à la milliseconde) sans fausser ses mesures : elle n'est pas émise. */
#define VP_SORTIE_TOLERANCE_S 0.0005
/* Un signal absent du flux plus longtemps que cela repart d'un temps de verrouillage nul (la règle
 * de coupure du moteur de `c_port/`, 60 s). */
#define VP_SORTIE_ABSENCE_S 60.0
/* Plus grand nombre d'octets d'une époque : quatre messages de station et sept constellations. */
#define VP_SORTIE_MAX_OCTETS (4u * 200u + 8u * GC_MAX_FRAME)
#define VP_SORTIE_CHAINE 32
/* Nouveau départ demandé par le service : la station change de numéro (le numéro donné, ou ce numéro
 * plus ce décalage, tour à tour). Un récepteur qui voit une autre station de référence repart de zéro ;
 * avec les seuls temps de verrouillage, il ne ferait qu'oublier ses entiers. Mesuré : résultats § 8. */
#define VP_SORTIE_ID_ALTERNE 1000

typedef struct {
    double cadence_s;   /* multiple entier de la milliseconde */
    double station_s;   /* période des messages de station */
    double tolerance_s; /* écart admis à la grille */
    double absence_s;
    uint16_t id_alterne; /* décalage du numéro de station à chaque nouveau départ demandé (0 : le numéro ne change pas) */
} vp_reglages_sortie;
void vp_reglages_sortie_defaut(vp_reglages_sortie *r);

/* La référence annoncée au rover. */
typedef struct {
    bool virtuelle; /* point sans antenne (station virtuelle) ; faux : base réelle servie telle quelle */
    uint16_t station_id;
    double position[3]; /* point de référence de l'antenne (ARP), ECEF, m */
    /* Base réelle seulement : ce qu'elle annonce elle-même (chaînes vides : inconnu). */
    double hauteur_antenne_m;
    char antenne[VP_SORTIE_CHAINE], numero_antenne[VP_SORTIE_CHAINE];
    char recepteur[VP_SORTIE_CHAINE], micrologiciel[VP_SORTIE_CHAINE], numero_recepteur[VP_SORTIE_CHAINE];
} vp_reference;

typedef enum {
    VP_SORTIE_EMISE = 0,
    VP_SORTIE_RIEN,        /* le service n'avait rien à servir */
    VP_SORTIE_HORS_GRILLE, /* époque hors de la grille de la cadence */
    VP_SORTIE_RETOUR,      /* époque déjà émise, ou plus ancienne que la dernière émise */
    VP_SORTIE_VIDE,        /* aucun signal qu'un MSM7 sache porter */
} vp_sortie_verdict;

/* Ce qui s'est passé à une époque. */
typedef struct {
    vp_sortie_verdict verdict;
    bool station;           /* messages de station émis */
    bool reference_changee; /* nouvelle référence (ou première) : tous les temps de verrouillage repartent */
    uint16_t station_id;    /* numéro de station émis */
    size_t n_trames, n_octets;
    size_t n_sat, n_signaux; /* émis */
    size_t n_sauts;          /* signaux dont le temps de verrouillage repart (hors premières apparitions) */
    size_t n_nouveaux;       /* signaux qui apparaissent */
    size_t n_non_emis;       /* signaux que le MSM7 ne sait pas porter (NavIC, signal sans code ni phase, GLONASS
                              * sans canal ou de canal inférieur à -7) */
    size_t epoques_manquantes; /* époques de la grille sautées juste avant celle-ci */
    double ecart_grille_s;
} vp_sortie_bilan;

/* Cumuls de la session. */
typedef struct {
    uint64_t emises, rien, hors_grille, retours, vides;
    uint64_t trous, epoques_manquantes;
    double plus_long_trou_s;
    double ecart_grille_max_s; /* sur les époques émises */
    uint64_t messages_station, changements_reference;
    uint64_t trames, octets;
    uint64_t signaux, sauts, non_emis;
    double station_max_s; /* plus long intervalle entre deux envois des messages de station */
    bool has_premiere, has_derniere;
    ge_epoch premiere, derniere;
} vp_sortie_compteurs;

typedef struct vp_sortie vp_sortie;
/* `r` nul : réglages par défaut. GC_OK, GC_ERR_NULL, GC_ERR_DOMAIN (réglages impossibles), GC_ERR_NOMEM. */
[[nodiscard]] int vp_sortie_creer(const vp_reglages_sortie *r, vp_sortie **out);
void vp_sortie_liberer(vp_sortie *s);

/* Une époque. `obs` nul : rien à servir (aucun octet). `repartir` : le service demande au rover de repartir
 * de zéro (tous les temps de verrouillage repartent, et le numéro de station change si `id_alterne`). `out` reçoit les trames (au plus `cap` octets ;
 * VP_SORTIE_MAX_OCTETS suffit toujours). GC_OK (lire `bilan->verdict`), GC_ERR_NULL, GC_ERR_BUF (rien n'est
 * émis, l'état de la session n'a pas changé), GC_ERR_NOMEM. */
[[nodiscard]] int vp_sortie_emettre(vp_sortie *s, const vp_reference *ref, const ge_epoch_obs *obs, bool repartir,
                                    uint8_t *out, size_t cap, size_t *out_len, vp_sortie_bilan *bilan);
const vp_sortie_compteurs *vp_sortie_cumuls(const vp_sortie *s);

/* Les messages de station seuls (1005, 1006, 1033, 1008), pour un rover qui arrive. `gps`, `glonass`,
 * `galileo` : indicateurs du 1005. GC_OK, GC_ERR_NULL, GC_ERR_BUF, GC_ERR_DOMAIN (position impossible). */
[[nodiscard]] int vp_sortie_trames_station(const vp_reference *ref, bool gps, bool glonass, bool galileo, uint8_t *out,
                                           size_t cap, size_t *out_len);

#endif
