/*
 * Banc VBS+ : les voies servies au rover, et le rover d'évaluation.
 *
 * Voies de référence (ce qui existe aujourd'hui) :
 *   base : la base la plus proche qui n'est pas mise de côté, seule ;
 *   vrs  : la station virtuelle du mode VRS (`gv_servir`) à la position du rover ; flux fermé
 *          après 3 s sans époque valide, repli sur la base la plus proche, nouvel essai toutes
 *          les 10 s ;
 *   vbs  : le VBS par tuiles (`gv_service_tuiles`, tuiles de 10 km, contrôle de pente à 2 cm).
 *
 * Voie VBS+ (ce chantier) :
 *   vbs+ : la veille d'intégrité (`vp_veille`) lit les mesures brutes des bases ; les bases
 *          qu'elle écarte se taisent, les signaux en quarantaine sont retirés, les sauts de cycle
 *          non déclarés sont marqués ; le cœur réseau et la fabrication (les mêmes modules que la
 *          voie vrs, une seconde instance) ne voient que ces mesures propres. Repli sur la base
 *          la plus proche qui n'est pas écartée et qui parle.
 *
 * Le rover est la ligne de base du dépôt (`ge_baseline`), en cinématique, avec les réglages du
 * post-traitement (`crates/hub/src/ppk.rs`). Il repart à froid toutes les 10 minutes, et à chaque
 * changement de station de référence (nouvelle position annoncée).
 */
#ifndef VP_VOIES_H
#define VP_VOIES_H

#include <stdio.h>

#include "vp_mesures.h"
#include "vp_scene.h"

typedef enum { VP_VOIE_BASE = 0, VP_VOIE_VRS, VP_VOIE_VBS, VP_VOIE_PLUS, VP_N_VOIES } vp_voie;
extern const char *const VP_VOIES[VP_N_VOIES];

#define VP_DEPART_S 600        /* un départ à froid toutes les 10 minutes */
#define VP_ROVER_Q 1500.0      /* marche aléatoire de position du rover (m²/s), défaut du PPK */
/* Premier rover d'évaluation, profil qui porte BeiDou : il cherche les entiers de GPS et de Galileo seulement. Avec ceux
 * de BeiDou en plus (le défaut de la bibliothèque), il fixe moins qu'à deux constellations, même dans un monde simulé
 * propre (réglage du 29/11/2026 sur les jours de réglage, docs/reel/protocole-3.md § 7). */
#define VP_ROVER1_ENTIERS (VP_SYS_G | VP_SYS_E)
#define VP_REFUS_AVANT_RENVOI_S 3.0 /* règle des 3 s du service VRS (#258) */
#define VP_NOUVEL_ESSAI_S 10.0 /* cadence supposée du nouvel essai du caster après un repli */
#define VP_TUILE_KM 10.0
/* Garde de courbure de la voie VBS+ : au-delà de cet écart entre la surface courbe et le plan (pire
 * satellite), la station virtuelle n'est plus servie (base la plus proche). Mesuré : résultats § 2.11. */
#define VP_COURBURE_SEUIL_M 0.08
/* Plan des bases restantes : un satellite dont une base s'éloigne du plan de plus que cela (ionosphère
 * ou part non dispersive) n'est pas émis. Mesuré : résultats § 4. */
/* Station témoin, jugement par base : seules les bases à moins de cela d'elle sont jugées (au-delà, une
 * ligne de base seule ne se fixe plus assez sûrement). */
#define VP_TEMOIN_PORTEE_KM 20.0
#define VP_PLAN_ECART_SAT_M 0.05
/* Plan des bases restantes : servi seulement si la base d'ancrage restante est à moins de cela du rover.
 * Au-delà (troisième régime), une passe sur 108 a 6 fausses fixations de plus : résultats § 4.4. */
#define VP_PLAN_PORTEE_KM 50.0

/* Joue la scène et ajoute les mesures à `t->m[scenario][voie][tranche]`. `journal` (facultatif)
 * reçoit une ligne par événement du réseau et par rover. GC_OK ou l'erreur d'un module. */
#include "gnss_vrs/gv_temoin.h"
#include "rover_integrite/ri_niveau.h"
#include "vp_rover2.h"
#include "vbs_plus/vp_brouillage.h"
#include "vbs_plus/vp_adapt.h"
#include "vbs_plus/vp_commune.h"
#include "vbs_plus/vp_flux.h"
#include "vbs_plus/vp_niveau.h"
#include "vbs_plus/vp_sortie.h"
#include "vbs_plus/vp_veille.h"

#define VP_GLONASS_ANCRE_KM 50.0 /* comme la portée de la phase d'une base seule */

/* Options d'un passage. `veille` nul : réglages par défaut. `diag` (facultatif) : une ligne CSV
 * par liaison et par époque (déplacement estimé, tests), pour régler les seuils. */
typedef struct {
    FILE *journal;
    FILE *diag;
    const vp_reglages_veille *veille;
    bool courbure; /* voie vbs+ : surface du second degré au lieu du plan (vp_champ) */
    double courbure_seuil_m; /* voie vbs+ : au-delà de cette courbure (pire satellite), mode dégradé (base la plus proche) ; 0 : jamais */
    size_t pas_reference;  /* le cœur de référence et ge_bases ne voient qu'une époque sur N (0 ou 1 : toutes) ; exige sans_rovers */
    bool sans_rovers;      /* surveillance seule : aucun rover, aucune voie servie */
    bool veille_au_pas;    /* surveillance seule : la veille aussi ne voit qu'une époque sur N */
    bool has_lien_inverse; /* une liaison lit le saut à l'envers (variation de l'époque du saut inversée) */
    size_t lien_inverse[2];
    size_t liens_surveillance; /* liaisons de surveillance ajoutées à la base visée (0 à 3), vers les bases qui ne sont pas ses voisines */
    bool refixer;        /* voie vbs+ : à l'entrée d'un signal en quarantaine, le rover servi par cette base repart de zéro */
    double refixer_el_deg; /* …seulement si le satellite est au-dessus de cette élévation */
    const gv_reglages_temoin *temoin; /* scène avec station témoin : réglages de la garde (nul : ceux du module porté) */
    bool temoin_sans_garde; /* la station témoin calcule, mais ne retire rien (référence, mêmes tirages) */
    bool temoin_par_base;   /* la station témoin juge chaque base proche séparément (la base portée jusqu'à elle, sans correction du réseau) ;
                             * une base jugée fausse est écartée pour tout le monde, comme par la veille */
    double temoin_portee_km; /* …bases à moins de cela de la station témoin (0 : VP_TEMOIN_PORTEE_KM) */
    bool temoin_coupe;      /* zone retirée : plus aucune correction (au lieu du repli sur la base la plus proche) */
    /* Continuité de phase de la voie vbs+ (étape 3). 0 : fabrication portée telle quelle (parties 1
     * et 2). 1 : fabrication VBS+ et session sans table (tout signal marqué d'un saut quand l'ancre
     * change). 2 : fabrication VBS+ et niveau commun des ambiguïtés. */
    int continuite;
    double alterner_s;  /* l'ancre change de sommet toutes les … secondes (essai de continuité ; 0 : jamais) */
    bool repli_plan;    /* un sommet du triangle muet ou écarté : plan des moindres carrés sur les bases qui restent, au lieu de la base seule */
    double proche_km;    /* station virtuelle non servable : la base la plus proche portée au point du rover (proximité), si elle est
                          * à moins de cela (0 : jamais, repli sur la base seule comme avant ; négatif : sans limite) */
    double bord_proche_km;   /* rover hors de tout triangle (bord du réseau) et à moins de cela d'une base qui parle : la proximité (la base
                              * portée au point du rover) au lieu du plan en extrapolation, qui ne passe pas par cette base (0 : jamais).
                              * Réglage livré : VP_PROCHE_KM. Trouvé sur données réelles (docs/reel/resultats.md § 5) : à 300 m d'une
                              * base, le plan en extrapolation laissait un biais de 5 à 7 cm (108 fausses fixations en une heure, 0 avec
                              * la proximité) ; les passages simulés où la règle peut agir ne changent pas d'un bit. */
    double proche_toujours_km; /* à moins de cela de la base la plus proche : proximité toujours, jamais d'interpolation (mesure de l'idée « pas d'interpolation inutile ») */
    /* Troisième régime : la voie vbs+ n'a plus qu'une base seule à proposer, et elle est à plus de `loin_km`.
     * 0 : la base seule, comme avant ; 1 : rien (pas de correction) ; 2 : le code seul (pas de phase : le rover
     * ne peut pas fixer). */
    double loin_km;
    int loin_mode;
    /* Septième piste (modèle d'atmosphère de la fabrication). */
    bool altitude;       /* terme d'altitude de la troposphère (vp_tropo) : estimé sur tout le réseau, lissé sur cinq minutes */
    bool krigeage;       /* plan des bases restantes : valeur au point par krigeage à dérive plane (vp_krigeage) */
    bool krigeage_partout; /* …et à l'intérieur du réseau aussi : le krigeage sur toutes les bases remplace le triangle */
    double krigeage_expo;  /* exposant du variogramme (0 : VP_KRIGEAGE_EXPO) */
    bool bord_plan;      /* rover hors de tout triangle (bord du réseau) : plan des bases proches, en extrapolation */
    double bord_courbure_m; /* …satellite non émis si la courbure du champ, ramenée au point du rover, dépasse cela (0 : sans ce contrôle) */
    double bord_retour_s;   /* …après un refus du plan au bord, pas de nouvel essai avant cela (0 : essai à chaque époque) */
    double bord_median_m;   /* …refusé si le satellite médian s'écarte du plan de plus que cela, avant tout retrait (0 : sans ce contrôle) */
    double bord_gain_max;   /* …refusé si le gain d'extrapolation du plan au point du rover dépasse cela (0 : sans limite) */
    double masque_moyen_deg; /* moyenne distance (ancre à plus de 15 km) : les satellites sous cette élévation ne sont pas émis (0 : tous) */
    bool niveau_garder;  /* niveau commun : désaccord sans saut déclaré = niveau gardé, satellite retiré de la station virtuelle (mesuré, non retenu) */
    double plan_ecart_sat_m; /* …satellite écarté si une base s'éloigne du plan de plus que cela (0 : VP_PLAN_ECART_SAT_M) */
    double plan_courbe_m;    /* …refusé si le pire satellite s'écarte du plan de plus que cela avant tout retrait (0 : le seuil de courbure) */
    double plan_median_m;    /* …ou si le satellite médian s'en écarte de plus que cela (0 : sans ce contrôle) */
    double plan_portee_km;   /* …seulement si la base d'ancrage restante est à moins de cela du rover (0 : VP_PLAN_PORTEE_KM ; négatif : sans limite) */
    bool repli_immediat; /* voie vbs+ : repli sur la base seule dès la première époque sans station virtuelle (sans l'attente de 3 s) : mesuré, non livré */
    double pont_km;      /* voie vbs+ : pendant cette attente, la proximité jusqu'à cette distance (0 : jamais) : mesuré, non livré */
    bool sans_id_alterne; /* sortie : un nouveau départ ne change pas le numéro de station (seuls les temps de verrouillage le disent) : mesuré, non livré */
    /* Niveau de protection du rover (c_port/rover-integrite), voie vbs+ : calculé à chaque époque avec ces réglages
     * (nullptr : non calculé) ; `protection_bilan` (facultatif) reçoit la confrontation à l'erreur vraie, tous rovers
     * réunis ; `integrite` (facultatif) : une ligne CSV par époque et par rover (ce que le rover sait, le rayon, l'erreur). */
    const ri_reglages *protection;
    ri_bilan *protection_bilan;
    FILE *integrite;
    /* PPP-RTK (c_port/ppp-rtk) : station virtuelle fabriquée depuis l'état de tout le réseau. 0 : éteint ; 1 : en secours,
     * quand le VBS+ n'a ni triangle, ni plan, ni proximité à proposer (au-delà de 50 km, trou, bord) ; 2 : partout, à la
     * place du triangle ; 3 : en secours seulement là où le repli serait dégradé (base utilisable la plus proche au-delà
     * de la limite de la base seule : code seul ou rien), jamais à la place d'une base seule servie en phase. */
    int etat_mode;
    bool etat_malgre_garde; /* …même quand la garde de courbure a refusé la station virtuelle du VBS+ */
    double etat_iono_max_m;     /* …satellite non rendu si l'incertitude de son ionosphère dépasse cela (0 : le réglage de pr_etat) */
    double etat_iono_mediane_m; /* …station d'état refusée si la médiane de cette incertitude dépasse cela (0 : sans) */
    /* Veille de la hauteur des bases par le mode commun du réseau (vp_hauteur). */
    double hauteur_seuil_m;   /* écart au réseau au-delà duquel une base est écartée (0 : veille éteinte) */
    bool hauteur_tropo_tenue; /* l'écart troposphérique de chaque liaison est tenu pour constant, au lieu d'être une inconnue */
    double hauteur_lissage_s, hauteur_duree_s; /* 0 : valeurs par défaut du module */
    FILE *hauteur_diag;       /* une ligne CSV par base et par époque */
    bool rtcm; /* voie vbs+ : le rover reçoit les trames RTCM de la sortie (vp_sortie), relues par vp_flux, au lieu des structures du service */
    vp_sortie_compteurs *bilan_sortie; /* avec `rtcm` : cumuls de la sortie, tous rovers confondus (facultatif) */
    vp_flux_compteurs *bilan_flux;     /* avec `rtcm` : ce que le lecteur a relu, et ses défauts (facultatif) */
    FILE *metriques;  /* journal des métriques de la voie vbs+ : une ligne JSON par événement (vp_telemetrie) */
    const char *etat; /* fichier d'état du contrat 22, réécrit toutes les 10 s du temps des données et à la fin */
    /* Second rover d'évaluation (vp_rover2), indépendant du premier : il reçoit les mêmes corrections aux mêmes époques
     * et ses compteurs vont dans `table2` (nullptr : pas de second rover). `erreurs2` (facultatif) : une ligne CSV par
     * époque, rover et voie. `rover2` (facultatif) : ses réglages. */
    vp_table *table2;
    FILE *erreurs2;
    /* Scène lue par tranches (vp_reel_flux) : appelée quand l'époque `k` n'est pas en mémoire ; elle doit charger sa
     * tranche dans la scène jouée. */
    int (*avancer)(void *ctx, size_t k);
    void *avancer_ctx;
    FILE *cadence;  /* service continu : une ligne CSV par minute (temps de calcul par époque, mémoire) */
    /* Veille à seuils adaptatifs (sujets D et E de la mission « réel, partie 2 »), éteinte par défaut. */
    FILE *deplacements;                   /* série, toutes les 10 s et par base, du déplacement estimé par la veille et de celui
                                           * du réseau à troposphère commune : pour mettre au point le détecteur hors ligne */
    const vp_reglages_adapt *adapt;       /* non nul : le détecteur juge le déplacement des bases (plan et hauteur) */
    bool adapt_reseau;                    /* …lu sur les ambiguïtés fixées du réseau (troposphère commune) et non sur la veille des liaisons */
    const vp_reglages_adapt *adapt_haut;  /* non nul : il juge la hauteur à troposphère commune */
    const vp_reglages_commune *commune;   /* réglages de la hauteur à troposphère commune (nul : par défaut) */
    double adapt_garde_plan_m, adapt_garde_haut_m; /* garde absolue laissée à la veille des liaisons pour une base dont le bruit
                                           * est mesuré (0 : ses seuils livrés restent) */
    bool adapt_sans_effet;                /* les bases signalées sont comptées et écrites au journal, mais pas écartées */
    /* Voie vbs+, scène qui porte GLONASS : le cœur réseau du dépôt ne traite pas GLONASS ; le VBS+ sert ses satellites
     * depuis la base d'ancrage, sans correction de réseau, jusqu'à cette distance (0 : VP_GLONASS_ANCRE_KM ; négatif :
     * jamais, GLONASS n'est alors servi qu'en proximité et en repli sur une base). */
    double glonass_ancre_km;
    FILE *par_rover; /* à la fin du passage : les compteurs de chaque rover et de chaque voie, pour les deux rovers d'évaluation
                      * (CSV ; le tableau rendu, lui, range par tranche de distance et mêle les rovers d'une même tranche) */
    FILE *fausses;  /* une ligne CSV par époque fixée fausse, pour les deux rovers d'évaluation et toutes les voies :
                     * de quoi compter les fausses fixations par épisodes et les lister */
    bool sans_rover1; /* le premier rover n'est pas joué (mise au point du second : bien plus rapide) */
    /* Premier rover, profil qui porte BeiDou : constellations dont il cherche les entiers (masque VP_SYS_* ; 0 :
     * VP_ROVER1_ENTIERS). Une constellation absente du masque reste mesurée, ses ambiguïtés restent flottantes. */
    unsigned rover1_entiers;
    FILE *erreurs1; /* premier rover : une ligne CSV par époque, rover et voie (toutes les voies, pas seulement vbs+) */
    bool erreurs_base_seule; /* erreurs1 et erreurs2 : la voie « base seule » uniquement (fichiers quatre fois plus petits) */
    const vp_rover2_reglages *rover2;
    FILE *erreurs; /* une ligne CSV par époque et par rover : solution de la voie vbs+ (fixée ou non, erreurs en plan et en hauteur) */
    FILE *sonde; /* une ligne CSV par époque, rover et voie servie en station virtuelle (scène avec sondes) */
    /* Détecteur d'interférences et de leurres (vp_brouillage), éteint par défaut. `brouillage` (nul : éteint) : un
     * détecteur par récepteur de la scène, bases 0 à 6 puis rovers, créés par l'appelant (et déjà mis en route s'il le
     * veut) ; une case nulle : ce récepteur n'est pas surveillé. Une base que son détecteur ne dit pas saine se tait
     * pour la voie vbs+, comme une base écartée par la veille ; les autres voies ne sont pas protégées. L'état d'un
     * rover n'a pas d'effet ici : c'est au rover de ne pas afficher une position fixée. `brouillage_etats`
     * (facultatif) : une ligne CSV par époque notée et par récepteur qui n'est pas sain, et une par base que la
     * veille tient écartée (rôle « veille » : c'est l'indicateur de cohérence entre bases). */
    vp_brouillage *const *brouillage;
    FILE *brouillage_etats;
    FILE *sonde_reelle; /* erreur de la correction vue par un rover dont la position est connue (scène réelle comme simulée) : une ligne
                         * CSV par époque notée, rover, voie, satellite et bande. La phase reçue et la phase du rover, chacune moins sa
                         * distance calculée, différenciées entre elles puis par rapport au satellite le plus haut, doivent retomber
                         * sur un nombre entier de cycles : la part fractionnaire est l'erreur de la correction (et le multitrajet du
                         * rover), à un cycle près. La part entière est écrite aussi : si elle change sans saut annoncé, un saut de
                         * cycle est passé dans la correction. */
} vp_options_jeu;
/* Réglages livrés de la voie vbs+ : garde de courbure (partie 2), niveau commun des ambiguïtés et repli sur
 * le plan des bases restantes (étape 3, partie 1), sortie par les trames RTCM (étape 4 : le rover ne reçoit que
 * ce que le lecteur relit des octets émis ; résultats § 8). À écrire dans un initialiseur de vp_options_jeu. */
/* Proximité en secours : quand ni le triangle ni le plan ne servent, la base qui parle la plus proche est
 * portée au point du rover si elle est à moins de cela. Mesuré : 5 km, aucune fausse fixation de plus ; 15 km,
 * 5 de plus dans un passage ; 50 km, 143 par atmosphère agitée (résultats § 5). */
#define VP_PROCHE_KM 5.0
/* Garde du plan des bases restantes : refusé si, avant tout retrait, le pire satellite s'écarte du plan de
 * plus que le seuil de courbure (8 cm). Mesuré sur un trou et un bord de réseau : 2 à 3 cm pour le pire
 * satellite par temps calme, 19 à 28 cm par atmosphère agitée (résultats § 6).
 * Second critère : le satellite médian à plus de VP_PLAN_MEDIAN_M. À l'intérieur du réseau (trou, base
 * manquante) : mesuré, non retenu, il ne retire aucune fausse fixation et coûte 25 points d'époques fixées
 * sur un front (option `plan_median_m`). Hors du réseau (extrapolation) : retenu (`bord_median_m`), un
 * passage y gagnait 3 fausses fixations sans lui. */
#define VP_PLAN_MEDIAN_M 0.02
/* Troisième régime (étape 3, partie 3 ; résultats § 6).
 * - Le plan des bases restantes garde sa limite (ancre à moins de VP_PLAN_PORTEE_KM) et reçoit une garde
 *   (pire satellite à plus de 8 cm du plan). Sans limite, il fixe plus de 80 % des époques à 50–100 km par temps calme, mais un
 *   passage du banc sur 99 y gagne 3 fausses fixations (écarts de hauteur de 10 à 13 cm, entiers justes) :
 *   option `plan_portee_km` négatif, non livrée.
 * - Une base seule à plus de VP_LOIN_KM n'est plus servie en phase : le code seul (mode dégradé, le rover ne
 *   peut pas fixer). Mesuré : dans un trou de réseau, la base seule à 50–75 km fixe 41 % des époques par
 *   temps calme, dont 67 fausses.
 * - Bord du réseau (rover hors de tout triangle) : plan des bases en extrapolation, avec trois contrôles :
 *   gain d'extrapolation au plus VP_BORD_GAIN_MAX (0,29 et 0,35 à 4 et 10 km hors d'un réseau de 30 km :
 *   gardés ; 0,44 à 19 km : refusé, il y restait 1 à 11 fausses fixations de plus par passage) ; courbure du
 *   champ ramenée au point au plus VP_BORD_COURBURE_M par satellite ; après un refus, pas de nouvel essai
 *   avant VP_BORD_RETOUR_S. S'y ajoute la garde du plan durcie (satellite médian à moins de VP_PLAN_MEDIAN_M). */
#define VP_LOIN_KM 50.0
#define VP_BORD_GAIN_MAX 0.40
#define VP_BORD_COURBURE_M 0.03
#define VP_BORD_RETOUR_S 600.0
#define VP_OPTIONS_LIVREES                                                                                              \
    .courbure_seuil_m = VP_COURBURE_SEUIL_M, .continuite = 2, .repli_plan = true, .proche_km = VP_PROCHE_KM,           \
    .bord_proche_km = VP_PROCHE_KM,                                                                                    \
    .loin_km = VP_LOIN_KM, .loin_mode = 2, .bord_plan = true,                                                          \
    .bord_courbure_m = VP_BORD_COURBURE_M, .bord_retour_s = VP_BORD_RETOUR_S, .bord_gain_max = VP_BORD_GAIN_MAX,           \
    .bord_median_m = VP_PLAN_MEDIAN_M, .rtcm = true
[[nodiscard]] int vp_jouer_avec(const vp_scene *s, vp_table *t, const vp_options_jeu *o);
[[nodiscard]] int vp_jouer(const vp_scene *s, vp_table *t, FILE *journal);

#endif
