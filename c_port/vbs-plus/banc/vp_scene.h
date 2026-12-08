/*
 * Banc VBS+ : scène simulée. Un réseau de sept bases (une au centre, six autour, en triangles
 * équilatéraux de côté `maille_km`), des rovers immobiles à des distances choisies de la base
 * centrale (la plus proche d'eux), et un scénario qui dérange les mesures.
 *
 * Tout vient de `ge_simnet` (graine fixe, vérité exacte). Les dérangements que le simulateur ne
 * sait pas faire sont appliqués ici, sur les mesures en mémoire, à partir de la vérité.
 */
#ifndef VP_SCENE_H
#define VP_SCENE_H

#include <stddef.h>
#include <stdint.h>

#include "gnss_engine/ge_simnet.h"

typedef enum {
    VP_SC_CALME = 0,     /* atmosphère calme ; le réalisme commun seulement */
    VP_SC_AGITEE,        /* gradient ionosphérique fort et onde */
    VP_SC_GRADIENT,      /* gradient fort et bosse mobile (champ non plan) */
    VP_SC_BASE_SAUTE,    /* l'antenne de la base centrale saute de 17 cm */
    VP_SC_DERIVE,        /* la base centrale dérive de 3 mm/min pendant 20 min (biais lent) */
    VP_SC_HORLOGE_SAT,   /* un satellite saute de 3 m (horloge), pour tous les récepteurs */
    VP_SC_MULTITRAJET,   /* fort multitrajet sur la base centrale (site médiocre) */
    VP_SC_BAS,           /* multitrajet de plus sur les satellites bas, tous récepteurs */
    VP_SC_COUPURE,       /* la base centrale se tait 30 s puis 5 min */
    VP_SC_SAUT_SIGNAL,   /* saut d'un cycle sur un seul signal de la base centrale, sans drapeau */
    VP_SC_SIGNAL_FAUX,   /* biais progressif sur une seule fréquence d'un satellite de la base centrale */
    VP_N_SCENARIOS
} vp_scenario;
extern const char *const VP_SCENARIOS[VP_N_SCENARIOS];
/* Rang d'un scénario par son nom : GC_OK ou GC_NONE. */
[[nodiscard]] int vp_scenario_de(const char *nom, vp_scenario *out);

/* Constellations de la scène et profils de rover : masques de bits. Zéro vaut GPS et Galileo, comme avant
 * l'arrivée de BeiDou et de GLONASS au banc (docs/reel/protocole-3.md). */
#define VP_SYS_G 1u
#define VP_SYS_E 2u
#define VP_SYS_C 4u /* BeiDou */
#define VP_SYS_R 8u /* GLONASS */
#define VP_SYS_DEFAUT (VP_SYS_G | VP_SYS_E)
#define VP_SYS_TOUT (VP_SYS_G | VP_SYS_E | VP_SYS_C | VP_SYS_R)
#define VP_MAX_PROFILS 4
/* Bit d'une constellation ; 0 si le banc ne la connaît pas. */
unsigned vp_sys_bit(gc_constellation sys);
/* Masque écrit en lettres (« G », « GE », « GEC », « GER », « GERC »… : lettres RINEX, sans répétition). GC_OK ;
 * GC_ERR_NULL ; GC_ERR_ARG (texte vide, lettre inconnue ou répétée, plus de quatre lettres). */
[[nodiscard]] int vp_sys_lire(const char *texte, unsigned *masque);
/* Les lettres d'un masque, dans l'ordre G, E, C, R (chaîne vide pour 0). */
void vp_sys_nom(unsigned masque, char out[8]);
/* Liste de profils séparés par des virgules (« G,GE,GEC,GER » : VP_MAX_PROFILS au plus). GC_OK ; GC_ERR_NULL ;
 * GC_ERR_ARG (liste vide, profil faux, trop de profils). */
[[nodiscard]] int vp_profils_lire(const char *texte, unsigned out[VP_MAX_PROFILS], size_t *n);
/* Un rover d'une scène réelle : « NOM » (quatre caractères) ou « NOM:PROFIL ». `longueur` : nombre de caractères à
 * lire dans `texte` (qui peut continuer). *profil reçoit 0 sans profil. GC_OK ; GC_ERR_NULL ; GC_ERR_ARG. */
[[nodiscard]] int vp_rover_lire(const char *texte, size_t longueur, char nom[5], unsigned *profil);

#define VP_N_BASES 7
#define VP_BASE_VISEE 0 /* la base centrale : celle que les scénarios dérangent */
#define VP_MAX_ROVERS 20 /* vingt rovers pour le service continu (une journée, un cœur) */
/* Multitrajet de site (part du modèle de vp_multitrajet) : rover, base. */
#define VP_MP_ROVER 1.0
#define VP_MP_BASE 0.3
/* Part du relief de chaque base (la base centrale est en bas). */
extern const double VP_RELIEF[VP_N_BASES];

/* Panne libre : posée par le temps du jeu entier (et non par le scénario), sur une scène entière ou lue par
 * tranches. Sert aux pannes tirées au sort et au service continu. */
typedef enum {
    VP_PANNE_SAUT,    /* l'antenne de la base saute de `enu` (m) à `debut_s` */
    VP_PANNE_DERIVE,  /* elle part à la vitesse `enu` (m/s) à `debut_s`, pendant `duree_s` (0 : sans fin), puis reste */
    VP_PANNE_SILENCE, /* la base se tait de `debut_s` pendant `duree_s` */
} vp_panne_genre;
typedef struct {
    vp_panne_genre genre;
    size_t base;     /* rang de la base dans la scène */
    double debut_s;  /* depuis le début de la fenêtre notée */
    double duree_s;
    double enu[3];
} vp_panne;
#define VP_MAX_PANNES 4

typedef struct {
    vp_scenario scenario;
    double maille_km;
    uint64_t graine;
    double chauffe_s, duree_s; /* réseau seul, puis fenêtre notée */
    double distances_km[VP_MAX_ROVERS];
    size_t n_rovers;
    double facteur; /* amplitude du saut ou de la dérive de la base (0 ou 1 : celle du scénario) */
    int direction;  /* du saut ou de la dérive : 0 celle du scénario ; 1 est, 2 nord, 3 haut (même longueur) */
    size_t base_visee;     /* base que le scénario dérange (0 : la base centrale, six liaisons ; 1 à 6 : trois liaisons) */
    bool reel;             /* bases aux positions données (réseau réel) ; un seul rover, à l'origine */
    double bases_km[7][2]; /* est, nord de chaque base par rapport au rover (km), la plus proche d'abord */
    size_t voisine_faible; /* base au très fort multitrajet (liaisons faibles) ; 0 : aucune (la base centrale ne peut pas l'être) */
    bool sans_multitrajet; /* pas de multitrajet de site (le rover garde ses deux fréquences) */
    /* Horloge libre : la base de rang `horloge_base` − 1 (0 : aucune ; 1 : la base centrale) a une horloge décalée de `horloge_s` secondes (les
     * autres stations gardent celles du simulateur, de 60 à 120 µs). Le simulateur prend alors la mesure à l'instant
     * décalé, comme un vrai récepteur. */
    size_t horloge_base;
    double horloge_s;
    bool verite_reseau; /* garde la vérité du réseau (entiers entre bases), pour compter les entiers faux du cœur */
    bool sans_centre;        /* réseau troué : la base centrale n'existe pas (elle se tait du début à la fin) */
    bool hors_reseau;        /* les rovers peuvent être hors du réseau (bord) : distance au centre jusqu'à deux fois le côté */
    /* Septième piste : relief et humidité non uniforme (0 : terrain plat à 150 m, humidité du simulateur). */
    double relief_m;         /* écart d'altitude entre bases : la base k est à 150 m + relief × VP_RELIEF[k] ; les rovers restent à 150 m + relief_rover_m */
    double relief_rover_m;
    double humide;           /* facteur sur la pente de l'humidité (5 cm et −3 cm de délai zénithal par 100 km, à 1) et sur sa pente en azimut (5 mm) */
    double bosse_humide_m;   /* cellule humide : délai zénithal de plus au centre de la cellule (rayon : la moitié du côté, posée à mi-côté vers les rovers) */
    double sauts_cycles_s;   /* sauts de cycle semés sur toutes les bases, un par base toutes les … secondes en moyenne (0 : aucun) : tailles de ±1 à ±9 cycles, un demi-cycle sur cinq, annoncés une fois sur deux */
    bool sauts_sans_demi;    /* …sans les demi-cycles : sauts entiers seulement */
    bool has_silence;        /* une base se tait, quel que soit le scénario */
    size_t silence_base;
    double silence_debut_s, silence_duree_s; /* comptés depuis le début de la fenêtre notée */
    bool temoin;    /* le dernier rover de la liste est une station témoin : une base hors du réseau (toutes ses fréquences,
                     * multitrajet d'une base), dans le même triangle que les rovers mais à 50° au lieu de 30° */
    bool sondes;    /* un récepteur jumeau de chaque rover, sans multitrajet, pour mesurer l'erreur des corrections */
    vp_panne pannes[VP_MAX_PANNES]; /* pannes libres, en plus de celle du scénario */
    size_t n_pannes;
    unsigned systemes;       /* constellations de la scène (0 : VP_SYS_DEFAUT). Scène simulée : celles que le simulateur tire */
    /* Scène simulée : chaque distance est rejouée sous chacun de ces profils, à partir des **mêmes mesures** (les
     * constellations hors du profil sont retirées d'une copie). 0 : un rover par distance, toutes les constellations.
     * Incompatible avec les sondes et la station témoin. */
    unsigned profils_liste[VP_MAX_PROFILS];
    size_t n_profils;
    /* Rempli par la création de la scène : constellations gardées par chaque rover (jamais 0 après la création). */
    unsigned profils[VP_MAX_ROVERS];
} vp_reglages_scene;

typedef struct {
    vp_reglages_scene reglages;
    ge_network_run run; /* récepteurs 0 à 6 : bases ; ensuite les rovers ; ensuite leurs jumeaux (sondes) */
    ge_net_receiver recepteurs[VP_N_BASES + 2 * VP_MAX_ROVERS];
    size_t n_recepteurs;
    double plan_km[VP_N_BASES + 2 * VP_MAX_ROVERS][2]; /* est, nord de chaque récepteur dans le plan du réseau */
    size_t n;         /* époques du jeu entier */
    size_t chauffe;   /* rang de la première époque notée */
    /* Scène lue par tranches (journée entière) : seules les époques [k0, k0 + n_stock) sont en mémoire, au rang
     * k − k0 des tableaux. Scène entière : k0 = 0 et n_stock = n. */
    size_t k0, n_stock;
    bool *muet;       /* VP_N_BASES × n_stock : la base ne dit rien à cette époque */
    char journal[512]; /* ce que le scénario a fait, en une ligne */
    bool has_verite;
    ge_network_truth verite; /* si reglages.verite_reseau */
} vp_scene;

/* GC_OK, GC_ERR_ARG (réglages), GC_ERR_NOMEM, ou l'erreur du simulateur. */
[[nodiscard]] int vp_scene_creer(const vp_reglages_scene *r, vp_scene *out);
void vp_scene_liberer(vp_scene *s);
/* Applique à une scène déjà remplie (simulée ou réelle) la panne de son scénario et ses réglages de panne
 * (silence, sauts de cycle semés, base sans centre). La scène doit porter, pour chaque récepteur et chaque
 * époque, l'azimut et l'élévation de ses satellites (`truth[k].sats`). */
void vp_scene_deranger(vp_scene *s);
/* Mesure de la base `b` à l'époque `k` : nullptr si elle se tait (ou si l'époque n'est pas en mémoire). */
const ge_epoch_obs *vp_scene_base(const vp_scene *s, size_t b, size_t k);
/* Récepteur jumeau (sonde) du rover `ir` : nullptr si la scène n'en a pas. */
const ge_receiver_run *vp_scene_sonde(const vp_scene *s, size_t ir);

/* ---- Dérangements (publics pour les essais) ---------------------------------------------- */

/* Ajoute `dm` mètres à la distance mesurée d'un satellite (code et phase de tous ses signaux). */
void vp_ajouter_portee(ge_epoch_obs *e, gc_sat sat, double dm);
/* Ajoute `dcode_m` au code et `dphase_m` à la phase des signaux d'une bande d'un satellite. */
void vp_ajouter_bande(ge_epoch_obs *e, gc_sat sat, uint8_t bande, double dcode_m, double dphase_m);
/* Ajoute `cycles` à la phase des signaux d'une bande d'un satellite (saut de cycle sans drapeau). */
void vp_ajouter_cycles(ge_epoch_obs *e, gc_sat sat, uint8_t bande, double cycles);
/* Variation de distance (m) vue vers un satellite quand l'antenne se déplace de `enu` (m). */
double vp_ecart_deplacement(const ge_sat_truth *s, const double enu[3]);
/* Multitrajet d'un signal (m) : sinusoïdes lentes, plus fortes pour les satellites bas,
 * reproductibles (dépendent seulement du récepteur, du satellite, de la bande et de l'instant). */
void vp_multitrajet(size_t recepteur, gc_sat sat, uint8_t bande, double t_s, double el, double *code_m,
                    double *phase_m);

#endif
