/*
 * Détection d'interférences et de leurres au niveau des mesures (docs/brouillage/protocole.md).
 *
 * Ce module ne rend aucun récepteur plus robuste : il lit des mesures déjà calculées (code, phase, rapport
 * signal/bruit, temps de verrouillage) d'UN récepteur, époque par époque, et dit si elles sont saines, dégradées
 * (brouillage : bruit, pertes, sauts) ou incohérentes (leurre : code qui s'écarte de la phase, saut d'horloge,
 * satellite en désaccord avec les autres). L'appelant en tire la protection : écarter une base, ne pas afficher
 * une position fixée. Éteint par défaut : rien ne l'appelle dans le service livré.
 *
 * Indicateurs (une valeur par époque, NAN si elle ne peut pas être calculée) :
 *   S  chute commune du rapport signal/bruit : médiane, sur les signaux, de (valeur − référence du signal) ;
 *   N  part des satellites perdus d'une époque à la suivante, et part des satellites en saut de cycle sur les
 *      dernières secondes (drapeau du récepteur, ou saut vu sur la combinaison sans géométrie ou sur la phase) ;
 *   C  bruit du code (dispersion, sur les satellites, de la variation de code − phase d'une époque à l'autre),
 *      bruit de la phase (même chose sur la combinaison sans géométrie), et écart commun du code à la phase
 *      (médiane, sur les satellites, de code − phase sans ionosphère moins sa référence d'il y a vingt minutes) ;
 *   H  saut d'horloge : part commune à tous les satellites de la seconde différence de la phase dans le temps ;
 *   R  résidus : par satellite, code sans ionosphère moins la distance calculée, horloge commune retirée, moins
 *      sa référence ; et, sur la phase, seconde différence dans le temps moins la part commune.
 * Les références sont des médianes glissantes ; elles sont gelées tant que l'état n'est pas « sain », pour qu'un
 * événement long ne devienne pas la nouvelle normale.
 *
 * Limites, par construction : une dérive commune au code et à la phase est une dérive d'horloge, invisible ici ;
 * l'indicateur R sur le code suppose une position connue à quelques mètres près et immobile (base, ou station
 * servie comme rover) ; il faut deux fréquences pour l'écart commun code − phase et pour voir un saut de cycle que
 * le récepteur n'annonce pas. Un satellite donné sur une seule fréquence est suivi pour tout le reste.
 */
#ifndef VP_BROUILLAGE_H
#define VP_BROUILLAGE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"

typedef enum { VP_BR_SAIN = 0, VP_BR_DEGRADE, VP_BR_INCOHERENT } vp_br_etat;
typedef enum {
    VP_BR_AUCUNE = 0,
    VP_BR_SNR,        /* S : chute commune du rapport signal/bruit */
    VP_BR_PERTES,     /* N : satellites perdus */
    VP_BR_SAUTS,      /* N : rafale de sauts de cycle */
    VP_BR_BRUIT,      /* C : bruit du code ou de la phase */
    VP_BR_CODE_PHASE, /* C : le code s'écarte de la phase, tous satellites ensemble */
    VP_BR_HORLOGE,    /* H : saut commun */
    VP_BR_RESIDUS,    /* R : un ou plusieurs satellites en désaccord avec les autres */
    VP_BR_N_CAUSES
} vp_br_cause;
extern const char *const VP_BR_CAUSES[VP_BR_N_CAUSES];

/* Indicateurs dont le seuil s'apprend sur la station. */
typedef enum {
    VP_BR_A_SNR = 0,    /* chute commune du rapport signal/bruit (dB) */
    VP_BR_A_SAUTS,      /* part des satellites en saut */
    VP_BR_A_BRUIT_CODE, /* m */
    VP_BR_A_BRUIT_PHASE,
    VP_BR_A_COMMUN,     /* écart commun code − phase (m) */
    VP_BR_A_HORLOGE,    /* saut commun (m) */
    VP_BR_A_RES_CODE,   /* résidu de code d'un satellite (m) */
    VP_BR_A_RES_PHASE,  /* écart de phase d'un satellite aux autres (m) */
    VP_BR_N_APPRIS
} vp_br_appris;

typedef struct {
    double snr_chute_db;     /* S : chute commune au-delà de laquelle… */
    double snr_duree_s;      /* …pendant cette durée */
    double pertes_part;      /* N : part des satellites perdus en une époque (ou manquants par rapport à la référence) */
    size_t sats_min;         /* N : moins de satellites que cela alors que la référence en a au moins le double = perte */
    double sauts_part;       /* N : part des satellites en saut sur… */
    double sauts_fenetre_s;  /* …cette fenêtre */
    double bruit_code_m;     /* C : dispersion du code d'une époque à l'autre */
    double bruit_phase_m;    /* C : dispersion de la phase (sans géométrie) d'une époque à l'autre */
    double bruit_duree_s;    /* …dépassée pendant cette durée (époques consécutives) */
    double bruit_franc;      /* …ou sans attendre, au-delà de ce multiple du seuil en service (0 : jamais) */
    double bruit_ensemble;   /* …ou sans attendre, code et phase ensemble au-delà de ce multiple de leur seuil (0 : jamais) */
    double cp_commun_m;      /* C : écart commun code − phase */
    double cp_duree_s;
    double horloge_saut_m;   /* H : saut commun de la phase */
    double residu_code_m;    /* R : résidu de code d'un satellite, lissé, moins sa référence */
    double residu_duree_s;
    double residu_phase_m;   /* R : saut de la phase d'un satellite par rapport aux autres */
    double retour_s;         /* retour à « sain » après ce temps sans aucun dépassement */
    double gel_max_s;        /* au-delà, les références se remettent à apprendre même si l'état n'est pas sain */
    double masque_deg;       /* élévation minimale pour l'indicateur R (les autres n'ont pas besoin d'éphémérides) */
    /* Seuils appris sur la station elle-même. Les stations saines diffèrent d'un facteur 5 à plus de 300 selon
     * l'indicateur (docs/brouillage/planchers.md) : chaque seuil ci-dessus n'est qu'un MINIMUM. Le seuil en service
     * est le plus grand du minimum et de `multiple` × le niveau propre de la station, qui est la médiane, sur
     * `appris_fenetre_s`, des maximums de l'indicateur par tranche de `appris_tranche_s`, appris seulement quand
     * l'état est sain (`rang` dit quel maximum est retenu). Tant que `appris_tranches_min` tranches ne sont pas apprises, les indicateurs appris ne
     * déclenchent rien (le détecteur dit `apprend`). Un multiple nul : seuil fixe, pas d'apprentissage. */
    double appris_fenetre_s, appris_tranche_s;
    size_t appris_tranches_min;
    double multiple[VP_BR_N_APPRIS];
    /* Rang, parmi les maximums par tranche de la fenêtre, du niveau propre de la station : 0,5 = médiane (indicateur
     * qui bouge vite), 1 = le plus grand (indicateur qui varie lentement, sur des dizaines de minutes). */
    double rang[VP_BR_N_APPRIS];
    /* Retard de l'apprentissage : le niveau ne tient pas compte des tranches plus récentes que cela. Sans retard, un
     * indicateur qui monte lentement (un code qui dérive) entraîne son propre seuil et n'est jamais vu ; avec lui,
     * une dérive plus lente que le retard finit quand même par être apprise : c'est une limite du détecteur. */
    double retard_s[VP_BR_N_APPRIS]; /* à la mise en route, le retard grandit avec le nombre de tranches apprises */
} vp_reglages_brouillage;
void vp_reglages_brouillage_defaut(vp_reglages_brouillage *r);

typedef struct {
    vp_br_etat etat;
    vp_br_cause cause;       /* de l'état en cours (la première qui l'a déclenché) */
    uint32_t depassements;   /* bit (1 << cause) pour chaque indicateur au-delà de son seuil à cette époque */
    size_t n_sats;           /* satellites suivis à cette époque (code et phase sur une fréquence au moins) */
    double s_chute_db;       /* S (négatif = chute) */
    double n_perdus_part;    /* N : part des signaux (un par fréquence suivie) perdus depuis l'époque précédente */
    double n_sauts_part;     /* N */
    double c_bruit_code_m, c_bruit_phase_m, c_commun_m; /* C */
    double h_saut_m;         /* H ; un saut d'une milliseconde entière est retiré et compté à part */
    bool h_milliseconde;     /* un saut d'une milliseconde entière (phase, code, ou les deux) a été reconnu et retiré */
    double r_code_m;         /* R : plus grand résidu de code lissé, en valeur absolue */
    double r_phase_m;        /* R : plus grand écart de phase d'un satellite aux autres */
    bool r_code_a_sat;
    gc_sat r_code_sat;       /* satellite du plus grand résidu de code */
    bool apprend;            /* les seuils appris ne sont pas encore établis : ces indicateurs ne déclenchent rien */
    double seuil[VP_BR_N_APPRIS]; /* seuil en service à cette époque (le minimum, ou le multiple du niveau appris) */
} vp_br_sortie;

typedef struct vp_brouillage vp_brouillage;

/* `pos` : position ECEF du récepteur (base : coordonnée connue ; rover immobile : position approchée) ; nul : pas
 * d'indicateur R sur le code. GC_OK ; GC_ERR_NULL ; GC_ERR_ARG (réglage non fini ou négatif) ; GC_ERR_NOMEM. */
[[nodiscard]] int vp_brouillage_creer(const vp_reglages_brouillage *r, const double pos[3], vp_brouillage **out);
void vp_brouillage_liberer(vp_brouillage *b);
/* Une époque. `obs` nul ou vide : le récepteur ne rend rien (tous les satellites perdus). `nav` nul : pas
 * d'indicateur R sur le code. GC_OK ; GC_ERR_NULL (b ou out) ; GC_ERR_ARG (époque antérieure à la précédente). */
[[nodiscard]] int vp_brouillage_epoque(vp_brouillage *b, ge_epoch t, const ge_epoch_obs *obs, const ge_nav_store *nav, vp_br_sortie *out);

#endif
