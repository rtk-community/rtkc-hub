/*
 * VBS+ : veille d'intégrité des bases, avant toute fabrication de corrections.
 *
 * À chaque époque, la veille lit les mesures brutes de toutes les bases et rend :
 *   - les bases dont l'antenne a bougé (saut ou dérive), à écarter ;
 *   - les couples (base, satellite, bande) à mettre en quarantaine (biais lent, signal/bruit
 *     incohérent, sauts répétés) ;
 *   - des mesures « propres » par base : signaux en quarantaine retirés, sauts de cycle non
 *     déclarés par le récepteur marqués (drapeau de saut), pour le cœur réseau et la synthèse.
 *
 * Méthode (moteur d'état en double différence, écrit en salle blanche) :
 *   1. Par base seule (« à la source ») : combinaison sans géométrie, Melbourne-Wübbena, cohérence
 *      code-porteuse, Doppler contre dérivée de la phase.
 *   2. Par liaison entre deux bases voisines, d'une époque à la suivante, bande par bande : la
 *      différence entre bases de la phase moins le modèle (géométrie, troposphère) ne doit changer
 *      que d'une horloge commune. Un écart sur un seul signal est un saut de cycle ; un écart
 *      cohérent sur tous les satellites (proportionnel à la direction de visée) est un pas de
 *      l'antenne.
 *   3. Par liaison, dans le temps : un filtre de Kalman sur la combinaison sans ionosphère, avec
 *      pour état le déplacement relatif des deux antennes, l'écart troposphérique zénithal, une
 *      horloge et une ambiguïté flottante par satellite. Le déplacement estimé suit une dérive
 *      lente ; le résidu de chaque satellite suit un biais lent sur un seul signal.
 *   4. Attribution par consensus : une faute vue sur toutes les liaisons d'une base, et pas sur
 *      les autres liaisons de ses voisines, appartient à cette base.
 *   5. Quarantaine avec hystérésis : entrée immédiate, sortie après une durée stable.
 *
 * Aucune dépendance hors des modules portés (éphémérides, modèles, mesures).
 */
#ifndef VP_VEILLE_H
#define VP_VEILLE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_eph.h"
#include "gnss_engine/ge_obs.h"

#define VP_V_MAX_BASES 64
#define VP_V_MAX_LIENS 256
#define VP_V_MAX_SATS 72
#define VP_V_MAX_BANDES 4
#define VP_V_MAX_AMB 96 /* ambiguïtés suivies par liaison (satellite × paire de bandes) */

typedef struct {
    double masque_deg;        /* élévation minimale pour le filtre des liaisons */
    double trou_max_s;        /* au-delà, les arcs d'une liaison repartent de zéro */
    /* À la source. */
    double gf_saut_m;         /* saut de la combinaison sans géométrie entre deux époques */
    double gf_pente_m_s;      /* tolérance de plus par seconde écoulée */
    double mw_saut_cycles;    /* saut Melbourne-Wübbena (cycles de voie large), plancher */
    double mw_sigmas;         /* et en écarts-types de l'arc */
    double code_porteuse_m;   /* saut de (code − phase) entre deux époques */
    double doppler_cycles;    /* écart entre la variation de phase et le Doppler, par époque */
    /* Entre bases, d'une époque à la suivante. */
    double td_saut_m;         /* résidu d'un signal au-delà duquel c'est un saut de cycle */
    double td_pas_m;          /* pas commun d'antenne pris en compte au-delà */
    double td_pas_sigmas;     /* …et s'il vaut ce nombre de fois sa propre incertitude */
    /* Filtre des liaisons. */
    double sigma_if_m;        /* bruit de la combinaison sans ionosphère au zénith */
    double q_dep_m2_s;        /* marche aléatoire du déplacement relatif */
    double q_haut_m2_s;       /* marche aléatoire du déplacement en hauteur (0 : celle du déplacement) */
    double q_zwd_m2_s;        /* marche aléatoire de l'écart troposphérique */
    double rattrapage_min_m;  /* déplacement commun (en plan) lu dans les résidus prédits : rendu à l'état au-delà… */
    double rattrapage_sigmas; /* …s'il vaut ce nombre de fois son incertitude, trois époques de suite */
    /* Dérive verticale : le filtre la range dans l'écart troposphérique (sur une époque, la hauteur
     * et la troposphère se ressemblent). Une base dont l'écart troposphérique varie plus que la
     * troposphère ne le peut, sur toutes ses liaisons, est une base qui monte ou descend. */
    double base_zwd_m;        /* variation de l'écart troposphérique d'une base au-delà de laquelle elle est écartée (0 : contrôle éteint) */
    double base_zwd_s;        /* …sur cette durée au plus */
    double sigma0_dep_m;      /* confiance de départ dans les positions des bases */
    double sigma0_zwd_m;
    /* Base qui bouge. */
    double base_plan_m, base_haut_m; /* déplacement au-delà duquel la base est écartée */
    double base_plan_anticipe_m; /* seuil du déplacement en plan anticipé (estimé + vitesse × retard) ; 0 : pas d'anticipation (défaut : mesurée, non retenue) */
    double base_vitesse_s;    /* la vitesse se lit sur cette durée */
    double base_retard_s;     /* retard du filtre devant une antenne qui bouge (mesuré au banc) */
    double base_retour_part;  /* retour sous cette part des seuils… */
    double base_retour_s;     /* …pendant cette durée */
    /* Biais lent sur un signal. */
    double residu_sigmas;     /* test local : résidu prédit d'une mesure, en écarts-types */
    double residu_min_m;      /* et au moins cette valeur */
    double residu_duree_s;    /* maintenu cette durée */
    double cumul_k;           /* innovations cumulées (test de Page) : dérive tolérée par époque, en écarts-types */
    double cumul_h;           /* …et seuil d'alarme de la somme */
    double sortie_s;          /* durée stable avant la sortie de quarantaine */
    size_t sains_min;         /* une base à qui il reste moins de satellites sains (et deux en quarantaine) est hors service */
    bool retirer_quarantaines; /* faux : la quarantaine est tenue et annoncée, mais les mesures propres gardent le signal */
    bool quarantaine_satellite; /* une bande en quarantaine retire tout le satellite des mesures propres de la base */
    /* Rapport signal/bruit. */
    double cnr_ecart_db;      /* en dessous des voisines, après retrait de l'écart propre à la base */
    double cnr_duree_s;
    /* Base seule, différence temporelle (mêmes seuils td_saut_m, td_pas_m, td_pas_sigmas). */
    bool td_seul_sauts;       /* marquer les sauts de cycle qu'elle trouve */
    bool td_seul_ecarte;      /* écarter la base sur un pas vu par elle seule, sans attendre les voisines */
    /* Sauts répétés. */
    uint32_t sauts_max;       /* sauts d'un même signal (de 1 à 4 ; 0 ou plus de 4 : compris comme 4)… */
    double sauts_fenetre_s;   /* …dans cette fenêtre : quarantaine */
    /* Réparation d'un saut de cycle sur une base. La position de la base est connue : d'une époque à la
     * suivante, sa phase moins le modèle ne change que de l'horloge du récepteur (lue sur les autres
     * signaux). Ce qui reste sur le signal qui a sauté est le nombre entier de cycles du saut : on le
     * retire de la phase, et le signal reste continu pour le réseau (au lieu d'être retiré le temps de
     * refixer son ambiguïté). Références (à vérifier) : Blewitt 1990 ; de Lacy, Reguzzoni et Sansò 2012 ;
     * Banville et Langley 2013. */
    bool reparer_sauts;          /* réglage livré : vrai (résultats § 9.1) ; faux : comme avant, le saut est marqué */
    double reparer_ecart_cycles; /* réparé seulement si le reste est à moins de cela d'un entier */
    double reparer_dt_max_s;     /* …et si les deux époques sont séparées de moins que cela */
    double reparer_demi_cycles;  /* un reste à moins de cela d'un demi-cycle est un saut d'un demi-cycle : le satellite est retiré des
                                  * mesures propres de cette base tant qu'un second demi-cycle ne l'a pas ramené à l'entier (0 : jamais) */
    double horloge_seuil_s;      /* horloge libre (vp_horloge.h) : au-delà de cet écart d'horloge, les mesures d'une base sont
                                  * ramenées à l'instant nominal avant tout le reste, et le contrôle Doppler de cette base
                                  * retire d'abord le tremblement commun de son horloge (négatif : jamais) */
} vp_reglages_veille;
void vp_reglages_veille_defaut(vp_reglages_veille *r);

typedef enum {
    VP_EV_BASE_ECARTEE = 0, /* enu : déplacement estimé (cause pas ou dérive) ; valeur : satellites sains (cause signaux) */
    VP_EV_BASE_REVENUE,
    VP_EV_SAUT,             /* saut de cycle marqué sur (base, sat, bande) ; valeur : résidu (m) */
    VP_EV_QUARANTAINE,      /* (base, sat, bande) retiré ; cause */
    VP_EV_LIBERE,
    VP_EV_BASE_PAS_SEULE,   /* pas de l'antenne vu par la base seule (différence temporelle) ; enu : le pas */
    VP_EV_REPARE,           /* saut de cycle réparé sur (base, sat, bande) ; valeur : le saut retiré (m), 0 = drapeau levé sans saut */
    VP_EV_PERDUS            /* mémoire refusée : des événements de cette époque manquent ; valeur : leur nombre (ni base ni satellite) */
} vp_ev_kind;
typedef enum {
    VP_CAUSE_AUCUNE = 0,
    VP_CAUSE_SOURCE_GF,     /* sans géométrie */
    VP_CAUSE_SOURCE_MW,     /* Melbourne-Wübbena */
    VP_CAUSE_SOURCE_CODE,   /* code-porteuse */
    VP_CAUSE_SOURCE_DOPPLER,
    VP_CAUSE_VOISINES,      /* saut vu par les voisines */
    VP_CAUSE_BIAIS,         /* biais lent vu par les voisines */
    VP_CAUSE_CNR,
    VP_CAUSE_SAUTS_REPETES,
    VP_CAUSE_PAS,           /* pas brusque de l'antenne */
    VP_CAUSE_DERIVE,        /* déplacement installé peu à peu */
    VP_CAUSE_SIGNAUX,       /* base appauvrie : trop peu de satellites sains */
    VP_CAUSE_SOURCE_TD,     /* différence temporelle de la base seule */
    VP_CAUSE_HAUTEUR,       /* antenne qui monte ou descend : l'écart troposphérique de la base varie trop */
    VP_CAUSE_DEMI_CYCLE     /* saut d'un demi-cycle : la phase n'est plus entière, le satellite est retiré de cette base */
} vp_cause;
const char *vp_cause_nom(vp_cause c);

typedef struct {
    vp_ev_kind kind;
    vp_cause cause;
    size_t base;
    gc_sat sat;      /* VP_EV_SAUT, VP_EV_QUARANTAINE, VP_EV_LIBERE */
    uint8_t bande;
    double valeur_m;
    double enu[3];   /* VP_EV_BASE_ECARTEE */
} vp_evenement;

typedef struct vp_veille vp_veille;

/* `positions` : n repères ECEF ; `liens` : nl paires (a, b) de rangs de bases voisines.
 * GC_OK, GC_ERR_NULL, GC_ERR_ARG (tailles, paire invalide), GC_ERR_NOMEM. */
[[nodiscard]] int vp_veille_creer(vp_veille **out, const vp_reglages_veille *r, const double (*positions)[3], size_t n,
                                  const size_t (*liens)[2], size_t nl);
void vp_veille_liberer(vp_veille *v);

/* Une époque : `obs[k]` nul si la base k ne dit rien. GC_OK ou une erreur. */
[[nodiscard]] int vp_veille_epoque(vp_veille *v, ge_epoch t, const ge_epoch_obs *const *obs, size_t n,
                                   const ge_nav_store *nav);

/* Résultats de la dernière époque. Tous ses événements y sont, quel que soit leur nombre ; si la mémoire a manqué, le
 * dernier est VP_EV_PERDUS. Le tableau est valable jusqu'à l'époque suivante. */
const vp_evenement *vp_veille_evenements(const vp_veille *v, size_t *n);
bool vp_veille_ecartee(const vp_veille *v, size_t base);
/* Seuils de déplacement propres à une base (plan et hauteur, m ; 0 : ceux des réglages). Sert à la veille à seuils
 * adaptatifs (`vp_adapt`) : une fois le bruit d'une base mesuré, c'est elle qui juge la base, et il ne reste ici
 * qu'une garde absolue plus large. Juste après un pas brusque, les seuils des réglages restent en service (un saut
 * se juge à l'époque même). Sans appel, rien ne change. */
void vp_veille_seuils_base(vp_veille *v, size_t base, double plan_m, double haut_m);
/* Déplacement estimé de la base (est, nord, haut, m) d'après ses liaisons : faux si inconnu. */
bool vp_veille_deplacement(const vp_veille *v, size_t base, double enu[3]);
/* Variation de l'écart troposphérique de la base (médiane de ses liaisons) sur la durée
 * `base_zwd_s` : faux si elle n'est pas encore connue. */
bool vp_veille_variation_zwd(const vp_veille *v, size_t base, double *variation_m);
/* Déplacement en plan anticipé (est, nord) : l'estimation plus le retard attendu du filtre. */
bool vp_veille_deplacement_anticipe(const vp_veille *v, size_t base, double plan[2]);
bool vp_veille_quarantaine(const vp_veille *v, size_t base, gc_sat sat, uint8_t bande);
size_t vp_veille_n_quarantaines(const vp_veille *v);
/* Vrai si une quarantaine est entrée à cette époque pour cette base ; *el_rad (facultatif) :
 * l'élévation du plus haut satellite concerné. Le signal était faux depuis un moment : ce qui a
 * été fabriqué avec lui peut avoir trompé un rover, qu'il faut alors faire repartir. */
bool vp_veille_alerte(const vp_veille *v, size_t base, double *el_rad);
/* Mesures propres de la base : nullptr si elle ne dit rien ou si elle est écartée. Valable
 * jusqu'à l'époque suivante. */
const ge_epoch_obs *vp_veille_propre(const vp_veille *v, size_t base);
/* Écart d'horloge de la base estimé à la dernière époque (s ; 0 s'il n'a pas pu l'être), et vrai si ses mesures ont
 * été ramenées à l'instant nominal. */
double vp_veille_horloge(const vp_veille *v, size_t base, bool *ramenee);

/* Différence temporelle de phase d'une base seule, à la dernière époque : déplacement de
 * l'antenne pendant l'époque (est, nord, haut), cumuls sur 60 s et 300 s, et le pas s'il est
 * significatif. Faux si l'ajustement n'a pas pu se faire. */
typedef struct {
    bool valide;
    size_t n_mesures;
    double epoque_enu[3];
    bool commun_retire;          /* le mouvement commun à toutes les bases a pu être retiré (trois bases au moins) */
    double epoque_nette_enu[3];  /* le même, moins le mouvement commun à toutes les bases */
    double cumul_60s_enu[3], cumul_300s_enu[3]; /* cumuls du déplacement net */
    bool pas;
    double pas_enu[3];
} vp_td_base;
bool vp_veille_td(const vp_veille *v, size_t base, vp_td_base *out);
/* Sauts de cycle d'une base depuis le démarrage : réparés, et laissés marqués faute d'un reste assez près d'un
 * entier (réglage `reparer_sauts`). */
void vp_veille_reparations(const vp_veille *v, size_t base, uint64_t *repares, uint64_t *laisses);
/* Plus grand écart à l'entier (cycles) parmi les sauts réparés de cette base. */
double vp_veille_reparation_reste_max(const vp_veille *v, size_t base);

/* Diagnostics d'une liaison (pour le banc, qui en tire les seuils) : déplacement relatif estimé
 * (est, nord, haut à la base b), plus grand résidu normalisé de l'époque, mesures utilisées. */
typedef struct {
    bool valide;
    double enu[3];
    double residu_max_sigmas; /* plus grand résidu prédit normalisé (test local) */
    size_t n_mesures;         /* mesures entrées dans le filtre */
    double test_global;       /* somme des innovations normalisées au carré (loi du χ² à n_mesures degrés) */
    double mdb_if_m;          /* biais minimal détectable médian d'une mesure sans ionosphère (puissance 80 %) */
    double commun_plan_m;     /* déplacement commun (en plan) lu dans les résidus prédits de l'époque */
    double commun_sigma_m;    /* et son écart-type */
    double commun_lisse_m;    /* le même, lissé sur dix secondes */
    double zwd_m;             /* écart troposphérique estimé (zénith, b moins a) */
} vp_diag_lien;
bool vp_veille_diag_lien(const vp_veille *v, size_t lien, vp_diag_lien *out);

#endif
