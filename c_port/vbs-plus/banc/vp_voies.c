#define _POSIX_C_SOURCE 200809L
#include "vp_voies.h"
#include "vp_reel.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_baseline.h"
#include "gnss_engine/ge_bases.h"
#include "gnss_engine/ge_netrtk.h"
#include "gnss_engine/ge_network.h"
#include "gnss_vrs/gv_geometrie.h"
#include "gnss_vrs/gv_pavage.h"
#include "gnss_vrs/gv_synthese.h"
#include "gnss_vrs/gv_tuiles.h"
#include "ppp_rtk/pr_etat.h"
#include "ppp_rtk/pr_message.h"
#include "vbs_plus/vp_champ.h"
#include "vbs_plus/vp_fabrique.h"
#include "vbs_plus/vp_flux.h"
#include "vbs_plus/vp_hauteur.h"
#include "vbs_plus/vp_sortie.h"
#include "vbs_plus/vp_telemetrie.h"
#include "vbs_plus/vp_tropo.h"

#define ROB_LIENS 24
#define ROB_HIST 640      /* 3 fenêtres de 150 s à 1 Hz, et une marge */
#define ROB_FENETRE_S 150.0 /* maintien de ge_bases */
#define ROB_TOL_M 0.03    /* une liaison qui s'écarte de plus de 3 cm (ou 30 %) de l'estimation est écartée */
#define ROB_REFUS_M 0.02  /* position refusée si les liaisons gardées s'écartent encore de plus de 2 cm */

const char *const VP_VOIES[VP_N_VOIES] = {"base", "vrs", "vbs", "vbs+"};

/* Ce que reçoit le rover à une époque : des mesures et la position annoncée de leur station. */
typedef struct {
    const ge_epoch_obs *obs; /* nullptr : rien reçu */
    double pos[3];
    bool repartir;           /* le service demande au rover de repartir de zéro (drapeaux de saut partout) */
    int base;                /* voie vbs+ : base réelle servie telle quelle ; -1 : station virtuelle au point du rover */
    vp_tele_service service; /* voie vbs+ : ce que le service a fait (pour le journal des métriques) */
} correction;

/* État du rover d'une voie. */
typedef struct {
    bool has_ligne;
    ge_baseline ligne;
    double ref[3];
    bool avait_correction;
    bool depart_ouvert, depart_fixe;
    size_t depart_k0;
    /* Dernière époque : pour la sonde. */
    bool has_sol, fixe;
    double err[3];
    bool continu; /* station témoin : pas de départ à froid programmé */
} rover;

/* État du second rover d'une voie. */
typedef struct {
    vp_rover2 *r;
    bool has_ref, avait_correction, depart_ouvert, depart_fixe;
    size_t depart_k0;
    double ref[3];
} rover_b;

/* État du mode VRS pour un rover (règle des 3 s, repli, nouvel essai). */
typedef struct {
    ge_msm7_encoder enc;
    bool repli;
    double dernier_valide_s, prochain_essai_s;
    bool courbe; /* la courbure a dépassé le seuil : mode dégradé jusqu'à la moitié du seuil */
    /* Continuité (voie vbs+) : époque fabriquée et mise au niveau commun, session du rover. */
    ge_epoch_obs fab;
    bool has_fab;
    vp_session *session;
    ge_epoch_obs code; /* troisième régime : copie sans phase de la base seule */
    bool has_code;
    bool plan; /* servi par le plan des bases restantes à l'époque précédente */
    double bord_apres_s; /* bord du réseau : pas d'essai du plan avant cet instant */
    bool bord_median; /* bord du réseau : satellite médian trop loin du plan à l'essai précédent */
    bool plan_courbe; /* garde du plan : champ trop courbe à l'essai précédent */
    bool plan_voulu; /* le triangle du rover a perdu un sommet et n'a pas encore resservi : le plan reste l'appui voulu */
    bool ecartees[VP_N_BASES]; /* bases que la veille tenait écartées à l'époque précédente */
    bool rompre; /* une base vient d'être écartée pour une faute : la prochaine émission marque tout d'un saut */
    vp_motif motif; /* pourquoi le rover n'a pas la station virtuelle de son triangle, au dernier essai */
    size_t ancre_plan;
} etat_vrs;

typedef struct {
    const vp_scene *s;
    FILE *journal;
    double reperes[VP_N_BASES][3];
    double coords[2 * VP_N_BASES];
    ge_net_core core;
    bool has_core;
    ge_surveillance_bases *surv;
    gv_service_tuiles *tuiles;
    size_t n_rovers;
    double rover_pos[VP_MAX_ROVERS][3];
    ge_geodetic rover_geo[VP_MAX_ROVERS];
    double rover_est[VP_MAX_ROVERS], rover_nord[VP_MAX_ROVERS];
    size_t proches[VP_MAX_ROVERS][VP_N_BASES]; /* bases, de la plus proche à la plus lointaine */
    size_t tranche[VP_MAX_ROVERS];
    rover rovers[VP_MAX_ROVERS][VP_N_VOIES];
    rover_b rovers2[VP_MAX_ROVERS][VP_N_VOIES];
    vp_table *table2;
    FILE *erreurs2, *erreurs1, *fausses;
    vp_mesure *par_rover; /* 2 × VP_MAX_ROVERS × VP_N_VOIES compteurs, si demandés */
    uint64_t servis[VP_N_VOIES][4], servis_epoques[VP_N_VOIES]; /* satellites servis, par voie et par constellation (G, E, C, R) */
    double glonass_ancre_m; /* voie vbs+ : GLONASS servi depuis l'ancre jusqu'à cette distance (0 : pas servi hors proximité) */
    FILE *par_rover_f;
    bool erreurs_base_seule;
    FILE *cadence;
    bool cad_ouvert;
    size_t cad_k;
    clock_t cad_debut, cad_rovers, cad_hors; /* cad_hors : lecture des fichiers d'une tranche, qui n'est pas du service */
    bool sans_rover1;
    unsigned rover1_entiers;
    etat_vrs vrs[VP_MAX_ROVERS];
    bool has_vrs;
    /* Voie VBS+ : veille, mesures propres, seconde instance du cœur réseau. */
    FILE *diag, *sonde, *erreurs, *sonde_reelle;
    bool courbure;
    double courbure_seuil_m;
    bool refixer;
    double refixer_el;
    uint64_t refixations;
    /* Liaisons de surveillance ajoutées (noms empruntés par les cœurs). */
    size_t pas_reference;
    bool sans_rovers;
    ge_name_pair paires_surv[3];
    size_t n_paires_surv;
    /* Vote : à chaque époque, combien de liaisons d'une base voient un même saut (règle de
     * ge_bases, comptée au lieu d'exigée de toutes). */
    ge_surveillance_bases *surv_vote;
    uint64_t vote_faux[VP_N_BASES + 1]; /* (base, époque) hors saut où au moins k liaisons sont d'accord */
    size_t vote_saut_accord, vote_saut_presentes; /* à l'époque du saut, pour la base visée */
    /* Règle robuste (à la place de l'unanimité), sur les mêmes variations que ge_bases : niveaux
     * des liaisons comme dans ge_bases, puis moindres carrés et test local sur les liaisons. */
    struct {
        size_t a, b;
        bool used;
        uint64_t seg;
        double niveau[3];
        struct {
            double t;
            uint64_t seg;
            double niveau[3];
        } hist[ROB_HIST];
        size_t h0, nh;
    } rob_liens[ROB_LIENS];
    struct {
        bool suspecte, ecartee;
        double t0;
    } rob_bases[VP_N_BASES];
    /* Règle combinée : différence temporelle de la base seule, puis ajustement du réseau. */
    struct {
        bool suspecte, ecartee, attend_t0;
        double t0, td[3];
    } comb_bases[VP_N_BASES];
    bool veille_au_pas;      /* surveillance seule : la veille ne voit que les époques de référence */
    /* Géométrie des satellites sur lesquels ge_bases lit la variation d'une liaison : ceux que
     * le cœur réseau corrige à cette époque et à la précédente. */
    gc_sat geo_prec[ROB_LIENS][48];
    size_t geo_n_prec[ROB_LIENS];
    uint64_t geo_mauvaises; /* variations écartées par le contrôle de géométrie */
    /* Différence temporelle de chaque base seule : moyenne et dispersion du déplacement d'une
     * époque, plus grands cumuls sur 60 s et 300 s (bases immobiles : c'est du bruit). */
    double td_somme[VP_N_BASES][3], td_carre[VP_N_BASES][3], td_cumul60[VP_N_BASES], td_cumul300[VP_N_BASES];
    uint64_t td_n[VP_N_BASES], td_pas[VP_N_BASES];
    bool has_lien_inverse;
    size_t lien_inverse[2];  /* liaison qui lit le saut à l'envers, à l'époque du saut */
    uint64_t degrade_epoques;
    /* Continuité de phase. */
    int continuite;
    double alterner_s;
    bool repli_plan, niveau_garder;
    double proche_m, proche_toujours_m, bord_proche_m, masque_moyen_rad, loin_m;
    int loin_mode;
    bool bord_plan;
    /* Septième piste. */
    bool altitude, krigeage, krigeage_partout;
    double krigeage_expo;
    bool has_pente;
    double pente, pente_min, pente_max, pente_somme;
    uint64_t pente_n, pente_refus, pente_vues, kriges_epoques;
    uint64_t loin_epoques, bord_epoques;
    uint64_t masques;
    uint64_t proche_epoques, pont_epoques;
    bool repli_immediat;
    double pont_m;
    double plan_ecart_sat_m, plan_portee_m, plan_courbe_m, plan_median_m, bord_courbure_m, bord_retour_s, bord_median_m, plan_courbes_somme, bord_gain_max, bord_gain_vu;
    uint64_t plan_refus_loin;
    uint64_t plan_hors_portee;
    vp_niveau *niveau;
    uint64_t em_changements, em_signaux, em_sauts, em_sauts_au_changement, em_retires, plan_epoques, plan_refus;
    double plan_ecart_max_m, plan_brut_max_m, plan_brut_somme_m, plan_median_somme_m, plan_ecartes_somme;
    uint64_t plan_n;
    uint64_t em_malsains;
    uint64_t em_ruptures, em_recalages, plan_refus_bases, plan_refus_sats, plan_refus_courbe, plan_sans;
    double em_recalage_max_m;
    double gain_courbure[VP_MAX_ROVERS]; /* gain de bruit de la mesure de courbure, par rover (géométrie) */
    double haut_commun_max[VP_N_BASES]; /* plus grande variation de l'écart troposphérique de la base (médiane de ses liaisons) */
    /* Garde du témoin : la station témoin (dernier rover) reçoit sa station virtuelle VBS+ et
     * vérifie sa position connue ; une zone retirée repasse ses rovers sur la base la plus proche. */
    bool has_temoin, temoin_sans_garde, temoin_coupe, temoin_par_base;
    double temoin_portee_m;
    rover temoin_rov[VP_N_BASES];       /* une ligne de base par base jugée */
    gv_garde *garde_bases;
    bool temoin_ecartee[VP_N_BASES];     /* bases que la station témoin tient pour fausses */
    /* Détecteur d'interférences et de leurres : un par récepteur (bases puis rovers), fournis par l'appelant. */
    vp_brouillage *const *br;
    FILE *br_etats;
    bool br_ecartee[VP_N_BASES];         /* bases que leur détecteur ne dit pas saines */
    uint64_t br_epoques[VP_N_BASES + VP_MAX_ROVERS], br_episodes[VP_N_BASES + VP_MAX_ROVERS]; /* époques notées non saines, entrées */
    bool br_etait[VP_N_BASES + VP_MAX_ROVERS];
    const ge_epoch_obs *propres_temoin[VP_N_BASES]; /* mesures propres de chaque base, avant ce retrait */
    uint64_t temoin_bases_retraits, temoin_bases_fixes[VP_N_BASES], temoin_bases_fausses[VP_N_BASES];
    size_t temoin;
    gv_garde *garde;
    uint64_t temoin_epoques, temoin_fixes, temoin_fausses, temoin_retraits;
    ge_truth_stats verite[2]; /* entiers du réseau contre la vérité : cœur de référence, cœur VBS+ */ /* époques-rover passées en mode dégradé pour courbure */
    vp_veille *veille;
    ge_net_core core_plus;
    bool has_core_plus;
    const ge_epoch_obs *propres[VP_N_BASES];
    etat_vrs plus[VP_MAX_ROVERS];
    /* Sortie (étape 4) : la voie vbs+ passe par les trames RTCM ; le rover reçoit ce que le lecteur en relit. */
    bool rtcm;
    vp_sortie *sorties[VP_MAX_ROVERS];
    vp_flux *flux[VP_MAX_ROVERS];
    ge_epoch_obs lue[VP_MAX_ROVERS];
    bool has_lue[VP_MAX_ROVERS];
    uint8_t *tampon;
    /* PPP-RTK : état du réseau à chaque époque, station virtuelle d'état, taille du flux d'état. */
    int etat_mode;
    bool etat_malgre_garde;
    double etat_mediane_m; /* station d'état refusée si l'incertitude ionosphérique médiane de ses satellites dépasse cela (0 : sans) */
    pr_reglages_etat etat_r;
    pr_reglages_modele etat_rm;
    pr_etat *etat;
    bool has_etat, has_etat_pivot;
    size_t etat_pivot;
    pr_diffusion *etat_diffusion;
    uint64_t etat_estimes, etat_sans, etat_epoques, etat_refus, etat_incertains, etat_octets, etat_rejets;
    double etat_sigma_somme, etat_sigma_max, etat_hors_max_km;
    /* Veille de la hauteur des bases par le mode commun du réseau. */
    vp_hauteur *hauteur;
    /* Veille à seuils adaptatifs : sur le déplacement de la veille (adapt) et sur la hauteur à troposphère commune
     * (adapt_haut). `adapt_ecartee` : base signalée par l'un des deux, écartée comme par la veille. */
    vp_adapt *adapt, *adapt_haut;
    vp_commune *commune;
    bool adapt_ecartee[VP_N_BASES], adapt_par[2][VP_N_BASES];
    bool adapt_sans_effet, adapt_reseau;
    double adapt_garde_plan_m, adapt_garde_haut_m;
    ge_geodetic commune_geo[VP_N_BASES];
    FILE *deplacements;
    uint64_t adapt_signalees[2], adapt_revenues[2];
    double hauteur_max[VP_N_BASES]; /* plus grand écart d'une base tant qu'elle n'est pas écartée */
    uint64_t hauteur_ecartees;
    /* Niveau de protection du rover (voie vbs+) : réglages, confrontation à l'erreur vraie par rover, journal par époque. */
    const ri_reglages *protection;
    ri_bilan protection_bilan[VP_MAX_ROVERS];
    FILE *integrite;
    vp_tele_service service_plus[VP_MAX_ROVERS]; /* dernier service de la voie vbs+ */
    /* Journal des métriques et fichier d'état (contrat 22). */
    vp_telemetrie *tele;
    size_t tele_rover[VP_MAX_ROVERS];
    const char *etat_chemin;
    vp_cause cause_ecart[VP_N_BASES];
    double dep_plan_max[VP_N_BASES], dep_haut_max[VP_N_BASES], dep_anticipe_max[VP_N_BASES]; /* tant que la base n'est pas écartée */
} banc;

/* Base hors service pour la voie vbs+ : écartée par la veille, jugée fausse par la station témoin, ou que son
 * détecteur d'interférences ne dit pas saine. */
static bool ecartee_plus(const banc *b, size_t q)
{
    return vp_veille_ecartee(b->veille, q) || b->temoin_ecartee[q] || vp_hauteur_ecartee(b->hauteur, q) || b->adapt_ecartee[q] || b->br_ecartee[q];
}

/* Indicateur B du protocole brouillage (cohérence entre bases) : c'est la veille livrée. Ses bases écartées sont
 * écrites dans le même fichier d'états, sous le rôle « veille ». */
static void brouillage_etats_veille(const banc *b, size_t k)
{
    if (!b->br_etats || k < b->s->chauffe) return;
    for (size_t q = 0; q < VP_N_BASES; q++)
        if (vp_veille_ecartee(b->veille, q)) fprintf(b->br_etats, "%zu,veille,%zu,1,base écartée\n", k - b->s->chauffe, q);
}

/* Détecteur d'interférences et de leurres : chaque récepteur de la scène est lu par le sien, sur ses mesures brutes.
 * Une base qui n'est pas saine se tait pour la voie vbs+ dès cette époque. */
static int brouillage_epoque(banc *b, size_t k, ge_epoch te, const ge_epoch_obs *const *bases, FILE *journal)
{
    const vp_scene *s = b->s;
    for (size_t q = 0; q < VP_N_BASES + b->n_rovers; q++) {
        if (!b->br[q]) continue;
        const ge_epoch_obs *obs = q < VP_N_BASES ? bases[q] : &s->run.receivers[q].obs[k - s->k0];
        vp_br_sortie e;
        int rc = vp_brouillage_epoque(b->br[q], te, obs, &s->run.nav, &e);
        if (rc != GC_OK) return rc;
        bool mal = e.etat != VP_BR_SAIN;
        if (q < VP_N_BASES) b->br_ecartee[q] = mal;
        if (k >= s->chauffe && mal) {
            b->br_epoques[q]++;
            if (!b->br_etait[q]) b->br_episodes[q]++;
            if (b->br_etats)
                fprintf(b->br_etats, "%zu,%s,%zu,%d,%s\n", k - s->chauffe, q < VP_N_BASES ? "base" : "rover", q < VP_N_BASES ? q : q - VP_N_BASES, (int)e.etat, VP_BR_CAUSES[e.cause]);
        }
        if (journal && k >= s->chauffe && mal != b->br_etait[q]) {
            if (mal)
                fprintf(journal, "  %6.0f s : %s %zu : mesures %s (%s)\n", (double)k - (double)s->chauffe, q < VP_N_BASES ? "base" : "rover", q < VP_N_BASES ? q : q - VP_N_BASES,
                        e.etat == VP_BR_DEGRADE ? "dégradées" : "incohérentes", VP_BR_CAUSES[e.cause]);
            else
                fprintf(journal, "  %6.0f s : %s %zu : mesures de nouveau saines\n", (double)k - (double)s->chauffe, q < VP_N_BASES ? "base" : "rover", q < VP_N_BASES ? q : q - VP_N_BASES);
        }
        b->br_etait[q] = mal;
    }
    return GC_OK;
}

static double distance(const double a[3], const double b[3])
{
    return sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

/* ---- Rover d'évaluation ------------------------------------------------------------------ */

/* Compteurs d'un rover et d'une voie pour un rover d'évaluation (1 ou 2), tenus à côté de ceux du tableau par
 * tranche de distance (les mêmes notes, rangées par rover). Nul si personne ne les a demandés. */
static vp_mesure *par_rover(const banc *b, int evaluateur, size_t ir, size_t voie)
{
    if (!b->par_rover || evaluateur < 1 || evaluateur > 2 || ir >= VP_MAX_ROVERS || voie >= VP_N_VOIES) return nullptr;
    return &b->par_rover[((size_t)(evaluateur - 1) * VP_MAX_ROVERS + ir) * VP_N_VOIES + voie];
}

static void fermer_depart(rover *r, vp_mesure *m, vp_mesure *mr, size_t k)
{
    if (!r->depart_ouvert) return;
    (void)k;
    if (!r->depart_fixe) {
        vp_noter_depart(m, false, 0.0);
        if (mr) vp_noter_depart(mr, false, 0.0);
    }
    r->depart_ouvert = false;
}

static void oublier_ligne(rover *r)
{
    if (r->has_ligne) ge_baseline_free(&r->ligne);
    r->has_ligne = false;
}

/* `profil` : constellations du rover (masque VP_SYS_…). Le rover du dépôt suit par défaut le GPS et Galileo ; BeiDou
 * et GLONASS s'ajoutent à sa liste (il fixe les entiers de BeiDou, jamais ceux de GLONASS). Rien d'autre n'est
 * changé à ses réglages. */
[[nodiscard]] static int nouvelle_ligne(rover *r, const double ref[3], unsigned profil, unsigned entiers)
{
    ge_baseline_config cfg;
    ge_baseline_config_default(&cfg);
    cfg.ppp.mode = (ge_pos_mode){.kind = GE_POS_KINEMATIC, .q = VP_ROVER_Q};
    if (profil & VP_SYS_C) cfg.ppp.systems[cfg.ppp.n_systems++] = GC_BEIDOU;
    if (profil & VP_SYS_R) cfg.ppp.systems[cfg.ppp.n_systems++] = GC_GLONASS;
    /* Réglages du post-traitement à 1 Hz (ppk.rs) : arc d'au moins 10 s, variance d'un cycle². */
    if (cfg.ppp.has_ar) {
        cfg.ppp.ar.min_arc_epochs = 10;
        cfg.ppp.ar.max_var_cycles2 = 1.0;
        /* Profil à BeiDou : constellations dont les entiers sont cherchés (VP_ROVER1_ENTIERS par défaut : BeiDou est
         * mesuré, ses ambiguïtés restent flottantes). Une constellation sans lettre (QZSS) garde le défaut de la
         * bibliothèque. Un profil sans BeiDou n'est pas touché : il reste celui d'avant, à l'identique. */
        if (profil & VP_SYS_C) {
            unsigned masque = entiers ? entiers : VP_ROVER1_ENTIERS;
            size_t n = 0;
            for (size_t i = 0; i < cfg.ppp.ar.n_systems; i++) {
                unsigned bit = vp_sys_bit(cfg.ppp.ar.systems[i]);
                if (bit == 0 || (bit & masque)) cfg.ppp.ar.systems[n++] = cfg.ppp.ar.systems[i];
            }
            cfg.ppp.ar.n_systems = n;
        }
    }
    int rc = ge_baseline_new(&r->ligne, &cfg, ref);
    if (rc != GC_OK) return rc;
    r->has_ligne = true;
    memcpy(r->ref, ref, sizeof r->ref);
    return GC_OK;
}

/* Sonde réelle : voir `sonde_reelle` de vp_options_jeu. */
static void sonder_correction(const banc *b, size_t ir, size_t voie, const correction *c, size_t k)
{
    const vp_scene *s = b->s;
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + ir];
    const ge_epoch_obs *er = &rr->obs[k - b->s->k0];
    ge_epoch t = rr->truth[k - b->s->k0].t;
    static const struct {
        gc_constellation sys;
        uint8_t bande;
    } voies[6] = {{GC_GPS, 1}, {GC_GPS, 2}, {GC_GPS, 5}, {GC_GALILEO, 1}, {GC_GALILEO, 5}, {GC_GALILEO, 7}};
    for (size_t v = 0; v < 6; v++) {
        double sd[64], el[64], lambda = 0.0;
        bool saut[64];
        gc_sat sat[64];
        size_t n = 0, ref = SIZE_MAX;
        for (size_t i = 0; i < er->n_sats && n < 64; i++) {
            const ge_sat_obs *sr = &er->sats[i];
            if (sr->sat.sys != voies[v].sys) continue;
            const ge_sat_obs *sc = ge_epoch_obs_sat(c->obs, sr->sat);
            if (!sc) continue;
            const ge_obs_signal *xr = nullptr, *xc = nullptr;
            for (size_t q = 0; q < sr->n_signals; q++)
                if (sr->signals[q].sig.band == voies[v].bande) xr = &sr->signals[q];
            for (size_t q = 0; q < sc->n_signals; q++)
                if (sc->signals[q].sig.band == voies[v].bande) xc = &sc->signals[q];
            double a, d, e;
            if (!xr || !xc || gc_wavelength(sr->sat.sys, voies[v].bande, false, 0, &lambda) != GC_OK) continue;
            if (!vp_reel_reste_phase(&s->run.nav, rr->truth[k - b->s->k0].pos, t, sr, xr, &a, &e) || !vp_reel_reste_phase(&s->run.nav, c->pos, t, sc, xc, &d, nullptr)) continue;
            sd[n] = (a - d) / lambda;
            saut[n] = xc->slip || (xc->has_lock && xc->lock_ms == 0) || xr->slip;
            el[n] = e;
            sat[n] = sr->sat;
            if (ref == SIZE_MAX || e > el[ref]) ref = n;
            n++;
        }
        for (size_t i = 0; i < n; i++) {
            if (i == ref) continue;
            double f = sd[i] - sd[ref], entier = round(f);
            f -= entier;
            char nom[8], nom_ref[8];
            gc_sat_format(sat[i], nom, sizeof nom);
            gc_sat_format(sat[ref], nom_ref, sizeof nom_ref);
            /* `entier` : la part entière de l'écart (elle ne doit changer d'une époque à l'autre que si un saut est
             * annoncé, sur ce satellite ou sur celui de référence) ; `saut` : un saut est annoncé à cette époque. */
            fprintf(b->sonde_reelle, "%zu,%zu,%s,%s,%u,%.1f,%.3f,%.4f,%.0f,%d,%s\n", k - s->chauffe, ir, VP_VOIES[voie], nom, (unsigned)voies[v].bande,
                    el[i] * 180.0 / 3.14159265358979323846, f, f * lambda, entier, saut[i] || saut[ref] ? 1 : 0, nom_ref);
        }
    }
}

/* Une époque fixée fausse (au-delà de 5 cm en plan ou de 10 cm en hauteur) : une ligne dans le fichier des fausses
 * fixations. `evaluateur` : 1 (rover du dépôt) ou 2 (second rover). */
static void noter_fausse(const banc *b, int evaluateur, size_t t_s, size_t ir, int voie, const double enu[3], double ratio, size_t n_sat)
{
    if (!b->fausses) return;
    double h = hypot(enu[0], enu[1]), v = fabs(enu[2]);
    if (h <= VP_FAUSSE_PLAN_M && v <= VP_FAUSSE_HAUT_M) return;
    fprintf(b->fausses, "%d,%zu,%zu,%zu,%s,%.4f,%.4f,%.4f,%.2f,%zu\n", evaluateur, t_s, ir, b->tranche[ir], VP_VOIES[voie], enu[0], enu[1], enu[2], ratio, n_sat);
}

/* Une époque du second rover : mêmes corrections, mêmes départs à froid, même vérité, ses propres compteurs. */
[[nodiscard]] static int rover2_epoque(banc *b, size_t ir, size_t voie, const correction *c, size_t k)
{
    const vp_scene *s = b->s;
    rover_b *r = &b->rovers2[ir][voie];
    if (!b->table2 || !r->r || k < s->chauffe) return GC_OK;
    vp_mesure *m = &b->table2->m[s->reglages.scenario][voie][b->tranche[ir]];
    vp_mesure *mr = par_rover(b, 2, ir, voie);
    size_t depuis = k - s->chauffe;
    if (depuis % VP_DEPART_S == 0) {
        if (r->depart_ouvert && !r->depart_fixe) {
            vp_noter_depart(m, false, 0.0);
            if (mr) vp_noter_depart(mr, false, 0.0);
        }
        vp_rover2_oublier(r->r);
        r->has_ref = false;
        r->depart_ouvert = true;
        r->depart_fixe = false;
        r->depart_k0 = k;
    }
    if (!c->obs) {
        vp_noter_sans_correction(m, r->avait_correction);
        if (mr) vp_noter_sans_correction(mr, r->avait_correction);
        r->avait_correction = false;
        return GC_OK;
    }
    r->avait_correction = true;
    if (r->has_ref && (c->repartir || distance(r->ref, c->pos) > 0.01)) {
        /* Nouvelle station de référence, ou nouveau départ demandé par le service : le rover repart de zéro. */
        vp_rover2_oublier(r->r);
        m->bascules++;
        if (mr) mr->bascules++;
    }
    memcpy(r->ref, c->pos, sizeof r->ref);
    r->has_ref = true;
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + ir];
    vp_rover2_solution sol;
    int rc = vp_rover2_epoque(r->r, c->obs, c->pos, &rr->obs[k - b->s->k0], &s->run.nav, rr->truth[k - b->s->k0].t, &sol);
    if (rc != GC_OK) return rc;
    if (!sol.has_pos) {
        vp_noter_sans_solution(m);
        if (mr) vp_noter_sans_solution(mr);
        if (b->erreurs2 && (!b->erreurs_base_seule || voie == VP_VOIE_BASE)) fprintf(b->erreurs2, "%zu,%zu,%s,0,0,0,,,,,,%zu,%zu\n", depuis, ir, VP_VOIES[voie], sol.n_sat, sol.n_amb);
        return GC_OK;
    }
    double d[3], enu[3];
    for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k - b->s->k0].pos[z];
    ge_geodetic_to_enu(&b->rover_geo[ir], d, enu);
    vp_noter_solution(m, sol.fixe, enu, sol.sigma_enu);
    if (mr) vp_noter_solution(mr, sol.fixe, enu, sol.sigma_enu);
    if (sol.fixe) noter_fausse(b, 2, depuis, ir, voie, enu, sol.ratio, sol.n_sat);
    if (sol.fixe && r->depart_ouvert && !r->depart_fixe) {
        r->depart_fixe = true;
        vp_noter_depart(m, true, (double)(k - r->depart_k0));
        if (mr) vp_noter_depart(mr, true, (double)(k - r->depart_k0));
    }
    if (b->erreurs2 && (!b->erreurs_base_seule || voie == VP_VOIE_BASE))
        fprintf(b->erreurs2, "%zu,%zu,%s,1,%d,%d,%.4f,%.4f,%.4f,%.2f,%.5f,%zu,%zu\n", depuis, ir, VP_VOIES[voie], sol.fixe ? 1 : 0, sol.tenue ? 1 : 0, enu[0], enu[1], enu[2],
                sol.ratio, sol.succes, sol.n_sat, sol.n_amb);
    return GC_OK;
}

/* Une époque du rover. `note` : l'époque est dans la fenêtre notée. */
[[nodiscard]] static int rover_epoque_calcul(banc *b, size_t ir, size_t voie, const correction *c, size_t k, vp_mesure *m)
{
    const vp_scene *s = b->s;
    rover *r = &b->rovers[ir][voie];
    vp_mesure *mr = par_rover(b, 1, ir, voie);
    r->has_sol = false;
    if (k < s->chauffe) return GC_OK;
    if (c->obs && voie < VP_N_VOIES) {
        /* Ce que la voie sert, par constellation (pour le journal). */
        b->servis_epoques[voie]++;
        for (size_t i = 0; i < c->obs->n_sats; i++) {
            unsigned bit = vp_sys_bit(c->obs->sats[i].sat.sys);
            if (bit) b->servis[voie][bit == VP_SYS_G ? 0 : bit == VP_SYS_E ? 1 : bit == VP_SYS_C ? 2 : 3]++;
        }
    }
    if (b->table2 && !(b->has_temoin && ir == b->temoin)) {
        int r2 = rover2_epoque(b, ir, voie, c, k);
        if (r2 != GC_OK) return r2;
    }
    if (b->sans_rover1) return GC_OK;
    size_t depuis = k - s->chauffe;
    if (r->continu ? depuis == 0 : depuis % VP_DEPART_S == 0) {
        /* Départ à froid programmé. */
        fermer_depart(r, m, mr, k);
        oublier_ligne(r);
        r->depart_ouvert = true;
        r->depart_fixe = false;
        r->depart_k0 = k;
    }
    if (!c->obs) {
        vp_noter_sans_correction(m, r->avait_correction);
        if (mr) vp_noter_sans_correction(mr, r->avait_correction);
        r->avait_correction = false;
        return GC_OK;
    }
    r->avait_correction = true;
    if (r->has_ligne && c->repartir) {
        /* Tous les signaux portent un drapeau de saut : le rover oublie ses entiers. */
        oublier_ligne(r);
        m->bascules++;
        if (mr) mr->bascules++;
    }
    if (r->has_ligne && distance(r->ref, c->pos) > 0.01) {
        /* Nouvelle station de référence : le rover repart de zéro. */
        oublier_ligne(r);
        m->bascules++;
        if (mr) mr->bascules++;
    }
    if (!r->has_ligne) {
        int rc = nouvelle_ligne(r, c->pos, b->s->reglages.profils[ir], b->rover1_entiers);
        if (rc != GC_OK) return rc;
    }
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + ir];
    if (b->sonde_reelle) sonder_correction(b, ir, voie, c, k);
    ge_ppp_solution sol;
    ge_ppp_error err;
    int rc = ge_baseline_process_pair(&r->ligne, c->obs, &rr->obs[k - b->s->k0], &s->run.nav, &sol, &err);
    if (rc == GC_ERR_DOMAIN) {
        vp_noter_sans_solution(m);
        if (mr) vp_noter_sans_solution(mr);
        return GC_OK;
    }
    if (rc != GC_OK) return rc;
    double d[3], enu[3];
    for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k - b->s->k0].pos[z];
    ge_geodetic_to_enu(&b->rover_geo[ir], d, enu);
    vp_noter_solution(m, sol.fixed, enu, sol.sigma_enu);
    if (mr) vp_noter_solution(mr, sol.fixed, enu, sol.sigma_enu);
    if (sol.fixed) noter_fausse(b, 1, k - s->chauffe, ir, voie, enu, sol.ratio, sol.n_sat);
    if (b->erreurs1 && (!b->erreurs_base_seule || voie == VP_VOIE_BASE))
        fprintf(b->erreurs1, "%zu,%zu,%s,1,%d,0,%.4f,%.4f,%.4f,%.2f,%.5f,%zu,%zu\n", k - s->chauffe, ir, VP_VOIES[voie], sol.fixed ? 1 : 0, enu[0], enu[1], enu[2], sol.ratio,
                sol.has_ar ? sol.ar.success_rate : 0.0, sol.n_sat, sol.has_ar ? sol.ar.n_fixed : (size_t)0);
    if (b->protection && voie == VP_VOIE_PLUS) {
        /* Ce que le rover sait de sa solution (pour le niveau de protection), et l'erreur vraie. */
        double flot[3], df[3] = {0.0, 0.0, 0.0}, vf = 0.0;
        bool has_flot = ge_ppp_position(&r->ligne.ppp, flot) == GC_OK;
        if (has_flot) {
            double d2[3];
            for (int z = 0; z < 3; z++) {
                d2[z] = sol.pos[z] - flot[z];
                double v;
                if (ge_ppp_variance(&r->ligne.ppp, ge_sk_pos((uint8_t)z), &v) == GC_OK) vf += v;
            }
            ge_geodetic_to_enu(&b->rover_geo[ir], d2, df);
        }
        const vp_tele_service *sv = &b->service_plus[ir];
        /* L'écart-type du flottant par axe local n'est pas connu sans sa covariance : celui de la position entière
         * (racine de la somme des variances) le majore sur chaque axe. */
        double sf = sqrt(fmax(vf, 0.0));
        ri_entree e = {.fixe = sol.fixed,
                       .sigma_enu = {sol.sigma_enu[0], sol.sigma_enu[1], sol.sigma_enu[2]},
                       .has_flottant = sol.fixed && has_flot,
                       .ecart_flottant_enu = {df[0], df[1], df[2]},
                       .sigma_flottant_enu = {sf, sf, sf},
                       .has_succes = sol.fixed && sol.has_ar,
                       .succes = sol.has_ar ? sol.ar.success_rate : 0.0,
                       .has_ratio = sol.fixed,
                       .ratio = sol.ratio,
                       .has_reseau = sv->has_sigma,
                       .sigma_reseau_m = sv->has_sigma ? hypot(sv->sigma_iono_m, sv->sigma_nondisp_m) : 0.0,
                       .degrade = sv->regime == VP_REGIME_CODE || sv->regime == VP_REGIME_RIEN};
        ri_niveau nv;
        if (ri_niveau_calculer(b->protection, &e, &nv) != 0) return GC_ERR_DOMAIN;
        ri_bilan_ajouter(&b->protection_bilan[ir], b->protection, &nv, sol.fixed, hypot(enu[0], enu[1]), fabs(enu[2]), (double)k);
        if (b->integrite)
            fprintf(b->integrite, "%zu,%zu,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%d,%.9g,%.3f,%zu,%.4f,%.3f,%.5f,%zu,%d,%.5f,%.5f,%.5f,%.5f,%s,%.5f,%.5f,%.5f,%.5f,%d,%u\n",
                    k - s->chauffe, ir, sol.fixed ? 1 : 0, enu[0], enu[1], enu[2], sol.sigma_enu[0], sol.sigma_enu[1], sol.sigma_enu[2], sol.has_ar ? 1 : 0,
                    sol.has_ar ? sol.ar.success_rate : 0.0, sol.ratio, sol.has_ar ? sol.ar.n_fixed : (size_t)0, sol.has_ar ? sol.ar.pos_var_ratio : 0.0,
                    sol.has_ar ? sol.ar.max_resid_sigma : 0.0, sol.rms_phase, sol.n_sat, has_flot ? 1 : 0, df[0], df[1], df[2], sf, vp_regime_nom(sv->regime),
                    sv->has_sigma ? sv->sigma_iono_m : 0.0, sv->has_sigma ? sv->sigma_nondisp_m : 0.0, isfinite(nv.plan_m) ? nv.plan_m : 999.0,
                    isfinite(nv.haut_m) ? nv.haut_m : 999.0, nv.alerte ? 1 : 0, nv.motifs);
    }
    r->has_sol = true;
    r->fixe = sol.fixed;
    memcpy(r->err, enu, sizeof enu);
    if (sol.fixed && r->depart_ouvert && !r->depart_fixe) {
        r->depart_fixe = true;
        vp_noter_depart(m, true, (double)(k - r->depart_k0));
        if (mr) vp_noter_depart(mr, true, (double)(k - r->depart_k0));
    }
    ge_ppp_solution_free(&sol);
    return GC_OK;
}

/* Service continu : le temps de calcul des rovers d'évaluation est compté à part de celui du service. */
[[nodiscard]] static int rover_epoque(banc *b, size_t ir, size_t voie, const correction *c, size_t k, vp_mesure *m)
{
    if (!b->cadence) return rover_epoque_calcul(b, ir, voie, c, k, m);
    clock_t t0 = clock();
    int rc = rover_epoque_calcul(b, ir, voie, c, k, m);
    b->cad_rovers += clock() - t0;
    return rc;
}

/* Mémoire résidente et son maximum (ko), lus dans /proc/self/status ; 0 si le système ne le dit pas. */
static void memoire_ko(unsigned long *rss, unsigned long *max)
{
    *rss = 0;
    *max = 0;
    FILE *f = fopen("/proc/self/status", "r");
    if (!f) return;
    char l[160];
    while (fgets(l, sizeof l, f)) {
        if (strncmp(l, "VmRSS:", 6) == 0) *rss = strtoul(l + 6, nullptr, 10);
        else if (strncmp(l, "VmHWM:", 6) == 0) *max = strtoul(l + 6, nullptr, 10);
    }
    fclose(f);
}

/* Début d'une époque (ou fin du jeu, `k` = SIZE_MAX) : écrit le temps de calcul de l'époque précédente. */
static void cadence_tour(banc *b, size_t k)
{
    if (!b->cadence) return;
    clock_t t = clock();
    if (b->cad_ouvert) {
        double total = 1e6 * (double)(t - b->cad_debut - b->cad_hors) / CLOCKS_PER_SEC, rovers = 1e6 * (double)b->cad_rovers / CLOCKS_PER_SEC;
        if (b->cad_k % 60 == 0) {
            unsigned long rss, max;
            memoire_ko(&rss, &max);
            fprintf(b->cadence, "%zu,%.0f,%.0f,%lu,%lu\n", b->cad_k, total, rovers, rss, max);
        } else {
            fprintf(b->cadence, "%zu,%.0f,%.0f,,\n", b->cad_k, total, rovers);
        }
    }
    b->cad_ouvert = k != SIZE_MAX;
    b->cad_k = k;
    b->cad_rovers = 0;
    b->cad_hors = 0;
    b->cad_debut = clock();
}

/* ---- Voies ------------------------------------------------------------------------------- */

/* Base la plus proche du rover qui n'est pas mise de côté. Faux si toutes le sont. */
static bool base_proche(const banc *b, size_t ir, size_t *out)
{
    for (size_t q = 0; q < VP_N_BASES; q++) {
        size_t base = b->proches[ir][q];
        if (!ge_surveillance_bases_ecartee(b->surv, base)) {
            *out = base;
            return true;
        }
    }
    return false;
}

static void corr_base(const banc *b, size_t base, size_t k, correction *c)
{
    c->obs = vp_scene_base(b->s, base, k);
    memcpy(c->pos, b->reperes[base], sizeof c->pos);
    c->base = (int)base;
}

static void voie_base(const banc *b, size_t ir, size_t k, correction *c)
{
    size_t base;
    *c = (correction){0};
    if (base_proche(b, ir, &base)) corr_base(b, base, k, c);
}

/* Vrai si la base vient de voir entrer un signal en quarantaine et que le rover doit repartir. */
static bool alerte_base(banc *b, size_t base)
{
    double el;
    if (!b->refixer || !vp_veille_alerte(b->veille, base, &el) || el < b->refixer_el) return false;
    b->refixations++;
    return true;
}

/* Repli de la voie VBS+ : la base la plus proche que la veille n'a pas écartée et qui parle. */
/* Copie d'une époque sans ses phases : le rover n'a que le code, il ne peut pas fixer. */
[[nodiscard]] static int code_seul(const ge_epoch_obs *o, ge_epoch_obs *out)
{
    *out = (ge_epoch_obs){.t = o->t, .station_id = o->station_id};
    for (size_t i = 0; i < o->n_sats; i++) {
        ge_sat_obs so = {.sat = o->sats[i].sat, .has_glo_channel = o->sats[i].has_glo_channel, .glo_channel = o->sats[i].glo_channel};
        int rc = GC_OK;
        for (size_t q = 0; q < o->sats[i].n_signals && rc == GC_OK; q++) {
            ge_obs_signal g = o->sats[i].signals[q];
            if (!g.has_code) continue;
            g.has_phase = false;
            g.phase = 0.0;
            rc = ge_sat_obs_push(&so, &g);
        }
        if (rc == GC_OK && so.n_signals > 0) rc = ge_epoch_obs_push(out, &so);
        ge_sat_obs_free(&so);
        if (rc != GC_OK) {
            ge_epoch_obs_free(out);
            return rc;
        }
    }
    return GC_OK;
}

static void repli_plus(banc *b, size_t ir, size_t k, correction *c)
{
    *c = (correction){0};
    if (b->plus[ir].has_code) {
        ge_epoch_obs_free(&b->plus[ir].code);
        b->plus[ir].has_code = false;
    }
    for (size_t q = 0; q < VP_N_BASES; q++) {
        size_t base = b->proches[ir][q];
        if (ecartee_plus(b, base) || !b->propres[base]) continue;
        if (b->loin_m > 0.0 && b->loin_mode != 0 && distance(b->rover_pos[ir], b->reperes[base]) > b->loin_m) {
            /* Troisième régime : pas de correction de phase d'une base seule lointaine. */
            if (k >= b->s->chauffe) b->loin_epoques++;
            if (b->loin_mode == 2 && code_seul(b->propres[base], &b->plus[ir].code) == GC_OK) {
                b->plus[ir].has_code = true;
                c->obs = &b->plus[ir].code;
                memcpy(c->pos, b->reperes[base], sizeof c->pos);
                c->base = (int)base;
            }
            return;
        }
        c->obs = b->propres[base];
        memcpy(c->pos, b->reperes[base], sizeof c->pos);
        c->base = (int)base;
        c->repartir = alerte_base(b, base);
        return;
    }
}

/* Vrai si le repli de la voie vbs+ serait dégradé pour ce rover : la base utilisable la plus proche est au-delà de
 * la limite de la base seule (code seul ou rien), ou aucune base ne parle. */
static bool repli_degrade(const banc *b, size_t ir)
{
    for (size_t q = 0; q < VP_N_BASES; q++) {
        size_t base = b->proches[ir][q];
        if (ecartee_plus(b, base) || !b->propres[base]) continue;
        return b->loin_m > 0.0 && b->loin_mode != 0 && distance(b->rover_pos[ir], b->reperes[base]) > b->loin_m;
    }
    return true;
}

/* Station virtuelle d'état (PPP-RTK) à la position du rover : fabriquée depuis l'état de tout le réseau, sans
 * base d'ancrage ; ses phases sont au niveau du pivot de l'état, comme une époque du VBS+ ancrée sur lui.
 * Refusée si moins de sept satellites passent le contrôle d'incertitude. */
[[nodiscard]] static int fabriquer_etat(banc *b, size_t ir, size_t k, ge_epoch_obs *out, vp_fabrique_info *info)
{
    pr_station_info si = {0};
    int rc = pr_etat_station(&b->etat_r, &b->etat_rm, b->etat, &b->s->run.nav, b->niveau, b->rover_pos[ir], out, &si);
    if (rc == GC_OK && (si.n_sat < 7 || (b->etat_mediane_m > 0.0 && si.sigma_iono_med_m > b->etat_mediane_m))) {
        /* Trop peu de satellites sûrs, ou un modèle régional trop incertain au point (médiane des satellites rendus). */
        ge_epoch_obs_free(out);
        rc = GC_NONE;
    }
    if (k >= b->s->chauffe) {
        if (rc == GC_OK) {
            b->etat_epoques++;
            b->etat_sigma_somme += si.sigma_iono_med_m;
            b->etat_sigma_max = fmax(b->etat_sigma_max, si.sigma_iono_max_m);
            b->etat_hors_max_km = fmax(b->etat_hors_max_km, si.hors_km);
        } else if (rc == GC_NONE) {
            b->etat_refus++;
        }
        b->etat_incertains += si.n_incertains;
    }
    if (rc == GC_OK)
        *info = (vp_fabrique_info){.appui = VP_APPUI_ETAT, .ancrage = b->etat->pivot, .n_sat = si.n_sat, .n_bases = b->etat->n_bases,
                                   .sigma_iono_m = si.sigma_iono_med_m, .sigma_nondisp_m = si.sigma_zwd_m};
    return rc;
}

/* Vrai si la veille tient un signal de ce satellite en quarantaine sur une base. */
static bool satellite_en_quarantaine(const banc *b, gc_sat sat)
{
    static const uint8_t bandes[] = {1, 2, 5, 6, 7, 8};
    for (size_t base = 0; base < VP_N_BASES; base++)
        for (size_t q = 0; q < sizeof bandes / sizeof *bandes; q++)
            if (vp_veille_quarantaine(b->veille, base, sat, bandes[q])) return true;
    return false;
}

/* Vrai si le rover est hors de l'enveloppe des bases qui parlent et ne sont pas écartées : vu du
 * rover, plus de 180° d'azimut sans base. C'est le bord du réseau, tel qu'il est à cette époque
 * (une base écartée peut y mettre un rover qui était dedans). */
static bool hors_des_bases(const banc *b, size_t ir, const ge_epoch_obs *const *bases)
{
    double az[VP_N_BASES];
    size_t n = 0;
    for (size_t q = 0; q < VP_N_BASES; q++) {
        if (!bases[q] || ecartee_plus(b, q)) continue;
        double de = b->coords[2 * q] - b->rover_est[ir], dn = b->coords[2 * q + 1] - b->rover_nord[ir];
        if (hypot(de, dn) < 1.0) return false; /* sur une base */
        az[n++] = atan2(de, dn);
    }
    if (n < 3) return true;
    for (size_t i = 1; i < n; i++) {
        double x = az[i];
        size_t j = i;
        while (j > 0 && az[j - 1] > x) {
            az[j] = az[j - 1];
            j--;
        }
        az[j] = x;
    }
    const double pi = 3.14159265358979323846;
    double trou = az[0] + 2.0 * pi - az[n - 1];
    for (size_t i = 1; i < n; i++) trou = fmax(trou, az[i] - az[i - 1]);
    return trou >= pi;
}

/* Vrai si un sommet du triangle géométrique du rover n'a pas de mesure (base muette ou écartée). */
static bool triangle_incomplet(const banc *b, const ge_net_core *core, const ge_net_epoch *ep, size_t ir, const ge_epoch_obs *const *bases)
{
    gv_resultat geo;
    if (gv_interpoler(core, ep, b->rover_est[ir], b->rover_nord[ir], b->coords, VP_N_BASES, GV_MOINDRES_CARRES, &geo) != GC_OK) return false;
    bool incomplet = false;
    if (geo.has_triangle && geo.triangle < core->n_triangles) {
        const size_t *som = core->triangles[geo.triangle].stations;
        for (int z = 0; z < 3; z++)
            if (!bases[som[z]] || ecartee_plus(b, som[z])) incomplet = true;
    }
    gv_resultat_free(&geo);
    return incomplet;
}

/* Mode VRS : `d` garde l'époque fabriquée jusqu'à ce que le rover l'ait lue (*a_liberer). */
[[nodiscard]] static int voie_vrs(banc *b, bool plus, size_t ir, size_t k, const ge_net_epoch *ep,
                                  const ge_epoch_obs *const *bases, gv_decision *d, bool *a_liberer, correction *c)
{
    etat_vrs *e = plus ? &b->plus[ir] : &b->vrs[ir];
    const ge_net_core *core = plus ? &b->core_plus : &b->core;
    double t = (double)k;
    *c = (correction){0};
    *a_liberer = false;
    bool essai = !e->repli || t >= e->prochain_essai_s;
    bool valide = false, incomplet = false, garde = false, garde_temoin = false, hors_reseau = false, par_pont = false;
    gv_demande dem = {.nav = &b->s->run.nav,
                      .coords = b->coords,
                      .n_coords = VP_N_BASES,
                      .est_m = b->rover_est[ir],
                      .nord_m = b->rover_nord[ir],
                      .bases = bases,
                      .n_bases = VP_N_BASES,
                      .station_id = 2101,
                      .methode = GV_LINEAIRE};
    memcpy(dem.position, b->rover_pos[ir], sizeof dem.position);
    if (essai) {
        int rc = gv_servir(core, ep, &dem, &e->enc, d);
        if (rc < 0) return rc;
        if (rc == GC_OK) {
            *a_liberer = true;
            valide = d->sert;
            if (valide && d->synthese.has_triangle && d->synthese.triangle < core->n_triangles) {
                const size_t *som = core->triangles[d->synthese.triangle].stations;
                if (plus) {
                    for (int z = 0; z < 3; z++)
                        if (ecartee_plus(b, som[z])) {
                            valide = false;
                            incomplet = true;
                        }
                } else {
                    valide = !ge_surveillance_bases_zone_ecartee(b->surv, som, 3);
                }
            }
        }
    }
    /* Bord du réseau : le rover est hors de l'enveloppe des bases utilisables, à cette époque. Le plan
     * n'y sert qu'en extrapolation, sous ses contrôles propres ; jamais par le chemin du triangle
     * incomplet, qui n'en a pas. */
    bool dehors = plus && b->continuite > 0 && hors_des_bases(b, ir, bases);
    if (dehors) {
        valide = false;
        hors_reseau = b->bord_plan && t >= e->bord_apres_s;
    }
    if (valide && plus && (b->courbure || b->courbure_seuil_m > 0.0) && d->synthese.has_triangle) {
        vp_courbure_sat *cs = nullptr;
        size_t ncs = 0;
        int rc = vp_champ_courbure(core, ep, b->coords, VP_N_BASES, d->synthese.triangle, b->rover_est[ir], b->rover_nord[ir], &cs, &ncs);
        if (rc < 0) return rc;
        if (rc == GC_OK && b->courbure_seuil_m > 0.0) {
            /* Garde : champ trop courbe pour le plan. Hystérésis à deux états. */
            double pire = 0.0;
            for (size_t q = 0; q < ncs; q++) {
                /* Un satellite dont un signal est en quarantaine sur une base n'est pas un
                 * témoin de la courbure : son écart est la faute du signal, pas l'ionosphère
                 * (mesuré : sans cela, le scénario signal-faux gagne 11 fausses fixations). */
                if (satellite_en_quarantaine(b, cs[q].sat)) continue;
                pire = fmax(pire, fabs(cs[q].iono_m));
            }
            for (size_t q = 0; q < ncs; q++) b->gain_courbure[ir] = fmax(b->gain_courbure[ir], cs[q].gain);
            if (pire > b->courbure_seuil_m) e->courbe = true;
            if (pire < 0.5 * b->courbure_seuil_m) e->courbe = false;
            if (e->courbe) {
                valide = false;
                garde = true;
                if (k >= b->s->chauffe) b->degrade_epoques++;
            }
        }
        /* Modèle à courbure : l'écart surface − plan est ajouté aux mesures fabriquées. */
        if (rc == GC_OK && valide && b->courbure) vp_champ_corriger(&d->synthese.epoch, cs, ncs, nullptr);
        free(cs);
    }
    if (valide && plus && d->synthese.has_triangle && d->synthese.triangle < core->n_triangles) {
        const size_t *som = core->triangles[d->synthese.triangle].stations;
        for (int z = 0; z < 3; z++)
            if (alerte_base(b, som[z])) c->repartir = true;
    }
    /* Garde du témoin : zone retirée, les rovers repassent sur la base la plus proche. La station
     * témoin, elle, continue de recevoir la station virtuelle : c'est elle qui juge du retour. */
    if (valide && plus && b->has_temoin && !b->temoin_sans_garde && ir != b->temoin && gv_garde_retiree(b->garde, 0)) {
        valide = false;
        garde = true;
        garde_temoin = true;
        if (k >= b->s->chauffe) b->temoin_epoques++;
        /* « Couper la zone » : plus aucune correction, plutôt qu'un repli sur une base seule. */
        if (b->temoin_coupe) {
            c->service = (vp_tele_service){.regime = VP_REGIME_RIEN, .motif = VP_MOTIF_TEMOIN};
            return GC_OK;
        }
    }
    if (plus && b->continuite > 0) {
        /* Une base qui vient d'être écartée par la veille (antenne qui a bougé) : le rover a pu fixer
         * ses ambiguïtés sur des corrections faussées. Il doit repartir : rupture voulue. Mesuré :
         * sans elle, une base qui dérive sur le réseau de 95 km laisse 27 fausses fixations au lieu de 6. */
        for (size_t q = 0; q < VP_N_BASES; q++) {
            bool ecartee = ecartee_plus(b, q);
            if (ecartee && !e->ecartees[q]) e->rompre = true;
            e->ecartees[q] = ecartee;
        }
        /* Fabrication VBS+ : ancre choisie, puis mise au niveau commun par la session du rover. */
        if (e->has_fab) {
            ge_epoch_obs_free(&e->fab);
            e->has_fab = false;
        }
        vp_fabrique_info info;
        int rf = GC_NONE;
        bool par_plan = false;
        vp_modele mod = {.pente_altitude = b->altitude && b->has_pente ? b->pente : 0.0, .krigeage = b->krigeage, .krigeage_expo = b->krigeage_expo,
                         .glonass_ancre = b->glonass_ancre_m > 0.0, .glonass_ancre_max_m = b->glonass_ancre_m};
        /* Essai « pas d'interpolation à courte distance » : tout près d'une base qui parle, la
         * proximité remplace la station virtuelle. */
        bool sans_interpolation = false;
        if (b->proche_toujours_m > 0.0) {
            size_t base = b->proches[ir][0];
            sans_interpolation = bases[base] && !ecartee_plus(b, base) &&
                                 distance(b->rover_pos[ir], b->reperes[base]) <= b->proche_toujours_m;
        }
        /* Au bord du réseau, tout près d'une base qui parle : la proximité plutôt que le plan en extrapolation. */
        bool bord_proche = false;
        if (b->bord_proche_m > 0.0 && dehors) {
            size_t base = b->proches[ir][0];
            bord_proche = bases[base] && !ecartee_plus(b, base) && distance(b->rover_pos[ir], b->reperes[base]) <= b->bord_proche_m;
        }
        /* PPP-RTK « partout » : la station d'état à la place de la station virtuelle du VBS+. */
        bool par_etat = false;
        if (b->etat_mode == 2 && b->has_etat && (!garde || b->etat_malgre_garde)) {
            rf = fabriquer_etat(b, ir, k, &e->fab, &info);
            if (rf < 0) return rf;
            if (rf == GC_OK) {
                valide = true;
                par_etat = true;
            }
        }
        if (par_etat) {
            e->plan_voulu = false;
        } else if (sans_interpolation) {
            valide = false;
        } else if (valide) {
            e->plan_voulu = false;
            size_t ancre = d->synthese.ancrage;
            if (b->alterner_s > 0.0 && d->synthese.has_triangle && d->synthese.triangle < core->n_triangles &&
                ((size_t)(t / b->alterner_s)) % 2 == 1) {
                /* Essai de continuité : l'ancre passe sur un autre sommet qui parle. */
                const size_t *som = core->triangles[d->synthese.triangle].stations;
                for (int z = 0; z < 3; z++)
                    if (som[z] != d->synthese.ancrage && bases[som[z]]) {
                        ancre = som[z];
                        break;
                    }
            }
            if (b->krigeage_partout) {
                /* Krigeage sur toutes les bases qui parlent, à la place du triangle (entiers fermés,
                 * sans retrait de satellite : c'est le champ courbe qu'on veut suivre). */
                bool utiles[VP_N_BASES];
                for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = bases[q] != nullptr && !ecartee_plus(b, q);
                rf = vp_fabriquer_plan_m(core, ep, &dem, ancre, utiles, true, 0.0, 0.0, 0.0, &mod, &e->fab, &info);
                if (rf == GC_OK && (info.n_sat < 7 || info.n_kriges < info.n_sat)) {
                    ge_epoch_obs_free(&e->fab);
                    rf = GC_NONE;
                }
                if (rf < 0) return rf;
                if (rf == GC_OK && k >= b->s->chauffe) b->kriges_epoques++;
            }
            if (rf != GC_OK) rf = vp_fabriquer_triangle_m(core, ep, &dem, ancre, &mod, &e->fab, &info);
            if (rf != GC_OK) valide = false;
        } else if (b->repli_plan && !garde && !bord_proche && (dehors ? hors_reseau : (incomplet || e->plan_voulu || triangle_incomplet(b, core, ep, ir, bases)))) {
            if (!hors_reseau) e->plan_voulu = true;
            /* Un sommet du triangle est muet ou écarté (ou vient de revenir, et le cœur réseau n'a pas
             * encore refermé le triangle) : plan sur les bases qui restent, ancré sur la plus proche
             * d'entre elles. Refusé si les bases ne tiennent pas sur un plan. */
            bool utiles[VP_N_BASES];
            for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = bases[q] != nullptr && !ecartee_plus(b, q);
            /* Ancre : celle du plan précédent si elle parle encore (une base qui vient de revenir
             * n'est pas tout de suite raccordée au réseau), puis les bases de la plus proche à la
             * plus lointaine, jusqu'à ce qu'un plan tienne. */
            bool refuse = false, hors_portee = false, refus_courbure = false, trop_loin_vu = false;
            for (size_t essai_a = 0; essai_a <= VP_N_BASES && !par_plan; essai_a++) {
                size_t ancre = essai_a == 0 ? (e->plan ? e->ancre_plan : SIZE_MAX) : b->proches[ir][essai_a - 1];
                if (ancre >= VP_N_BASES || !utiles[ancre] || (essai_a > 0 && e->plan && ancre == e->ancre_plan)) continue;
                /* Portée : l'ancre restante doit être dans le régime de moyenne distance. */
                if (distance(b->rover_pos[ir], b->reperes[ancre]) > b->plan_portee_m) {
                    hors_portee = true;
                    continue;
                }
                /* Entiers fermés d'abord ; sinon entiers fixés, contrôlés par le plan lui-même. */
                double cp = hors_reseau ? b->bord_courbure_m : 0.0;
                double gp = hors_reseau ? b->bord_gain_max : 0.0;
                rf = vp_fabriquer_plan_m(core, ep, &dem, ancre, utiles, true, b->plan_ecart_sat_m, cp, gp, &mod, &e->fab, &info);
                if (rf == GC_OK && info.n_sat < 7) {
                    /* Trop peu de satellites fermés (le cœur referme ses triangles un à un quand une
                     * base revient) : on essaie avec les entiers fixés. */
                    ge_epoch_obs_free(&e->fab);
                    rf = GC_NONE;
                }
                if (rf == GC_NONE) rf = vp_fabriquer_plan_m(core, ep, &dem, ancre, utiles, false, b->plan_ecart_sat_m, cp, gp, &mod, &e->fab, &info);
                if (rf < 0) return rf;
                if (rf != GC_OK) {
                    /* Rien à rendre : dire pourquoi, au bord. */
                    if (hors_reseau && info.n_lointains > 0 && info.n_lointains >= info.n_courbes) {
                        trop_loin_vu = true;
                        if (k >= b->s->chauffe) b->bord_gain_vu = fmax(b->bord_gain_vu, info.gain_point);
                    } else if (hors_reseau && info.n_courbes > 0) {
                        refus_courbure = true;
                    }
                    continue;
                }
                if (k >= b->s->chauffe) {
                    b->plan_ecart_max_m = fmax(b->plan_ecart_max_m, info.ecart_plan_iono_m);
                    b->plan_brut_max_m = fmax(b->plan_brut_max_m, info.ecart_brut_iono_m);
                    b->plan_brut_somme_m += info.ecart_brut_iono_m;
                    b->plan_median_somme_m += info.ecart_median_iono_m;
                    b->plan_ecartes_somme += (double)info.n_ecartes;
                    b->plan_courbes_somme += (double)info.n_courbes;
                    b->plan_n++;
                }
                /* Garde du plan : le champ n'est pas plan si les bases s'en écartent (écart brut, avant
                 * tout retrait). Hystérésis : entrée au seuil, sortie à sa moitié. */
                bool courbe = (b->plan_courbe_m > 0.0 && info.ecart_brut_iono_m > (e->plan_courbe ? 0.5 : 1.0) * b->plan_courbe_m) ||
                              (b->plan_median_m > 0.0 && info.ecart_median_iono_m > (e->plan_courbe ? 0.5 : 1.0) * b->plan_median_m);
                e->plan_courbe = courbe;
                /* Hors du réseau, contrôle durci : le satellite médian aussi (jugé sur sept satellites au
                 * moins ; même hystérésis, état à part). */
                if (hors_reseau && b->bord_median_m > 0.0) {
                    if (info.n_sat >= 7) e->bord_median = info.ecart_median_iono_m > (e->bord_median ? 0.5 : 1.0) * b->bord_median_m;
                    courbe = courbe || e->bord_median;
                }
                /* Trop peu de satellites parce que l'extrapolation est trop lointaine pour la plupart. */
                bool trop_loin = hors_reseau && info.n_sat < 7 && info.n_lointains > 0 && info.n_lointains >= info.n_courbes;
                if (k >= b->s->chauffe && hors_reseau) b->bord_gain_vu = fmax(b->bord_gain_vu, info.gain_point);
                if (info.n_bases < 3 || info.n_sat < 7 || courbe || trop_loin) {
                    /* Refus pour courbure : la garde du plan, ou trop de satellites écartés par le contrôle au point. */
                    if (courbe || (info.n_sat < 7 && info.n_courbes > 0 && !trop_loin)) refus_courbure = true;
                    if (k >= b->s->chauffe) {
                        if (info.n_bases < 3)
                            b->plan_refus_bases++;
                        else if (trop_loin)
                            trop_loin_vu = true;
                        else if (info.n_sat < 7)
                            b->plan_refus_sats++;
                        else
                            b->plan_refus_courbe++;
                    }
                    ge_epoch_obs_free(&e->fab);
                    rf = GC_NONE;
                    refuse = true;
                    continue;
                }
                valide = true;
                par_plan = true;
                e->ancre_plan = ancre;
                if (k >= b->s->chauffe) {
                    b->plan_epoques++;
                    if (hors_reseau) b->bord_epoques++;
                }
            }
            /* Au bord, un refus pour courbure vaut pour un moment : la perturbation qui passe sur le réseau
             * continue vers le rover, que les bases ne voient plus. (Un réseau pas encore prêt, lui, se réessaie.) */
            if (!par_plan && hors_reseau && refus_courbure && b->bord_retour_s > 0.0) e->bord_apres_s = t + b->bord_retour_s;
            if (!par_plan && trop_loin_vu && k >= b->s->chauffe) b->plan_refus_loin++;
            if (!par_plan) {
                rf = GC_NONE;
                if (k >= b->s->chauffe) {
                    if (refuse)
                        b->plan_refus++;
                    else if (hors_portee)
                        b->plan_hors_portee++;
                    else
                        b->plan_sans++;
                }
            }
        }
        if (rf != GC_OK && !valide && (b->proche_m > 0.0 || sans_interpolation)) {
            /* Proximité : ni triangle ni plan ; la base qui parle la plus proche, portée au point
             * du rover, sans correction du réseau. La position annoncée ne change pas : le rover ne
             * repart pas. */
            for (size_t q = 0; q < VP_N_BASES; q++) {
                size_t base = b->proches[ir][q];
                if (!bases[base] || ecartee_plus(b, base)) continue;
                double limite = fmax(b->proche_m, sans_interpolation ? b->proche_toujours_m : 0.0);
                bool loin = distance(b->rover_pos[ir], b->reperes[base]) > limite;
                /* Pont (mesuré, non livré) : pendant l'attente qui précède le repli, la proximité au-delà de sa
                 * limite, pour ne laisser aucun trou dans le flux. */
                bool pont = loin && b->pont_m > 0.0 && !e->repli && t - e->dernier_valide_s < VP_REFUS_AVANT_RENVOI_S &&
                            distance(b->rover_pos[ir], b->reperes[base]) <= b->pont_m;
                if (loin && !pont) break;
                rf = vp_fabriquer_proche_m(core, &dem, base, &mod, &e->fab, &info);
                if (rf == GC_OK) {
                    valide = true;
                    par_pont = pont;
                    if (k >= b->s->chauffe) {
                        if (pont)
                            b->pont_epoques++;
                        else
                            b->proche_epoques++;
                    }
                }
                break;
            }
        }
        /* PPP-RTK en secours : ni triangle, ni plan, ni proximité ; la station d'état si elle est assez sûre. */
        if (rf != GC_OK && !valide && (b->etat_mode == 1 || (b->etat_mode == 3 && repli_degrade(b, ir))) && b->has_etat &&
            (!garde || b->etat_malgre_garde)) {
            rf = fabriquer_etat(b, ir, k, &e->fab, &info);
            if (rf == GC_OK) {
                valide = true;
                par_etat = true;
            }
        }
        if (rf < 0) return rf;
        if (rf == GC_OK) {
            e->has_fab = true;
            if (b->niveau && b->niveau_garder) {
                /* Un satellite dont une liaison de l'appui est en désaccord n'entre pas dans la station
                 * virtuelle : les entiers du réseau y sont faux. */
                size_t appui[VP_N_BASES], na = 0;
                if (info.appui == VP_APPUI_TRIANGLE && info.triangle < core->n_triangles) {
                    for (int z = 0; z < 3; z++) appui[na++] = core->triangles[info.triangle].stations[z];
                } else {
                    for (size_t q = 0; q < VP_N_BASES; q++)
                        if (bases[q] && !ecartee_plus(b, q)) appui[na++] = q;
                }
                size_t gardes = 0;
                for (size_t i = 0; i < e->fab.n_sats; i++) {
                    if (!vp_niveau_satellite_sain(b->niveau, appui, na, e->fab.sats[i].sat)) {
                        ge_sat_obs_free(&e->fab.sats[i]);
                        if (k >= b->s->chauffe) b->em_malsains++;
                        continue;
                    }
                    if (gardes != i) {
                        e->fab.sats[gardes] = e->fab.sats[i];
                        memset(&e->fab.sats[i], 0, sizeof e->fab.sats[i]);
                    }
                    gardes++;
                }
                e->fab.n_sats = gardes;
            }
            if (b->masque_moyen_rad > 0.0 && distance(b->rover_pos[ir], b->reperes[info.ancrage]) > 15e3) {
                /* Masque d'élévation de la moyenne distance : l'erreur d'interpolation croît vers
                 * l'horizon ; les satellites bas ne sont pas émis. Élévation vue du rover. */
                const ge_epoch_truth *vt = &b->s->run.receivers[VP_N_BASES + ir].truth[k - b->s->k0];
                size_t gardes = 0;
                for (size_t i = 0; i < e->fab.n_sats; i++) {
                    double el = 1e9;
                    for (size_t q = 0; q < vt->n_sats; q++)
                        if (gc_sat_cmp(vt->sats[q].sat, e->fab.sats[i].sat) == 0) el = vt->sats[q].el;
                    if (el < b->masque_moyen_rad) {
                        ge_sat_obs_free(&e->fab.sats[i]);
                        if (k >= b->s->chauffe) b->masques++;
                        continue;
                    }
                    if (gardes != i) {
                        e->fab.sats[gardes] = e->fab.sats[i];
                        memset(&e->fab.sats[i], 0, sizeof e->fab.sats[i]);
                    }
                    gardes++;
                }
                e->fab.n_sats = gardes;
            }
            if (e->rompre) {
                vp_session_rompre(e->session);
                c->repartir = true;
                e->rompre = false;
                if (k >= b->s->chauffe) b->em_ruptures++;
            }
            vp_emission em;
            int rs = vp_session_emettre(e->session, b->continuite == 2 ? b->niveau : nullptr, info.ancrage, (int)info.appui, t, &e->fab, &em);
            if (rs != GC_OK) return rs;
            if (k >= b->s->chauffe) {
                b->em_changements += em.ancre_changee;
                b->em_signaux += em.signaux;
                b->em_sauts += em.sauts;
                if (em.ancre_changee) b->em_sauts_au_changement += em.sauts;
                b->em_retires += em.retires;
                b->em_recalages += em.recalages;
                b->em_recalage_max_m = fmax(b->em_recalage_max_m, em.recalage_max_m);
            }
            if (e->fab.n_sats == 0) valide = false;
            c->service = (vp_tele_service){.regime = info.appui == VP_APPUI_ETAT     ? VP_REGIME_ETAT
                                                     : info.appui == VP_APPUI_PROCHE ? VP_REGIME_PROXIMITE
                                                     : par_plan                      ? (hors_reseau ? VP_REGIME_BORD : VP_REGIME_PLAN)
                                                                                     : VP_REGIME_TRIANGLE,
                                           .has_ancre = true,
                                           .ancre = info.ancrage,
                                           .ancre_km = info.ancrage < VP_N_BASES ? distance(b->rover_pos[ir], b->reperes[info.ancrage]) / 1e3 : 0.0,
                                           .n_sat = e->fab.n_sats,
                                           .has_sigma = info.appui != VP_APPUI_PROCHE,
                                           .sigma_iono_m = info.sigma_iono_m,
                                           .sigma_nondisp_m = info.sigma_nondisp_m};
        }
        e->plan = valide && par_plan;
    }
    if (plus) {
        /* Pourquoi le rover n'a pas la station virtuelle de son triangle. Sans nouvel essai, le motif du dernier. */
        if (dehors)
            e->motif = VP_MOTIF_HORS;
        else if (garde)
            e->motif = garde_temoin ? VP_MOTIF_TEMOIN : VP_MOTIF_COURBURE;
        else if (incomplet || e->plan_voulu)
            e->motif = VP_MOTIF_BASE;
        else if (essai && *a_liberer && !d->sert)
            e->motif = d->motif == GV_HORS_DU_RESEAU ? VP_MOTIF_HORS : VP_MOTIF_PEU;
        else if (essai)
            e->motif = valide ? VP_MOTIF_OK : VP_MOTIF_PEU;
    }
    if (valide) {
        e->repli = false;
        if (!par_pont) e->dernier_valide_s = t;
        c->obs = plus && b->continuite > 0 ? &e->fab : &d->synthese.epoch;
        memcpy(c->pos, b->rover_pos[ir], sizeof c->pos);
        c->base = -1;
        c->service.motif = e->motif;
        c->service.repartir = c->repartir;
        return GC_OK;
    }
    /* Au bord, un plan refusé n'attend pas : la base seule tout de suite (le rover y était déjà). */
    if (!e->repli && (dehors || (plus && b->repli_immediat) || t - e->dernier_valide_s >= VP_REFUS_AVANT_RENVOI_S)) e->repli = true;
    if (e->repli) {
        if (essai) e->prochain_essai_s = t + VP_NOUVEL_ESSAI_S;
        if (plus)
            repli_plus(b, ir, k, c);
        else
            voie_base(b, ir, k, c);
    }
    if (plus) {
        bool code = c->obs && e->has_code && c->obs == &e->code;
        c->service = (vp_tele_service){.regime = !c->obs ? VP_REGIME_RIEN : code ? VP_REGIME_CODE : VP_REGIME_BASE,
                                       .motif = code ? VP_MOTIF_LOIN : e->motif == VP_MOTIF_OK ? VP_MOTIF_PEU : e->motif,
                                       .has_ancre = c->obs != nullptr,
                                       .ancre = c->obs ? (size_t)c->base : 0,
                                       .ancre_km = c->obs ? distance(b->rover_pos[ir], b->reperes[c->base]) / 1e3 : 0.0,
                                       .n_sat = c->obs ? c->obs->n_sats : 0,
                                       .repartir = c->repartir};
    }
    return GC_OK;
}

static void voie_vbs(const banc *b, size_t ir, size_t k, const gv_envoi *envois, size_t n, correction *c)
{
    *c = (correction){0};
    const gv_envoi *e = nullptr;
    for (size_t q = 0; q < n; q++)
        if (envois[q].id == ir + 1) e = &envois[q];
    if (!e) return;
    switch (e->kind) {
    case GV_ENVOI_TUILE: {
        const gv_flux *f = gv_service_tuiles_flux(b->tuiles, e->tuile);
        if (!f) return;
        c->obs = gv_flux_derniere(f);
        gv_flux_centre(f, c->pos);
        break;
    }
    case GV_ENVOI_PERSONNELLE: {
        gv_abonne_vue vue;
        if (!gv_service_tuiles_abonne(b->tuiles, ir + 1, &vue) || !vue.has_personnelle) return;
        c->obs = vue.derniere_personnelle;
        memcpy(c->pos, vue.position_personnelle, sizeof c->pos);
        break;
    }
    case GV_ENVOI_REPLI:
        if (e->has_base && e->base < VP_N_BASES) corr_base(b, e->base, k, c);
        break;
    }
}

/* ---- Sortie RTCM --------------------------------------------------------------------------- */

/* Numéros de station du banc : la station virtuelle, et chaque base réelle. */
#define ID_VIRTUELLE 2101
#define ID_BASE 1

/* Livre au rover de la voie vbs+ ce que le service a décidé. Avec `rtcm`, la décision passe par la
 * sortie (vp_sortie), et le rover ne reçoit que ce que le lecteur (vp_flux) relit des octets : la
 * position du 1005/1006, les mesures des MSM7, les sauts par les seuls temps de verrouillage. */
/* Ce que le rover annonce après son époque (comme la qualité de sa GGA). */
static void annoncer(banc *b, size_t ir, size_t k)
{
    if (!b->tele || k < b->s->chauffe) return;
    const rover *r = &b->rovers[ir][VP_VOIE_PLUS];
    vp_telemetrie_fix(b->tele, b->tele_rover[ir], r->has_sol && r->fixe);
}

[[nodiscard]] static int livrer_plus(banc *b, size_t ir, size_t k, const correction *c, vp_mesure *m)
{
    b->service_plus[ir] = c->service;
    if (!b->rtcm) {
        if (b->tele) vp_telemetrie_service(b->tele, b->tele_rover[ir], &c->service, nullptr);
        int rd = rover_epoque(b, ir, VP_VOIE_PLUS, c, k, m);
        if (rd == GC_OK) annoncer(b, ir, k);
        return rd;
    }
    if (b->has_lue[ir]) {
        ge_epoch_obs_free(&b->lue[ir]);
        b->has_lue[ir] = false;
    }
    vp_reference ref = {.virtuelle = c->base < 0, .station_id = (uint16_t)(c->base < 0 ? ID_VIRTUELLE : ID_BASE + c->base)};
    memcpy(ref.position, c->pos, sizeof ref.position);
    size_t n = 0;
    vp_sortie_bilan bilan;
    int rc = vp_sortie_emettre(b->sorties[ir], &ref, c->obs, c->repartir, b->tampon, VP_SORTIE_MAX_OCTETS, &n, &bilan);
    if (rc != GC_OK) return rc;
    if (b->tele) vp_telemetrie_service(b->tele, b->tele_rover[ir], &c->service, &bilan);
    correction recu = {.base = c->base};
    if (n > 0) {
        rc = vp_flux_pousser(b->flux[ir], b->tampon, n, c->obs->t);
        if (rc != GC_OK) return rc;
        vp_flux_epoque lu;
        while (vp_flux_prendre(b->flux[ir], &lu)) {
            if (b->has_lue[ir]) ge_epoch_obs_free(&b->lue[ir]);
            b->lue[ir] = lu.obs;
            b->has_lue[ir] = true;
            memcpy(recu.pos, lu.position, sizeof recu.pos);
            recu.obs = lu.has_position ? &b->lue[ir] : nullptr;
            /* Une autre station de référence (numéro ou position) : le rover repart de zéro. */
            recu.repartir = lu.reference_changee;
        }
    }
    rc = rover_epoque(b, ir, VP_VOIE_PLUS, &recu, k, m);
    if (rc == GC_OK) annoncer(b, ir, k);
    return rc;
}

/* Cumuls de la sortie et du flux relu, tous rovers confondus. `duree_s` : temps de flux cumulé. */
static void bilan_sortie(const banc *b, vp_sortie_compteurs *pe, vp_flux_compteurs *pl, double *pduree)
{
    vp_sortie_compteurs e = {0};
    vp_flux_compteurs l = {0};
    double duree_s = 0.0;
    for (size_t ir = 0; ir < b->n_rovers; ir++) {
        const vp_sortie_compteurs *c = vp_sortie_cumuls(b->sorties[ir]);
        const vp_flux_compteurs *f = vp_flux_cumuls(b->flux[ir]);
        e.emises += c->emises;
        e.rien += c->rien;
        e.hors_grille += c->hors_grille;
        e.retours += c->retours;
        e.vides += c->vides;
        e.trous += c->trous;
        e.epoques_manquantes += c->epoques_manquantes;
        e.plus_long_trou_s = fmax(e.plus_long_trou_s, c->plus_long_trou_s);
        e.ecart_grille_max_s = fmax(e.ecart_grille_max_s, c->ecart_grille_max_s);
        e.messages_station += c->messages_station;
        e.changements_reference += c->changements_reference;
        e.octets += c->octets;
        e.signaux += c->signaux;
        e.sauts += c->sauts;
        e.non_emis += c->non_emis;
        e.station_max_s = fmax(e.station_max_s, c->station_max_s);
        if (c->has_premiere) duree_s += ge_epoch_diff(c->derniere, c->premiere) + VP_SORTIE_CADENCE_S;
        l.epoques += f->epoques;
        l.references += f->references;
        l.trous += f->trous;
        l.epoques_manquantes += f->epoques_manquantes;
        l.plus_long_trou_s = fmax(l.plus_long_trou_s, f->plus_long_trou_s);
        l.station_max_s = fmax(l.station_max_s, f->station_max_s);
        l.mesures_sans_station += f->mesures_sans_station;
        l.numeros_meles += f->numeros_meles;
        l.positions_incoherentes += f->positions_incoherentes;
        l.antennes_incoherentes += f->antennes_incoherentes;
        l.hors_grille += f->hors_grille;
        l.retours += f->retours;
        l.epoques_ouvertes += f->epoques_ouvertes;
        l.illisibles += f->illisibles;
        l.verrous_non_remis += f->verrous_non_remis;
        l.crc_faux += f->crc_faux;
    }
    *pe = e;
    *pl = l;
    if (pduree) *pduree = duree_s;
}

/* ---- Garde du témoin ----------------------------------------------------------------------- */

/* Une époque de la station témoin : elle reçoit la station virtuelle VBS+ fabriquée pour sa
 * propre position, calcule sa ligne de base, et compare à sa position connue. Le constat va à la
 * garde du module porté (gv_temoin), pour la zone 0 (le triangle des rovers du banc). */
[[nodiscard]] static int temoin_epoque(banc *b, size_t k, ge_epoch te, const ge_net_epoch *ep_plus)
{
    size_t it = b->temoin;
    correction c;
    gv_decision d;
    bool a_liberer = false;
    vp_mesure jetee = {0}; /* la station témoin n'est pas un rover : rien n'est compté */
    int rc = voie_vrs(b, true, it, k, ep_plus, b->propres, &d, &a_liberer, &c);
    if (rc == GC_OK) rc = livrer_plus(b, it, k, &c, &jetee);
    rover *r = &b->rovers[it][VP_VOIE_PLUS];
    /* Seule une station virtuelle se juge : sur un repli (base réelle), pas de constat. */
    if (rc == GC_OK && k >= b->s->chauffe && c.obs && r->has_sol && distance(c.pos, b->rover_pos[it]) < 0.01) {
        gv_constat ct = {.t = te, .fixe = r->fixe, .est_m = r->err[0], .nord_m = r->err[1], .haut_m = r->err[2]};
        if (ct.fixe) b->temoin_fixes++;
        if (gv_constat_fausse(&ct, gv_garde_reglages(b->garde))) b->temoin_fausses++;
        bool has = false;
        gv_evenement_temoin ev;
        rc = gv_garde_noter(b->garde, 0, &ct, &has, &ev);
        if (rc == GC_OK && b->tele)
            vp_telemetrie_temoin(b->tele, ct.fixe, sqrt(ct.est_m * ct.est_m + ct.nord_m * ct.nord_m + ct.haut_m * ct.haut_m),
                                 gv_garde_retiree(b->garde, 0));
        if (rc == GC_OK && has) {
            if (ev.kind == GV_RETRAIT) b->temoin_retraits++;
            if (b->journal)
                fprintf(b->journal, "  %6.0f s : station témoin : zone %s%s%.*s\n", (double)k - (double)b->s->chauffe,
                        ev.kind == GV_RETRAIT ? "retirée" : "rendue", ev.kind == GV_RETRAIT ? " : " : "",
                        ev.kind == GV_RETRAIT ? (int)ev.raison.len : 0, ev.raison.s ? ev.raison.s : "");
            gv_evenement_temoin_free(&ev);
        }
        /* Après une fausse fixation, le filtre de la station témoin repart de zéro. */
        if (rc == GC_OK && gv_garde_prendre_relance(b->garde, 0)) oublier_ligne(r);
    }
    if (a_liberer) gv_decision_free(&d);
    return rc;
}

/* La station témoin juge chaque base proche, une par une : les mesures de la base, portées jusqu'à
 * elle sans aucune correction du réseau, lui donnent une position ; l'écart à sa position connue
 * va à une garde par base (celle du module porté). Une base retirée par cette garde est écartée
 * pour toute la voie vbs+, comme par la veille : c'est le contrôle qui voit une antenne monter ou
 * descendre lentement, et qui dit de quelle base il s'agit. */
[[nodiscard]] static int temoin_bases_epoque(banc *b, size_t k, ge_epoch te)
{
    const vp_scene *s = b->s;
    size_t it = b->temoin;
    const ge_receiver_run *rr = &s->run.receivers[VP_N_BASES + it];
    gv_demande dem = {.nav = &s->run.nav, .coords = b->coords, .n_coords = VP_N_BASES, .est_m = b->rover_est[it], .nord_m = b->rover_nord[it],
                      .bases = b->propres_temoin, .n_bases = VP_N_BASES, .station_id = 2102, .methode = GV_LINEAIRE};
    memcpy(dem.position, b->rover_pos[it], sizeof dem.position);
    for (size_t q = 0; q < VP_N_BASES; q++) {
        rover *r = &b->temoin_rov[q];
        if (!b->propres_temoin[q] || distance(b->rover_pos[it], b->reperes[q]) > b->temoin_portee_m) continue;
        ge_epoch_obs ep;
        int rc = vp_fabriquer_proche(&b->core_plus, &dem, q, &ep, nullptr);
        if (rc == GC_NONE) continue;
        if (rc != GC_OK) return rc;
        if (!r->has_ligne) {
            rc = nouvelle_ligne(r, b->rover_pos[it], 0, 0);
            if (rc != GC_OK) {
                ge_epoch_obs_free(&ep);
                return rc;
            }
        }
        ge_ppp_solution sol;
        ge_ppp_error err;
        rc = ge_baseline_process_pair(&r->ligne, &ep, &rr->obs[k - b->s->k0], &s->run.nav, &sol, &err);
        ge_epoch_obs_free(&ep);
        if (rc == GC_ERR_DOMAIN) continue;
        if (rc != GC_OK) return rc;
        double d[3], enu[3];
        for (int z = 0; z < 3; z++) d[z] = sol.pos[z] - rr->truth[k - b->s->k0].pos[z];
        ge_geodetic_to_enu(&b->rover_geo[it], d, enu);
        bool fixe = sol.fixed;
        ge_ppp_solution_free(&sol);
        if (k < s->chauffe) continue;
        gv_constat ct = {.t = te, .fixe = fixe, .est_m = enu[0], .nord_m = enu[1], .haut_m = enu[2]};
        if (fixe) b->temoin_bases_fixes[q]++;
        if (gv_constat_fausse(&ct, gv_garde_reglages(b->garde_bases))) b->temoin_bases_fausses[q]++;
        bool has = false;
        gv_evenement_temoin ev;
        rc = gv_garde_noter(b->garde_bases, q, &ct, &has, &ev);
        if (rc != GC_OK) return rc;
        if (has) {
            b->temoin_ecartee[q] = ev.kind == GV_RETRAIT;
            if (ev.kind == GV_RETRAIT) b->temoin_bases_retraits++;
            if (b->journal)
                fprintf(b->journal, "  %6.0f s : station témoin : base %zu %s%s%.*s\n", (double)k - (double)s->chauffe, q,
                        ev.kind == GV_RETRAIT ? "écartée" : "rendue", ev.kind == GV_RETRAIT ? " : " : "",
                        ev.kind == GV_RETRAIT ? (int)ev.raison.len : 0, ev.raison.s ? ev.raison.s : "");
            gv_evenement_temoin_free(&ev);
        }
        if (gv_garde_prendre_relance(b->garde_bases, q)) oublier_ligne(r);
    }
    return GC_OK;
}

/* ---- Sonde : erreur de la station virtuelle, satellite par satellite ---------------------- */

/* La station virtuelle est fabriquée à la position du rover ; son jumeau sans multitrajet y
 * mesure la vérité. La double différence de phase entre les deux doit tomber sur un entier :
 * l'écart à l'entier (en mètres) est l'erreur de la correction pour ce satellite, par rapport au
 * satellite le plus haut de sa constellation. `bande` : 1, ou la seconde bande du rover. */
/* Vitesse radiale d'un satellite vu du jumeau (m/s), par différence des distances vraies. */
static bool vitesse_radiale(const ge_epoch_truth *avant, const ge_epoch_truth *apres, gc_sat sat, double *v)
{
    const ge_sat_truth *a = nullptr, *c = nullptr;
    for (size_t q = 0; q < avant->n_sats; q++)
        if (avant->sats[q].sat.sys == sat.sys && avant->sats[q].sat.prn == sat.prn) a = &avant->sats[q];
    for (size_t q = 0; q < apres->n_sats; q++)
        if (apres->sats[q].sat.sys == sat.sys && apres->sats[q].sat.prn == sat.prn) c = &apres->sats[q];
    double dt = ge_epoch_diff(apres->t, avant->t);
    if (!a || !c || !(dt > 0.0)) return false;
    *v = (c->range - a->range) / dt;
    return true;
}

/* `ecart_horloge_s` : horloge du jumeau moins celle de la base d'ancrage. La station virtuelle
 * garde l'instant de mesure de sa base d'ancrage ; le jumeau mesure à un autre instant, et la
 * distance au satellite a changé entre les deux (jusqu'à 0,5 m) : on la ramène au même instant. */
static void sonde_erreur(const ge_epoch_obs *virt, const ge_epoch_obs *jumeau, const ge_epoch_truth *avant,
                         const ge_epoch_truth *verite, const ge_epoch_truth *apres, double ecart_horloge_s, bool seconde,
                         double *e_max, double *e_rms, size_t *n)
{
    *e_max = 0.0;
    *e_rms = 0.0;
    *n = 0;
    double somme = 0.0;
    const gc_constellation systemes[2] = {GC_GPS, GC_GALILEO};
    for (int y = 0; y < 2; y++) {
        uint8_t bande = !seconde ? 1 : (systemes[y] == GC_GPS ? 2 : 7);
        double sd[64], el[64], lambda = 0.0, el_ref = -1.0, sd_ref = 0.0;
        size_t ns = 0;
        for (size_t i = 0; i < virt->n_sats && ns < 64; i++) {
            const ge_sat_obs *sv = &virt->sats[i];
            if (sv->sat.sys != systemes[y]) continue;
            const ge_sat_obs *sj = ge_epoch_obs_sat(jumeau, sv->sat);
            if (!sj) continue;
            const ge_obs_signal *a = nullptr, *c = nullptr;
            for (size_t q = 0; q < sv->n_signals; q++)
                if (sv->signals[q].sig.band == bande && sv->signals[q].has_phase) a = &sv->signals[q];
            for (size_t q = 0; q < sj->n_signals; q++)
                if (sj->signals[q].sig.band == bande && sj->signals[q].has_phase) c = &sj->signals[q];
            if (!a || !c || a->sig.attr != c->sig.attr) continue;
            double f, e = -1.0;
            if (gc_frequency(sv->sat.sys, bande, false, 0, &f) != GC_OK) continue;
            for (size_t q = 0; q < verite->n_sats; q++)
                if (verite->sats[q].sat.sys == sv->sat.sys && verite->sats[q].sat.prn == sv->sat.prn) e = verite->sats[q].el;
            if (e < 10.0 * 3.14159265358979323846 / 180.0) continue;
            double vr;
            if (!vitesse_radiale(avant, apres, sv->sat, &vr)) continue;
            lambda = GC_C / f;
            sd[ns] = a->phase - c->phase - vr * ecart_horloge_s * f / GC_C;
            el[ns] = e;
            if (e > el_ref) {
                el_ref = e;
                sd_ref = sd[ns];
            }
            ns++;
        }
        for (size_t i = 0; i < ns; i++) {
            if (el[i] == el_ref) continue;
            double dd = sd[i] - sd_ref;
            double ecart = fabs(dd - round(dd)) * lambda;
            if (ecart > *e_max) *e_max = ecart;
            somme += ecart * ecart;
            (*n)++;
        }
    }
    if (*n > 0) *e_rms = sqrt(somme / (double)*n);
}

static void sonde_ecrire(const banc *b, size_t ir, size_t k, size_t voie, const correction *c, const gv_decision *d,
                         bool a_decision, const ge_net_core *core, const ge_net_epoch *ep)
{
    const ge_receiver_run *jumeau = vp_scene_sonde(b->s, ir);
    if (!b->sonde || !jumeau || k < b->s->chauffe || !c->obs || distance(c->pos, b->rover_pos[ir]) > 0.01) return;
    if (!a_decision || !d->sert || d->synthese.ancrage >= VP_N_BASES || k == 0 || k + 1 >= b->s->n) return;
    double ecart_horloge = jumeau->truth[k - b->s->k0].clock_s - b->s->run.receivers[d->synthese.ancrage].truth[k - b->s->k0].clock_s;
    double e1, r1, e2, r2;
    size_t n1, n2;
    sonde_erreur(c->obs, &jumeau->obs[k - b->s->k0], &jumeau->truth[k - b->s->k0 - 1], &jumeau->truth[k - b->s->k0], &jumeau->truth[k - b->s->k0 + 1], ecart_horloge, false, &e1,
                 &r1, &n1);
    sonde_erreur(c->obs, &jumeau->obs[k - b->s->k0], &jumeau->truth[k - b->s->k0 - 1], &jumeau->truth[k - b->s->k0], &jumeau->truth[k - b->s->k0 + 1], ecart_horloge, true, &e2,
                 &r2, &n2);
    /* Indicateur de courbure : plus grand écart surface − plan, tous satellites. */
    double courbure_iono = -1.0, courbure_nd = -1.0;
    size_t n_courbure = 0;
    if (d->synthese.has_triangle) {
        vp_courbure_sat *cs = nullptr;
        size_t ncs = 0;
        if (vp_champ_courbure(core, ep, b->coords, VP_N_BASES, d->synthese.triangle, b->rover_est[ir], b->rover_nord[ir], &cs, &ncs) ==
            GC_OK) {
            courbure_iono = courbure_nd = 0.0;
            for (size_t q = 0; q < ncs; q++) {
                courbure_iono = fmax(courbure_iono, fabs(cs[q].iono_m));
                courbure_nd = fmax(courbure_nd, fabs(cs[q].nondisp_m));
            }
            n_courbure = ncs;
            free(cs);
        }
    }
    const rover *r = &b->rovers[ir][voie];
    fprintf(b->sonde, "%zu,%zu,%s,%.4f,%.4f,%.4f,%.4f,%zu,%.4f,%.4f,%d,%d,%.4f,%.4f,%.4f,%.4f,%zu\n", k - b->s->chauffe, ir, VP_VOIES[voie], e1, r1,
            e2, r2, n1, a_decision && d->sert ? d->synthese.sigma_iono_m : -1.0,
            a_decision && d->sert ? d->synthese.sigma_nondisp_m : -1.0, r->has_sol ? 1 : 0, r->has_sol && r->fixe ? 1 : 0,
            r->has_sol ? hypot(r->err[0], r->err[1]) : -1.0, r->has_sol ? fabs(r->err[2]) : -1.0, courbure_iono, courbure_nd,
            n_courbure);
}

/* ---- Mise en place ----------------------------------------------------------------------- */

static void banc_liberer(banc *b)
{
    free(b->par_rover);
    b->par_rover = nullptr;
    for (size_t ir = 0; ir < VP_MAX_ROVERS; ir++)
        for (size_t v = 0; v < VP_N_VOIES; v++) {
            oublier_ligne(&b->rovers[ir][v]);
            vp_rover2_free(b->rovers2[ir][v].r);
            b->rovers2[ir][v].r = nullptr;
        }
    if (b->has_vrs)
        for (size_t ir = 0; ir < b->n_rovers; ir++) {
            ge_msm7_encoder_free(&b->vrs[ir].enc);
            ge_msm7_encoder_free(&b->plus[ir].enc);
            if (b->plus[ir].has_fab) ge_epoch_obs_free(&b->plus[ir].fab);
            if (b->plus[ir].has_code) ge_epoch_obs_free(&b->plus[ir].code);
            vp_session_liberer(b->plus[ir].session);
        }
    for (size_t ir = 0; ir < VP_MAX_ROVERS; ir++) {
        vp_sortie_liberer(b->sorties[ir]);
        vp_flux_liberer(b->flux[ir]);
        if (b->has_lue[ir]) ge_epoch_obs_free(&b->lue[ir]);
    }
    free(b->tampon);
    vp_telemetrie_liberer(b->tele);
    vp_hauteur_liberer(b->hauteur);
    vp_adapt_liberer(b->adapt);
    vp_adapt_liberer(b->adapt_haut);
    vp_commune_liberer(b->commune);
    free(b->etat);
    pr_diffusion_liberer(b->etat_diffusion);
    vp_veille_liberer(b->veille);
    vp_niveau_liberer(b->niveau);
    if (b->garde) gv_garde_free(b->garde);
    if (b->garde_bases) gv_garde_free(b->garde_bases);
    for (size_t q = 0; q < VP_N_BASES; q++) oublier_ligne(&b->temoin_rov[q]);
    if (b->has_core_plus) ge_net_core_free(&b->core_plus);
    if (b->tuiles) gv_service_tuiles_free(b->tuiles);
    if (b->surv) ge_surveillance_bases_free(b->surv);
    if (b->surv_vote) ge_surveillance_bases_free(b->surv_vote);
    if (b->has_core) ge_net_core_free(&b->core);
}

[[nodiscard]] static int banc_creer(banc *b, const vp_scene *s, const vp_options_jeu *o)
{
    memset(b, 0, sizeof *b);
    b->s = s;
    b->journal = o->journal;
    b->diag = o->diag;
    b->sonde = o->sonde;
    b->erreurs = o->erreurs;
    b->table2 = o->table2;
    b->erreurs2 = o->erreurs2;
    b->erreurs1 = o->erreurs1;
    b->erreurs_base_seule = o->erreurs_base_seule;
    b->fausses = o->fausses;
    b->par_rover_f = o->par_rover;
    /* GLONASS, voie vbs+ : servi depuis la base d'ancrage, sans correction de réseau, quand la scène en porte. */
    if ((s->reglages.systemes & VP_SYS_R) && o->glonass_ancre_km >= 0.0) b->glonass_ancre_m = 1e3 * (o->glonass_ancre_km > 0.0 ? o->glonass_ancre_km : VP_GLONASS_ANCRE_KM);
    if (o->par_rover) {
        b->par_rover = calloc((size_t)2 * VP_MAX_ROVERS * VP_N_VOIES, sizeof *b->par_rover);
        if (!b->par_rover) return GC_ERR_NOMEM;
    }
    b->cadence = o->cadence;
    b->sans_rover1 = o->sans_rover1 && o->table2;
    b->rover1_entiers = o->rover1_entiers;
    for (size_t ir = 0; b->table2 && ir < s->reglages.n_rovers; ir++)
        for (size_t v = 0; v < VP_N_VOIES; v++) {
            int r2 = vp_rover2_new(o->rover2, &b->rovers2[ir][v].r);
            if (r2 != GC_OK) return r2;
        }
    b->sonde_reelle = o->sonde_reelle;
    b->courbure = o->courbure;
    b->courbure_seuil_m = o->courbure_seuil_m;
    b->pas_reference = o->sans_rovers && o->pas_reference > 1 ? o->pas_reference : 1;
    b->sans_rovers = o->sans_rovers;
    b->veille_au_pas = o->veille_au_pas;
    b->has_lien_inverse = o->has_lien_inverse;
    b->lien_inverse[0] = o->lien_inverse[0];
    b->lien_inverse[1] = o->lien_inverse[1];
    b->refixer = o->refixer;
    b->refixer_el = o->refixer_el_deg * 3.14159265358979323846 / 180.0;
    b->n_rovers = s->reglages.n_rovers;
    b->continuite = o->continuite;
    b->alterner_s = o->alterner_s;
    b->repli_plan = o->repli_plan;
    b->niveau_garder = o->niveau_garder;
    b->proche_toujours_m = 1e3 * o->proche_toujours_km;
    b->bord_proche_m = 1e3 * o->bord_proche_km;
    b->loin_m = 1e3 * o->loin_km;
    b->loin_mode = o->loin_mode;
    b->rtcm = o->rtcm;
    b->repli_immediat = o->repli_immediat;
    b->pont_m = 1e3 * o->pont_km;
    b->bord_plan = o->bord_plan;
    b->altitude = o->altitude;
    b->krigeage = o->krigeage || o->krigeage_partout;
    b->krigeage_partout = o->krigeage_partout;
    b->krigeage_expo = o->krigeage_expo;
    b->masque_moyen_rad = o->masque_moyen_deg * 3.14159265358979323846 / 180.0;
    b->proche_m = o->proche_km > 0.0 ? 1e3 * o->proche_km : o->proche_km < 0.0 ? 1e12 : 0.0;
    b->plan_ecart_sat_m = o->plan_ecart_sat_m > 0.0 ? o->plan_ecart_sat_m : VP_PLAN_ECART_SAT_M;
    b->plan_courbe_m = o->plan_courbe_m > 0.0 ? o->plan_courbe_m : o->plan_courbe_m < 0.0 ? 0.0 : b->courbure_seuil_m;
    b->plan_median_m = o->plan_median_m;
    b->bord_courbure_m = o->bord_courbure_m;
    b->bord_retour_s = o->bord_retour_s;
    b->bord_median_m = o->bord_median_m;
    b->bord_gain_max = o->bord_gain_max;
    b->plan_portee_m = o->plan_portee_km > 0.0 ? 1e3 * o->plan_portee_km : o->plan_portee_km < 0.0 ? 1e12 : 1e3 * VP_PLAN_PORTEE_KM;
    if (s->reglages.temoin) {
        b->has_temoin = true;
        b->temoin = b->n_rovers - 1;
        b->temoin_sans_garde = o->temoin_sans_garde;
        b->temoin_coupe = o->temoin_coupe;
        b->temoin_par_base = o->temoin_par_base;
        b->temoin_portee_m = 1e3 * (o->temoin_portee_km > 0.0 ? o->temoin_portee_km : VP_TEMOIN_PORTEE_KM);
        gv_reglages_temoin rt;
        if (o->temoin)
            rt = *o->temoin;
        else
            gv_reglages_temoin_default(&rt);
        int rg = gv_garde_new(&rt, &b->garde);
        if (rg != GC_OK) return rg;
        rg = gv_garde_new(&rt, &b->garde_bases);
        if (rg != GC_OK) return rg;
        b->rovers[b->temoin][VP_VOIE_PLUS].continu = true;
    }
    ge_net_station st[VP_N_BASES];
    for (size_t k = 0; k < VP_N_BASES; k++) {
        ge_geodetic_to_ecef(s->recepteurs[k].marker, b->reperes[k]);
        ge_net_station_new(&st[k], s->recepteurs[k].name.s, s->recepteurs[k].name.len, b->reperes[k]);
    }
    ge_net_config ncfg;
    ge_net_config_default(&ncfg);
    /* BeiDou : ajouté à la liste des constellations du cœur réseau quand la scène en porte (ses paires de
     * fréquences, B1I avec B3I ou B2I, sont celles du cœur). GLONASS : le cœur réseau du dépôt le refuse. */
    if (s->reglages.systemes & VP_SYS_C) {
        ncfg.systems[ncfg.n_systems++] = GC_BEIDOU;
        ncfg.wl.systems[ncfg.wl.n_systems++] = GC_BEIDOU;
        ncfg.nl.systems[ncfg.nl.n_systems++] = GC_BEIDOU;
    }
    /* Liaisons de surveillance de la base visée vers ses non-voisines (les plus proches d'abord). */
    size_t iv = s->reglages.base_visee < VP_N_BASES ? s->reglages.base_visee : VP_BASE_VISEE;
    if (iv >= 1 && o->liens_surveillance > 0) {
        size_t autres[3] = {(iv - 1 + 2) % 6 + 1, (iv - 1 + 4) % 6 + 1, (iv - 1 + 3) % 6 + 1};
        for (size_t q = 0; q < 3 && q < o->liens_surveillance; q++) {
            b->paires_surv[q] = (ge_name_pair){{s->recepteurs[iv].name.s, s->recepteurs[iv].name.len},
                                              {s->recepteurs[autres[q]].name.s, s->recepteurs[autres[q]].name.len}};
            b->n_paires_surv++;
        }
        ncfg.surveillance_links = b->paires_surv;
        ncfg.n_surveillance_links = b->n_paires_surv;
    }
    int rc = ge_net_core_new(&b->core, &ncfg, st, VP_N_BASES);
    if (rc != GC_OK) return rc;
    b->has_core = true;
    rc = ge_net_core_new(&b->core_plus, &ncfg, st, VP_N_BASES);
    if (rc != GC_OK) return rc;
    b->has_core_plus = true;
    /* La veille compare les bases que le cœur réseau relie. */
    size_t paires[VP_V_MAX_LIENS][2], np = 0;
    for (size_t q = 0; q < b->core.n_links && np < VP_V_MAX_LIENS; q++) {
        paires[np][0] = b->core.links[q].a;
        paires[np][1] = b->core.links[q].b;
        np++;
    }
    vp_reglages_veille rv;
    if (o->veille)
        rv = *o->veille;
    else
        vp_reglages_veille_defaut(&rv);
    rc = vp_veille_creer(&b->veille, &rv, (const double (*)[3])b->reperes, VP_N_BASES, (const size_t (*)[2])paires, np);
    if (rc != GC_OK) return rc;
    gv_plan plan;
    rc = gv_plan_du_reseau((const double (*)[3])b->reperes, VP_N_BASES, &plan);
    if (rc != GC_OK) return rc < 0 ? rc : GC_ERR_ARG;
    gv_coordonnees(&plan, (const double (*)[3])b->reperes, VP_N_BASES, b->coords);
    ge_reglages_bases rb;
    ge_reglages_bases_default(&rb);
    rc = ge_surveillance_bases_new(&b->surv, VP_N_BASES, &rb);
    if (rc != GC_OK) return rc;
    rc = ge_surveillance_bases_new(&b->surv_vote, VP_N_BASES, &rb);
    if (rc != GC_OK) return rc;

    gv_pavage pavage;
    rc = gv_pavage_nouveau(ge_geodetic_from_ecef(plan.centroid), VP_TUILE_KM * 1e3, &pavage);
    if (rc != GC_OK) return rc < 0 ? rc : GC_ERR_ARG;
    gv_reglages_tuiles rt;
    gv_reglages_tuiles_default(&rt);
    for (size_t ir = 0; ir < b->n_rovers; ir++) {
        const ge_net_receiver *rv = &s->recepteurs[VP_N_BASES + ir];
        ge_geodetic_to_ecef(rv->marker, b->rover_pos[ir]);
        b->rover_geo[ir] = rv->marker;
        gv_plan_projeter(&plan, b->rover_pos[ir], &b->rover_est[ir], &b->rover_nord[ir]);
        /* Bases triées par distance (tri par insertion, stable). */
        double dist[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) {
            /* Une base qui n'existe pas (réseau troué) est rangée après toutes les autres. */
            double d = s->reglages.sans_centre && q == 0 ? 1e12 : distance(b->rover_pos[ir], b->reperes[q]);
            size_t i = q;
            while (i > 0 && dist[i - 1] > d) {
                dist[i] = dist[i - 1];
                b->proches[ir][i] = b->proches[ir][i - 1];
                i--;
            }
            dist[i] = d;
            b->proches[ir][i] = q;
        }
        b->tranche[ir] = vp_tranche(dist[0] / 1e3);
        ge_msm7_encoder_init(&b->vrs[ir].enc);
        b->vrs[ir].dernier_valide_s = -1e9;
        ge_msm7_encoder_init(&b->plus[ir].enc);
        b->plus[ir].dernier_valide_s = -1e9;
    }
    b->has_vrs = true;
    if (b->rtcm) {
        b->tampon = malloc(VP_SORTIE_MAX_OCTETS);
        if (!b->tampon) return GC_ERR_NOMEM;
        for (size_t ir = 0; ir < b->n_rovers; ir++) {
            vp_reglages_sortie rs;
            vp_reglages_sortie_defaut(&rs);
            if (o->sans_id_alterne) rs.id_alterne = 0;
            rc = vp_sortie_creer(&rs, &b->sorties[ir]);
            if (rc == GC_OK) rc = vp_flux_creer(VP_SORTIE_CADENCE_S, &b->flux[ir]);
            if (rc != GC_OK) return rc;
        }
    }
    b->protection = o->protection;
    for (size_t ir = 0; ir < VP_MAX_ROVERS; ir++) ri_bilan_init(&b->protection_bilan[ir], 1.0);
    b->integrite = b->protection ? o->integrite : nullptr;
    if (b->integrite)
        fprintf(b->integrite, "t_s,rover,fixe,err_e,err_n,err_u,sig_e,sig_n,sig_u,has_ar,succes,ratio,n_fixes,pos_var_ratio,max_resid,rms_phase,n_sat,has_flot,"
                              "df_e,df_n,df_u,sig_flot,regime,sig_iono,sig_nd,rayon_plan,rayon_haut,alerte,motifs\n");
    b->etat_mode = o->etat_mode;
    b->etat_malgre_garde = o->etat_malgre_garde;
    if (b->etat_mode != 0) {
        pr_reglages_etat_defaut(&b->etat_r);
        if (o->etat_iono_max_m > 0.0) b->etat_r.iono_max_m = o->etat_iono_max_m;
        b->etat_mediane_m = o->etat_iono_mediane_m;
        pr_reglages_modele_defaut(&b->etat_rm);
        b->etat = malloc(sizeof *b->etat);
        if (!b->etat) return GC_ERR_NOMEM;
        rc = pr_diffusion_creer(&b->etat_diffusion);
        if (rc != GC_OK) return rc;
    }
    if (o->hauteur_seuil_m > 0.0) {
        vp_reglages_hauteur rh;
        vp_reglages_hauteur_defaut(&rh);
        rh.seuil_m = o->hauteur_seuil_m;
        rh.tropo_libre = !o->hauteur_tropo_tenue;
        if (o->hauteur_lissage_s > 0.0) rh.lissage_s = o->hauteur_lissage_s;
        if (o->hauteur_duree_s > 0.0) rh.duree_s = o->hauteur_duree_s;
        rc = vp_hauteur_creer(&rh, VP_N_BASES, o->hauteur_diag, &b->hauteur);
        if (rc != GC_OK) return rc;
    }
    b->deplacements = o->deplacements;
    b->br = o->brouillage;
    b->br_etats = o->brouillage_etats;
    if (b->br_etats) fprintf(b->br_etats, "t_s,role,rang,etat,cause\n");
    b->adapt_sans_effet = o->adapt_sans_effet;
    b->adapt_reseau = o->adapt_reseau;
    b->adapt_garde_plan_m = o->adapt_garde_plan_m;
    b->adapt_garde_haut_m = o->adapt_garde_haut_m;
    if (o->adapt) {
        rc = vp_adapt_creer(o->adapt, VP_N_BASES, &b->adapt);
        if (rc != GC_OK) return rc;
    }
    if (o->adapt_haut || o->deplacements || (o->adapt && o->adapt_reseau)) {
        /* Hauteur à troposphère commune : position de chaque base dans le plan du réseau et son altitude (km). */
        double enh[VP_N_BASES][3];
        for (size_t q = 0; q < VP_N_BASES; q++) {
            enh[q][0] = s->plan_km[q][0];
            enh[q][1] = s->plan_km[q][1];
            enh[q][2] = s->recepteurs[q].marker.h / 1000.0;
            b->commune_geo[q] = ge_geodetic_from_ecef(b->reperes[q]);
        }
        rc = vp_commune_creer(o->commune, VP_N_BASES, enh, &b->commune);
        if (rc != GC_OK) return rc;
    }
    if (o->adapt_haut) {
        vp_reglages_adapt rh = *o->adapt_haut;
        rh.plan = false;
        rh.haut = true;
        rc = vp_adapt_creer(&rh, VP_N_BASES, &b->adapt_haut);
        if (rc != GC_OK) return rc;
    }
    if (b->deplacements) fprintf(b->deplacements, "t_s,base,lue,est_m,nord_m,haut_m,ecartee,reseau_lue,reseau_est_m,reseau_nord_m,reseau_haut_m,reseau_sigma_haut_m\n");
    if (o->metriques || o->etat) {
        char noms[VP_N_BASES][8];
        vp_tele_base tb[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) {
            ge_geodetic g = ge_geodetic_from_ecef(b->reperes[q]);
            snprintf(noms[q], sizeof noms[q], "B%zu", q);
            tb[q] = (vp_tele_base){.nom = noms[q], .lat_deg = g.lat * 180.0 / 3.14159265358979323846, .lon_deg = g.lon * 180.0 / 3.14159265358979323846};
        }
        rc = vp_telemetrie_creer(tb, VP_N_BASES, VP_SORTIE_CADENCE_S, o->metriques, &b->tele);
        for (size_t ir = 0; rc == GC_OK && ir < b->n_rovers; ir++) {
            /* Jeton de session du banc : pas de hasard ici, pour des passages répétables. */
            char session[24];
            snprintf(session, sizeof session, "r-%08x", (unsigned)(0x7f3a0000u + ir));
            rc = vp_telemetrie_rover(b->tele, session, &b->tele_rover[ir]);
        }
        if (rc != GC_OK) return rc;
        b->etat_chemin = o->etat;
    }
    if (b->continuite > 0) {
        for (size_t ir = 0; ir < b->n_rovers; ir++) {
            rc = vp_session_creer(&b->plus[ir].session);
            if (rc != GC_OK) return rc;
        }
        if (b->continuite == 2) {
            vp_reglages_niveau rn;
            vp_reglages_niveau_defaut(&rn);
            rn.garder_en_desaccord = b->niveau_garder;
            rc = vp_niveau_creer(&b->niveau, &rn, VP_N_BASES);
            if (rc != GC_OK) return rc;
        }
    }
    /* Hauteur du sol : celle des rovers (terrain plat du banc). */
    rt.hauteur = (gv_hauteur){.fixe = true, .h_m = s->recepteurs[VP_N_BASES].marker.h};
    rc = gv_service_tuiles_nouveau(&pavage, &rt, &b->core, &b->tuiles);
    if (rc != GC_OK) return rc < 0 ? rc : GC_ERR_ARG;
    for (size_t ir = 0; ir < b->n_rovers; ir++) {
        bool change;
        gv_tuile avant, apres;
        if (b->has_temoin && ir == b->temoin) continue; /* la station témoin n'est pas un abonné */
        rc = gv_service_tuiles_position(b->tuiles, ir + 1, b->rover_pos[ir], &change, &avant, &apres);
        if (rc != GC_OK) return rc;
    }
    return GC_OK;
}

static int cmp_double_voies(const void *a, const void *c)
{
    double x = *(const double *)a, y = *(const double *)c;
    return (x > y) - (x < y);
}

/* Inverse la matrice 4 × 4 symétrique `a` (Gauss-Jordan à pivot partiel). Faux si singulière. */
static bool inverser4(double a[4][4], double inv[4][4])
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) inv[i][j] = i == j ? 1.0 : 0.0;
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int l = c + 1; l < 4; l++)
            if (fabs(a[l][c]) > fabs(a[piv][c])) piv = l;
        if (!(fabs(a[piv][c]) > 1e-9)) return false;
        for (int k = 0; k < 4; k++) {
            double t = a[c][k];
            a[c][k] = a[piv][k];
            a[piv][k] = t;
            t = inv[c][k];
            inv[c][k] = inv[piv][k];
            inv[piv][k] = t;
        }
        double d = a[c][c];
        for (int k = 0; k < 4; k++) {
            a[c][k] /= d;
            inv[c][k] /= d;
        }
        for (int l = 0; l < 4; l++) {
            if (l == c) continue;
            double f = a[l][c];
            for (int k = 0; k < 4; k++) {
                a[l][k] -= f * a[c][k];
                inv[l][k] -= f * inv[c][k];
            }
        }
    }
    return true;
}

typedef struct {
    size_t avant, communs;  /* satellites corrigés à l'époque précédente ; communs aux deux époques */
    double trou_azimut_deg; /* plus grand secteur d'azimut sans satellite */
    double pdop;            /* dilution de précision (position + horloge) des satellites communs ; 99 si indéterminée */
    bool bonne;
} geometrie_lien;

#define GEO_SATS_MIN 5
#define GEO_PDOP_MAX 6.0
#define GEO_TROU_MAX_DEG 180.0

/* Géométrie des satellites communs à l'époque précédente et à celle-ci, pour une liaison : c'est
 * sur eux que ge_bases ajuste le déplacement. « Tous du même côté du ciel » : un secteur de plus
 * de 180° sans satellite, ou une dilution de précision au-delà de 6. */
static void geometrie_de(banc *b, const ge_link_epoch *le, size_t base_b, size_t k, geometrie_lien *g)
{
    size_t il = le->link;
    *g = (geometrie_lien){.pdop = 99.0, .trou_azimut_deg = 360.0};
    if (il >= ROB_LIENS) return;
    const ge_epoch_truth *vt = &b->s->run.receivers[base_b].truth[k - b->s->k0];
    double az[48], a[4][4] = {{0.0}};
    size_t n = 0;
    g->avant = b->geo_n_prec[il];
    for (size_t q = 0; q < le->n_corr && n < 48; q++) {
        bool commun = false;
        for (size_t z = 0; z < b->geo_n_prec[il]; z++)
            if (b->geo_prec[il][z].sys == le->sats[q].sat.sys && b->geo_prec[il][z].prn == le->sats[q].sat.prn) commun = true;
        if (!commun) continue;
        for (size_t z = 0; z < vt->n_sats; z++) {
            if (vt->sats[z].sat.sys != le->sats[q].sat.sys || vt->sats[z].sat.prn != le->sats[q].sat.prn) continue;
            double ce = cos(vt->sats[z].el), h[4] = {sin(vt->sats[z].az) * ce, cos(vt->sats[z].az) * ce, sin(vt->sats[z].el), 1.0};
            for (int i = 0; i < 4; i++)
                for (int j = 0; j < 4; j++) a[i][j] += h[i] * h[j];
            az[n++] = vt->sats[z].az * 180.0 / 3.14159265358979323846;
            break;
        }
    }
    g->communs = n;
    if (n >= 2) {
        qsort(az, n, sizeof *az, cmp_double_voies);
        double trou = az[0] + 360.0 - az[n - 1];
        for (size_t i = 1; i < n; i++) trou = fmax(trou, az[i] - az[i - 1]);
        g->trou_azimut_deg = trou;
    }
    double inv[4][4];
    if (n >= 4 && inverser4(a, inv)) g->pdop = sqrt(fmax(inv[0][0] + inv[1][1] + inv[2][2], 0.0));
    g->bonne = n >= GEO_SATS_MIN && g->pdop <= GEO_PDOP_MAX && g->trou_azimut_deg <= GEO_TROU_MAX_DEG;
    /* Mémoire pour l'époque suivante. */
    b->geo_n_prec[il] = 0;
    for (size_t q = 0; q < le->n_corr && b->geo_n_prec[il] < 48; q++) b->geo_prec[il][b->geo_n_prec[il]++] = le->sats[q].sat;
}

/* Estimation robuste d'un déplacement d'après ce que voient des liaisons (vecteurs signés) :
 * médiane, retrait des liaisons qui s'en écartent (test local), moyenne des liaisons gardées
 * (moindres carrés à poids égaux). Rend le nombre de liaisons gardées, l'estimation et le plus
 * grand écart restant. `garde[i]` dit si la liaison i est gardée. */
static size_t estimer_robuste(const double (*v)[3], size_t n, double d[3], double *ecart_max, bool *garde)
{
    d[0] = d[1] = d[2] = 0.0;
    *ecart_max = 0.0;
    if (n == 0) return 0;
    double m[3], tmp[ROB_LIENS];
    for (int c = 0; c < 3; c++) {
        for (size_t i = 0; i < n; i++) tmp[i] = v[i][c];
        qsort(tmp, n, sizeof *tmp, cmp_double_voies);
        m[c] = n % 2 ? tmp[n / 2] : 0.5 * (tmp[n / 2 - 1] + tmp[n / 2]);
    }
    double nm = sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
    double tol = fmax(ROB_TOL_M, 0.3 * nm);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        double e = sqrt((v[i][0] - m[0]) * (v[i][0] - m[0]) + (v[i][1] - m[1]) * (v[i][1] - m[1]) + (v[i][2] - m[2]) * (v[i][2] - m[2]));
        garde[i] = e <= tol;
        if (!garde[i]) continue;
        for (int c = 0; c < 3; c++) d[c] += v[i][c];
        k++;
    }
    if (k == 0) return 0;
    for (int c = 0; c < 3; c++) d[c] /= (double)k;
    for (size_t i = 0; i < n; i++) {
        if (!garde[i]) continue;
        double e = sqrt((v[i][0] - d[0]) * (v[i][0] - d[0]) + (v[i][1] - d[1]) * (v[i][1] - d[1]) + (v[i][2] - d[2]) * (v[i][2] - d[2]));
        if (e > *ecart_max) *ecart_max = e;
    }
    return k;
}

/* Marche d'une liaison autour de t0 (niveau moyen après moins niveau moyen avant, dans le même
 * segment), comme `marche` de ge_bases. */
static bool rob_marche(const banc *b, size_t il, double t0, double fin, double out[3])
{
    uint64_t seg = 0;
    bool has = false;
    size_t na = 0, np = 0;
    double avant[3] = {0.0, 0.0, 0.0}, apres[3] = {0.0, 0.0, 0.0};
    for (size_t q = 0; q < b->rob_liens[il].nh; q++) {
        size_t i = (b->rob_liens[il].h0 + q) % ROB_HIST;
        if (b->rob_liens[il].hist[i].t == t0) {
            seg = b->rob_liens[il].hist[i].seg;
            has = true;
        }
    }
    if (!has) return false;
    for (size_t q = 0; q < b->rob_liens[il].nh; q++) {
        size_t i = (b->rob_liens[il].h0 + q) % ROB_HIST;
        double t = b->rob_liens[il].hist[i].t;
        if (b->rob_liens[il].hist[i].seg != seg) continue;
        if (t >= t0 - ROB_FENETRE_S && t < t0) {
            for (int c = 0; c < 3; c++) avant[c] += b->rob_liens[il].hist[i].niveau[c];
            na++;
        } else if (t >= t0 && t <= fin) {
            for (int c = 0; c < 3; c++) apres[c] += b->rob_liens[il].hist[i].niveau[c];
            np++;
        }
    }
    if (na < 2 || np < 2) return false;
    for (int c = 0; c < 3; c++) out[c] = apres[c] / (double)np - avant[c] / (double)na;
    return true;
}

typedef struct {
    double u[3];       /* déplacement ajusté de la base (est, nord, haut) */
    size_t gardees, lues, retirees;
    double ecart;      /* plus grand écart restant sur les liaisons gardées de la base */
    bool designee;     /* la base est la plus déplacée du réseau */
    double poids;      /* poids a priori « immobile » que l'ajustement lui laisse */
} rob_confirmation;

/* Confirmation par ajustement du réseau : marches de toutes les liaisons sur la fenêtre de
 * maintien, ajustées ensemble par moindres carrés (ge_network_adjust : déplacement de chaque
 * base, les bases étant a priori immobiles). Test local : la liaison qui contredit le plus
 * l'ajustement est retirée, et on recommence. `diag` : écrit quelle liaison bloquerait
 * l'unanimité de ge_bases. */
static void confirmer_reseau(const banc *b, size_t base, double t0, double t, bool diag, rob_confirmation *out)
{
    const ge_reglages_bases *r = ge_surveillance_bases_reglages(b->surv_vote);
    double rel = t - (double)b->s->chauffe;
    double maintien = b->pas_reference <= 5 ? r->maintien_rapide_m : r->maintien_m;
    double u[3] = {0.0, 0.0, 0.0}, poids = 1.0, ecart = 0.0;
    bool designee = false;
    size_t gardees = 0, retirees = 0;
    ge_link lk[ROB_LIENS];
    size_t lk_lien[ROB_LIENS], nlk = 0, total = 0;
    double marches[ROB_LIENS][3];
    for (size_t il = 0; il < ROB_LIENS && nlk < ROB_LIENS; il++) {
        if (!b->rob_liens[il].used) continue;
        bool sienne = b->rob_liens[il].a == base || b->rob_liens[il].b == base;
        if (sienne) total++;
        double m[3];
        if (!rob_marche(b, il, t0, t, m)) continue;
        ge_geodetic g = ge_geodetic_from_ecef(b->reperes[b->rob_liens[il].b]);
        lk[nlk] = (ge_link){.from = b->rob_liens[il].a, .to = b->rob_liens[il].b, .sigma = 0.02};
        ge_geodetic_from_enu(&g, m, lk[nlk].l);
        memcpy(marches[nlk], m, sizeof m);
        lk_lien[nlk] = il;
        nlk++;
    }
    size_t lues = 0;
    for (size_t i = 0; i < nlk; i++)
        if (lk[i].from == base || lk[i].to == base) lues++;
    /* Diagnostic de l'unanimité de ge_bases : médiane de ses liaisons, puis chaque liaison. */
    if (b->journal && diag) {
        double med[3], tmp[ROB_LIENS];
        size_t ns = 0;
        double siennes[ROB_LIENS][3];
        size_t sl[ROB_LIENS];
        for (size_t i = 0; i < nlk; i++) {
            double signe = lk[i].to == base ? 1.0 : (lk[i].from == base ? -1.0 : 0.0);
            if (signe == 0.0) continue;
            for (int c = 0; c < 3; c++) siennes[ns][c] = signe * marches[i][c];
            sl[ns++] = lk_lien[i];
        }
        for (int c = 0; c < 3; c++) {
            for (size_t i = 0; i < ns; i++) tmp[i] = siennes[i][c];
            qsort(tmp, ns, sizeof *tmp, cmp_double_voies);
            med[c] = ns == 0 ? 0.0 : (ns % 2 ? tmp[ns / 2] : 0.5 * (tmp[ns / 2 - 1] + tmp[ns / 2]));
        }
        double nm = sqrt(med[0] * med[0] + med[1] * med[1] + med[2] * med[2]);
        fprintf(b->journal, "  %6.0f s : confirmation, base %zu, liaisons (projection sur la médiane / travers, en m) :", rel, base);
        size_t bloquees = 0;
        for (size_t i = 0; i < ns; i++) {
            double p = nm > 1e-9 ? (siennes[i][0] * med[0] + siennes[i][1] * med[1] + siennes[i][2] * med[2]) / nm : 0.0;
            double n2 = siennes[i][0] * siennes[i][0] + siennes[i][1] * siennes[i][1] + siennes[i][2] * siennes[i][2];
            double perp = sqrt(fmax(n2 - p * p, 0.0));
            bool bloque = p <= maintien || perp > r->travers * fmax(p, maintien);
            if (bloque) bloquees++;
            fprintf(b->journal, " %zu-%zu %+.3f/%.3f%s", b->rob_liens[sl[i]].a, b->rob_liens[sl[i]].b, p, perp, bloque ? " BLOQUE" : "");
        }
        fprintf(b->journal, " ; %zu bloquent l'unanimité ; %zu non lue(s) sur %zu\n", bloquees, total - ns, total);
    }
    ge_network_config nc;
    ge_network_config_default(&nc);
    for (;;) {
        ge_network_result nr;
        if (nlk == 0 || ge_network_adjust(VP_N_BASES, lk, nlk, &nc, &nr) != GC_OK) break;
        /* Pire liaison : écart entre la marche lue et celle que rend l'ajustement. */
        size_t pire = SIZE_MAX;
        double e_pire = 0.0;
        ecart = 0.0;
        gardees = 0;
        for (size_t i = 0; i < nlk; i++) {
            double e2 = 0.0;
            for (int c = 0; c < 3; c++) {
                double e = lk[i].l[c] - (nr.stations[lk[i].to].u[c] - nr.stations[lk[i].from].u[c]);
                e2 += e * e;
            }
            double e = sqrt(e2);
            if (e > e_pire) {
                e_pire = e;
                pire = i;
            }
            if (lk[i].from == base || lk[i].to == base) {
                gardees++;
                if (e > ecart) ecart = e;
            }
        }
        size_t plus_deplacee = 0;
        for (size_t i = 1; i < nr.n_stations; i++) {
            double a2 = 0.0, b2 = 0.0;
            for (int c = 0; c < 3; c++) {
                a2 += nr.stations[i].u[c] * nr.stations[i].u[c];
                b2 += nr.stations[plus_deplacee].u[c] * nr.stations[plus_deplacee].u[c];
            }
            if (a2 > b2) plus_deplacee = i;
        }
        designee = plus_deplacee == base;
        poids = nr.stations[base].prior_weight;
        ge_geodetic g = ge_geodetic_from_ecef(b->reperes[base]);
        ge_geodetic_to_enu(&g, nr.stations[base].u, u);
        ge_network_result_free(&nr);
        if (pire == SIZE_MAX || e_pire <= ROB_TOL_M || gardees <= 2) break;
        /* Adaptation : la liaison qui contredit est retirée. */
        for (size_t i = pire; i + 1 < nlk; i++) {
            lk[i] = lk[i + 1];
            lk_lien[i] = lk_lien[i + 1];
        }
        nlk--;
        retirees++;
    }
    *out = (rob_confirmation){.gardees = gardees, .lues = lues, .retirees = retirees, .ecart = ecart, .designee = designee, .poids = poids};
    memcpy(out->u, u, sizeof u);
}

/* Règle robuste, à chaque époque vue par ge_bases : déclenchement sur la variation d'une époque,
 * confirmation sur les marches après la fenêtre de maintien, l'une et l'autre par estimation
 * robuste au lieu de l'unanimité. Écrit aussi quelle liaison bloquerait l'unanimité. */
static void robuste_epoque(banc *b, const ge_variation *vars, size_t nv, double t)
{
    const ge_reglages_bases *r = ge_surveillance_bases_reglages(b->surv_vote);
    for (size_t i = 0; i < nv; i++) {
        size_t il = vars[i].lien;
        if (il >= ROB_LIENS) continue;
        b->rob_liens[il].used = true;
        b->rob_liens[il].a = vars[i].a;
        b->rob_liens[il].b = vars[i].b;
        if (vars[i].has_d) {
            for (int c = 0; c < 3; c++) b->rob_liens[il].niveau[c] += vars[i].d_m[c];
        } else {
            b->rob_liens[il].seg++;
            b->rob_liens[il].niveau[0] = b->rob_liens[il].niveau[1] = b->rob_liens[il].niveau[2] = 0.0;
        }
        size_t w = (b->rob_liens[il].h0 + b->rob_liens[il].nh) % ROB_HIST;
        if (b->rob_liens[il].nh == ROB_HIST)
            b->rob_liens[il].h0 = (b->rob_liens[il].h0 + 1) % ROB_HIST;
        else
            b->rob_liens[il].nh++;
        b->rob_liens[il].hist[w].t = t;
        b->rob_liens[il].hist[w].seg = b->rob_liens[il].seg;
        memcpy(b->rob_liens[il].hist[w].niveau, b->rob_liens[il].niveau, sizeof b->rob_liens[il].niveau);
    }
    size_t iv = b->s->reglages.base_visee < VP_N_BASES ? b->s->reglages.base_visee : VP_BASE_VISEE;
    double rel = t - (double)b->s->chauffe;
    double maintien = b->pas_reference <= 5 ? r->maintien_rapide_m : r->maintien_m;
    for (size_t base = 0; base < VP_N_BASES; base++) {
        if (b->rob_bases[base].ecartee) continue;
        double v[ROB_LIENS][3], d[3], ecart;
        bool garde[ROB_LIENS];
        size_t n = 0;
        if (!b->rob_bases[base].suspecte) {
            for (size_t i = 0; i < nv && n < ROB_LIENS; i++) {
                if (!vars[i].has_d) continue;
                double signe = vars[i].b == base ? 1.0 : (vars[i].a == base ? -1.0 : 0.0);
                if (signe == 0.0) continue;
                for (int c = 0; c < 3; c++) v[n][c] = signe * vars[i].d_m[c];
                n++;
            }
            size_t k = estimer_robuste((const double (*)[3])v, n, d, &ecart, garde);
            double norme = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (n >= 2 && k >= 2 && 2 * k > n && norme > r->saut_m) {
                b->rob_bases[base].suspecte = true;
                b->rob_bases[base].t0 = t;
            }
            continue;
        }
        if (t - b->rob_bases[base].t0 < ROB_FENETRE_S) continue;
        b->rob_bases[base].suspecte = false;
        /* Confirmation : marches de toutes les liaisons du réseau sur la fenêtre de maintien,
         * ajustées ensemble par moindres carrés (ge_network_adjust : déplacement de chaque base,
         * les bases étant a priori immobiles). Test local : la liaison qui contredit le plus
         * l'ajustement est retirée, et on recommence. */
        rob_confirmation cf;
        confirmer_reseau(b, base, b->rob_bases[base].t0, t, base == iv, &cf);
        const double *u = cf.u;
        size_t gardees = cf.gardees, lues = cf.lues, retirees = cf.retirees;
        bool designee = cf.designee;
        double poids = cf.poids;
        ecart = cf.ecart;
        double norme = sqrt(u[0] * u[0] + u[1] * u[1] + u[2] * u[2]);
        if (gardees >= 2 && designee && poids < 0.5 && norme > maintien) {
            b->rob_bases[base].ecartee = true;
            if (b->journal)
                fprintf(b->journal,
                        "  %6.0f s : règle robuste, base %zu : mise de côté (est %+.3f, nord %+.3f, haut %+.3f m ; %zu liaisons gardées sur "
                        "%zu lues, %zu retirées dans le réseau ; écart restant %.3f m ; position %s)\n",
                        rel, base, u[0], u[1], u[2], gardees, lues, retirees, ecart, ecart <= ROB_REFUS_M && gardees >= 3 ? "proposée" : "refusée");
        }
    }
}

/* Règle combinée : la différence temporelle de la base seule déclenche (quelle base, quand, dans
 * quel sens), l'ajustement du réseau confirme et chiffre après la fenêtre de maintien. */
static void combinee_epoque(banc *b, double t, bool epoque_reference)
{
    for (size_t base = 0; base < VP_N_BASES && t >= (double)b->s->chauffe; base++) {
        vp_td_base td;
        if (!vp_veille_td(b->veille, base, &td)) continue;
        for (int c = 0; c < 3; c++) {
            b->td_somme[base][c] += td.epoque_nette_enu[c];
            b->td_carre[base][c] += td.epoque_nette_enu[c] * td.epoque_nette_enu[c];
        }
        b->td_n[base]++;
        if (td.pas) b->td_pas[base]++;
        b->td_cumul60[base] = fmax(b->td_cumul60[base], hypot(td.cumul_60s_enu[0], td.cumul_60s_enu[1]));
        b->td_cumul300[base] = fmax(b->td_cumul300[base], hypot(td.cumul_300s_enu[0], td.cumul_300s_enu[1]));
    }
    const ge_reglages_bases *r = ge_surveillance_bases_reglages(b->surv_vote);
    double rel = t - (double)b->s->chauffe;
    double maintien = b->pas_reference <= 5 ? r->maintien_rapide_m : r->maintien_m;
    for (size_t base = 0; base < VP_N_BASES; base++) {
        vp_td_base td;
        if (vp_veille_td(b->veille, base, &td) && td.pas) {
            if (b->journal)
                fprintf(b->journal, "  %6.0f s : différence temporelle, base %zu : pas (est %+.3f, nord %+.3f, haut %+.3f m)\n", rel, base,
                        td.pas_enu[0], td.pas_enu[1], td.pas_enu[2]);
            if (!b->comb_bases[base].ecartee && !b->comb_bases[base].suspecte) {
                b->comb_bases[base].suspecte = true;
                b->comb_bases[base].attend_t0 = true;
                memcpy(b->comb_bases[base].td, td.pas_enu, sizeof td.pas_enu);
            }
        }
        if (!epoque_reference || !b->comb_bases[base].suspecte) continue;
        if (b->comb_bases[base].attend_t0) {
            /* Première époque de référence à partir du pas : c'est elle qui porte la variation. */
            b->comb_bases[base].t0 = t;
            b->comb_bases[base].attend_t0 = false;
        }
        if (t - b->comb_bases[base].t0 < ROB_FENETRE_S) continue;
        b->comb_bases[base].suspecte = false;
        rob_confirmation cf;
        confirmer_reseau(b, base, b->comb_bases[base].t0, t, false, &cf);
        const double *pas = b->comb_bases[base].td;
        double norme = sqrt(cf.u[0] * cf.u[0] + cf.u[1] * cf.u[1] + cf.u[2] * cf.u[2]);
        double accord = cf.u[0] * pas[0] + cf.u[1] * pas[1] + cf.u[2] * pas[2];
        double diff = sqrt((cf.u[0] - pas[0]) * (cf.u[0] - pas[0]) + (cf.u[1] - pas[1]) * (cf.u[1] - pas[1]) + (cf.u[2] - pas[2]) * (cf.u[2] - pas[2]));
        bool confirme = cf.gardees >= 2 && cf.designee && cf.poids < 0.5 && norme > maintien && accord > 0.0;
        if (confirme) b->comb_bases[base].ecartee = true;
        if (b->journal)
            fprintf(b->journal,
                    "  %6.0f s : règle combinée, base %zu : %s (réseau : est %+.3f, nord %+.3f, haut %+.3f m ; %zu liaisons gardées sur %zu "
                    "lues ; écart restant %.3f m ; écart au pas de la différence temporelle %.3f m ; position %s)\n",
                    rel, base, confirme ? "mise de côté" : "non confirmée", cf.u[0], cf.u[1], cf.u[2], cf.gardees, cf.lues, cf.ecart, diff,
                    confirme && cf.ecart <= ROB_REFUS_M && cf.gardees >= 3 && diff <= 0.03 ? "proposée" : "refusée");
    }
}

/* Vote : pour chaque base, nombre de liaisons présentes à cette époque et nombre de liaisons
 * « d'accord » au sens de ge_bases (variation projetée sur la direction médiane au-dessus du
 * seuil de saut, composante de travers bornée). ge_bases exige que toutes soient d'accord. */
static void vote_epoque(banc *b, const ge_variation *vars, size_t nv, size_t k)
{
    const ge_reglages_bases *r = ge_surveillance_bases_reglages(b->surv_vote);
    const vp_scene *s = b->s;
    size_t iv = s->reglages.base_visee < VP_N_BASES ? s->reglages.base_visee : VP_BASE_VISEE;
    bool saut = s->reglages.scenario == VP_SC_BASE_SAUTE && k >= s->chauffe + 1200 && k <= s->chauffe + 1202;
    for (size_t base = 0; base < VP_N_BASES && k >= s->chauffe; base++) {
        double vues[16][3];
        size_t nvu = 0;
        for (size_t i = 0; i < nv && nvu < 16; i++) {
            if (!vars[i].has_d) continue;
            double signe = vars[i].b == base ? 1.0 : (vars[i].a == base ? -1.0 : 0.0);
            if (signe == 0.0) continue;
            for (int c = 0; c < 3; c++) vues[nvu][c] = signe * vars[i].d_m[c];
            nvu++;
        }
        size_t accord = 0;
        if (nvu > 0) {
            double m[3], tmp[16];
            for (int c = 0; c < 3; c++) {
                for (size_t i = 0; i < nvu; i++) tmp[i] = vues[i][c];
                qsort(tmp, nvu, sizeof *tmp, cmp_double_voies);
                m[c] = nvu % 2 ? tmp[nvu / 2] : 0.5 * (tmp[nvu / 2 - 1] + tmp[nvu / 2]);
            }
            double nm = sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]);
            if (nm > 1e-9)
                for (size_t i = 0; i < nvu; i++) {
                    double p = (vues[i][0] * m[0] + vues[i][1] * m[1] + vues[i][2] * m[2]) / nm;
                    double n2 = vues[i][0] * vues[i][0] + vues[i][1] * vues[i][1] + vues[i][2] * vues[i][2];
                    double perp = sqrt(fmax(n2 - p * p, 0.0));
                    if (p > r->saut_m && perp <= r->travers * fmax(p, r->saut_m)) accord++;
                }
        }
        if (saut && base == iv) {
            if (accord > b->vote_saut_accord || b->vote_saut_presentes == 0) {
                b->vote_saut_accord = accord;
                b->vote_saut_presentes = nvu;
            }
        } else if (!(s->reglages.scenario == VP_SC_BASE_SAUTE && k >= s->chauffe + 1200 && k <= s->chauffe + 1202)) {
            /* Hors de l'époque du saut (les voisines de la base qui saute voient aussi une liaison bouger). */
            for (size_t q = 1; q <= accord && q <= VP_N_BASES; q++) b->vote_faux[q]++;
        }
    }
    robuste_epoque(b, vars, nv, (double)k);
}

static const char *const EVENEMENTS[] = {"mise de côté", "revenue", "nouvelle position", "réintégrée", "suivi perdu"};
static const char *const EV_VEILLE[] = {"base écartée", "base revenue", "saut marqué", "quarantaine", "libéré", "pas vu par la base seule", "saut réparé", "événements perdus"};

/* Plus grand déplacement estimé et plus grande variation de l'écart troposphérique de chaque base. */
static void suivre_haut_commun(banc *b, size_t k)
{
    if (k < b->s->chauffe) return;
    for (size_t base = 0; base < VP_N_BASES; base++) {
        if (ecartee_plus(b, base)) continue;
        double enu[3];
        if (vp_veille_deplacement(b->veille, base, enu)) {
            b->dep_plan_max[base] = fmax(b->dep_plan_max[base], hypot(enu[0], enu[1]));
            b->dep_haut_max[base] = fmax(b->dep_haut_max[base], fabs(enu[2]));
        }
        double var;
        if (vp_veille_variation_zwd(b->veille, base, &var)) b->haut_commun_max[base] = fmax(b->haut_commun_max[base], fabs(var));
    }
}

/* Suites d'un détecteur adaptatif (`lequel` : 0 sur le déplacement de la veille, 1 sur la hauteur à troposphère
 * commune) : bases signalées et revenues, écrites au journal ; une base signalée est écartée comme par la veille. */
static void adapt_suites(banc *b, size_t k, int lequel)
{
    const vp_adapt *a = lequel ? b->adapt_haut : b->adapt;
    const char *nom = lequel ? "veille de hauteur à troposphère commune" : "veille adaptative";
    double t = (double)k - (double)b->s->chauffe;
    for (size_t q = 0; q < VP_N_BASES; q++) {
        vp_adapt_base e;
        if (!vp_adapt_etat(a, q, &e)) continue;
        if (vp_adapt_vient_de_signaler(a, q)) {
            b->adapt_signalees[lequel]++;
            b->adapt_par[lequel][q] = true;
            if (b->journal)
                fprintf(b->journal, "  %6.0f s : %s, base %zu : signalée (%s ; écart est %+.3f, nord %+.3f, haut %+.3f m ; bruit mesuré %.1f / %.1f / %.1f mm)\n", t, nom,
                        q, e.cause == VP_ADAPT_PLAN ? "plan" : "hauteur", e.ecart_m[0], e.ecart_m[1], e.ecart_m[2], 1e3 * e.sigma_m[0], 1e3 * e.sigma_m[1],
                        1e3 * e.sigma_m[2]);
        }
        if (vp_adapt_vient_de_revenir(a, q)) {
            b->adapt_revenues[lequel]++;
            b->adapt_par[lequel][q] = false;
            if (b->journal) fprintf(b->journal, "  %6.0f s : %s, base %zu : revenue\n", t, nom, q);
        }
        b->adapt_ecartee[q] = !b->adapt_sans_effet && (b->adapt_par[0][q] || b->adapt_par[1][q]);
    }
}

/* Azimut d'un satellite vu d'une base, par les éphémérides radiodiffusées (pour le réseau à troposphère commune). */
typedef struct {
    const banc *b;
    ge_epoch t;
} ctx_azimut;
static bool azimut_de(void *ctx, size_t base, gc_sat sat, double *az)
{
    const ctx_azimut *c = ctx;
    if (base >= VP_N_BASES) return false;
    const ge_ephemeris *eph = ge_nav_store_select(&c->b->s->run.nav, sat, c->t);
    if (!eph || !ge_eph_healthy(eph)) return false;
    ge_sat_state x = ge_eph_state(eph, c->t);
    double el;
    ge_azimuth_elevation(&c->b->commune_geo[base], c->b->reperes[base], x.pos, az, &el);
    return isfinite(*az);
}

/* Veille à seuils adaptatifs et réseau à troposphère commune : une époque, après la veille des liaisons. `ep` :
 * l'époque du cœur réseau (nul : le réseau à troposphère commune n'est pas lu à cette époque). */
[[nodiscard]] static int adaptative_epoque(banc *b, size_t k, ge_epoch te, const ge_net_epoch *ep)
{
    if (!b->adapt && !b->adapt_haut && !b->deplacements) return GC_OK;
    double enu[VP_N_BASES][3] = {{0.0}}, res[VP_N_BASES][3] = {{0.0}}, haut[VP_N_BASES][3] = {{0.0}}, sigma[VP_N_BASES][3] = {{0.0}};
    bool lue[VP_N_BASES], lue_r[VP_N_BASES] = {false};
    for (size_t q = 0; q < VP_N_BASES; q++) {
        lue[q] = !vp_veille_ecartee(b->veille, q) && vp_veille_deplacement(b->veille, q, enu[q]);
        if (!lue[q]) enu[q][0] = enu[q][1] = enu[q][2] = 0.0;
    }
    if (b->commune && ep) {
        ctx_azimut ctx = {b, te};
        int rc = vp_commune_epoque(b->commune, &b->core, ep, azimut_de, &ctx);
        if (rc != GC_OK) return rc;
        for (size_t q = 0; q < VP_N_BASES; q++) {
            lue_r[q] = vp_commune_deplacement(b->commune, q, res[q], sigma[q]);
            if (!lue_r[q]) res[q][0] = res[q][1] = res[q][2] = 0.0;
            haut[q][2] = res[q][2];
        }
    }
    if (b->deplacements && k % 10 == 0) {
        for (size_t q = 0; q < VP_N_BASES; q++)
            fprintf(b->deplacements, "%.0f,%zu,%d,%.4f,%.4f,%.4f,%d,%d,%.4f,%.4f,%.4f,%.4f\n", (double)k - (double)b->s->chauffe, q, lue[q] ? 1 : 0, enu[q][0], enu[q][1], enu[q][2],
                    vp_veille_ecartee(b->veille, q) ? 1 : 0, lue_r[q] ? 1 : 0, res[q][0], res[q][1], res[q][2], sigma[q][2]);
    }
    if (b->adapt && (!b->adapt_reseau || ep)) {
        int rc = b->adapt_reseau ? vp_adapt_epoque(b->adapt, (double)k, (const double (*)[3])res, lue_r, nullptr) : vp_adapt_epoque(b->adapt, (double)k, (const double (*)[3])enu, lue, nullptr);
        if (rc != GC_OK) return rc;
        adapt_suites(b, k, 0);
        /* Une base dont le bruit est mesuré est jugée par le détecteur : la veille des liaisons ne garde pour elle
         * qu'une garde absolue. Avant, ses seuils livrés restent seuls en service. */
        for (size_t q = 0; q < VP_N_BASES; q++) {
            vp_adapt_base e;
            bool mesuree = vp_adapt_etat(b->adapt, q, &e) && e.etablie && b->adapt_garde_plan_m > 0.0 && b->adapt_garde_haut_m > 0.0 && !b->adapt_sans_effet;
            vp_veille_seuils_base(b->veille, q, mesuree ? b->adapt_garde_plan_m : 0.0, mesuree ? b->adapt_garde_haut_m : 0.0);
        }
    }
    if (b->adapt_haut && ep) {
        int rc = vp_adapt_epoque(b->adapt_haut, (double)k, (const double (*)[3])haut, lue_r, nullptr);
        if (rc != GC_OK) return rc;
        adapt_suites(b, k, 1);
    }
    return GC_OK;
}

static void journal_veille(const banc *b, size_t k)
{
    size_t n;
    const vp_evenement *ev = vp_veille_evenements(b->veille, &n);
    double t = (double)k - (double)b->s->chauffe;
    for (size_t q = 0; ev && q < n; q++) {
        const vp_evenement *e = &ev[q];
        if (e->kind == VP_EV_BASE_PAS_SEULE) continue; /* écrit par la règle combinée */
        if (e->kind == VP_EV_PERDUS) {
            fprintf(b->journal, "  %6.0f s : veille, %.0f %s (mémoire refusée)\n", t, e->valeur_m, EV_VEILLE[e->kind]);
            continue;
        }
        if (e->kind == VP_EV_BASE_ECARTEE || e->kind == VP_EV_BASE_REVENUE) {
            fprintf(b->journal, "  %6.0f s : veille, base %zu : %s (%s ; est %+.3f, nord %+.3f, haut %+.3f m)\n", t, e->base,
                    EV_VEILLE[e->kind], vp_cause_nom(e->cause), e->enu[0], e->enu[1], e->enu[2]);
        } else {
            char nom[8];
            gc_sat_format(e->sat, nom, sizeof nom);
            fprintf(b->journal, "  %6.0f s : veille, base %zu, %s bande %u : %s (%s, %+.3f m)\n", t, e->base, nom,
                    (unsigned)e->bande, EV_VEILLE[e->kind], vp_cause_nom(e->cause), e->valeur_m);
        }
    }
}

int vp_jouer(const vp_scene *s, vp_table *t, FILE *journal)
{
    vp_options_jeu o = {.journal = journal, VP_OPTIONS_LIVREES};
    return vp_jouer_avec(s, t, &o);
}

int vp_jouer_avec(const vp_scene *s, vp_table *t, const vp_options_jeu *o)
{
    if (!s || !t || !o) return GC_ERR_NULL;
    FILE *journal = o->journal;
    banc *b = malloc(sizeof *b);
    if (!b) return GC_ERR_NOMEM;
    int rc = banc_creer(b, s, o);
    vp_mesure (*mes)[VP_N_TRANCHES] = t->m[s->reglages.scenario];
    if (rc == GC_OK && b->sonde)
        fprintf(b->sonde, "t_s,rover,voie,e1_max_m,e1_rms_m,e2_max_m,e2_rms_m,n_sat,sigma_iono_m,sigma_nondisp_m,solution,fixe,"
                          "err_plan_m,err_haut_m,courbure_iono_m,courbure_nd_m,n_courbure\n");
    if (rc == GC_OK && b->diag) fprintf(b->diag, "t_s,lien,a,b,valide,est_m,nord_m,haut_m,w_max,test_global,n_mesures,mdb_if_m,commun_plan_m,commun_sigma_m,commun_lisse_m,zwd_m\n");
    for (size_t k = 0; rc == GC_OK && k < s->n; k++) {
        /* Scène lue par tranches : la tranche de cette époque est chargée par l'appelant. */
        if (k - s->k0 >= s->n_stock) {
            clock_t lecture = clock();
            rc = o && o->avancer ? o->avancer(o->avancer_ctx, k) : GC_ERR_ARG;
            b->cad_hors += clock() - lecture;
            if (rc != GC_OK || k < s->k0 || k - s->k0 >= s->n_stock) {
                if (rc == GC_OK) rc = GC_ERR_ARG;
                break;
            }
        }
        cadence_tour(b, k);
        ge_epoch te = s->run.receivers[0].truth[k - b->s->k0].t;
        const ge_epoch_obs *bases[VP_N_BASES];
        for (size_t q = 0; q < VP_N_BASES; q++) bases[q] = vp_scene_base(s, q, k);
        if (b->br) {
            rc = brouillage_epoque(b, k, te, bases, journal);
            if (rc != GC_OK) break;
        }
        if (b->sans_rovers && k % b->pas_reference != 0) {
            /* Époque que la surveillance de référence ne voit pas : la veille seule la lit (sauf
             * si elle est mise à la même cadence). */
            if (b->veille_au_pas) continue;
            rc = vp_veille_epoque(b->veille, te, bases, VP_N_BASES, &s->run.nav);
            if (rc == GC_OK) brouillage_etats_veille(b, k);
            if (rc == GC_OK) rc = adaptative_epoque(b, k, te, nullptr);
            if (rc == GC_OK && journal) journal_veille(b, k);
            suivre_haut_commun(b, k);
            if (rc == GC_OK) combinee_epoque(b, (double)k, false);
            continue;
        }
        ge_net_epoch ep;
        rc = ge_net_core_process(&b->core, te, bases, VP_N_BASES, &s->run.nav, &ep);
        if (rc != GC_OK) break;
        ge_evenement_base *evs = nullptr;
        size_t nev = 0;
        /* Variations des liaisons (les mêmes pour ge_bases, le vote et la règle robuste). Une
         * liaison peut être faite « lire à l'envers » à l'époque du saut. */
        ge_variation *vars = nullptr;
        size_t nvars = 0;
        rc = ge_surveillance_bases_variations(b->surv_vote, &b->core, &ep, &s->run.nav, te, &vars, &nvars);
        if (rc == GC_OK && b->has_lien_inverse && k == s->chauffe + 1200)
            for (size_t q = 0; q < nvars; q++)
                if ((vars[q].a == b->lien_inverse[0] && vars[q].b == b->lien_inverse[1]) ||
                    (vars[q].a == b->lien_inverse[1] && vars[q].b == b->lien_inverse[0]))
                    for (int c = 0; c < 3; c++) vars[q].d_m[c] = -vars[q].d_m[c];
        if (rc == GC_OK) {
            /* La seconde instance avance elle aussi : ge_bases règle sa lecture des variations
             * sur la cadence qu'il a vue (mode rapide à 1 Hz), les deux doivent lire pareil. */
            ge_evenement_base *ignores = nullptr;
            size_t n_ignores = 0;
            rc = ge_surveillance_bases_avancer(b->surv_vote, te, vars, nvars, (const double (*)[3])b->reperes, VP_N_BASES, &ignores, &n_ignores);
            free(ignores);
        }
        /* ge_bases, tel qu'il est : `noter` (variations puis avancer) ; avec une liaison inversée,
         * les mêmes variations, modifiées. */
        if (rc == GC_OK && !b->has_lien_inverse)
            rc = ge_surveillance_bases_noter(b->surv, &b->core, &ep, &s->run.nav, te, &evs, &nev);
        else if (rc == GC_OK)
            rc = ge_surveillance_bases_avancer(b->surv, te, vars, nvars, (const double (*)[3])b->reperes, VP_N_BASES, &evs, &nev);
        /* Géométrie de chaque liaison ; la règle robuste et le vote ne gardent que les variations
         * lues sur une bonne géométrie (ge_bases, lui, reçoit tout : il n'a pas ce contrôle). */
        if (rc == GC_OK) {
            size_t iv = s->reglages.base_visee < VP_N_BASES ? s->reglages.base_visee : VP_BASE_VISEE;
            bool saut = s->reglages.scenario == VP_SC_BASE_SAUTE && k == s->chauffe + 1200;
            for (size_t q = 0; q < ep.n_links; q++) {
                size_t il = ep.links[q].link;
                if (il >= b->core.n_links) continue;
                size_t la = b->core.links[il].a, lb = b->core.links[il].b;
                geometrie_lien g;
                geometrie_de(b, &ep.links[q], lb, k, &g);
                if (journal && saut && (la == iv || lb == iv))
                    fprintf(journal, "  %6.0f s : à l'époque du saut, liaison %zu-%zu : %zu satellites corrigés avant, %zu gardés (%zu relâchés) ; "
                                     "ceux qui restent : trou d'azimut %.0f°, dilution %.1f%s\n",
                            (double)k - (double)s->chauffe, la, lb, g.avant, g.communs, g.avant > g.communs ? g.avant - g.communs : 0,
                            g.trou_azimut_deg, g.pdop, g.bonne ? "" : " : géométrie refusée");
                for (size_t z = 0; z < nvars; z++)
                    if (vars[z].lien == il && vars[z].has_d && !g.bonne) {
                        vars[z].has_d = false;
                        if (k >= s->chauffe) b->geo_mauvaises++;
                    }
            }
        }
        if (rc == GC_OK && journal)
            for (size_t q = 0; q < nev; q++)
                fprintf(journal, "  %6.0f s : base %zu %s (est %+.3f, nord %+.3f, haut %+.3f m)\n", (double)k - (double)s->chauffe,
                        evs[q].base, evs[q].kind <= GE_EV_SUIVI_PERDU ? EVENEMENTS[evs[q].kind] : "?", evs[q].saut_m[0],
                        evs[q].saut_m[1], evs[q].saut_m[2]);
        free(evs);
        if (rc == GC_OK) vote_epoque(b, vars, nvars, k);
        free(vars);
        /* VBS+ : la veille d'abord, puis le cœur réseau sur les mesures propres. */
        ge_net_epoch ep_plus = {0};
        bool has_ep_plus = false;
        if (rc == GC_OK) rc = vp_veille_epoque(b->veille, te, bases, VP_N_BASES, &s->run.nav);
        if (rc == GC_OK) brouillage_etats_veille(b, k);
        if (rc == GC_OK) rc = adaptative_epoque(b, k, te, &ep);
        if (rc == GC_OK) combinee_epoque(b, (double)k, true);
        if (rc == GC_OK && b->sans_rovers) {
            if (journal) journal_veille(b, k);
            suivre_haut_commun(b, k);
            ge_net_epoch_free(&ep);
            continue;
        }
        if (rc == GC_OK) {
            if (journal) journal_veille(b, k);
            suivre_haut_commun(b, k);
            for (size_t q = 0; q < VP_N_BASES; q++) {
                b->propres[q] = vp_veille_propre(b->veille, q);
                b->propres_temoin[q] = b->propres[q];
                /* Une base que la station témoin tient pour fausse se tait pour le réseau. */
                if (b->temoin_ecartee[q] || b->adapt_ecartee[q] || b->br_ecartee[q]) b->propres[q] = nullptr;
                double enu[3];
                if (k >= s->chauffe && !ecartee_plus(b, q) && vp_veille_deplacement(b->veille, q, enu)) {
                    b->dep_plan_max[q] = fmax(b->dep_plan_max[q], hypot(enu[0], enu[1]));
                    b->dep_haut_max[q] = fmax(b->dep_haut_max[q], fabs(enu[2]));
                    double pa[2];
                    if (vp_veille_deplacement_anticipe(b->veille, q, pa)) b->dep_anticipe_max[q] = fmax(b->dep_anticipe_max[q], hypot(pa[0], pa[1]));
                }
            }
            /* Jugement des bases par la station témoin : son verdict vaut dès l'époque suivante. */
            if (b->has_temoin && b->temoin_par_base) {
                rc = temoin_bases_epoque(b, k, te);
                if (rc != GC_OK) break;
            }
            rc = ge_net_core_process(&b->core_plus, te, b->propres, VP_N_BASES, &s->run.nav, &ep_plus);
            has_ep_plus = rc == GC_OK;
            /* Niveau commun des ambiguïtés : relevé sur chaque liaison, à chaque époque. */
            if (rc == GC_OK && b->niveau) rc = vp_niveau_epoque(b->niveau, &b->core_plus, &ep_plus, b->propres, VP_N_BASES, &s->run.nav, (double)k);
            /* PPP-RTK : l'état du réseau de cette époque, sur toutes les bases utilisables. Le pivot (la base dont
             * l'état porte l'horloge) reste le même tant qu'il parle. */
            if (rc == GC_OK && b->etat_mode != 0 && b->niveau) {
                bool utiles[VP_N_BASES];
                size_t pivot = SIZE_MAX;
                for (size_t q = 0; q < VP_N_BASES; q++) utiles[q] = b->propres[q] != nullptr && !ecartee_plus(b, q);
                if (b->has_etat_pivot && utiles[b->etat_pivot]) pivot = b->etat_pivot;
                for (size_t q = 0; q < VP_N_BASES && pivot == SIZE_MAX; q++)
                    if (utiles[q]) pivot = q;
                b->has_etat = false;
                int re = pivot == SIZE_MAX ? GC_NONE : pr_etat_estimer(&b->etat_r, &b->etat_rm, &b->core_plus, b->propres, utiles, VP_N_BASES, b->niveau,
                                                                       &s->run.nav, pivot, b->etat);
                if (re < 0) rc = re;
                if (re == GC_OK) {
                    b->has_etat = true;
                    b->has_etat_pivot = true;
                    b->etat_pivot = pivot;
                    if (k >= s->chauffe) {
                        /* Taille du flux d'état de cette époque (un seul flux pour toute la région). */
                        uint8_t *octets = nullptr;
                        size_t n_octets = 0;
                        rc = pr_diffusion_encoder(b->etat_diffusion, b->etat, &octets, &n_octets, nullptr);
                        free(octets);
                        b->etat_estimes++;
                        b->etat_octets += n_octets;
                        b->etat_rejets += b->etat->n_rejets;
                    }
                } else if (k >= s->chauffe) {
                    b->etat_sans++;
                }
            }
            /* Veille de hauteur : lue sur les entiers fixés du cœur réseau ; son verdict vaut dès l'époque suivante. */
            if (rc == GC_OK && b->hauteur) {
                rc = vp_hauteur_epoque(b->hauteur, &b->core_plus, &ep_plus, (double)k);
                for (size_t q = 0; rc == GC_OK && q < VP_N_BASES; q++) {
                    vp_hauteur_base hb;
                    if (!vp_hauteur_etat(b->hauteur, q, &hb)) continue;
                    if (vp_hauteur_vient_d_ecarter(b->hauteur, q)) {
                        b->hauteur_ecartees++;
                        if (journal)
                            fprintf(journal, "  %6.0f s : veille de hauteur, base %zu : écartée (écart au réseau %+.3f m)\n",
                                    (double)k - (double)s->chauffe, q, hb.ecart_m);
                    }
                    if (k >= s->chauffe && hb.lue && hb.etablie && !hb.ecartee) b->hauteur_max[q] = fmax(b->hauteur_max[q], fabs(hb.ecart_m));
                }
            }
            /* Journal des métriques : bases, événements de la veille, liaisons et triangles, accord des entiers. */
            if (rc == GC_OK && b->tele) {
                size_t nev = 0;
                const vp_evenement *ev = vp_veille_evenements(b->veille, &nev);
                vp_telemetrie_epoque(b->tele, te);
                for (size_t q = 0; ev && q < nev; q++) {
                    if (ev[q].kind == VP_EV_BASE_ECARTEE && ev[q].base < VP_N_BASES) b->cause_ecart[ev[q].base] = ev[q].cause;
                    /* Une mise à l'écart est peut-être parmi les événements perdus : plus aucune cause n'est sûre. */
                    if (ev[q].kind == VP_EV_PERDUS)
                        for (size_t z = 0; z < VP_N_BASES; z++) b->cause_ecart[z] = VP_CAUSE_AUCUNE;
                }
                for (size_t q = 0; q < VP_N_BASES; q++)
                    vp_telemetrie_base(b->tele, q, b->propres_temoin[q] != nullptr, ecartee_plus(b, q), b->cause_ecart[q]);
                rc = vp_telemetrie_veille(b->tele, ev, ev ? nev : 0);
                if (rc == GC_OK) rc = vp_telemetrie_reseau(b->tele, &b->core_plus, &ep_plus);
                if (rc == GC_OK && b->niveau) {
                    vp_bilan_niveau bn;
                    vp_niveau_bilan(b->niveau, &bn);
                    vp_telemetrie_fermeture(b->tele, bn.mesures, bn.mesures ? sqrt(bn.ecart_carre / (double)bn.mesures) : 0.0, bn.ecart_max_cycles, bn.conflits);
                }
            }
            /* Terme d'altitude de la troposphère : une pente pour tout le réseau, vue de la première
             * base qui parle, lissée (constante de temps de cinq minutes). */
            if (rc == GC_OK && b->altitude) {
                bool utiles[VP_N_BASES];
                size_t ancre = SIZE_MAX;
                for (size_t q = 0; q < VP_N_BASES; q++) {
                    utiles[q] = b->propres[q] != nullptr && !ecartee_plus(b, q);
                    if (utiles[q] && ancre == SIZE_MAX) ancre = q;
                }
                vp_altitude alt;
                int ra = ancre == SIZE_MAX ? GC_NONE : vp_tropo_altitude(&b->core_plus, &ep_plus, te, ancre, utiles, b->coords, VP_N_BASES, true, &alt);
                if (ra == GC_NONE && ancre != SIZE_MAX) ra = vp_tropo_altitude(&b->core_plus, &ep_plus, te, ancre, utiles, b->coords, VP_N_BASES, false, &alt);
                if (ra < 0) rc = ra;
                if (ra == GC_OK) {
                    b->pente_n++;
                    double a = fmax(1.0 / 300.0, 1.0 / (double)b->pente_n);
                    b->pente = b->has_pente ? b->pente + a * (alt.pente - b->pente) : alt.pente;
                    b->has_pente = true;
                    if (k >= s->chauffe) {
                        b->pente_min = b->pente_vues ? fmin(b->pente_min, b->pente) : b->pente;
                        b->pente_max = b->pente_vues ? fmax(b->pente_max, b->pente) : b->pente;
                        b->pente_somme += b->pente;
                        b->pente_vues++;
                    }
                } else if (k >= s->chauffe) {
                    b->pente_refus++;
                }
            }
        }
        if (rc == GC_OK && s->has_verite && k >= s->chauffe) {
            ge_truth_stats_compare(&b->verite[0], &b->core, &ep, &s->verite, k);
            ge_truth_stats_compare(&b->verite[1], &b->core_plus, &ep_plus, &s->verite, k);
        }
        if (rc == GC_OK && b->diag)
            for (size_t q = 0; q < b->core.n_links; q++) {
                vp_diag_lien dl;
                if (!vp_veille_diag_lien(b->veille, q, &dl)) continue;
                fprintf(b->diag, "%.0f,%zu,%zu,%zu,%d,%.4f,%.4f,%.4f,%.2f,%.1f,%zu,%.4f,%.4f,%.4f,%.4f,%.4f\n", (double)k - (double)s->chauffe,
                        q, b->core.links[q].a, b->core.links[q].b, dl.valide ? 1 : 0, dl.enu[0], dl.enu[1], dl.enu[2],
                        dl.residu_max_sigmas, dl.test_global, dl.n_mesures, dl.mdb_if_m, dl.commun_plan_m, dl.commun_sigma_m,
                        dl.commun_lisse_m, dl.zwd_m);
            }
        /* VBS par tuiles : une époque pour tous les rovers. */
        gv_envoi *envois = nullptr;
        size_t n_envois = 0;
        if (rc == GC_OK) {
            gv_reseau_tuiles rt = {.core = &b->core, .epoch = &ep, .nav = &s->run.nav, .bases = bases, .n_bases = VP_N_BASES, .t = te};
            gv_gardes gardes = {.bases = b->surv, .temoin = nullptr};
            rc = gv_service_tuiles_epoque(b->tuiles, &rt, &gardes, &envois, &n_envois);
        }
        for (size_t ir = 0; rc == GC_OK && ir < b->n_rovers; ir++) {
            correction c;
            if (b->has_temoin && ir == b->temoin) {
                rc = temoin_epoque(b, k, te, &ep_plus);
                continue;
            }
            vp_mesure *m = &mes[VP_VOIE_BASE][b->tranche[ir]];
            voie_base(b, ir, k, &c);
            rc = rover_epoque(b, ir, VP_VOIE_BASE, &c, k, m);
            if (rc != GC_OK) break;

            gv_decision d;
            bool a_liberer = false;
            m = &mes[VP_VOIE_VRS][b->tranche[ir]];
            rc = voie_vrs(b, false, ir, k, &ep, bases, &d, &a_liberer, &c);
            if (rc == GC_OK) rc = rover_epoque(b, ir, VP_VOIE_VRS, &c, k, m);
            if (rc == GC_OK) sonde_ecrire(b, ir, k, VP_VOIE_VRS, &c, &d, a_liberer, &b->core, &ep);
            if (a_liberer) gv_decision_free(&d);
            if (rc != GC_OK) break;

            m = &mes[VP_VOIE_VBS][b->tranche[ir]];
            voie_vbs(b, ir, k, envois, n_envois, &c);
            rc = rover_epoque(b, ir, VP_VOIE_VBS, &c, k, m);
            if (rc != GC_OK) break;

            a_liberer = false;
            m = &mes[VP_VOIE_PLUS][b->tranche[ir]];
            rc = voie_vrs(b, true, ir, k, &ep_plus, b->propres, &d, &a_liberer, &c);
            if (rc == GC_OK) rc = livrer_plus(b, ir, k, &c, m);
            if (rc == GC_OK) sonde_ecrire(b, ir, k, VP_VOIE_PLUS, &c, &d, a_liberer, &b->core_plus, &ep_plus);
            if (rc == GC_OK && b->erreurs && k >= s->chauffe) {
                const rover *rv = &b->rovers[ir][VP_VOIE_PLUS];
                fprintf(b->erreurs, "%zu,%zu,%d,%d,%d,%.4f,%.4f\n", k - s->chauffe, ir, c.obs ? 1 : 0, rv->has_sol ? 1 : 0, rv->has_sol && rv->fixe ? 1 : 0,
                        rv->has_sol ? hypot(rv->err[0], rv->err[1]) : -1.0, rv->has_sol ? rv->err[2] : 0.0);
            }
            if (a_liberer) gv_decision_free(&d);
        }
        gv_envois_free(envois, n_envois);
        ge_net_epoch_free(&ep);
        if (has_ep_plus) ge_net_epoch_free(&ep_plus);
        /* Fichier d'état : toutes les 10 s du temps des données (contrat 22). */
        if (rc == GC_OK && b->tele && b->etat_chemin && k % 10 == 0) rc = vp_telemetrie_ecrire(b->tele, b->etat_chemin, (double)time(nullptr));
    }
    if (rc == GC_OK && b->tele && b->etat_chemin) rc = vp_telemetrie_ecrire(b->tele, b->etat_chemin, (double)time(nullptr));
    cadence_tour(b, SIZE_MAX);
    /* Derniers départs à froid encore ouverts. */
    if (rc == GC_OK)
        for (size_t ir = 0; ir < b->n_rovers; ir++) {
            if (b->has_temoin && ir == b->temoin) continue;
            for (size_t v = 0; v < VP_N_VOIES; v++) {
                fermer_depart(&b->rovers[ir][v], &mes[v][b->tranche[ir]], par_rover(b, 1, ir, v), s->n);
                rover_b *r2 = &b->rovers2[ir][v];
                if (b->table2 && r2->depart_ouvert && !r2->depart_fixe) {
                    vp_noter_depart(&b->table2->m[s->reglages.scenario][v][b->tranche[ir]], false, 0.0);
                    if (par_rover(b, 2, ir, v)) vp_noter_depart(par_rover(b, 2, ir, v), false, 0.0);
                }
                r2->depart_ouvert = false;
            }
        }
    if (rc == GC_OK && journal && s->reglages.systemes != VP_SYS_DEFAUT && !b->sans_rovers) {
        /* Ce que chaque voie a servi, en moyenne par époque et par rover. */
        char lettres[8];
        vp_sys_nom(s->reglages.systemes, lettres);
        fprintf(journal, "  constellations de la scène : %s ; satellites servis par époque et par rover (GPS/Galileo/BeiDou/GLONASS) :", lettres);
        for (size_t v = 0; v < VP_N_VOIES; v++) {
            double ne = b->servis_epoques[v] ? (double)b->servis_epoques[v] : 1.0;
            fprintf(journal, " %s %.1f/%.1f/%.1f/%.1f%s", VP_VOIES[v], (double)b->servis[v][0] / ne, (double)b->servis[v][1] / ne, (double)b->servis[v][2] / ne,
                    (double)b->servis[v][3] / ne, v + 1 < VP_N_VOIES ? " ;" : "\n");
        }
    }
    if (rc == GC_OK && b->par_rover_f) {
        /* Compteurs par rover : une ligne par rover d'évaluation, par rover et par voie. */
        fprintf(b->par_rover_f, "evaluateur,rover,nom,profil,base_km,tranche,voie,epoques,sans_correction,trous,solutions,fixees,fausses,hors_sigma,bascules,"
                                "departs,departs_sans_fix,somme_h2,somme_v2\n");
        for (int ev = 1; ev <= 2; ev++) {
            if ((ev == 1 && b->sans_rover1) || (ev == 2 && !b->table2)) continue;
            for (size_t ir = 0; ir < b->n_rovers; ir++) {
                if (b->has_temoin && ir == b->temoin) continue;
                char profil[8];
                vp_sys_nom(s->reglages.profils[ir], profil);
                for (size_t v = 0; v < VP_N_VOIES; v++) {
                    const vp_mesure *x = par_rover(b, ev, ir, v);
                    fprintf(b->par_rover_f, "%d,%zu,%.*s,%s,%.3f,%zu,%s,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.9g,%.9g\n", ev, ir,
                            (int)s->recepteurs[VP_N_BASES + ir].name.len, s->recepteurs[VP_N_BASES + ir].name.s, profil,
                            distance(b->rover_pos[ir], b->reperes[b->proches[ir][0]]) / 1000.0, b->tranche[ir], VP_VOIES[v],
                            (unsigned long long)x->epoques, (unsigned long long)x->sans_correction, (unsigned long long)x->trous,
                            (unsigned long long)x->solutions, (unsigned long long)x->fixees, (unsigned long long)x->fausses,
                            (unsigned long long)x->hors_sigma, (unsigned long long)x->bascules, (unsigned long long)x->departs,
                            (unsigned long long)x->departs_sans_fix, x->somme_h2, x->somme_v2);
                }
            }
        }
    }
    if (rc == GC_OK && b->rtcm) {
        vp_sortie_compteurs e;
        vp_flux_compteurs l;
        bilan_sortie(b, &e, &l, nullptr);
        if (o->bilan_sortie) *o->bilan_sortie = e;
        if (o->bilan_flux) *o->bilan_flux = l;
    }
    if (rc == GC_OK && journal && b->rtcm) {
        /* Sortie RTCM : ce que la sortie a émis et ce que le lecteur a relu, tous rovers confondus. */
        vp_sortie_compteurs e;
        vp_flux_compteurs l;
        double duree_s;
        bilan_sortie(b, &e, &l, &duree_s);
        fprintf(journal, "  sortie RTCM : %llu époques émises, %llu sans rien à servir, %llu hors grille, %llu répétées ou en arrière, %llu vides ; "
                         "%llu trous (%llu époques manquantes, le plus long %.0f s) ; écart à la grille %.3f ms au plus ; "
                         "%llu envois des messages de station (%.0f s au plus entre deux), %llu références ; "
                         "%llu signaux émis, %llu sauts signalés, %llu non portés par le MSM7 ; %.0f octets par seconde et par rover\n",
                (unsigned long long)e.emises, (unsigned long long)e.rien, (unsigned long long)e.hors_grille, (unsigned long long)e.retours,
                (unsigned long long)e.vides, (unsigned long long)e.trous, (unsigned long long)e.epoques_manquantes, e.plus_long_trou_s,
                1e3 * e.ecart_grille_max_s, (unsigned long long)e.messages_station, e.station_max_s, (unsigned long long)e.changements_reference,
                (unsigned long long)e.signaux, (unsigned long long)e.sauts, (unsigned long long)e.non_emis,
                duree_s > 0.0 ? (double)e.octets / duree_s : 0.0);
        fprintf(journal, "  flux relu : %llu époques, %llu références, %llu trous (%llu époques manquantes, le plus long %.0f s), %.0f s au plus entre deux annonces de la station ; "
                         "défauts : %llu (mesures sans station %llu, numéros mêlés %llu, positions en désaccord %llu, antennes en désaccord %llu, hors grille %llu, "
                         "répétées %llu, époques jamais fermées %llu, illisibles %llu, verrouillage non remis à zéro %llu, CRC faux %llu)\n",
                (unsigned long long)l.epoques, (unsigned long long)l.references, (unsigned long long)l.trous, (unsigned long long)l.epoques_manquantes,
                l.plus_long_trou_s, l.station_max_s, (unsigned long long)vp_flux_defauts(&l), (unsigned long long)l.mesures_sans_station,
                (unsigned long long)l.numeros_meles, (unsigned long long)l.positions_incoherentes, (unsigned long long)l.antennes_incoherentes,
                (unsigned long long)l.hors_grille, (unsigned long long)l.retours, (unsigned long long)l.epoques_ouvertes,
                (unsigned long long)l.illisibles, (unsigned long long)l.verrous_non_remis, (unsigned long long)l.crc_faux);
    }
    if (rc == GC_OK && journal && b->continuite > 0) {
        fprintf(journal, "  continuité (%s) : %llu ruptures voulues (base écartée) ; %llu changements d'ancre ; %llu signaux émis, dont %llu marqués d'un saut (%llu aux changements d'ancre) ; %llu signaux retirés ; %llu satellites retirés pour désaccord du réseau ; %llu parts communes de signal recalées (%.3f m au plus) ; "
                         "%llu époques-rover servies par le plan des bases restantes, %llu refusées (essais : %llu trop peu de bases, %llu trop peu de satellites, %llu champ trop courbe), %llu sans plan possible, %llu hors de portée (plus grand écart d'une base au plan : %.0f mm) ; %llu époques-rover servies en proximité ; %llu au bord (plan en extrapolation) ; %llu sans phase (base seule trop loin) ; %llu en pont de proximité\n",
                b->continuite == 2 ? "niveau commun" : "sans table", (unsigned long long)b->em_ruptures, (unsigned long long)b->em_changements, (unsigned long long)b->em_signaux,
                (unsigned long long)b->em_sauts, (unsigned long long)b->em_sauts_au_changement, (unsigned long long)b->em_retires,
                (unsigned long long)b->em_malsains,
                (unsigned long long)b->em_recalages, b->em_recalage_max_m,
                (unsigned long long)b->plan_epoques, (unsigned long long)b->plan_refus, (unsigned long long)b->plan_refus_bases,
                (unsigned long long)b->plan_refus_sats, (unsigned long long)b->plan_refus_courbe, (unsigned long long)b->plan_sans,
                (unsigned long long)b->plan_hors_portee, 1e3 * b->plan_ecart_max_m, (unsigned long long)b->proche_epoques,
                (unsigned long long)b->bord_epoques, (unsigned long long)b->loin_epoques, (unsigned long long)b->pont_epoques);
        if (b->niveau) {
            vp_bilan_niveau bn;
            vp_niveau_bilan(b->niveau, &bn);
            fprintf(journal, "  niveau commun : %llu mesures de liaison accordées (écart à l'entier : %.3f cycle en moyenne quadratique, %.3f au plus) ; %llu niveaux posés, %llu réparés, "
                             "%llu références nouvelles ; %llu (base, signal, époque) en désaccord, non émis\n",
                    (unsigned long long)bn.mesures, bn.mesures ? sqrt(bn.ecart_carre / (double)bn.mesures) : 0.0, bn.ecart_max_cycles,
                    (unsigned long long)bn.poses, (unsigned long long)bn.reparations, (unsigned long long)bn.references, (unsigned long long)bn.conflits);
        }
    }
    if (rc == GC_OK && journal && b->plan_n > 0)
        fprintf(journal, "  plan des bases restantes, écart brut des bases au plan (ionosphère, avant retrait) : pire satellite %.0f mm en moyenne, %.0f mm au plus ; "
                         "satellite médian %.0f mm en moyenne ; %.1f satellites écartés par époque, %.1f pour courbure au point\n",
                1e3 * b->plan_brut_somme_m / (double)b->plan_n, 1e3 * b->plan_brut_max_m, 1e3 * b->plan_median_somme_m / (double)b->plan_n,
                b->plan_ecartes_somme / (double)b->plan_n, b->plan_courbes_somme / (double)b->plan_n);
    if (rc == GC_OK && journal && b->altitude)
        fprintf(journal, "  altitude : pente du reste troposphérique zénithal %.1f mm par km en moyenne (de %.1f à %.1f) sur %llu époques ; %llu époques sans estimation\n",
                b->pente_vues ? 1e6 * b->pente_somme / (double)b->pente_vues : 0.0, 1e6 * b->pente_min, 1e6 * b->pente_max,
                (unsigned long long)b->pente_vues, (unsigned long long)b->pente_refus);
    if (rc == GC_OK && journal && b->krigeage_partout)
        fprintf(journal, "  krigeage : %llu époques-rover servies par krigeage sur toutes les bases (à la place du triangle)\n",
                (unsigned long long)b->kriges_epoques);
    if (rc == GC_OK && journal && (b->bord_gain_vu > 0.0 || b->plan_refus_loin > 0))
        fprintf(journal, "  bord du réseau : gain d'extrapolation du plan (satellite médian) %.2f au plus ; %llu époques-rover refusées pour extrapolation trop lointaine\n",
                b->bord_gain_vu, (unsigned long long)b->plan_refus_loin);
    if (rc == GC_OK && journal && b->has_temoin && b->temoin_par_base) {
        fprintf(journal, "  station témoin, jugement par base (époques fixées / fausses) :");
        for (size_t q = 0; q < VP_N_BASES; q++)
            if (b->temoin_bases_fixes[q] || b->temoin_bases_fausses[q])
                fprintf(journal, " B%zu %llu/%llu", q, (unsigned long long)b->temoin_bases_fixes[q], (unsigned long long)b->temoin_bases_fausses[q]);
        fprintf(journal, " ; %llu bases écartées\n", (unsigned long long)b->temoin_bases_retraits);
    }
    if (rc == GC_OK && journal && b->has_temoin)
        fprintf(journal, "  station témoin : %llu époques fixées, dont %llu fausses ; %llu retraits de la zone ; %llu époques-rover repassées sur la base la plus proche%s\n",
                (unsigned long long)b->temoin_fixes, (unsigned long long)b->temoin_fausses, (unsigned long long)b->temoin_retraits,
                (unsigned long long)b->temoin_epoques, b->temoin_sans_garde ? " (garde éteinte)" : "");
    ri_bilan tous;
    ri_bilan_init(&tous, 1.0);
    if (rc == GC_OK && b->protection) {
        for (size_t ir = 0; ir < VP_MAX_ROVERS; ir++) ri_bilan_fusionner(&tous, &b->protection_bilan[ir]);
        if (o->protection_bilan) *o->protection_bilan = tous;
    }
    if (rc == GC_OK && journal) {
        fprintf(journal, "  veille, plus grand déplacement estimé d'une base non écartée (plan/haut/plan anticipé, mm) :");
        for (size_t q = 0; q < VP_N_BASES; q++)
            fprintf(journal, " B%zu %.0f/%.0f/%.0f", q, 1e3 * b->dep_plan_max[q], 1e3 * b->dep_haut_max[q], 1e3 * b->dep_anticipe_max[q]);
        fprintf(journal, " ; quarantaines en cours : %zu ; époques en mode dégradé (courbure) : %llu\n",
                vp_veille_n_quarantaines(b->veille), (unsigned long long)b->degrade_epoques);
        fprintf(journal, "  refixations demandées aux rovers : %llu\n", (unsigned long long)b->refixations);
        if (b->etat_mode != 0)
            fprintf(journal, "  PPP-RTK (station d'état, mode %s) : état estimé à %llu époques, pas d'état à %llu ; %llu époques-rover servies par la station d'état, "
                             "%llu refusées (moins de sept satellites sûrs), %llu satellites refusés pour incertitude ; incertitude ionosphérique médiane %.1f mm en moyenne, "
                             "%.1f mm au pire satellite rendu ; rover jusqu'à %.1f km hors des bases ; %llu mesures de base écartées ; flux d'état : %.0f octets par seconde pour la région\n",
                    b->etat_mode == 2 ? "partout" : b->etat_mode == 3 ? "loin" : "secours", (unsigned long long)b->etat_estimes, (unsigned long long)b->etat_sans, (unsigned long long)b->etat_epoques,
                    (unsigned long long)b->etat_refus, (unsigned long long)b->etat_incertains,
                    b->etat_epoques ? 1e3 * b->etat_sigma_somme / (double)b->etat_epoques : 0.0, 1e3 * b->etat_sigma_max, b->etat_hors_max_km,
                    (unsigned long long)b->etat_rejets, b->etat_estimes ? (double)b->etat_octets / (double)b->etat_estimes : 0.0);
        if (b->hauteur) {
            fprintf(journal, "  veille de hauteur : %llu bases écartées ; plus grand écart au réseau d'une base non écartée (mm) :",
                    (unsigned long long)b->hauteur_ecartees);
            for (size_t q = 0; q < VP_N_BASES; q++) fprintf(journal, " B%zu %.0f", q, 1e3 * b->hauteur_max[q]);
            fprintf(journal, "\n");
        }
        if (b->adapt)
            fprintf(journal, "  veille adaptative : %llu bases signalées, %llu revenues\n", (unsigned long long)b->adapt_signalees[0], (unsigned long long)b->adapt_revenues[0]);
        if (b->adapt_haut)
            fprintf(journal, "  veille de hauteur à troposphère commune : %llu bases signalées, %llu revenues\n", (unsigned long long)b->adapt_signalees[1],
                    (unsigned long long)b->adapt_revenues[1]);
        if (b->protection) {
            fprintf(journal, "  niveau de protection (risque %.0e par époque, limites d'alerte %.0f cm en plan et %.0f cm en hauteur) : %llu époques, %llu fixées ; "
                             "rayon utilisable (sans alerte) à %llu époques ; erreur vraie au-delà du rayon à %llu époques, dont %llu sans alerte ; "
                             "erreur au-delà de la limite sans alerte à %llu époques en %llu fois, la plus longue de %.0f s ; rayon en plan, époques sans alerte : "
                             "médiane %.1f cm, 95 %% sous %.1f cm ; pire erreur / rayon sans alerte : %.2f\n",
                    b->protection->risque, 100.0 * b->protection->limite_plan_m, 100.0 * b->protection->limite_haut_m, (unsigned long long)tous.epoques,
                    (unsigned long long)tous.fixees, (unsigned long long)tous.utiles, (unsigned long long)tous.depassements,
                    (unsigned long long)tous.depassements_utiles, (unsigned long long)tous.trompeuses, (unsigned long long)tous.episodes, tous.delai_max_s,
                    tous.utiles ? 100.0 * ri_bilan_rayon_plan(&tous, 50.0) : 0.0, tous.utiles ? 100.0 * ri_bilan_rayon_plan(&tous, 95.0) : 0.0, tous.pire_rapport);
        }
        uint64_t repares = 0, laisses = 0;
        double reste_max = 0.0;
        for (size_t q = 0; q < VP_N_BASES; q++) {
            uint64_t r1, r2;
            vp_veille_reparations(b->veille, q, &r1, &r2);
            repares += r1;
            laisses += r2;
            reste_max = fmax(reste_max, vp_veille_reparation_reste_max(b->veille, q));
        }
        fprintf(journal, "  sauts de cycle des bases : %llu réparés, %llu laissés marqués (reste trop loin d'un entier) ; plus grand reste d'un saut réparé : %.3f cycle\n",
                (unsigned long long)repares, (unsigned long long)laisses, reste_max);
    }
    if (rc == GC_OK && journal) {
        fprintf(journal, "  vote, à l'époque du saut : %zu liaisons d'accord sur %zu présentes ; hors saut, (base, époque) avec au moins k liaisons d'accord :",
                b->vote_saut_accord, b->vote_saut_presentes);
        for (size_t q = 1; q <= 6; q++) fprintf(journal, " k=%zu %llu", q, (unsigned long long)b->vote_faux[q]);
        fprintf(journal, "\n");
    }
    if (rc == GC_OK && journal) {
        fprintf(journal, "  différence temporelle par base seule, mouvement commun retiré (moyenne est/nord/haut puis écart-type, mm par époque ; pas vus ; plus grand cumul en plan sur 60 s / 300 s, mm) :");
        for (size_t q = 0; q < VP_N_BASES; q++) {
            double n = b->td_n[q] ? (double)b->td_n[q] : 1.0, m[3], e[3];
            for (int c = 0; c < 3; c++) {
                m[c] = b->td_somme[q][c] / n;
                e[c] = sqrt(fmax(b->td_carre[q][c] / n - m[c] * m[c], 0.0));
            }
            fprintf(journal, " B%zu %+.2f/%+.2f/%+.2f %.2f/%.2f/%.2f %llu %.0f/%.0f ;", q, 1e3 * m[0], 1e3 * m[1], 1e3 * m[2], 1e3 * e[0], 1e3 * e[1],
                    1e3 * e[2], (unsigned long long)b->td_pas[q], 1e3 * b->td_cumul60[q], 1e3 * b->td_cumul300[q]);
        }
        fprintf(journal, "\n");
    }
    if (rc == GC_OK && journal) {
        fprintf(journal, "  veille, plus grande variation de l'écart troposphérique d'une base non écartée (médiane de ses liaisons, mm) :");
        for (size_t q = 0; q < VP_N_BASES; q++) fprintf(journal, " B%zu %.0f", q, 1e3 * b->haut_commun_max[q]);
        fprintf(journal, "\n");
    }
    if (rc == GC_OK && journal) {
        fprintf(journal, "  garde de courbure, gain de bruit de la mesure par rover (géométrie) :");
        for (size_t ir = 0; ir < b->n_rovers; ir++) fprintf(journal, " %.2f", b->gain_courbure[ir]);
        fprintf(journal, "\n");
    }
    if (rc == GC_OK && journal)
        fprintf(journal, "  contrôle de géométrie : %llu variations de liaison écartées de la règle robuste\n", (unsigned long long)b->geo_mauvaises);
    if (rc == GC_OK && journal && s->has_verite)
        for (int q = 0; q < 2; q++)
            fprintf(journal,
                    "  entiers du réseau, cœur %s : %llu vérifiés ; voie large fausse %llu ; voie étroite fausse %llu, dont "
                    "fermée (servie) %llu\n",
                    q ? "VBS+" : "de référence", (unsigned long long)b->verite[q].nl_checked,
                    (unsigned long long)b->verite[q].wl_wrong, (unsigned long long)b->verite[q].nl_wrong,
                    (unsigned long long)b->verite[q].nl_wrong_closed);
    banc_liberer(b);
    free(b);
    return rc;
}
