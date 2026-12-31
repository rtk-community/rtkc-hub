#define _POSIX_C_SOURCE 200809L
#include "vbs_plus/vp_veille.h"
#include "vbs_plus/vp_horloge.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_time.h"
#include "gnss_vrs/gv_tropo.h"

#define PI 3.14159265358979323846
#define NB 3                       /* bandes suivies par constellation */
#define NP 2                       /* paires sans ionosphère : (0,1) et (0,2) */
#define NS (5 + VP_V_MAX_AMB)      /* état d'une liaison : horloge, déplacement, tropo, ambiguïtés */
#define I_CLK 0
#define I_DEP 1
#define I_ZWD 4
#define I_AMB 5
#define MAX_EV 256
#define MAX_QUAR 128
#define MAX_TD (VP_V_MAX_SATS * NB)
#define TD_HIST 320                /* mémoire des déplacements d'une époque d'une base seule */
#define ZWD_N 128                  /* relevés de l'écart troposphérique d'une base */
#define ZWD_PAS_S 30.0
#define ZWD_ETABLI_S 600.0          /* l'écart troposphérique n'est relevé qu'après ce temps de filtre */
#define HIST_N 64                  /* mémoire du déplacement d'une base (époques) */
#define AGE_MIN_S 60.0             /* un arc est jugé (biais lent) après cette durée */
#define VAR_HORLOGE 1.0e10

void vp_reglages_veille_defaut(vp_reglages_veille *r)
{
    *r = (vp_reglages_veille){
        .masque_deg = 10.0,
        .trou_max_s = 10.0,
        .gf_saut_m = 0.05,
        .gf_pente_m_s = 5.0e-4,
        .mw_saut_cycles = 3.0,
        .mw_sigmas = 6.0,
        .code_porteuse_m = 5.0,
        .doppler_cycles = 0.5,
        .td_saut_m = 0.04,
        .td_pas_m = 0.02,
        .td_pas_sigmas = 6.0,
        .sigma_if_m = 0.006,
        .q_dep_m2_s = 1.0e-9,
        .q_zwd_m2_s = 2.5e-9,
        .rattrapage_sigmas = 6.0,
        .rattrapage_min_m = 0.02,
        .base_zwd_m = 0.0,
        .base_zwd_s = 1800.0,
        .sigma0_dep_m = 0.001,
        .sigma0_zwd_m = 0.03,
        .base_plan_m = 0.025,
        .base_haut_m = 0.045,
        .base_plan_anticipe_m = 0.0,
        .base_vitesse_s = 60.0,
        .base_retard_s = 120.0,
        .base_retour_part = 0.5,
        .base_retour_s = 1800.0,
        .residu_sigmas = 5.0,
        .residu_min_m = 0.05,
        .residu_duree_s = 10.0,
        .cumul_k = 1.5,
        .cumul_h = 30.0,
        .sortie_s = 600.0,
        .cnr_ecart_db = 10.0,
        .cnr_duree_s = 10.0,
        .retirer_quarantaines = false,
        .quarantaine_satellite = true,
        .sains_min = 7,
        .td_seul_sauts = false,
        .td_seul_ecarte = false,
        .sauts_max = 3,
        .sauts_fenetre_s = 60.0,
        .reparer_sauts = true,
        .reparer_ecart_cycles = 0.15,
        .reparer_dt_max_s = 2.5,
        .reparer_demi_cycles = 0.15,
        .horloge_seuil_s = VP_HORLOGE_SEUIL_S,
    };
}

static const char *const CAUSES[] = {"aucune",       "sans géométrie", "Melbourne-Wübbena", "code-porteuse",
                                     "Doppler",      "voisines",       "biais lent",        "signal/bruit",
                                     "sauts répétés", "pas",            "dérive",            "trop peu de satellites sains",
                                     "différence temporelle", "hauteur", "demi-cycle"};
const char *vp_cause_nom(vp_cause c) { return (size_t)c < sizeof CAUSES / sizeof *CAUSES ? CAUSES[c] : "?"; }

/* ---- Bandes suivies ---------------------------------------------------------------------- */

/* Bandes suivies d'une constellation, dans l'ordre des paires. Faux : constellation non suivie
 * (ses mesures passent telles quelles). */
static bool bandes_de(gc_constellation sys, uint8_t out[NB])
{
    if (sys == GC_GPS) {
        out[0] = 1;
        out[1] = 2;
        out[2] = 5;
        return true;
    }
    if (sys == GC_GALILEO) {
        out[0] = 1;
        out[1] = 5;
        out[2] = 7;
        return true;
    }
    return false;
}

static int rang_bande(gc_constellation sys, uint8_t bande)
{
    uint8_t b[NB];
    if (!bandes_de(sys, b)) return -1;
    for (int k = 0; k < NB; k++)
        if (b[k] == bande) return k;
    return -1;
}

/* Le bruit des mesures grandit quand le satellite descend : les seuils en mètres sont donnés
 * pour 30° et plus, et élargis en dessous (1 à 30°, 2 à 15°, 2,9 à 10°). */
static double elargi(double el) { return fmax(1.0, 0.5 / fmax(sin(el), 0.05)); }

static bool meme_sat(gc_sat a, gc_sat b) { return a.sys == b.sys && a.prn == b.prn; }

/* ---- Vue d'un satellite depuis une base -------------------------------------------------- */

typedef struct {
    bool has;
    uint32_t attr;
    double f, lambda;
    double z;        /* phase en mètres moins le modèle (distance, troposphère) */
    double phi;      /* phase brute (cycles) */
    bool has_p;
    double p;        /* code moins le modèle */
    bool has_cnr;
    double cnr;
    bool has_dop;
    double dop;
    bool has_lock;
    uint64_t lock;
    bool declare;    /* saut annoncé par le récepteur */
    bool saut;       /* saut à cette époque (annoncé ou trouvé) */
    bool repare;     /* saut réparé à cette époque : la phase est de nouveau continue */
    bool tente;      /* réparation essayée et refusée à cette époque (reste trop loin d'un entier) */
    bool demi_libere; /* aucune différence de phase entre deux arcs distincts */
} vue_sig;

typedef struct {
    gc_sat sat;
    double e[3];     /* direction de visée (ECEF) */
    double el, mw;   /* élévation, fonction de projection humide */
    uint32_t iode;   /* éphéméride du modèle : un changement fait un petit saut du modèle */
    vue_sig s[NB];
} vue;

typedef struct {
    bool has;
    double t_s;
    size_t n;
    vue v[VP_V_MAX_SATS];
} vues;

static const vue *vue_de(const vues *vs, gc_sat sat)
{
    for (size_t i = 0; i < vs->n; i++)
        if (meme_sat(vs->v[i].sat, sat)) return &vs->v[i];
    return nullptr;
}

/* ---- Suivi par base ---------------------------------------------------------------------- */

#define ATTRS_DEMI 6 /* maximum par bande des tables MSM de ge_obs.c (GPS L1 et L2) */
typedef struct {
    bool actif;
    uint32_t attr;
    double vu_s;
    bool has_lock;
    uint64_t lock;
} arc_demi;

typedef struct {
    bool used;
    gc_sat sat;
    double vu_s;
    uint32_t mw_n;
    double mw_moy, mw_m2;          /* Melbourne-Wübbena de l'arc (cycles) : moyenne, somme des carrés centrés */
    bool has_iono;                 /* variation de l'ionosphère par époque (m sur la première bande), lissée */
    double iono_epoque;
    uint32_t iono_n;
    double iono_s;                 /* instant de la dernière mise à jour */
    double cnr_mauvais_s[NB];
    double sauts_t[NB][4];         /* instants des derniers sauts */
    uint8_t sauts_n[NB];
    /* Réparation des sauts de cycle. */
    int64_t repare[NB];            /* cycles retirés de la phase de chaque bande, cumulés */
    bool has_iono_rep;             /* dernière variation lissée de l'ionosphère, gardée même quand l'arc saute */
    double iono_rep, iono_rep_s;
    bool has_emis[NB];             /* temps de verrouillage émis à l'époque précédente (mesures propres) */
    uint64_t emis_ms[NB];
    double emis_s[NB];
    int64_t verrou_plus_ms[NB];    /* à ajouter au temps de verrouillage du récepteur : le signal réparé n'a pas été perdu */
    arc_demi demi[NB][ATTRS_DEMI]; /* un marqueur par signal, et non par bande */
} suivi_sat;

typedef struct {
    gc_sat sat;
    uint8_t bande;
    vp_cause cause;
    double depuis_s, mauvais_s;    /* entrée, dernière époque en faute */
} quarantaine;

/* Variation d'un signal d'une époque à la suivante (entre deux bases, ou sur une base seule). */
typedef struct {
    gc_sat sat;
    uint8_t rang;                  /* rang de la bande */
    bool saut;
    double td, residu;
    double large;                  /* élargissement du seuil selon l'élévation */
    double commun;                 /* part commune à toutes les bases (base seule) */
} td_obs;

typedef struct base_s {
    double pos[3];
    ge_geodetic geo;
    vues cur, prec;
    suivi_sat suivi[VP_V_MAX_SATS];
    quarantaine quar[MAX_QUAR];
    size_t n_quar;
    bool ecartee;
    vp_td_base td;                 /* différence temporelle de la base seule, à cette époque */
    double td_brut[3], td_var[3];  /* déplacement de l'époque (ECEF) et sa variance par composante */
    td_obs tdl[MAX_TD];            /* variations d'une époque, signal par signal, avant ajustement */
    double tdl_visee[MAX_TD][3];
    uint16_t tdl_vue[MAX_TD];
    size_t n_tdl;
    double tdl_horloge;            /* médiane de ces variations : l'horloge du récepteur */
    bool td_fit;                   /* l'ajustement de la différence temporelle a réussi à cette époque */
    double td_x[4];                /* …horloge du récepteur et déplacement de l'époque (ECEF), en mètres */
    uint64_t repares, non_repares; /* sauts réparés, sauts laissés (reste trop loin d'un entier) */
    double repare_reste_max;       /* plus grand écart à l'entier parmi les sauts réparés (cycles) */
    bool has_td_debut;
    double td_debut_s;             /* première époque où la différence temporelle a pu se faire */
    double td_hist[TD_HIST][3];    /* déplacements d'une époque (ENU), anneau, pour les cumuls */
    double td_hist_t[TD_HIST];
    size_t td_i, td_n;
    bool alerte;                   /* une quarantaine est entrée à cette époque */
    double alerte_el;              /* élévation la plus haute des satellites entrés (rad) */
    bool pauvre;                   /* trop peu de satellites sains : hors service elle aussi */
    double pauvre_s;               /* dernière époque où elle l'était */
    double retour_depuis_s;
    double seuil_plan_m, seuil_haut_m; /* seuils de déplacement propres à cette base (0 : ceux des réglages) */
    bool has_dep;
    double dep[3];                 /* déplacement estimé (ENU) */
    /* Écart troposphérique de la base (médiane de ses liaisons), relevé toutes les ZWD_PAS_S. */
    double zwd_hist[ZWD_N], zwd_hist_t[ZWD_N];
    size_t zwd_i, zwd_n;
    bool has_zwd_t0;
    double zwd_t0;                 /* premier instant où la base a été jugée : le filtre met ZWD_ETABLI_S à se poser */
    bool has_zwd_var;
    double zwd_var;                /* plus grande variation sur la durée base_zwd_s */
    double hist[HIST_N][2];        /* déplacement en plan des dernières secondes (anneau) */
    double hist_t[HIST_N];
    size_t hist_i, hist_n;
    double anticipe[2];            /* déplacement en plan anticipé : estimé + retard du filtre */
    double pas_s;                  /* dernier pas brusque vu sur une de ses liaisons */
    bool has_propre;
    ge_epoch_obs propre;
    /* Horloge libre : mesures de l'époque ramenées à l'instant nominal (vp_horloge.h). */
    bool has_ramenee;
    ge_epoch_obs ramenee;
    const ge_epoch_obs *lue; /* celles que la veille lit à cette époque : `ramenee`, ou les mesures reçues */
    double horloge_s;
} base;

/* ---- Liaison ----------------------------------------------------------------------------- */

typedef struct {
    bool used;
    gc_sat sat;
    uint8_t paire;
    uint32_t attr[4];
    double init_s, vu_s;
    double mauvais_s;
    double cumul_haut, cumul_bas;  /* innovations cumulées (test de Page, des deux côtés) */
    bool signale;                  /* résidu installé hors tolérance */
    bool vu;                       /* mesuré à cette époque */
    double residu, sigma;
} slot;

typedef struct {
    size_t a, b;
    bool has_prec;
    double prec_s;
    double x[NS];
    double *p;                     /* NS × NS */
    slot slots[VP_V_MAX_AMB];
    td_obs td[MAX_TD];
    size_t n_td;
    bool pas;                      /* pas brusque appliqué à cette époque */
    uint32_t rattrapage_n;         /* époques de suite où les résidus portent un même déplacement */
    double commun_lisse[2];        /* ce déplacement commun (est, nord), lissé sur dix secondes */
    vp_diag_lien diag;
} lien;

struct vp_veille {
    vp_reglages_veille r;
    size_t n_bases, n_liens;
    base *bases;
    lien *liens;
    bool has_t0;
    ge_epoch t0;
    double t_s;
    vp_evenement ev[MAX_EV];
    size_t n_ev;
};

/* ---- Outils ------------------------------------------------------------------------------ */

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Médiane (le tableau est trié sur place) ; 0 pour un tableau vide. */
static double mediane(double *v, size_t n)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

static void evenement(vp_veille *v, vp_ev_kind kind, vp_cause cause, size_t b, gc_sat sat, uint8_t bande, double val,
                      const double enu[3])
{
    if (v->n_ev >= MAX_EV) return;
    vp_evenement *e = &v->ev[v->n_ev++];
    *e = (vp_evenement){.kind = kind, .cause = cause, .base = b, .sat = sat, .bande = bande, .valeur_m = val};
    if (enu) memcpy(e->enu, enu, sizeof e->enu);
}

/* Résout un système 4 × 4 symétrique défini positif (élimination de Gauss à pivot). */
static bool resoudre4(double a[4][4], double b[4], double x[4])
{
    int ordre[4] = {0, 1, 2, 3};
    for (int c = 0; c < 4; c++) {
        int piv = c;
        for (int l = c + 1; l < 4; l++)
            if (fabs(a[ordre[l]][c]) > fabs(a[ordre[piv]][c])) piv = l;
        int tmp = ordre[c];
        ordre[c] = ordre[piv];
        ordre[piv] = tmp;
        double d = a[ordre[c]][c];
        if (!(fabs(d) > 1e-12)) return false;
        for (int l = c + 1; l < 4; l++) {
            double f = a[ordre[l]][c] / d;
            for (int k = c; k < 4; k++) a[ordre[l]][k] -= f * a[ordre[c]][k];
            b[ordre[l]] -= f * b[ordre[c]];
        }
    }
    for (int c = 3; c >= 0; c--) {
        double s = b[ordre[c]];
        for (int k = c + 1; k < 4; k++) s -= a[ordre[c]][k] * x[k];
        x[c] = s / a[ordre[c]][c];
    }
    return true;
}

/* ---- Géométrie --------------------------------------------------------------------------- */

/* Distance, direction et horloge du satellite pour une réception à `t` (heure vraie). */
static bool visee(const ge_nav_store *nav, gc_sat sat, ge_epoch t, const double rcv[3], double *r, double e[3],
                  double pos[3], double *dts, uint32_t *iode)
{
    double tau = 0.075;
    for (int k = 0; k < 3; k++) {
        ge_epoch tx = ge_epoch_add_secs(t, -tau);
        const ge_ephemeris *eph = ge_nav_store_select(nav, sat, tx);
        if (!eph) return false;
        ge_sat_state st = ge_eph_state(eph, tx);
        if (!isfinite(st.pos[0]) || !isfinite(st.pos[1]) || !isfinite(st.pos[2])) return false;
        *r = ge_geometric_range(rcv, st.pos, e, pos);
        if (!isfinite(*r) || *r < 1.0e6) return false;
        /* Horloge radiodiffusée plus la correction relativiste périodique (−2 r·v / c²) : sa
         * variation atteint 2 mm par seconde, et suit la vitesse radiale du satellite ; sans elle,
         * une base immobile semble bouger de 5 mm par seconde (mesuré au banc). */
        *dts = ge_eph_clock(eph, tx) - 2.0 * (st.pos[0] * st.vel[0] + st.pos[1] * st.vel[1] + st.pos[2] * st.vel[2]) / (GC_C * GC_C);
        if (iode) *iode = ge_eph_iode(eph);
        tau = *r / GC_C;
    }
    return true;
}

/* Vues d'une base à une époque. */
static suivi_sat *suivi_de(base *b, gc_sat sat, double t_s, bool creer);

static arc_demi *demi_de(suivi_sat *sv, int k, uint32_t attr)
{
    arc_demi *libre = nullptr;
    for (size_t j = 0; j < ATTRS_DEMI; j++) {
        arc_demi *d = &sv->demi[k][j];
        if (d->actif && d->attr == attr) return d;
        if (!d->actif && !libre) libre = d;
    }
    return libre;
}

static size_t demis_actifs(const suivi_sat *sv)
{
    size_t n = 0;
    for (int k = 0; sv && k < NB; k++)
        for (size_t j = 0; j < ATTRS_DEMI; j++) n += sv->demi[k][j].actif;
    return n;
}

/* Le suivi de l'arc lit le signal brut, même quand son bit demi-cycle exclut sa phase du modèle. */
static bool arc_demi_repart(const vp_veille *v, const ge_sat_obs *so, arc_demi *d, uint8_t bande)
{
    double dt = v->t_s - d->vu_s;
    const ge_obs_signal *sg = ge_sat_obs_signal(so, (gc_signal){.band = bande, .attr = d->attr});
    if (sg && sg->slip) return true;
    if (dt > v->r.trou_max_s) {
        /* Après un trou, une phase sur un autre attribut constitue aussi un nouvel arc de cette bande. */
        for (size_t i = 0; i < so->n_signals; i++)
            if (so->signals[i].sig.band == bande && so->signals[i].has_phase) return true;
    }
    if (!sg || !sg->has_phase) return false;
    bool recul = sg->has_lock && d->has_lock && sg->lock_ms < d->lock;
    d->vu_s = v->t_s;
    d->has_lock = sg->has_lock;
    d->lock = sg->lock_ms;
    return recul;
}

static void verifier_arcs_demi(vp_veille *v, size_t ib, const ge_sat_obs *so, vue *u, suivi_sat *sv,
                              const uint8_t bandes[NB])
{
    if (!sv) return;
    for (int k = 0; k < NB; k++) {
        for (size_t j = 0; j < ATTRS_DEMI; j++) {
            arc_demi *d = &sv->demi[k][j];
            if (!d->actif || !arc_demi_repart(v, so, d, bandes[k])) continue;
            d->actif = false;
            vue_sig *s = &u->s[k];
            if (s->has && s->attr == d->attr) s->demi_libere = true;
            evenement(v, VP_EV_LIBERE, VP_CAUSE_DEMI_CYCLE, ib, u->sat, bandes[k], 0.0, nullptr);
        }
    }
}

static void voir(vp_veille *v, size_t ib, const ge_epoch_obs *obs, const ge_nav_store *nav, ge_epoch t)
{
    base *b = &v->bases[ib];
    double t_s = v->t_s;
    vues *vs = &b->cur;
    vs->has = true;
    vs->t_s = t_s;
    vs->n = 0;
    /* Horloge du récepteur, d'après les codes : l'instant vrai de la mesure. */
    double ecarts[VP_V_MAX_SATS];
    size_t ne = 0;
    for (size_t i = 0; i < obs->n_sats && ne < VP_V_MAX_SATS; i++) {
        const ge_sat_obs *so = &obs->sats[i];
        uint8_t bandes[NB];
        if (!bandes_de(so->sat.sys, bandes)) continue;
        double r, e[3], pos[3], dts;
        if (!visee(nav, so->sat, t, b->pos, &r, e, pos, &dts, nullptr)) continue;
        for (size_t q = 0; q < so->n_signals; q++)
            if (so->signals[q].has_code && so->signals[q].sig.band == bandes[0]) {
                ecarts[ne++] = (so->signals[q].code - r) / GC_C + dts;
                break;
            }
    }
    double dt_rcv = mediane(ecarts, ne);
    if (!isfinite(dt_rcv) || fabs(dt_rcv) > 0.5) dt_rcv = 0.0;
    ge_epoch t_vrai = ge_epoch_add_secs(t, -dt_rcv);
    double doy = ge_day_of_year(t);
    for (size_t i = 0; i < obs->n_sats && vs->n < VP_V_MAX_SATS; i++) {
        const ge_sat_obs *so = &obs->sats[i];
        uint8_t bandes[NB];
        if (!bandes_de(so->sat.sys, bandes)) continue;
        vue *u = &vs->v[vs->n];
        memset(u, 0, sizeof *u);
        u->sat = so->sat;
        suivi_sat *sr = suivi_de(b, so->sat, t_s, false);
        double r, pos[3], dts, az;
        if (!visee(nav, so->sat, t_vrai, b->pos, &r, u->e, pos, &dts, &u->iode)) {
            verifier_arcs_demi(v, ib, so, u, sr, bandes);
            continue;
        }
        ge_azimuth_elevation(&b->geo, b->pos, pos, &az, &u->el);
        if (!(u->el > 0.0)) {
            verifier_arcs_demi(v, ib, so, u, sr, bandes);
            continue;
        }
        double mh;
        ge_niell_mapping(&b->geo, u->el, doy, &mh, &u->mw);
        /* Le modèle retire aussi l'horloge du satellite : entre deux bases elle s'annule, mais
         * d'une époque à la suivante, sur une base seule, sa marche compterait pour une vitesse. */
        double modele = r + gv_tropo_incline(&b->geo, u->el, doy) - GC_C * dts;
        bool un = false;
        for (size_t q = 0; q < so->n_signals; q++) {
            const ge_obs_signal *sg = &so->signals[q];
            int k = rang_bande(so->sat.sys, sg->sig.band);
            if (k < 0 || u->s[k].has || !sg->has_phase || sg->half_cycle) continue;
            double f;
            if (gc_frequency(so->sat.sys, sg->sig.band, so->has_glo_channel, so->glo_channel, &f) != GC_OK) continue;
            vue_sig *s = &u->s[k];
            s->has = true;
            s->attr = sg->sig.attr;
            s->f = f;
            s->lambda = GC_C / f;
            /* Les cycles des sauts déjà réparés sont retirés : la phase vue ici est continue. */
            s->phi = sg->phase - (sr ? (double)sr->repare[k] : 0.0);
            s->z = s->phi * s->lambda - modele;
            s->has_p = sg->has_code;
            s->p = sg->code - modele;
            s->has_cnr = sg->has_cnr;
            s->cnr = sg->cnr;
            s->has_dop = sg->has_doppler;
            s->dop = sg->doppler;
            s->has_lock = sg->has_lock;
            s->lock = sg->lock_ms;
            s->declare = sg->slip;
            un = true;
        }
        verifier_arcs_demi(v, ib, so, u, sr, bandes);
        if (un) vs->n++;
    }
}

/* ---- Suivi d'un satellite à une base ----------------------------------------------------- */

static suivi_sat *suivi_de(base *b, gc_sat sat, double t_s, bool creer)
{
    suivi_sat *libre = nullptr, *vieux = nullptr;
    for (size_t i = 0; i < VP_V_MAX_SATS; i++) {
        suivi_sat *s = &b->suivi[i];
        if (s->used && meme_sat(s->sat, sat)) return s;
        if (!s->used && !libre) libre = s;
        if (s->used && (!vieux || s->vu_s < vieux->vu_s)) vieux = s;
    }
    if (!creer) return nullptr;
    suivi_sat *s = libre ? libre : vieux;
    if (!s) return nullptr;
    memset(s, 0, sizeof *s);
    s->used = true;
    s->sat = sat;
    s->vu_s = t_s;
    return s;
}

static quarantaine *quarantaine_de(base *b, gc_sat sat, uint8_t bande)
{
    for (size_t i = 0; i < b->n_quar; i++)
        if (meme_sat(b->quar[i].sat, sat) && b->quar[i].bande == bande) return &b->quar[i];
    return nullptr;
}

/* Entrée en quarantaine, ou prolongation si le couple y est déjà. */
static void mettre_en_quarantaine(vp_veille *v, size_t ib, gc_sat sat, uint8_t bande, vp_cause cause, double val)
{
    base *b = &v->bases[ib];
    quarantaine *q = quarantaine_de(b, sat, bande);
    if (q) {
        q->mauvais_s = v->t_s;
        return;
    }
    if (b->n_quar >= MAX_QUAR) return;
    b->quar[b->n_quar++] = (quarantaine){.sat = sat, .bande = bande, .cause = cause, .depuis_s = v->t_s, .mauvais_s = v->t_s};
    const vue *u = vue_de(&b->cur, sat);
    double el = u ? u->el : 0.0;
    if (!b->alerte || el > b->alerte_el) b->alerte_el = el;
    b->alerte = true;
    evenement(v, VP_EV_QUARANTAINE, cause, ib, sat, bande, val, nullptr);
}

/* Marque un saut de cycle sur (base, satellite, rang de bande) ; les sauts répétés mènent en
 * quarantaine. `annonce` : le récepteur l'a déclaré lui-même (pas d'événement). */
static void marquer_saut(vp_veille *v, size_t ib, vue *u, int k, vp_cause cause, double val, bool annonce)
{
    if (u->s[k].saut) return;
    u->s[k].saut = true;
    uint8_t bandes[NB];
    if (!bandes_de(u->sat.sys, bandes)) return;
    if (!annonce) evenement(v, VP_EV_SAUT, cause, ib, u->sat, bandes[k], val, nullptr);
    suivi_sat *s = suivi_de(&v->bases[ib], u->sat, v->t_s, true);
    if (!s) return;
    s->mw_n = 0;
    uint32_t max = v->r.sauts_max;
    if (max == 0 || max > 4) max = 4;
    if (s->sauts_n[k] < max) {
        s->sauts_t[k][s->sauts_n[k]++] = v->t_s;
    } else {
        for (uint32_t q = 1; q < max; q++) s->sauts_t[k][q - 1] = s->sauts_t[k][q];
        s->sauts_t[k][max - 1] = v->t_s;
    }
    if (s->sauts_n[k] >= max && v->t_s - s->sauts_t[k][0] <= v->r.sauts_fenetre_s)
        mettre_en_quarantaine(v, ib, u->sat, bandes[k], VP_CAUSE_SAUTS_REPETES, val);
}

/* Contrôles à la source : une base seule, d'une époque à la suivante. */
static void controler_source(vp_veille *v, size_t ib)
{
    base *b = &v->bases[ib];
    const vp_reglages_veille *r = &v->r;
    if (!b->prec.has) return;
    double dt = b->cur.t_s - b->prec.t_s;
    bool suite = dt > 0.0 && dt <= r->trou_max_s;
    /* Doppler : un saut d'horloge du récepteur toucherait tous les signaux à la fois. */
    size_t dop_vus = 0, dop_hors = 0;
    /* Base à horloge libre (écart d'horloge au-delà du seuil, vp_horloge.h) : son horloge tremble de quelques
     * centimètres d'une seconde à l'autre, dans la phase et le code mais pas dans le Doppler, que le récepteur lisse
     * (IGNP : écart-type 0,28 cycle en L1, docs/horloge-libre/reglage.md). Ce tremblement est le même, en mètres,
     * pour tous les signaux de la base : sa médiane est retirée avant de juger chaque signal. Un vrai saut, propre à
     * un signal, reste entier. Une base asservie n'est pas touchée. */
    double commun_m = 0.0;
    if (b->has_ramenee && suite) {
        double ec[MAX_TD];
        size_t ne = 0;
        for (size_t i = 0; i < b->cur.n; i++) {
            const vue *u = &b->cur.v[i];
            const vue *p = vue_de(&b->prec, u->sat);
            for (int k = 0; p && k < NB && ne < MAX_TD; k++) {
                const vue_sig *s = &u->s[k], *sp = &p->s[k];
                if (!s->has || !sp->has || sp->attr != s->attr || !s->has_dop || !sp->has_dop || !(s->lambda > 0.0)) continue;
                double e = ((s->phi - sp->phi) + 0.5 * (s->dop + sp->dop) * dt) * s->lambda;
                if (isfinite(e)) ec[ne++] = e;
            }
        }
        if (ne >= 4) commun_m = mediane(ec, ne);
    }
    for (int passe = 0; passe < 2; passe++) {
        for (size_t i = 0; i < b->cur.n; i++) {
            vue *u = &b->cur.v[i];
            const vue *p = vue_de(&b->prec, u->sat);
            double large = elargi(u->el);
            for (int k = 0; k < NB; k++) {
                vue_sig *s = &u->s[k];
                if (!s->has) continue;
                const vue_sig *sp = p ? &p->s[k] : nullptr;
                bool continu = suite && sp && sp->has && sp->attr == s->attr;
                if (passe == 0) {
                    bool recul = sp && sp->has && s->has_lock && sp->has_lock && s->lock < sp->lock;
                    if (s->declare || recul || !continu) marquer_saut(v, ib, u, k, VP_CAUSE_AUCUNE, 0.0, true);
                    if (continu && s->has_dop && sp->has_dop) {
                        dop_vus++;
                        double attendu = -0.5 * (s->dop + sp->dop) * dt + (s->lambda > 0.0 ? commun_m / s->lambda : 0.0);
                        if (fabs((s->phi - sp->phi) - attendu) > r->doppler_cycles * fmax(1.0, dt)) dop_hors++;
                    }
                    continue;
                }
                /* Sous le masque, les mesures passent sans contrôle (personne ne s'en sert). */
                if (!continu || s->saut || u->el < r->masque_deg * PI / 180.0) continue;
                if (s->has_dop && sp->has_dop && 2 * dop_hors <= dop_vus) {
                    double attendu = -0.5 * (s->dop + sp->dop) * dt + (s->lambda > 0.0 ? commun_m / s->lambda : 0.0);
                    double ecart = (s->phi - sp->phi) - attendu;
                    if (fabs(ecart) > r->doppler_cycles * fmax(1.0, dt))
                        marquer_saut(v, ib, u, k, VP_CAUSE_SOURCE_DOPPLER, ecart * s->lambda, false);
                }
                if (!s->saut && s->has_p && sp->has_p) {
                    double d = (s->p - s->z) - (sp->p - sp->z);
                    if (fabs(d) > r->code_porteuse_m * large) marquer_saut(v, ib, u, k, VP_CAUSE_SOURCE_CODE, d, false);
                }
            }
            if (passe == 0 || !p || u->el < r->masque_deg * PI / 180.0) continue;
            /* Sans géométrie : une bande est en faute si toutes ses paires sautent. */
            double seuil = (r->gf_saut_m + r->gf_pente_m_s * dt) * large;
            bool paire_ok[NB][NB] = {{false}}, paire_saut[NB][NB] = {{false}};
            double ecart_gf[NB][NB] = {{0.0}};
            for (int i1 = 0; i1 < NB; i1++)
                for (int i2 = i1 + 1; i2 < NB; i2++) {
                    const vue_sig *a = &u->s[i1], *c = &u->s[i2], *ap = &p->s[i1], *cp = &p->s[i2];
                    if (!suite || !a->has || !c->has || !ap->has || !cp->has || a->attr != ap->attr || c->attr != cp->attr)
                        continue;
                    if (a->saut || c->saut) continue;
                    double d = (a->z - c->z) - (ap->z - cp->z);
                    paire_ok[i1][i2] = paire_ok[i2][i1] = true;
                    ecart_gf[i1][i2] = ecart_gf[i2][i1] = d;
                    if (fabs(d) > seuil) paire_saut[i1][i2] = paire_saut[i2][i1] = true;
                }
            for (int k = 0; k < NB; k++) {
                int vues_p = 0, sauts_p = 0;
                double val = 0.0;
                for (int q = 0; q < NB; q++) {
                    if (q == k || !paire_ok[k][q]) continue;
                    vues_p++;
                    if (paire_saut[k][q]) {
                        sauts_p++;
                        val = ecart_gf[k][q];
                    }
                }
                if (vues_p > 0 && sauts_p == vues_p) marquer_saut(v, ib, u, k, VP_CAUSE_SOURCE_GF, val, false);
            }
            /* Melbourne-Wübbena sur la première paire. */
            const vue_sig *s1 = &u->s[0], *s2 = &u->s[1];
            suivi_sat *sv = suivi_de(b, u->sat, v->t_s, true);
            if (!sv) continue;
            sv->vu_s = v->t_s;
            if (!s1->has || !s2->has || !s1->has_p || !s2->has_p) continue;
            if (s1->saut || s2->saut) {
                sv->mw_n = 0;
                continue;
            }
            double l_wl = GC_C / (s1->f - s2->f);
            double mw = ((s1->f * s1->z - s2->f * s2->z) / (s1->f - s2->f) - (s1->f * s1->p + s2->f * s2->p) / (s1->f + s2->f)) / l_wl;
            if (sv->mw_n >= 10) {
                double sigma = sqrt(sv->mw_m2 / (double)(sv->mw_n - 1));
                double ecart = mw - sv->mw_moy;
                if (fabs(ecart) > fmax(r->mw_saut_cycles * large, r->mw_sigmas * sigma)) {
                    marquer_saut(v, ib, u, 0, VP_CAUSE_SOURCE_MW, ecart * l_wl, false);
                    marquer_saut(v, ib, u, 1, VP_CAUSE_SOURCE_MW, ecart * l_wl, false);
                    sv->mw_n = 0;
                    continue;
                }
            }
            sv->mw_n++;
            double delta = mw - sv->mw_moy;
            sv->mw_moy += delta / (double)sv->mw_n;
            sv->mw_m2 += delta * (mw - sv->mw_moy);
            if (sv->mw_n == 1) sv->mw_m2 = 0.0;
        }
    }
}

/* ---- Liaison : d'une époque à la suivante ------------------------------------------------ */

/* Ajuste « horloge + pas d'antenne » sur les variations d'une époque. Rend vrai si un pas commun
 * est établi (dans pas[3], ECEF, base b par rapport à a) ; marque les signaux qui sautent. */
static bool ajuster_td(td_obs *td, size_t n, const vp_reglages_veille *r, const double (*visees)[3], double pas[3], double cov[3],
                       double brut[3], bool *has_brut, double var_brut[3], double *horloge)
{
    if (has_brut) *has_brut = false;
    pas[0] = pas[1] = pas[2] = 0.0;
    if (n == 0) return false;
    double tmp[MAX_TD];
    for (size_t i = 0; i < n; i++) tmp[i] = td[i].td;
    double med = mediane(tmp, n);
    bool calme = true;
    for (size_t i = 0; i < n; i++) {
        td[i].residu = td[i].td - med;
        if (fabs(td[i].residu) > 0.5 * r->td_pas_m * td[i].large) calme = false;
    }
    if (calme && !has_brut) return false;
    /* Moindres carrés avec retrait du pire résidu. */
    bool garde[MAX_TD];
    for (size_t i = 0; i < n; i++) garde[i] = true;
    size_t n_garde = n;
    double x[4] = {med, 0.0, 0.0, 0.0};
    bool ajuste = false, reussi = false;
    double inv_diag[3] = {0.0, 0.0, 0.0};
    while (n_garde >= 8) {
        double a[4][4] = {{0.0}}, bb[4] = {0.0};
        for (size_t i = 0; i < n; i++) {
            if (!garde[i]) continue;
            double h[4] = {1.0, -visees[i][0], -visees[i][1], -visees[i][2]};
            double poids = 1.0 / (td[i].large * td[i].large);
            for (int p = 0; p < 4; p++) {
                bb[p] += poids * h[p] * td[i].td;
                for (int q = 0; q < 4; q++) a[p][q] += poids * h[p] * h[q];
            }
        }
        double a2[4][4];
        memcpy(a2, a, sizeof a);
        if (!resoudre4(a, bb, x)) break;
        ajuste = true;
        double pire = 0.0;
        size_t ipire = 0;
        double s2 = 0.0;
        for (size_t i = 0; i < n; i++) {
            double res = td[i].td - (x[0] - visees[i][0] * x[1] - visees[i][1] * x[2] - visees[i][2] * x[3]);
            td[i].residu = res;
            if (!garde[i]) continue;
            double norme = fabs(res) / td[i].large;
            s2 += norme * norme;
            if (norme > pire) {
                pire = norme;
                ipire = i;
            }
        }
        if (pire <= r->td_saut_m) {
            if (brut && has_brut) {
                brut[0] = x[1];
                brut[1] = x[2];
                brut[2] = x[3];
                *has_brut = true;
                if (horloge) *horloge = x[0];
            }
            reussi = true;
            /* Variance des trois composantes : s² fois la diagonale de l'inverse (approchée par
             * trois résolutions). */
            double s2u = n_garde > 4 ? s2 / (double)(n_garde - 4) : s2;
            for (int c = 0; c < 3; c++) {
                double am[4][4], em[4] = {0.0}, col[4];
                memcpy(am, a2, sizeof am);
                em[c + 1] = 1.0;
                inv_diag[c] = resoudre4(am, em, col) ? fmax(col[c + 1], 0.0) * fmax(s2u, 1e-6) : 1e-4;
            }
            break;
        }
        garde[ipire] = false;
        n_garde--;
        ajuste = false;
    }
    if (reussi && var_brut)
        for (int c = 0; c < 3; c++) var_brut[c] = inv_diag[c];
    if (ajuste && 4 * (n - n_garde) <= n) {
        for (size_t i = 0; i < n; i++)
            if (!garde[i]) td[i].saut = true;
        double norme = sqrt(x[1] * x[1] + x[2] * x[2] + x[3] * x[3]);
        /* Un pas n'est retenu que s'il est grand devant sa propre incertitude : sinon le bruit
         * d'une époque, ajouté de temps en temps, ferait errer le déplacement estimé. */
        double chi2 = 0.0;
        for (int c = 0; c < 3; c++) chi2 += x[c + 1] * x[c + 1] / fmax(inv_diag[c], 1e-12);
        if (norme >= r->td_pas_m && chi2 >= r->td_pas_sigmas * r->td_pas_sigmas) {
            for (int c = 0; c < 3; c++) {
                pas[c] = x[c + 1];
                cov[c] = inv_diag[c];
            }
            return true;
        }
        return false;
    }
    /* Pas d'ajustement fiable : écart à la médiane. */
    for (size_t i = 0; i < n; i++) {
        td[i].residu = td[i].td - med;
        td[i].saut = fabs(td[i].residu) > r->td_saut_m * td[i].large;
    }
    return false;
}

/* ---- Base seule : différence temporelle de phase ----------------------------------------- */

/* D'une époque à la suivante, sur une base seule et sans aucune voisine : la phase moins le
 * modèle (distance à la position connue, troposphère, horloge du satellite) ne doit changer que
 * de l'horloge du récepteur, commune à tous les signaux. Les ambiguïtés s'annulent. Ce qui reste
 * et qui suit la direction de visée est un déplacement de l'antenne pendant l'époque ; ce qui
 * reste sur un seul signal est un saut de cycle. */
static void td_base_seule(vp_veille *v, size_t ib)
{
    base *b = &v->bases[ib];
    const vp_reglages_veille *r = &v->r;
    b->td = (vp_td_base){0};
    b->n_tdl = 0;
    b->td_fit = false;
    if (!b->prec.has) return;
    double dt = b->cur.t_s - b->prec.t_s;
    if (!(dt > 0.0) || dt > r->trou_max_s) {
        b->td_n = 0;
        b->has_td_debut = false;
        return;
    }
    double masque = r->masque_deg * PI / 180.0;
    td_obs *td = b->tdl;
    double (*visees)[3] = b->tdl_visee;
    size_t n = 0;
    for (size_t i = 0; i < b->cur.n && n < MAX_TD; i++) {
        const vue *u = &b->cur.v[i];
        const vue *p = vue_de(&b->prec, u->sat);
        if (!p || u->el < masque || u->iode != p->iode) continue;
        /* Variation de l'ionosphère : elle atteint 1 à 2 mm par seconde sur un satellite bas et
         * dépend de la direction (gradient), donc elle passerait pour une vitesse de l'antenne
         * (mesuré : 1,6 mm/s en plan). On la lit sur la combinaison sans géométrie des deux
         * premières bandes, lissée sur trente secondes, et on la rend à chaque bande. */
        const vue_sig *a0 = &u->s[0], *a1 = &u->s[1], *p0 = &p->s[0], *p1 = &p->s[1];
        suivi_sat *sv = suivi_de(b, u->sat, v->t_s, true);
        bool paire = a0->has && a1->has && p0->has && p1->has && a0->attr == p0->attr && a1->attr == p1->attr && !a0->saut && !a1->saut;
        if (!sv) continue;
        if (!paire) {
            sv->has_iono = false;
            continue;
        }
        double gamma = (a0->f / a1->f) * (a0->f / a1->f);
        double iono_inst = ((a0->z - a1->z) - (p0->z - p1->z)) / (gamma - 1.0);
        if (!sv->has_iono || v->t_s - sv->iono_s > r->trou_max_s) {
            sv->iono_epoque = iono_inst;
            sv->iono_n = 1;
            sv->has_iono = true;
        } else {
            /* Moyenne simple pendant les trente premières secondes, puis oubli exponentiel. */
            sv->iono_n++;
            sv->iono_epoque += fmax(fmin(1.0, dt / 30.0), 1.0 / (double)sv->iono_n) * (iono_inst - sv->iono_epoque);
        }
        sv->iono_s = v->t_s;
        sv->has_iono_rep = true;
        sv->iono_rep = sv->iono_epoque;
        sv->iono_rep_s = v->t_s;
        for (int k = 0; k < NB && n < MAX_TD; k++) {
            const vue_sig *s = &u->s[k], *sp = &p->s[k];
            if (!s->has || !sp->has || s->attr != sp->attr || s->saut) continue;
            double rapport = (a0->f / s->f) * (a0->f / s->f);
            td[n] = (td_obs){.sat = u->sat, .rang = (uint8_t)k, .td = s->z - sp->z + sv->iono_epoque * rapport, .large = elargi(u->el)};
            memcpy(visees[n], u->e, sizeof u->e);
            b->tdl_vue[n] = (uint16_t)i;
            n++;
        }
    }
    b->n_tdl = n;
    double tmp[MAX_TD];
    for (size_t i = 0; i < n; i++) tmp[i] = td[i].td;
    b->tdl_horloge = mediane(tmp, n);
}

/* Ajustement de la différence temporelle de chaque base, après retrait, satellite par satellite
 * et signal par signal, de ce qui est commun à toutes les bases (médiane sur les bases de la
 * variation moins l'horloge de chaque récepteur). Ce terme commun est l'horloge du satellite
 * que le message radiodiffusé ne décrit pas : au banc, jusqu'à 1 mm par seconde, donc 2 à 3 cm
 * en 30 s. Le retirer ne dépend d'aucune liaison en particulier, et une seule base qui bouge ne
 * déplace pas la médiane. Il faut au moins trois bases ; sinon l'ajustement se fait tel quel. */
static void td_ajuster_bases(vp_veille *v)
{
    const vp_reglages_veille *r = &v->r;
    size_t actives[VP_V_MAX_BASES], na = 0;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        if (b->n_tdl > 0 && b->cur.has && b->cur.t_s == v->t_s && b->prec.has) actives[na++] = ib;
    }
    for (size_t qa = 0; qa < na; qa++) {
        base *b = &v->bases[actives[qa]];
        for (size_t i = 0; i < b->n_tdl; i++) {
            b->tdl[i].commun = 0.0;
            if (na < 3) continue;
            double vals[VP_V_MAX_BASES];
            size_t nv = 0;
            for (size_t qb = 0; qb < na; qb++) {
                const base *o = &v->bases[actives[qb]];
                for (size_t j = 0; j < o->n_tdl; j++)
                    if (o->tdl[j].rang == b->tdl[i].rang && meme_sat(o->tdl[j].sat, b->tdl[i].sat)) {
                        vals[nv++] = o->tdl[j].td - o->tdl_horloge;
                        break;
                    }
            }
            if (nv >= 3) b->tdl[i].commun = mediane(vals, nv);
        }
    }
    for (size_t qa = 0; qa < na; qa++) {
        size_t ib = actives[qa];
        base *b = &v->bases[ib];
        for (size_t i = 0; i < b->n_tdl; i++) b->tdl[i].td -= b->tdl[i].commun;
        double pas[3], cov[3] = {0.0, 0.0, 0.0}, brut[3] = {0.0, 0.0, 0.0}, var[3] = {0.0, 0.0, 0.0}, horloge = 0.0;
        bool has_brut = false;
        (void)ajuster_td(b->tdl, b->n_tdl, r, (const double (*)[3])b->tdl_visee, pas, cov, brut, &has_brut, var, &horloge);
        b->td.n_mesures = b->n_tdl;
        if (!has_brut) continue;
        b->td_fit = true;
        b->td_x[0] = horloge;
        memcpy(&b->td_x[1], brut, sizeof brut);
        b->td.valide = true;
        b->td.commun_retire = na >= 3;
        memcpy(b->td_brut, brut, sizeof brut);
        memcpy(b->td_var, var, sizeof var);
        ge_geodetic_to_enu(&b->geo, brut, b->td.epoque_enu);
        /* Sauts de cycle : les signaux que l'ajustement a écartés. */
        if (r->td_seul_sauts)
            for (size_t i = 0; i < b->n_tdl; i++)
                if (b->tdl[i].saut) marquer_saut(v, ib, &b->cur.v[b->tdl_vue[i]], b->tdl[i].rang, VP_CAUSE_SOURCE_TD, b->tdl[i].residu, false);
    }
}

/* Réparation des sauts de cycle d'une base (réglage `reparer_sauts`). Pour chaque signal marqué d'un
 * saut à cette époque et suivi à l'époque précédente : sa variation, moins l'horloge du récepteur et le
 * déplacement de l'époque (ajustés sur les signaux qui n'ont pas sauté), moins la variation de
 * l'ionosphère (lissée avant le saut), vaut le saut lui-même. S'il est à moins de `reparer_ecart_cycles`
 * d'un nombre entier de cycles, ce nombre est retiré de la phase, pour cette époque et les suivantes, et
 * le signal n'est plus marqué. Sinon (demi-cycle, mesure trop bruitée), le saut reste marqué.
 * Sans ajustement réussi à cette époque (trop peu de signaux sains), rien n'est réparé. */
static void reparer_sauts(vp_veille *v, size_t ib)
{
    base *b = &v->bases[ib];
    const vp_reglages_veille *r = &v->r;
    if (!r->reparer_sauts || !b->td_fit || !b->prec.has || !b->cur.has || b->cur.t_s != v->t_s) return;
    double dt = b->cur.t_s - b->prec.t_s;
    if (!(dt > 0.0) || dt > r->reparer_dt_max_s) return;
    double masque = r->masque_deg * PI / 180.0;
    for (size_t i = 0; i < b->cur.n; i++) {
        vue *u = &b->cur.v[i];
        const vue *p = vue_de(&b->prec, u->sat);
        if (!p || u->el < masque || u->iode != p->iode) continue;
        suivi_sat *sv = suivi_de(b, u->sat, v->t_s, false);
        if (!sv || !sv->has_iono_rep || v->t_s - sv->iono_rep_s > r->reparer_dt_max_s + dt) continue;
        uint8_t bandes[NB];
        double f0;
        if (!bandes_de(u->sat.sys, bandes) || gc_frequency(u->sat.sys, bandes[0], false, 0, &f0) != GC_OK) continue;
        double attendu = b->td_x[0] - (u->e[0] * b->td_x[1] + u->e[1] * b->td_x[2] + u->e[2] * b->td_x[3]);
        /* Tous les signaux du satellite qui ont sauté doivent valoir un entier : un saut de même longueur sur
         * toutes ses bandes (un mètre, par exemple) n'est pas un saut de cycle, et une bande qui s'y trouverait
         * par hasard près d'un entier ne doit pas être « réparée ». */
        double reste[NB] = {0.0}, entier[NB] = {0.0};
        bool candidat[NB] = {false};
        bool tous_entiers = true;
        int n_candidats = 0;
        for (int k = 0; k < NB; k++) {
            vue_sig *s = &u->s[k];
            const vue_sig *sp = &p->s[k];
            if (!s->has || !s->saut || s->repare || s->tente || s->demi_libere || !sp->has || sp->attr != s->attr) continue;
            double rapport = (f0 / s->f) * (f0 / s->f);
            reste[k] = (s->z - sp->z + sv->iono_rep * rapport - attendu) / s->lambda;
            entier[k] = round(reste[k]);
            candidat[k] = true;
            n_candidats++;
            if (!isfinite(reste[k]) || fabs(entier[k]) > 1.0e9 || fabs(reste[k] - entier[k]) > r->reparer_ecart_cycles) tous_entiers = false;
        }
        for (int k = 0; k < NB; k++) {
            if (!candidat[k]) continue;
            vue_sig *s = &u->s[k];
            if (!tous_entiers) {
                s->tente = true;
                b->non_repares++;
                /* Un demi-cycle sur un seul signal : sa phase n'est plus entière (ou le redevient). Un réseau qui
                 * la prendrait telle quelle fixerait des entiers faux : le satellite sort des mesures de cette base. */
                if (isfinite(reste[k]) && r->reparer_demi_cycles > 0.0 && fabs(fabs(reste[k] - entier[k]) - 0.5) <= r->reparer_demi_cycles) {
                    arc_demi *d = demi_de(sv, k, s->attr);
                    if (!d) continue;
                    d->actif = !d->actif;
                    if (d->actif) *d = (arc_demi){true, s->attr, v->t_s, s->has_lock, s->lock};
                    evenement(v, d->actif ? VP_EV_QUARANTAINE : VP_EV_LIBERE, VP_CAUSE_DEMI_CYCLE, ib, u->sat, bandes[k], reste[k] * s->lambda, nullptr);
                }
                continue;
            }
            sv->repare[k] += (int64_t)entier[k];
            s->phi -= entier[k];
            s->z -= entier[k] * s->lambda;
            s->saut = false;
            s->repare = true;
            b->repares++;
            b->repare_reste_max = fmax(b->repare_reste_max, fabs(reste[k] - entier[k]));
            evenement(v, VP_EV_REPARE, VP_CAUSE_SOURCE_TD, ib, u->sat, bandes[k], entier[k] * s->lambda, nullptr);
        }
        (void)n_candidats;
    }
}

/* Cumuls de la différence temporelle. Le déplacement d'une époque d'une base seule porte un
 * terme commun à toutes les bases (la marche des horloges des satellites que le message
 * radiodiffusé ne décrit pas : jusqu'à 1 mm par seconde au banc). On le retire par la médiane
 * sur les bases, composante par composante : cela ne dépend d'aucune liaison en particulier, et
 * une seule base qui bouge ne déplace pas la médiane. Il faut au moins trois bases. */
static void td_cumuler(vp_veille *v)
{
    const vp_reglages_veille *r = &v->r;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        if (!b->td.valide || b->cur.t_s != v->t_s) continue;
        double net[3], chi2 = 0.0, norme2 = 0.0;
        for (int c = 0; c < 3; c++) {
            net[c] = b->td_brut[c];
            chi2 += net[c] * net[c] / fmax(b->td_var[c], 1e-12);
            norme2 += net[c] * net[c];
        }
        ge_geodetic_to_enu(&b->geo, net, b->td.epoque_nette_enu);
        if (!b->has_td_debut) {
            b->has_td_debut = true;
            b->td_debut_s = v->t_s;
        }
        memcpy(b->td_hist[b->td_i], b->td.epoque_nette_enu, sizeof b->td.epoque_nette_enu);
        b->td_hist_t[b->td_i] = v->t_s;
        b->td_i = (b->td_i + 1) % TD_HIST;
        if (b->td_n < TD_HIST) b->td_n++;
        for (size_t q = 0; q < b->td_n; q++) {
            size_t i = (b->td_i + TD_HIST - 1 - q) % TD_HIST;
            double age = v->t_s - b->td_hist_t[i];
            for (int c = 0; c < 3; c++) {
                if (age < 60.0) b->td.cumul_60s_enu[c] += b->td_hist[i][c];
                if (age < 300.0) b->td.cumul_300s_enu[c] += b->td_hist[i][c];
            }
        }
        /* Pas de l'antenne : le déplacement net de l'époque est grand, et grand devant sa propre
         * incertitude (mêmes seuils que le pas vu entre deux bases). */
        /* Pas de décision pendant les trente premières secondes : la variation de l'ionosphère
         * de chaque satellite n'est pas encore lissée. */
        /* Le bruit de la différence temporelle d'une base seule croît comme la racine de la durée
         * entre deux époques (mesuré : 1,4 mm en plan à 1 s, 7,5 mm à 30 s) : le seuil du pas
         * suit la même loi (2 cm à 1 s, 11 cm à 30 s). */
        double seuil_pas = r->td_pas_m * sqrt(fmax(1.0, b->cur.t_s - b->prec.t_s));
        if (v->t_s - b->td_debut_s >= 30.0 && norme2 >= seuil_pas * seuil_pas && chi2 >= r->td_pas_sigmas * r->td_pas_sigmas) {
            b->td.pas = true;
            memcpy(b->td.pas_enu, b->td.epoque_nette_enu, sizeof b->td.pas_enu);
            gc_sat aucun = {0};
            evenement(v, VP_EV_BASE_PAS_SEULE, VP_CAUSE_PAS, ib, aucun, 0, sqrt(norme2), b->td.pas_enu);
            if (r->td_seul_ecarte && !b->ecartee) {
                b->ecartee = true;
                b->retour_depuis_s = -1.0;
                memcpy(b->dep, b->td.pas_enu, sizeof b->dep);
                b->has_dep = true;
                evenement(v, VP_EV_BASE_ECARTEE, VP_CAUSE_PAS, ib, aucun, 0, 0.0, b->td.pas_enu);
            }
        }
    }
}

/* ---- Liaison : filtre -------------------------------------------------------------------- */

#define P(l, i, j) ((l)->p[(i) * NS + (j)])

static void effacer_etat(lien *l, size_t i, double var)
{
    for (size_t k = 0; k < NS; k++) {
        P(l, i, k) = 0.0;
        P(l, k, i) = 0.0;
    }
    P(l, i, i) = var;
}

static slot *slot_de(lien *l, gc_sat sat, uint8_t paire, double t_s, bool *neuf)
{
    slot *libre = nullptr;
    *neuf = false;
    for (size_t k = 0; k < VP_V_MAX_AMB; k++) {
        slot *s = &l->slots[k];
        if (s->used && meme_sat(s->sat, sat) && s->paire == paire) return s;
        if (!s->used && !libre) libre = s;
    }
    if (!libre) return nullptr;
    memset(libre, 0, sizeof *libre);
    libre->used = true;
    libre->sat = sat;
    libre->paire = paire;
    libre->init_s = t_s;
    *neuf = true;
    return libre;
}

typedef struct {
    slot *s;
    size_t etat;       /* rang de l'ambiguïté dans l'état */
    double y, h_dep[3], h_zwd, sigma;
    bool exclu;
    bool repart;       /* arc neuf ou qui a sauté : ambiguïté à poser */
} mesure;

static bool quarantaine_paire(const vp_veille *v, size_t ib, gc_sat sat, uint8_t paire)
{
    uint8_t bandes[NB];
    if (!bandes_de(sat.sys, bandes)) return false;
    const base *b = &v->bases[ib];
    for (size_t i = 0; i < b->n_quar; i++)
        if (meme_sat(b->quar[i].sat, sat) && (b->quar[i].bande == bandes[0] || b->quar[i].bande == bandes[1 + paire]))
            return true;
    return false;
}

static void traiter_lien(vp_veille *v, lien *l)
{
    const vp_reglages_veille *r = &v->r;
    base *ba = &v->bases[l->a], *bb = &v->bases[l->b];
    l->n_td = 0;
    l->pas = false;
    l->diag = (vp_diag_lien){0};
    for (size_t k = 0; k < VP_V_MAX_AMB; k++) l->slots[k].vu = false;
    if (!ba->cur.has || !bb->cur.has || ba->cur.t_s != v->t_s || bb->cur.t_s != v->t_s) return;
    double dt = l->has_prec ? v->t_s - l->prec_s : 0.0;
    bool suite = l->has_prec && dt > 0.0 && dt <= r->trou_max_s;
    if (!suite)
        for (size_t k = 0; k < VP_V_MAX_AMB; k++) l->slots[k].used = false;

    /* 1. D'une époque à la suivante, bande par bande. */
    double masque = r->masque_deg * PI / 180.0;
    double visees[MAX_TD][3];
    bool prec_ok = suite && ba->prec.has && bb->prec.has && ba->prec.t_s == l->prec_s && bb->prec.t_s == l->prec_s;
    if (prec_ok)
        for (size_t i = 0; i < bb->cur.n && l->n_td < MAX_TD; i++) {
            const vue *ub = &bb->cur.v[i];
            const vue *ua = vue_de(&ba->cur, ub->sat), *pa = vue_de(&ba->prec, ub->sat), *pb = vue_de(&bb->prec, ub->sat);
            if (!ua || !pa || !pb || ub->el < masque || ua->el < masque) continue;
            for (int k = 0; k < NB && l->n_td < MAX_TD; k++) {
                const vue_sig *sa = &ua->s[k], *sb = &ub->s[k], *qa = &pa->s[k], *qb = &pb->s[k];
                if (!sa->has || !sb->has || !qa->has || !qb->has) continue;
                if (sa->saut || sb->saut || sa->attr != qa->attr || sb->attr != qb->attr || sa->attr != sb->attr) continue;
                td_obs *o = &l->td[l->n_td];
                *o = (td_obs){.sat = ub->sat, .rang = (uint8_t)k, .td = (sb->z - sa->z) - (qb->z - qa->z),
                              .large = fmax(elargi(ub->el), elargi(ua->el))};
                memcpy(visees[l->n_td], ub->e, sizeof ub->e);
                l->n_td++;
            }
        }
    double pas[3], cov_pas[3] = {0.0, 0.0, 0.0};
    l->pas = ajuster_td(l->td, l->n_td, r, visees, pas, cov_pas, nullptr, nullptr, nullptr, nullptr);

    /* 2. Prédiction. */
    if (suite) {
        for (int c = 0; c < 3; c++) P(l, I_DEP + c, I_DEP + c) += r->q_dep_m2_s * dt;
        if (r->q_haut_m2_s > r->q_dep_m2_s) {
            /* La hauteur suit une marche plus libre que le plan (sinon une dérive verticale part
             * dans l'écart troposphérique et les ambiguïtés). */
            double haut[3] = {0.0, 0.0, 1.0}, u[3];
            ge_geodetic_from_enu(&bb->geo, haut, u);
            for (int c = 0; c < 3; c++)
                for (int d2 = 0; d2 < 3; d2++) P(l, I_DEP + c, I_DEP + d2) += (r->q_haut_m2_s - r->q_dep_m2_s) * dt * u[c] * u[d2];
        }
        P(l, I_ZWD, I_ZWD) += r->q_zwd_m2_s * dt;
    }
    if (l->pas)
        for (int c = 0; c < 3; c++) {
            l->x[I_DEP + c] += pas[c];
            P(l, I_DEP + c, I_DEP + c) += cov_pas[c];
        }
    effacer_etat(l, I_CLK, VAR_HORLOGE);
    l->x[I_CLK] = 0.0;

    /* 3. Mesures sans ionosphère. */
    mesure mes[2 * VP_V_MAX_SATS];
    size_t nm = 0;
    for (size_t i = 0; i < bb->cur.n; i++) {
        const vue *ub = &bb->cur.v[i];
        const vue *ua = vue_de(&ba->cur, ub->sat);
        if (!ua || ub->el < masque || ua->el < masque) continue;
        for (uint8_t p = 0; p < NP && nm < 2 * VP_V_MAX_SATS; p++) {
            int k1 = 0, k2 = 1 + p;
            const vue_sig *a1 = &ua->s[k1], *a2 = &ua->s[k2], *b1 = &ub->s[k1], *b2 = &ub->s[k2];
            if (!a1->has || !a2->has || !b1->has || !b2->has || a1->attr != b1->attr || a2->attr != b2->attr) continue;
            bool neuf;
            slot *s = slot_de(l, ub->sat, p, v->t_s, &neuf);
            if (!s) continue;
            size_t etat = I_AMB + (size_t)(s - l->slots);
            double f1 = b1->f, f2 = b2->f;
            double alpha = f1 * f1 / (f1 * f1 - f2 * f2), beta = f2 * f2 / (f1 * f1 - f2 * f2);
            mesure *m = &mes[nm];
            m->s = s;
            m->etat = etat;
            m->y = alpha * (b1->z - a1->z) - beta * (b2->z - a2->z);
            for (int c = 0; c < 3; c++) m->h_dep[c] = -ub->e[c];
            m->h_zwd = ub->mw;
            m->sigma = r->sigma_if_m / fmax(sin(ub->el), 0.1);
            /* L'arc repart si un des quatre signaux a sauté ou changé, ou après un trou. */
            bool saute = a1->saut || a2->saut || b1->saut || b2->saut;
            for (size_t q = 0; q < l->n_td; q++)
                if (l->td[q].saut && meme_sat(l->td[q].sat, ub->sat) && (l->td[q].rang == k1 || l->td[q].rang == k2))
                    saute = true;
            uint32_t attrs[4] = {a1->attr, a2->attr, b1->attr, b2->attr};
            if (!neuf && (memcmp(attrs, s->attr, sizeof attrs) != 0 || v->t_s - s->vu_s > r->trou_max_s)) saute = true;
            m->repart = neuf || saute;
            if (m->repart) {
                memcpy(s->attr, attrs, sizeof attrs);
                s->init_s = v->t_s;
                s->mauvais_s = 0.0;
                s->cumul_haut = s->cumul_bas = 0.0;
                s->signale = false;
            }
            s->vu = true;
            s->vu_s = v->t_s;
            m->exclu = s->signale || quarantaine_paire(v, l->a, ub->sat, p) || quarantaine_paire(v, l->b, ub->sat, p);
            nm++;
        }
    }
    /* Arcs qui ne sont plus vus : état rendu. */
    for (size_t k = 0; k < VP_V_MAX_AMB; k++) {
        slot *s = &l->slots[k];
        if (s->used && !s->vu && v->t_s - s->vu_s > r->trou_max_s) {
            s->used = false;
            effacer_etat(l, I_AMB + k, 0.0);
        }
    }

    /* Horloge commune de l'époque : médiane sur les arcs établis (sur tous, s'il n'y en a aucun).
     * Une ambiguïté neuve est posée par rapport à cette horloge, avec la variance de sa propre
     * mesure : l'horloge et la moyenne des ambiguïtés ne sont pas séparables, c'est ce choix qui
     * fixe leur partage. */
    {
        double ec[2 * VP_V_MAX_SATS];
        size_t ne = 0;
        for (int tous = 0; tous < 2 && ne == 0; tous++)
            for (size_t i = 0; i < nm; i++) {
                const mesure *m = &mes[i];
                if (!tous && (m->repart || m->exclu)) continue;
                double pred = (m->repart ? 0.0 : l->x[m->etat]) + m->h_zwd * l->x[I_ZWD];
                for (int c = 0; c < 3; c++) pred += m->h_dep[c] * l->x[I_DEP + c];
                ec[ne++] = m->y - pred;
            }
        double horloge0 = mediane(ec, ne);
        for (size_t i = 0; i < nm; i++) {
            const mesure *m = &mes[i];
            if (!m->repart) continue;
            double pred = horloge0 + m->h_zwd * l->x[I_ZWD], var = m->sigma * m->sigma;
            for (int c = 0; c < 3; c++) pred += m->h_dep[c] * l->x[I_DEP + c];
            var += m->h_zwd * m->h_zwd * P(l, I_ZWD, I_ZWD);
            for (int c = 0; c < 3; c++)
                for (int d2 = 0; d2 < 3; d2++) var += m->h_dep[c] * P(l, I_DEP + c, I_DEP + d2) * m->h_dep[d2];
            l->x[m->etat] = m->y - pred;
            effacer_etat(l, m->etat, var);
        }
    }

    /* 4. Détection et identification (procédure DIA), avant toute mise à jour : résidu prédit de
     * chaque mesure, normalisé par son écart-type (test local). Une mesure hors tolérance est
     * écartée de l'époque : elle ne touche pas l'état. */
    size_t actifs[NS], na = 0;
    for (size_t k = 0; k < I_AMB; k++) actifs[na++] = k;
    for (size_t k = 0; k < VP_V_MAX_AMB; k++)
        if (l->slots[k].used) actifs[na++] = I_AMB + k;
    double predit[2 * VP_V_MAX_SATS], var_pred[2 * VP_V_MAX_SATS], ecarts[2 * VP_V_MAX_SATS];
    size_t n_ec = 0;
    for (size_t i = 0; i < nm; i++) {
        const mesure *m = &mes[i];
        double h[NS];
        for (size_t q = 0; q < na; q++) h[actifs[q]] = 0.0;
        for (int c = 0; c < 3; c++) h[I_DEP + c] = m->h_dep[c];
        h[I_ZWD] = m->h_zwd;
        h[m->etat] = 1.0;
        double pred = 0.0, var = m->sigma * m->sigma;
        for (size_t q = 0; q < na; q++) {
            size_t a = actifs[q];
            if (a == I_CLK || h[a] == 0.0) continue;
            pred += h[a] * l->x[a];
            for (size_t w = 0; w < na; w++)
                if (actifs[w] != I_CLK) var += h[a] * P(l, a, actifs[w]) * h[actifs[w]];
        }
        predit[i] = m->y - pred;
        var_pred[i] = var;
        /* L'horloge commune vient des arcs établis seulement. */
        if (!m->exclu && v->t_s - m->s->init_s >= 1.0) ecarts[n_ec++] = predit[i];
    }
    double horloge = mediane(ecarts, n_ec);
    double commun_plan = 0.0, commun_sigma = 0.0;
    /* Hypothèse « l'antenne a bougé » avant l'hypothèse « un signal est faux ». Le déplacement
     * suit une marche aléatoire lente : devant une antenne qui bouge vite (un mât qui penche en
     * quelques secondes ou quelques minutes), l'état traîne, et les résidus prédits de tous les
     * satellites portent ensemble le retard. On l'ajuste à chaque époque (horloge + déplacement) ;
     * s'il est grand en plan, bien au-delà de son incertitude, trois époques de suite, il est
     * rendu à l'état. Seule la partie horizontale est rendue : sur une époque, la hauteur ne se
     * sépare pas d'une erreur de troposphère. */
    {
        double a[4][4] = {{0.0}}, bn[4] = {0.0};
        size_t distincts = 0;
        gc_sat dernier = {0};
        bool premier = true;
        for (size_t i = 0; i < nm; i++) {
            const mesure *m = &mes[i];
            if (m->exclu || v->t_s - m->s->init_s < AGE_MIN_S) continue;
            double h[4] = {1.0, m->h_dep[0], m->h_dep[1], m->h_dep[2]}, poids = 1.0 / (m->sigma * m->sigma);
            for (int p = 0; p < 4; p++) {
                bn[p] += poids * h[p] * (predit[i] - horloge);
                for (int q = 0; q < 4; q++) a[p][q] += poids * h[p] * h[q];
            }
            if (premier || !meme_sat(dernier, m->s->sat)) distincts++;
            premier = false;
            dernier = m->s->sat;
        }
        double sol[4], a2[4][4];
        memcpy(a2, a, sizeof a);
        bool grand = false, tres_grand = false;
        commun_plan = commun_sigma = 0.0;
        double plan_ecef[3] = {0.0, 0.0, 0.0}, var_max = 0.0;
        if (distincts >= 7 && suite && resoudre4(a, bn, sol)) {
            /* Covariance du déplacement (bloc 3 × 3 de l'inverse), tournée dans le repère local. */
            double cov[3][3], tourne[3][3];
            bool ok = true;
            for (int c = 0; c < 3; c++) {
                double am[4][4], em[4] = {0.0}, col[4];
                memcpy(am, a2, sizeof am);
                em[c + 1] = 1.0;
                if (!resoudre4(am, em, col)) ok = false;
                for (int q = 0; q < 3; q++) cov[q][c] = ok ? col[q + 1] : 0.0;
            }
            for (int c = 0; c < 3; c++) {
                double colonne[3] = {cov[0][c], cov[1][c], cov[2][c]}, t[3];
                ge_geodetic_to_enu(&bb->geo, colonne, t);
                for (int q = 0; q < 3; q++) tourne[q][c] = t[q];
            }
            double var_plan = 0.0;
            for (int q = 0; q < 2; q++) {
                double t[3];
                ge_geodetic_to_enu(&bb->geo, tourne[q], t);
                var_plan += fmax(t[q], 0.0);
            }
            double d3[3] = {sol[1], sol[2], sol[3]}, enu[3];
            ge_geodetic_to_enu(&bb->geo, d3, enu);
            double plan = hypot(enu[0], enu[1]), seuil = fmax(r->rattrapage_min_m, r->rattrapage_sigmas * sqrt(var_plan));
            commun_plan = plan;
            commun_sigma = sqrt(var_plan);
            double alpha = fmin(1.0, dt / 10.0);
            for (int c = 0; c < 2; c++) l->commun_lisse[c] += alpha * (enu[c] - l->commun_lisse[c]);
            grand = ok && plan >= seuil;
            tres_grand = ok && plan >= 2.0 * seuil;
            var_max = var_plan;
            enu[2] = 0.0;
            ge_geodetic_from_enu(&bb->geo, enu, plan_ecef);
        }
        l->rattrapage_n = grand ? l->rattrapage_n + 1 : 0;
        /* Trois époques de suite, ou tout de suite si le retard vaut deux fois le seuil. */
        if (l->rattrapage_n >= 3 || tres_grand) {
            l->rattrapage_n = 0;
            l->pas = true;
            for (int c = 0; c < 3; c++) {
                l->x[I_DEP + c] += plan_ecef[c];
                P(l, I_DEP + c, I_DEP + c) += var_max;
            }
            n_ec = 0;
            for (size_t i = 0; i < nm; i++) {
                for (int c = 0; c < 3; c++) predit[i] -= mes[i].h_dep[c] * plan_ecef[c];
                if (!mes[i].exclu && v->t_s - mes[i].s->init_s >= 1.0) ecarts[n_ec++] = predit[i];
            }
            horloge = mediane(ecarts, n_ec);
        }
    }
    l->x[I_CLK] = horloge;
    double pire = 0.0, mdb[2 * VP_V_MAX_SATS];
    size_t n_mdb = 0;
    bool rejet[2 * VP_V_MAX_SATS];
    for (size_t i = 0; i < nm; i++) {
        mesure *m = &mes[i];
        slot *s = m->s;
        s->residu = predit[i] - horloge;
        s->sigma = sqrt(var_pred[i]);
        rejet[i] = false;
        bool etabli = v->t_s - s->init_s >= AGE_MIN_S && n_ec >= 5;
        if (!etabli) continue;
        double w = s->residu / s->sigma;
        if (!m->exclu) {
            if (fabs(w) > pire) pire = fabs(w);
            mdb[n_mdb++] = (r->residu_sigmas + 0.84) * s->sigma;
        }
        /* Test local d'une époque. */
        bool hors = fabs(w) > r->residu_sigmas && fabs(s->residu) > r->residu_min_m;
        if (hors) {
            rejet[i] = true;
            s->mauvais_s += suite ? dt : 0.0;
            if (s->mauvais_s >= r->residu_duree_s) s->signale = true;
        } else {
            s->mauvais_s = 0.0;
        }
        /* Innovations cumulées (test de Page) : voit un biais lent que chaque époque laisse
         * passer. Les deux sommes retombent à zéro quand le signal redevient juste. */
        s->cumul_haut = fmin(fmax(0.0, s->cumul_haut + w - r->cumul_k), 2.0 * r->cumul_h);
        s->cumul_bas = fmin(fmax(0.0, s->cumul_bas - w - r->cumul_k), 2.0 * r->cumul_h);
        if (fabs(s->residu) > r->residu_min_m && (s->cumul_haut > r->cumul_h || s->cumul_bas > r->cumul_h))
            s->signale = true;
        else if (s->cumul_haut == 0.0 && s->cumul_bas == 0.0 && !hors)
            s->signale = false;
        if (s->signale) m->exclu = true;
    }
    /* 5. Adaptation et mise à jour (scalaire, sur les états actifs). La somme des innovations
     * normalisées au carré est le test global de l'époque. */
    size_t n_maj = 0;
    double t_global = 0.0;
    for (size_t i = 0; i < nm; i++) {
        const mesure *m = &mes[i];
        if (m->exclu || rejet[i]) continue;
        double h[NS];
        for (size_t q = 0; q < na; q++) h[actifs[q]] = 0.0;
        h[I_CLK] = 1.0;
        for (int c = 0; c < 3; c++) h[I_DEP + c] = m->h_dep[c];
        h[I_ZWD] = m->h_zwd;
        h[m->etat] = 1.0;
        double ph[NS], sv = m->sigma * m->sigma, innov = m->y;
        for (size_t q = 0; q < na; q++) {
            size_t a = actifs[q];
            double acc = 0.0;
            for (size_t w = 0; w < na; w++) acc += P(l, a, actifs[w]) * h[actifs[w]];
            ph[a] = acc;
            innov -= h[a] * l->x[a];
        }
        for (size_t q = 0; q < na; q++) sv += h[actifs[q]] * ph[actifs[q]];
        if (!(sv > 0.0) || !isfinite(innov)) continue;
        if (v->t_s - m->s->init_s >= AGE_MIN_S) t_global += innov * innov / sv;
        for (size_t q = 0; q < na; q++) {
            size_t a = actifs[q];
            double gain = ph[a] / sv;
            l->x[a] += gain * innov;
            for (size_t w = 0; w < na; w++) P(l, a, actifs[w]) -= gain * ph[actifs[w]];
        }
        n_maj++;
    }
    l->has_prec = true;
    l->prec_s = v->t_s;
    double enu[3], d[3] = {l->x[I_DEP], l->x[I_DEP + 1], l->x[I_DEP + 2]};
    ge_geodetic_to_enu(&bb->geo, d, enu);
    l->diag = (vp_diag_lien){.valide = n_maj >= 5,
                             .residu_max_sigmas = pire,
                             .n_mesures = n_maj,
                             .test_global = t_global,
                             .mdb_if_m = mediane(mdb, n_mdb),
                             .commun_plan_m = commun_plan,
                             .commun_sigma_m = commun_sigma,
                             .commun_lisse_m = hypot(l->commun_lisse[0], l->commun_lisse[1]),
                             .zwd_m = l->x[I_ZWD]};
    memcpy(l->diag.enu, enu, sizeof enu);
}

/* ---- Attribution par consensus ----------------------------------------------------------- */

static const td_obs *td_de(const lien *l, gc_sat sat, uint8_t rang)
{
    for (size_t q = 0; q < l->n_td; q++)
        if (l->td[q].rang == rang && meme_sat(l->td[q].sat, sat)) return &l->td[q];
    return nullptr;
}

static const slot *slot_vu(const lien *l, gc_sat sat, uint8_t paire)
{
    for (size_t k = 0; k < VP_V_MAX_AMB; k++)
        if (l->slots[k].used && l->slots[k].vu && l->slots[k].paire == paire && meme_sat(l->slots[k].sat, sat))
            return &l->slots[k];
    return nullptr;
}

/* Sauts vus entre bases : la base dont toutes les liaisons voient le saut. */
static void attribuer_sauts(vp_veille *v)
{
    for (size_t il = 0; il < v->n_liens; il++) {
        const lien *l = &v->liens[il];
        for (size_t q = 0; q < l->n_td; q++) {
            if (!l->td[q].saut) continue;
            gc_sat sat = l->td[q].sat;
            uint8_t rang = l->td[q].rang;
            size_t bouts[2] = {l->a, l->b};
            bool coupable[2] = {false, false};
            for (int c = 0; c < 2; c++) {
                size_t vus = 0, sautes = 0;
                for (size_t jl = 0; jl < v->n_liens; jl++) {
                    const lien *m = &v->liens[jl];
                    if (m->a != bouts[c] && m->b != bouts[c]) continue;
                    const td_obs *o = td_de(m, sat, rang);
                    if (!o) continue;
                    vus++;
                    if (o->saut) sautes++;
                }
                coupable[c] = vus > 0 && sautes == vus;
            }
            for (int c = 0; c < 2; c++) {
                if (!coupable[c]) continue;
                base *b = &v->bases[bouts[c]];
                for (size_t i = 0; i < b->cur.n; i++)
                    if (meme_sat(b->cur.v[i].sat, sat))
                        marquer_saut(v, bouts[c], &b->cur.v[i], rang, VP_CAUSE_VOISINES, l->td[q].residu, false);
            }
        }
    }
}

/* Biais lents : (base, satellite, paire) hors tolérance sur toutes les liaisons de la base. */
static void attribuer_biais(vp_veille *v)
{
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        if (!b->cur.has || b->cur.t_s != v->t_s) continue;
        for (size_t i = 0; i < b->cur.n; i++) {
            gc_sat sat = b->cur.v[i].sat;
            uint8_t bandes[NB];
            if (!bandes_de(sat.sys, bandes)) continue;
            bool vue_p[NP] = {false, false}, faute[NP] = {false, false};
            double val[NP] = {0.0, 0.0}, moyenne[NP] = {0.0, 0.0};
            for (uint8_t p = 0; p < NP; p++) {
                size_t vus = 0, signales = 0;
                for (size_t jl = 0; jl < v->n_liens; jl++) {
                    const lien *m = &v->liens[jl];
                    if (m->a != ib && m->b != ib) continue;
                    const slot *s = slot_vu(m, sat, p);
                    if (!s) continue;
                    vus++;
                    moyenne[p] += s->residu;
                    /* Un arc signalé dont le résidu est revenu près de zéro ne compte plus : il
                     * attend seulement que ses sommes cumulées retombent. */
                    if (s->signale && fabs(s->residu) > 0.5 * v->r.residu_min_m) {
                        signales++;
                        val[p] = s->residu;
                    }
                }
                if (vus > 0) moyenne[p] /= (double)vus;
                vue_p[p] = vus > 0;
                /* La faute est celle de cette base si toutes ses liaisons la voient, et, quand
                 * elle n'en a qu'une, si l'autre bout est blanchi par ses autres liaisons. */
                faute[p] = vus > 0 && signales == vus;
                if (faute[p] && vus == 1)
                    for (size_t jl = 0; jl < v->n_liens && faute[p]; jl++) {
                        const lien *m = &v->liens[jl];
                        if (m->a != ib && m->b != ib) continue;
                        const slot *s = slot_vu(m, sat, p);
                        if (!s) continue;
                        size_t autre = m->a == ib ? m->b : m->a, v2 = 0, s2 = 0;
                        for (size_t kl = 0; kl < v->n_liens; kl++) {
                            const lien *o = &v->liens[kl];
                            if (o->a != autre && o->b != autre) continue;
                            const slot *t = slot_vu(o, sat, p);
                            if (!t) continue;
                            v2++;
                            if (t->signale && fabs(t->residu) > 0.5 * v->r.residu_min_m) s2++;
                        }
                        if (v2 > 1 && s2 == v2) faute[p] = false;
                    }
            }
            /* Quelle bande ? La première bande est dans les deux paires : si elle est en faute,
             * les deux résidus bougent ensemble ; sinon un seul bouge. Quand une seule paire a
             * déjà franchi le seuil, le résidu de l'autre tranche (au moins la moitié du sien :
             * première bande). */
            if (faute[0] && faute[1]) {
                mettre_en_quarantaine(v, ib, sat, bandes[0], VP_CAUSE_BIAIS, val[0]);
            } else if (faute[0]) {
                if (!vue_p[1]) {
                    mettre_en_quarantaine(v, ib, sat, bandes[0], VP_CAUSE_BIAIS, val[0]);
                    mettre_en_quarantaine(v, ib, sat, bandes[1], VP_CAUSE_BIAIS, val[0]);
                } else if (fabs(moyenne[1]) >= 0.5 * fabs(moyenne[0])) {
                    mettre_en_quarantaine(v, ib, sat, bandes[0], VP_CAUSE_BIAIS, val[0]);
                } else {
                    mettre_en_quarantaine(v, ib, sat, bandes[1], VP_CAUSE_BIAIS, val[0]);
                }
            } else if (faute[1]) {
                if (vue_p[0] && fabs(moyenne[0]) >= 0.5 * fabs(moyenne[1]))
                    mettre_en_quarantaine(v, ib, sat, bandes[0], VP_CAUSE_BIAIS, val[1]);
                else
                    mettre_en_quarantaine(v, ib, sat, bandes[2], VP_CAUSE_BIAIS, val[1]);
            }
        }
    }
}

/* Rapport signal/bruit : un signal nettement sous celui des voisines, une fois retiré l'écart
 * habituel de la base (récepteur et antenne différents). */
static void controler_cnr(vp_veille *v, double dt)
{
    const vp_reglages_veille *r = &v->r;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        if (!b->cur.has || b->cur.t_s != v->t_s) continue;
        for (int k = 0; k < NB; k++) {
            double ecart[VP_V_MAX_SATS], tri[VP_V_MAX_SATS];
            bool has[VP_V_MAX_SATS];
            size_t n = 0;
            for (size_t i = 0; i < b->cur.n; i++) {
                has[i] = false;
                const vue_sig *s = &b->cur.v[i].s[k];
                if (!s->has || !s->has_cnr) continue;
                double vois[VP_V_MAX_BASES];
                size_t nv = 0;
                for (size_t jl = 0; jl < v->n_liens && nv < VP_V_MAX_BASES; jl++) {
                    const lien *m = &v->liens[jl];
                    if (m->a != ib && m->b != ib) continue;
                    const base *o = &v->bases[m->a == ib ? m->b : m->a];
                    if (!o->cur.has || o->cur.t_s != v->t_s) continue;
                    const vue *u = vue_de(&o->cur, b->cur.v[i].sat);
                    if (u && u->s[k].has && u->s[k].has_cnr) vois[nv++] = u->s[k].cnr;
                }
                if (nv == 0) continue;
                ecart[i] = s->cnr - mediane(vois, nv);
                has[i] = true;
                tri[n++] = ecart[i];
            }
            if (n < 4) continue;
            double propre = mediane(tri, n);
            uint8_t bandes[NB];
            for (size_t i = 0; i < b->cur.n; i++) {
                if (!has[i] || !bandes_de(b->cur.v[i].sat.sys, bandes)) continue;
                suivi_sat *sv = suivi_de(b, b->cur.v[i].sat, v->t_s, true);
                if (!sv) continue;
                if (ecart[i] - propre < -r->cnr_ecart_db) {
                    sv->cnr_mauvais_s[k] += dt;
                    if (sv->cnr_mauvais_s[k] >= r->cnr_duree_s)
                        mettre_en_quarantaine(v, ib, b->cur.v[i].sat, bandes[k], VP_CAUSE_CNR, ecart[i] - propre);
                } else {
                    sv->cnr_mauvais_s[k] = 0.0;
                }
            }
        }
    }
}

/* Bases qui ont bougé : médiane, composante par composante, du déplacement vu par ses liaisons. */
static void juger_bases(vp_veille *v)
{
    const vp_reglages_veille *r = &v->r;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        double comp[3][VP_V_MAX_LIENS], zwds[VP_V_MAX_LIENS];
        size_t n = 0, n_zwds = 0;
        bool pas = false;
        for (size_t jl = 0; jl < v->n_liens; jl++) {
            const lien *m = &v->liens[jl];
            if ((m->a != ib && m->b != ib) || !m->diag.valide) continue;
            /* Une voisine déjà écartée ne témoigne plus. */
            size_t autre = m->a == ib ? m->b : m->a;
            if (v->bases[autre].ecartee && !b->ecartee) continue;
            double signe = m->b == ib ? 1.0 : -1.0;
            for (int c = 0; c < 3; c++) comp[c][n] = signe * m->diag.enu[c];
            zwds[n_zwds++] = signe * m->diag.zwd_m;
            if (m->pas) pas = true;
            n++;
        }
        if (pas) b->pas_s = v->t_s;
        b->has_dep = n >= 2;
        if (!b->has_dep) continue;
        for (int c = 0; c < 3; c++) b->dep[c] = mediane(comp[c], n);
        double plan = hypot(b->dep[0], b->dep[1]), haut = fabs(b->dep[2]);
        /* Écart troposphérique de la base : médiane de ses liaisons, comparée à ses relevés des
         * dernières minutes. Une variation que la troposphère ne peut pas faire, vue par toutes
         * les liaisons, est une antenne qui monte ou descend. */
        double zwd = mediane(zwds, n_zwds);
        b->has_zwd_var = false;
        b->zwd_var = 0.0;
        for (size_t q = 0; q < b->zwd_n; q++) {
            double age = v->t_s - b->zwd_hist_t[q];
            if (age < 0.0 || age > r->base_zwd_s) continue;
            if (fabs(zwd - b->zwd_hist[q]) > fabs(b->zwd_var)) b->zwd_var = zwd - b->zwd_hist[q];
            b->has_zwd_var = true;
        }
        size_t dernier = (b->zwd_i + ZWD_N - 1) % ZWD_N;
        if (!b->has_zwd_t0) {
            b->has_zwd_t0 = true;
            b->zwd_t0 = v->t_s;
        }
        if (v->t_s - b->zwd_t0 >= ZWD_ETABLI_S &&
            (b->zwd_n == 0 || v->t_s - b->zwd_hist_t[dernier] >= ZWD_PAS_S || v->t_s < b->zwd_hist_t[dernier])) {
            b->zwd_hist[b->zwd_i] = zwd;
            b->zwd_hist_t[b->zwd_i] = v->t_s;
            b->zwd_i = (b->zwd_i + 1) % ZWD_N;
            if (b->zwd_n < ZWD_N) b->zwd_n++;
        }
        bool monte = r->base_zwd_m > 0.0 && b->has_zwd_var && fabs(b->zwd_var) > r->base_zwd_m;
        /* Anticipation : le filtre suit une antenne qui bouge avec un retard proportionnel à sa
         * vitesse. On lit la vitesse sur la dernière minute et on ajoute le retard attendu. */
        double plan_anticipe = plan;
        {
            double vieux_t = v->t_s, vieux[2] = {b->dep[0], b->dep[1]};
            bool has_vieux = false;
            for (size_t q = 0; q < b->hist_n; q++) {
                double age = v->t_s - b->hist_t[q];
                if (age >= r->base_vitesse_s * 0.75 && age <= r->base_vitesse_s * 1.5 && (!has_vieux || b->hist_t[q] > vieux_t - 1e9)) {
                    if (!has_vieux || fabs(age - r->base_vitesse_s) < fabs(v->t_s - vieux_t - r->base_vitesse_s)) {
                        vieux_t = b->hist_t[q];
                        vieux[0] = b->hist[q][0];
                        vieux[1] = b->hist[q][1];
                        has_vieux = true;
                    }
                }
            }
            b->anticipe[0] = b->dep[0];
            b->anticipe[1] = b->dep[1];
            if (has_vieux && v->t_s > vieux_t) {
                double k = r->base_retard_s / (v->t_s - vieux_t);
                b->anticipe[0] += k * (b->dep[0] - vieux[0]);
                b->anticipe[1] += k * (b->dep[1] - vieux[1]);
            }
            plan_anticipe = hypot(b->anticipe[0], b->anticipe[1]);
            b->hist[b->hist_i][0] = b->dep[0];
            b->hist[b->hist_i][1] = b->dep[1];
            b->hist_t[b->hist_i] = v->t_s;
            b->hist_i = (b->hist_i + 1) % HIST_N;
            if (b->hist_n < HIST_N) b->hist_n++;
        }
        /* Seuils propres à la base (garde de la veille adaptative) : ils valent pour un déplacement installé peu à peu.
         * Juste après un pas brusque vu sur une de ses liaisons, les seuils des réglages restent : un saut se juge à
         * l'époque même, comme avant. */
        bool pas_recent = v->t_s - b->pas_s <= 2.0;
        double seuil_plan = b->seuil_plan_m > 0.0 && !pas_recent ? b->seuil_plan_m : r->base_plan_m;
        double seuil_haut = b->seuil_haut_m > 0.0 && !pas_recent ? b->seuil_haut_m : r->base_haut_m;
        if (!b->ecartee) {
            bool anticipe = r->base_plan_anticipe_m > 0.0 && plan_anticipe > r->base_plan_anticipe_m;
            if (plan > seuil_plan || haut > seuil_haut || anticipe || monte) {
                b->ecartee = true;
                b->retour_depuis_s = -1.0;
                gc_sat aucun = {0};
                bool seule = monte && !(plan > seuil_plan || haut > seuil_haut || anticipe);
                evenement(v, VP_EV_BASE_ECARTEE, seule ? VP_CAUSE_HAUTEUR : v->t_s - b->pas_s <= 2.0 ? VP_CAUSE_PAS : VP_CAUSE_DERIVE, ib,
                          aucun, 0, seule ? fabs(b->zwd_var) : hypot(plan, haut), b->dep);
            }
        } else {
            bool calme = plan < r->base_retour_part * seuil_plan && haut < r->base_retour_part * seuil_haut &&
                         (r->base_zwd_m <= 0.0 || !b->has_zwd_var || fabs(b->zwd_var) < r->base_retour_part * r->base_zwd_m);
            if (!calme) {
                b->retour_depuis_s = -1.0;
            } else if (b->retour_depuis_s < 0.0) {
                b->retour_depuis_s = v->t_s;
            } else if (v->t_s - b->retour_depuis_s >= r->base_retour_s) {
                b->ecartee = false;
                gc_sat aucun = {0};
                evenement(v, VP_EV_BASE_REVENUE, VP_CAUSE_AUCUNE, ib, aucun, 0, hypot(plan, haut), b->dep);
            }
        }
    }
}

/* Base appauvrie : au moins deux satellites en quarantaine, et moins de `sains_min` satellites
 * sains au-dessus du masque. Elle ne peut plus nourrir une station virtuelle sûre, ni servir de
 * repli : elle est mise hors service comme une base écartée, jusqu'à `sortie_s` après. */
static void juger_pauvres(vp_veille *v)
{
    const vp_reglages_veille *r = &v->r;
    double masque = r->masque_deg * PI / 180.0;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        if (!b->cur.has || b->cur.t_s != v->t_s) continue;
        size_t sains = 0, malades = 0;
        for (size_t i = 0; i < b->cur.n; i++) {
            if (b->cur.v[i].el < masque) continue;
            bool q = false;
            for (size_t k = 0; k < b->n_quar; k++)
                if (meme_sat(b->quar[k].sat, b->cur.v[i].sat)) q = true;
            if (q)
                malades++;
            else
                sains++;
        }
        bool pauvre = r->retirer_quarantaines && malades >= 2 && sains < r->sains_min;
        gc_sat aucun = {0};
        if (pauvre) {
            if (!b->pauvre && !b->ecartee) evenement(v, VP_EV_BASE_ECARTEE, VP_CAUSE_SIGNAUX, ib, aucun, 0, (double)sains, nullptr);
            b->pauvre = true;
            b->pauvre_s = v->t_s;
        } else if (b->pauvre && v->t_s - b->pauvre_s >= r->sortie_s) {
            b->pauvre = false;
            if (!b->ecartee) evenement(v, VP_EV_BASE_REVENUE, VP_CAUSE_SIGNAUX, ib, aucun, 0, (double)sains, nullptr);
        }
    }
}

/* Sorties de quarantaine : durée stable écoulée depuis la dernière faute. */
static void liberer_quarantaines(vp_veille *v)
{
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        size_t w = 0;
        for (size_t i = 0; i < b->n_quar; i++) {
            quarantaine q = b->quar[i];
            if (v->t_s - q.mauvais_s >= v->r.sortie_s) {
                evenement(v, VP_EV_LIBERE, q.cause, ib, q.sat, q.bande, 0.0, nullptr);
                continue;
            }
            b->quar[w++] = q;
        }
        b->n_quar = w;
    }
}

/* ---- Mesures propres --------------------------------------------------------------------- */

[[nodiscard]] static int fabriquer_propre(vp_veille *v, size_t ib, const ge_epoch_obs *obs)
{
    base *b = &v->bases[ib];
    if (b->has_propre) ge_epoch_obs_free(&b->propre);
    b->has_propre = false;
    if (!obs || b->ecartee || b->pauvre) return GC_OK;
    memset(&b->propre, 0, sizeof b->propre);
    b->propre.t = obs->t;
    b->propre.station_id = obs->station_id;
    b->has_propre = true;
    for (size_t i = 0; i < obs->n_sats; i++) {
        const ge_sat_obs *so = &obs->sats[i];
        const vue *u = vue_de(&b->cur, so->sat);
        /* Une bande en quarantaine retire tout le satellite de cette base : un satellite laissé à
         * une seule fréquence fait fixer faux le rover (mesuré au banc, scénario signal-faux :
         * 118 à 263 fausses fixations par passage au lieu de 0 à 65). La quarantaine reste
         * tenue et annoncée bande par bande. */
        if (v->r.retirer_quarantaines && v->r.quarantaine_satellite) {
            bool retire = false;
            for (size_t q = 0; q < b->n_quar; q++)
                if (meme_sat(b->quar[q].sat, so->sat)) retire = true;
            if (retire) continue;
        }
        if (v->r.reparer_sauts) {
            /* Un signal décalé d'un demi-cycle retire tout le satellite de cette base. */
            const suivi_sat *sd = suivi_de(b, so->sat, v->t_s, false);
            if (demis_actifs(sd)) continue;
        }
        ge_sat_obs copie = {.sat = so->sat, .has_glo_channel = so->has_glo_channel, .glo_channel = so->glo_channel};
        int rc = GC_OK;
        for (size_t q = 0; q < so->n_signals && rc == GC_OK; q++) {
            ge_obs_signal sg = so->signals[q];
            int k = rang_bande(so->sat.sys, sg.sig.band);
            if (k >= 0) {
                if (v->r.retirer_quarantaines && quarantaine_de(b, so->sat, sg.sig.band)) continue;
                bool suivi = u && u->s[k].has && u->s[k].attr == sg.sig.attr;
                suivi_sat *sr = v->r.reparer_sauts && suivi ? suivi_de(b, so->sat, v->t_s, false) : nullptr;
                if (sr) {
                    /* Sauts réparés : les cycles retirés, et un temps de verrouillage qui ne retombe pas
                     * (le signal n'a pas été perdu pour le réseau). Un saut non réparé rend la main au
                     * temps de verrouillage du récepteur. */
                    if (sg.has_phase) sg.phase -= (double)sr->repare[k];
                    if (u->s[k].repare) {
                        sg.slip = false;
                        if (sg.has_lock && sr->has_emis[k])
                            sr->verrou_plus_ms[k] = (int64_t)sr->emis_ms[k] + (int64_t)llround((v->t_s - sr->emis_s[k]) * 1e3) - (int64_t)sg.lock_ms;
                    } else if (u->s[k].saut) {
                        sr->verrou_plus_ms[k] = 0;
                    }
                    if (sg.has_lock && sr->verrou_plus_ms[k] > 0) sg.lock_ms += (uint64_t)sr->verrou_plus_ms[k];
                }
                if (suivi && u->s[k].saut && !u->s[k].declare) {
                    sg.slip = true;
                    if (sg.has_lock) sg.lock_ms = 0;
                }
                if (sr) {
                    sr->has_emis[k] = sg.has_lock;
                    sr->emis_ms[k] = sg.lock_ms;
                    sr->emis_s[k] = v->t_s;
                }
            }
            rc = ge_sat_obs_push(&copie, &sg);
        }
        if (rc == GC_OK && copie.n_signals > 0) rc = ge_epoch_obs_push(&b->propre, &copie);
        ge_sat_obs_free(&copie);
        if (rc != GC_OK) return rc;
    }
    return GC_OK;
}

/* ---- Interface --------------------------------------------------------------------------- */

int vp_veille_creer(vp_veille **out, const vp_reglages_veille *r, const double (*positions)[3], size_t n,
                    const size_t (*liens)[2], size_t nl)
{
    if (!out || !r || !positions || (nl > 0 && !liens)) return GC_ERR_NULL;
    *out = nullptr;
    if (n == 0 || n > VP_V_MAX_BASES || nl > VP_V_MAX_LIENS) return GC_ERR_ARG;
    for (size_t k = 0; k < nl; k++)
        if (liens[k][0] >= n || liens[k][1] >= n || liens[k][0] == liens[k][1]) return GC_ERR_ARG;
    vp_veille *v = calloc(1, sizeof *v);
    if (!v) return GC_ERR_NOMEM;
    v->r = *r;
    v->n_bases = n;
    v->n_liens = nl;
    v->bases = calloc(n, sizeof *v->bases);
    v->liens = calloc(nl ? nl : 1, sizeof *v->liens);
    if (!v->bases || !v->liens) {
        vp_veille_liberer(v);
        return GC_ERR_NOMEM;
    }
    for (size_t k = 0; k < n; k++) {
        memcpy(v->bases[k].pos, positions[k], sizeof v->bases[k].pos);
        v->bases[k].geo = ge_geodetic_from_ecef(positions[k]);
        v->bases[k].pas_s = -1.0e9;
    }
    for (size_t k = 0; k < nl; k++) {
        lien *l = &v->liens[k];
        l->a = liens[k][0];
        l->b = liens[k][1];
        l->p = calloc(NS * NS, sizeof *l->p);
        if (!l->p) {
            vp_veille_liberer(v);
            return GC_ERR_NOMEM;
        }
        for (int c = 0; c < 3; c++) P(l, I_DEP + c, I_DEP + c) = r->sigma0_dep_m * r->sigma0_dep_m;
        P(l, I_ZWD, I_ZWD) = r->sigma0_zwd_m * r->sigma0_zwd_m;
    }
    *out = v;
    return GC_OK;
}

void vp_veille_liberer(vp_veille *v)
{
    if (!v) return;
    if (v->bases)
        for (size_t k = 0; k < v->n_bases; k++) {
            if (v->bases[k].has_propre) ge_epoch_obs_free(&v->bases[k].propre);
            if (v->bases[k].has_ramenee) ge_epoch_obs_free(&v->bases[k].ramenee);
        }
    if (v->liens)
        for (size_t k = 0; k < v->n_liens; k++) free(v->liens[k].p);
    free(v->bases);
    free(v->liens);
    free(v);
}

int vp_veille_epoque(vp_veille *v, ge_epoch t, const ge_epoch_obs *const *obs, size_t n, const ge_nav_store *nav)
{
    if (!v || !obs || !nav) return GC_ERR_NULL;
    if (!v->has_t0) {
        v->has_t0 = true;
        v->t0 = t;
    }
    double t_s = ge_epoch_diff(t, v->t0);
    double dt = t_s - v->t_s;
    v->t_s = t_s;
    v->n_ev = 0;
    for (size_t ib = 0; ib < v->n_bases; ib++) v->bases[ib].alerte = false;
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        base *b = &v->bases[ib];
        const ge_epoch_obs *o = ib < n ? obs[ib] : nullptr;
        /* Horloge libre : les mesures sont ramenées à l'instant nominal avant que quoi que ce soit ne les lise. */
        if (b->has_ramenee) ge_epoch_obs_free(&b->ramenee);
        b->has_ramenee = false;
        b->horloge_s = 0.0;
        b->lue = o;
        if (o && v->r.horloge_seuil_s >= 0.0) {
            ge_epoch_obs r = {0};
            int rh = vp_horloge_ramener(o, b->pos, nav, v->r.horloge_seuil_s, &r, &b->horloge_s);
            if (rh == GC_ERR_NOMEM) return rh;
            if (rh == GC_OK) {
                b->ramenee = r;
                b->has_ramenee = true;
                b->lue = &b->ramenee;
            }
        }
        o = b->lue;
        if (!o) continue;
        if (b->cur.has) b->prec = b->cur;
        voir(v, ib, o, nav, t);
        controler_source(v, ib);
        td_base_seule(v, ib);
    }
    td_ajuster_bases(v);
    /* Sauts trouvés à la source ou annoncés : réparés avant que les liaisons ne les voient. */
    for (size_t ib = 0; ib < v->n_bases; ib++) reparer_sauts(v, ib);
    td_cumuler(v);
    for (size_t il = 0; il < v->n_liens; il++) traiter_lien(v, &v->liens[il]);
    attribuer_sauts(v);
    /* Sauts trouvés par les voisines : réparés avant l'émission des mesures propres. */
    for (size_t ib = 0; ib < v->n_bases; ib++) reparer_sauts(v, ib);
    attribuer_biais(v);
    if (dt > 0.0 && dt <= v->r.trou_max_s) controler_cnr(v, dt);
    juger_bases(v);
    liberer_quarantaines(v);
    juger_pauvres(v);
    for (size_t ib = 0; ib < v->n_bases; ib++) {
        int rc = fabriquer_propre(v, ib, v->bases[ib].lue);
        if (rc != GC_OK) return rc;
        /* Horloge libre : les mesures rendues sont entièrement ramenées (géométrie et horloge disent le même instant).
         * La veille, elle, a lu celles où le terme d'horloge commun reste, pour comparer chaque satellite à son passé. */
        if (v->bases[ib].has_ramenee && v->bases[ib].has_propre) vp_horloge_retirer_commun(&v->bases[ib].propre, v->bases[ib].horloge_s);
    }
    return GC_OK;
}

double vp_veille_horloge(const vp_veille *v, size_t base, bool *ramenee)
{
    if (ramenee) *ramenee = false;
    if (!v || base >= v->n_bases) return 0.0;
    if (ramenee) *ramenee = v->bases[base].has_ramenee;
    return v->bases[base].horloge_s;
}

const vp_evenement *vp_veille_evenements(const vp_veille *v, size_t *n)
{
    if (!v || !n) return nullptr;
    *n = v->n_ev;
    return v->ev;
}

void vp_veille_seuils_base(vp_veille *v, size_t base, double plan_m, double haut_m)
{
    if (!v || base >= v->n_bases) return;
    v->bases[base].seuil_plan_m = plan_m > 0.0 && isfinite(plan_m) ? plan_m : 0.0;
    v->bases[base].seuil_haut_m = haut_m > 0.0 && isfinite(haut_m) ? haut_m : 0.0;
}

bool vp_veille_ecartee(const vp_veille *v, size_t base)
{
    return v && base < v->n_bases && (v->bases[base].ecartee || v->bases[base].pauvre);
}

bool vp_veille_deplacement(const vp_veille *v, size_t base, double enu[3])
{
    if (!v || !enu || base >= v->n_bases || !v->bases[base].has_dep) return false;
    memcpy(enu, v->bases[base].dep, sizeof v->bases[base].dep);
    return true;
}

bool vp_veille_quarantaine(const vp_veille *v, size_t base, gc_sat sat, uint8_t bande)
{
    if (!v || base >= v->n_bases) return false;
    const struct base_s *b = &v->bases[base];
    for (size_t i = 0; i < b->n_quar; i++)
        if (meme_sat(b->quar[i].sat, sat) && b->quar[i].bande == bande) return true;
    return false;
}

size_t vp_veille_n_quarantaines(const vp_veille *v)
{
    size_t n = 0;
    for (size_t ib = 0; v && ib < v->n_bases; ib++) {
        const base *b = &v->bases[ib];
        n += b->n_quar;
        for (size_t i = 0; i < VP_V_MAX_SATS; i++) n += demis_actifs(&b->suivi[i]);
    }
    return n;
}

const ge_epoch_obs *vp_veille_propre(const vp_veille *v, size_t base)
{
    if (!v || base >= v->n_bases || !v->bases[base].has_propre) return nullptr;
    return &v->bases[base].propre;
}

bool vp_veille_diag_lien(const vp_veille *v, size_t lien, vp_diag_lien *out)
{
    if (!v || !out || lien >= v->n_liens) return false;
    *out = v->liens[lien].diag;
    return true;
}

bool vp_veille_variation_zwd(const vp_veille *v, size_t base, double *variation_m)
{
    if (!v || !variation_m || base >= v->n_bases || !v->bases[base].has_zwd_var) return false;
    *variation_m = v->bases[base].zwd_var;
    return true;
}

bool vp_veille_deplacement_anticipe(const vp_veille *v, size_t base, double plan[2])
{
    if (!v || !plan || base >= v->n_bases || !v->bases[base].has_dep) return false;
    plan[0] = v->bases[base].anticipe[0];
    plan[1] = v->bases[base].anticipe[1];
    return true;
}

bool vp_veille_alerte(const vp_veille *v, size_t base, double *el_rad)
{
    if (!v || base >= v->n_bases || !v->bases[base].alerte) return false;
    if (el_rad) *el_rad = v->bases[base].alerte_el;
    return true;
}

void vp_veille_reparations(const vp_veille *v, size_t base, uint64_t *repares, uint64_t *laisses)
{
    bool ok = v && base < v->n_bases;
    if (repares) *repares = ok ? v->bases[base].repares : 0;
    if (laisses) *laisses = ok ? v->bases[base].non_repares : 0;
}

double vp_veille_reparation_reste_max(const vp_veille *v, size_t base) { return v && base < v->n_bases ? v->bases[base].repare_reste_max : 0.0; }

bool vp_veille_td(const vp_veille *v, size_t base, vp_td_base *out)
{
    if (!v || !out || base >= v->n_bases) return false;
    *out = v->bases[base].td;
    return out->valide;
}
