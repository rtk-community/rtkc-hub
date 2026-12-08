/*
 * Contrôle croisé de plusieurs récepteurs branchés sur une même antenne (ligne de base nulle), à
 * partir de flux RTCM 3 enregistrés (2 à 4 fichiers).
 *
 * Rien n'est réécrit ici : le décodage (trames, MSM, éphémérides) est celui du moteur porté
 * (`ge_feeder`), la position autonome celle de `ge_spp_solve`, les sauts de cycle propres à chaque
 * récepteur ceux du contrôle qualité par signal du moteur (`ge_signal_qc`, celui du hub), et les
 * constats « même récepteur lu deux fois », « bande affaiblie » et « satellites manquants » ceux du
 * contrôle croisé du mode pro de la Station (`st_crosscheck`), joués sur des instantanés.
 *
 * Ce module ajoute ce qui n'existait pas : l'alignement des époques communes de plusieurs
 * fichiers, les simples et doubles différences entre récepteurs (code et phase, même signal,
 * effet de l'écart d'horloge entre récepteurs retiré), les sauts de cycle vus entre récepteurs, la
 * ligne de base estimée (code, et phase tant qu'elle reste sous le quart de longueur d'onde),
 * et un verdict chiffré contre des seuils lus dans un fichier (voir
 * docs/mesures/protocole-quatre-recepteurs.md).
 *
 * Entrées extérieures : les octets des fichiers (trames bornées à 1 023 octets de charge par le
 * moteur, époques en désordre écartées et comptées) et le fichier de seuils (lignes bornées, clés
 * connues seulement, valeurs finies dans un intervalle par clé).
 */
#ifndef CR_CONTROLE_H
#define CR_CONTROLE_H

#include <stddef.h>
#include <stdint.h>

#include "c_port/compat.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_time.h"

#define CR_MIN_RECEPTEURS 2
#define CR_MAX_RECEPTEURS 4
#define CR_MAX_PAIRES 6
#define CR_MAX_CLES 64
#define CR_MAX_EVENEMENTS 32
#define CR_NOM_MAX 64
#define CR_TEXTE_MAX 32
/* Fichier de seuils : au plus 64 lignes de 200 octets. */
#define CR_SEUILS_MAX_OCTETS 12800

/* ---- Réglages et seuils ------------------------------------------------------------------- */
typedef struct {
    /* Réglages de calcul. */
    double masque_deg;      /* élévation minimale des différences et des constats (°) */
    double saut_cycles;     /* résidu (en cycles) au-delà duquel une différence dans le temps est un saut */
    double ecart_max_s;     /* au-delà, deux époques communes ne sont pas comparées dans le temps */
    double intervalle_spp_s; /* une position autonome par récepteur toutes les N secondes */
    double instantane_s;    /* un instantané du contrôle croisé de la Station toutes les N secondes */
    double fenetre_qc_s;    /* fenêtre du contrôle qualité par signal */
    /* Seuils du verdict. */
    double epoques_min;       /* époques communes minimales pour conclure */
    double part_epoques_min;  /* part des époques d'un récepteur qui sont communes à tous */
    double part_satellites_min; /* part des satellites vus par les autres (mêmes systèmes) que le récepteur voit */
    double dd_code_rms_m;     /* doubles différences de code */
    double dd_phase_rms_m;    /* doubles différences de phase, partie non entière */
    double ligne_code_m;      /* norme de la ligne de base estimée en code */
    double ligne_phase_m;     /* norme de la ligne de base estimée en phase */
    double sauts_pour_mille_max; /* sauts entre récepteurs pour mille différences testées */
    double cn0_ecart_db;      /* écart moyen de C/N0 d'une bande entre deux récepteurs */
    double part_constats_max; /* part des instantanés où la Station ferait un constat */
    double annonce_ecart_m;   /* écart entre positions annoncées (1005/1006) */
    double spp_ecart_m;       /* écart entre positions autonomes médianes */
} cr_seuils;

/* Valeurs par défaut (celles du protocole). */
void cr_seuils_defaut(cr_seuils *s);
/* Lit un fichier de seuils (texte : « clé valeur » par ligne, « # » commente) par-dessus *s.
 * GC_OK ; GC_ERR_ARG (clé inconnue, valeur absente, illisible, non finie, hors de son intervalle,
 * ligne trop longue, trop de lignes) avec le numéro de ligne dans *ligne_err ; GC_ERR_NULL. */
[[nodiscard]] int cr_seuils_lire(const char *texte, size_t n, cr_seuils *s, size_t *ligne_err);

/* ---- Sources ------------------------------------------------------------------------------ */
/* Rend le nombre d'octets lus (0 : fin). */
typedef size_t (*cr_lire_fn)(void *ctx, uint8_t *tampon, size_t cap);
typedef struct {
    cr_lire_fn lire;
    void *ctx;
    const char *nom;
} cr_source;

/* ---- Résultats ---------------------------------------------------------------------------- */
typedef struct {
    char cle[8];
    uint64_t n;
    double s, s2, max_abs;
} cr_stat;

typedef struct {
    cr_stat v[CR_MAX_CLES];
    size_t n;
    uint64_t debord;
} cr_stats;

typedef struct {
    double t_s; /* secondes depuis la première époque commune */
    char sat[8], sig[4];
    double cycles;
} cr_evenement;

typedef struct {
    char nom[CR_NOM_MAX];
    uint64_t octets, trames, crc_faux, octets_ecartes, msm_rejetes, ephemerides, autres;
    uint64_t epoques, epoques_communes, hors_ordre;
    /* 1005/1006 */
    bool has_annonce, has_hauteur;
    uint16_t station_id;
    double annonce[3], hauteur_m;
    uint64_t n_annonces, changements_annonce;
    /* 1033 */
    bool has_materiel;
    char recepteur[CR_TEXTE_MAX], firmware[CR_TEXTE_MAX], antenne[CR_TEXTE_MAX];
    /* Satellites (époques communes, au-dessus du masque si l'élévation est connue). */
    double sats_somme, vus_des_autres, vus_aussi;
    uint64_t sats_systeme[8];
    /* Sauts annoncés par le récepteur (indicateur de verrouillage) et contrôle qualité du moteur. */
    uint64_t sauts_annonces, qc_sauts, qc_phases, qc_attendues, qc_observees;
    cr_stats multitrajet; /* carrés des RMS par fenêtre, par bande (« G1 ») */
    /* Position autonome. */
    double *spp;
    size_t n_spp, cap_spp;
    bool has_spp_mediane;
    double spp_mediane[3];
    /* Constats du contrôle croisé de la Station. */
    uint64_t constat_meme, constat_bande, constat_manquants;
} cr_recepteur;

typedef struct {
    size_t a, b;
    uint64_t epoques;
    double communs_somme;
    cr_stats cn0;      /* C/N0(b) − C/N0(a), par bande (« G1 ») */
    cr_stats dd_code;  /* m, par signal (« G1C ») */
    cr_stats dd_phase; /* m, partie non entière, par signal */
    uint64_t dd_code_ecartees;
    uint64_t tests_saut, sauts, sauts_horloge, sans_correction, avec_correction;
    cr_evenement evenements[CR_MAX_EVENEMENTS];
    size_t n_evenements;
    double horloge_max_s;
    /* Équations normales de la ligne de base B = position(b) − position(a), en ECEF. */
    double nc[9], uc[3], yyc;
    uint64_t obs_c;
    double np[9], up[3], yyp;
    uint64_t obs_p;
    /* Différences dans le temps : époque précédente. */
    void *prec;
    size_t n_prec, cap_prec;
    bool has_prec;
    ge_epoch t_prec;
    double dt_prec_s;
} cr_paire;

typedef struct {
    size_t n;
    cr_recepteur r[CR_MAX_RECEPTEURS];
    size_t n_paires;
    cr_paire p[CR_MAX_PAIRES];
    uint64_t epoques_communes, instantanes;
    bool has_debut;
    ge_epoch debut, fin;
    bool has_reference; /* position approchée de l'antenne (annoncée, sinon autonome) */
    double reference[3];
} cr_resultat;

void cr_resultat_liberer(cr_resultat *r);

/* Analyse complète : lit les n sources jusqu'au bout. `date` : une époque à moins d'une
 * demi-semaine du début de l'enregistrement (lève l'ambiguïté de semaine des MSM).
 * GC_OK, GC_ERR_NULL, GC_ERR_ARG (n hors de [2, 4]), GC_ERR_NOMEM. */
[[nodiscard]] int cr_analyser(const cr_source *src, size_t n, ge_epoch date, const cr_seuils *s, cr_resultat *out);

/* ---- Verdict ------------------------------------------------------------------------------ */
typedef struct {
    char quoi[48];   /* nom du critère */
    char qui[160];   /* récepteur ou paire */
    double valeur, seuil;
    bool superieur;  /* vrai : la valeur doit rester au plus au seuil ; faux : au moins */
    bool requis;     /* faux : critère indicatif, non évalué s'il manque la donnée */
    bool evalue;     /* la valeur existe */
    bool ok;         /* tenu (un critère requis non évalué n'est pas tenu) */
} cr_critere;

typedef struct {
    cr_critere *c;
    size_t n, cap;
    bool conclu;   /* assez d'époques communes */
    bool conforme; /* tous les critères tenus */
} cr_verdict;

[[nodiscard]] int cr_conclure(const cr_resultat *r, const cr_seuils *s, cr_verdict *v);
void cr_verdict_liberer(cr_verdict *v);

/* Grandeurs dérivées. */
bool cr_ligne_code(const cr_paire *p, const double ref[3], double enu[3], double sigma[3]);
bool cr_ligne_phase(const cr_paire *p, const double ref[3], double enu[3], double sigma[3]);
double cr_stat_rms(const cr_stats *s);  /* toutes clés réunies ; NaN si vide */
double cr_stat_moyenne(const cr_stat *s);
double cr_stat_rms1(const cr_stat *s);

/* ---- Sorties ------------------------------------------------------------------------------ */
/* Texte et JSON (alloués, terminés par NUL, à libérer par free). GC_ERR_NOMEM. */
[[nodiscard]] int cr_texte(const cr_resultat *r, const cr_seuils *s, const cr_verdict *v, char **out);
[[nodiscard]] int cr_json(const cr_resultat *r, const cr_seuils *s, const cr_verdict *v, char **out);

/* ---- Fabrication de flux d'essai (simulateur du moteur) ----------------------------------- */
typedef struct {
    uint64_t graine;          /* bruit, biais et ambiguïtés propres au récepteur (≠ 0) */
    double horloge_s;         /* écart d'horloge du récepteur */
    double decalage_enu[3];   /* l'antenne vue par ce récepteur est déplacée de tant (m) */
    uint8_t bande_affaiblie;  /* 0 : aucune ; sinon chiffre de bande */
    double affaiblissement_db;
    uint16_t station_id;
} cr_fab_recepteur;

typedef struct {
    size_t r;
    gc_sat sat;
    double t_s;
    int64_t cycles;
} cr_fab_saut;

typedef struct {
    ge_epoch debut;
    double duree_s, intervalle_s;
    uint64_t graine_monde;
    size_t n;
    cr_fab_recepteur r[CR_MAX_RECEPTEURS];
    cr_fab_saut sauts[8];
    size_t n_sauts;
    bool glonass; /* ajoute GLONASS (1020 et MSM7) */
} cr_fab_config;

void cr_fab_config_defaut(cr_fab_config *c, size_t n);

typedef struct {
    uint8_t *b;
    size_t n, cap;
} cr_octets;

/* Un flux RTCM (1005, 1033, éphémérides, MSM7) par récepteur. GC_OK, GC_ERR_ARG, GC_ERR_NOMEM. */
[[nodiscard]] int cr_fabriquer(const cr_fab_config *c, cr_octets out[CR_MAX_RECEPTEURS]);
void cr_octets_liberer(cr_octets *o);

/* Source sur un tampon en mémoire (essais, fuzz) : `pas` octets au plus par lecture. */
typedef struct {
    const uint8_t *b;
    size_t n, pos, pas;
} cr_memoire;
size_t cr_lire_memoire(void *ctx, uint8_t *tampon, size_t cap);

#endif
