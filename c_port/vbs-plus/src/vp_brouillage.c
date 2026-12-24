/* Détection d'interférences et de leurres au niveau des mesures : voir vp_brouillage.h. */
#include "vbs_plus/vp_brouillage.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"
#include "gnss_engine/ge_models.h"

#define NS 96            /* satellites suivis à la fois */
#define PAS_REF_S 10.0   /* un échantillon de référence toutes les dix secondes (moyenne de la tranche) */
#define NH 60            /* dix minutes d'échantillons */
#define NCP 180          /* trente minutes d'échantillons (code − phase) */
#define NREC 6           /* une minute d'échantillons récents */
#define CP_REC 3         /* l'écart de code − phase : moyenne des trente dernières secondes */
#define CP_TENUE 0.7     /* …une alarme tient tant qu'il reste au-dessus de cette part de son seuil */
#define RETARD_NET 5.0   /* retard vu sur un satellite : son saut dépasse ce multiple de la dispersion des autres… */
#define RETARD_TENUE 0.5 /* …son résidu de code le confirme s'il en montre cette part… */
#define RETARD_ATTENTE_S 40.0 /* …l'alarme tient ce temps après le saut (le résidu lissé sur 30 s s'établit)… */
#define RETARD_OUBLI_S 10.0   /* …puis ce temps après la dernière confirmation */
#define CP_AGE_MIN 120   /* la référence de code − phase : les échantillons vieux de vingt à trente minutes */
#define CP_REF_MIN 30    /* …au moins cinq minutes d'entre eux */
#define REF_MIN 12       /* deux minutes d'échantillons avant de juger */
#define RES_AGE_MIN 6    /* la référence des résidus : les échantillons vieux de plus d'une minute */
#define OUBLI_S 1800.0   /* un satellite absent depuis trente minutes rend sa place */
#define TROU_S 5.0       /* au-delà, deux époques ne se comparent plus */
#define SAUT_GF_M 0.05   /* saut de la combinaison sans géométrie d'une époque à l'autre = saut de cycle */
#define MS_M (GC_C * 1e-3)
#define EPH_MARCHE_MAX_M 100.0 /* marche admise de la distance calculée entre deux éphémérides successives */
#define NA 240           /* tranches d'apprentissage gardées au plus */

const char *const VP_BR_CAUSES[VP_BR_N_CAUSES] = {"aucune", "signal/bruit", "satellites perdus", "sauts de cycle", "bruit",
                                                  "code contre phase", "horloge", "résidus"};

/* Anneau d'échantillons : `v[(tete + NX - 1 - age) % NX]` est l'échantillon d'âge `age` (0 : le dernier). */
typedef struct {
    double somme;
    size_t n; /* tranche en cours */
} cumul;

typedef struct {
    bool actif;
    gc_sat sat;
    ge_epoch vu;          /* dernière époque où il a été vu (code et phase sur une fréquence au moins) */
    bool has_prec;        /* les valeurs ci-dessous sont celles de l'époque précédente du récepteur */
    size_t nf;            /* fréquences suivies : 2, ou 1 (satellite que le récepteur ne donne que sur une fréquence) */
    uint8_t bande[2];
    double f[2];
    double code[2], phase_m[2];
    uint64_t lock_ms[2];
    bool has_lock[2];
    bool has_dl;          /* `dl`, `dc` : variation de la phase et du code (première fréquence) à l'époque précédente */
    double dl, dc;
    bool has_saut;
    ge_epoch saut;        /* dernier saut de cycle (annoncé ou vu) */
    /* Rapport signal/bruit, par fréquence. */
    double cnr_ref[2][NH];
    size_t cnr_n[2], cnr_tete[2];
    cumul cnr_c[2];
    /* Code − phase sans ionosphère. */
    double cp_ref[NCP];
    size_t cp_n, cp_tete;
    double cp_rec[NREC];
    size_t cp_rn, cp_rt;
    cumul cp_c;
    /* Résidu de code. */
    double res_ref[NH];
    size_t res_n, res_tete;
    double res_rec[NREC];
    size_t res_rn, res_rt;
    cumul res_c;
    /* Retard vu sur ce satellite (phase et code sautés ensemble, à l'écart des autres) : taille signée, époque du
     * dernier saut, dernière époque où le résidu de code l'a confirmé. */
    bool has_retard, has_retard_vu;
    double retard_m;
    ge_epoch retard_saut, retard_vu;
    double pm; /* phase moins distance calculée, à l'époque précédente */
    bool has_pm;
    bool has_eph;
    ge_ephemeris eph;  /* dernière éphéméride utilisée (copie) */
    double eph_decal;  /* marches de la distance calculée aux changements d'éphéméride, cumulées et retirées */
} suivi;

struct vp_brouillage {
    vp_reglages_brouillage r;
    bool has_pos;
    double pos[3];
    ge_geodetic geo;
    double ztd;
    bool has_t;
    ge_epoch t;           /* époque précédente */
    bool has_dt;
    double dt_prec;       /* pas entre les deux époques précédentes : une seconde différence demande deux pas égaux */
    ge_epoch tranche;     /* début de la tranche de référence en cours */
    bool has_tranche;
    suivi s[NS];
    size_t n_prec;        /* signaux suivis (code et phase) à l'époque précédente */
    double nb_ref[NH];    /* nombre de satellites, par tranche */
    size_t nb_n, nb_tete;
    cumul nb_c;
    vp_br_etat etat;
    vp_br_cause cause;
    bool has_debut;
    ge_epoch debut;       /* début de l'état non sain en cours */
    double dessus_s[VP_BR_N_CAUSES]; /* durée consécutive au-delà du seuil */
    double calme_s;       /* durée sans aucun dépassement */
    double horloge;       /* horloge du récepteur, suivie par la phase d'une époque à l'autre (à une constante près) */
    /* Seuils appris : maximum de chaque indicateur par tranche, sur la fenêtre. */
    double a_max[VP_BR_N_APPRIS][NA];
    size_t a_n[VP_BR_N_APPRIS], a_tete[VP_BR_N_APPRIS], a_cap;
    double a_cours[VP_BR_N_APPRIS]; /* maximum de la tranche en cours */
    bool a_has[VP_BR_N_APPRIS];
    bool a_propre;        /* la tranche en cours n'a vu que l'état sain */
    bool has_a_debut;
    ge_epoch a_debut;     /* début de la tranche d'apprentissage en cours */
};

void vp_reglages_brouillage_defaut(vp_reglages_brouillage *r)
{
    if (!r) return;
    *r = (vp_reglages_brouillage){
        .snr_chute_db = 4.0,
        .snr_duree_s = 5.0,
        .pertes_part = 0.34,
        .sats_min = 4,
        .sauts_part = 0.40,
        .sauts_fenetre_s = 10.0,
        .bruit_code_m = 1.0,
        .bruit_phase_m = 0.01,
        .bruit_duree_s = 3.0,
        .bruit_franc = 2.0,
        .bruit_ensemble = 1.0,
        .cp_commun_m = 0.25,
        .cp_duree_s = 30.0,
        .horloge_saut_m = 2.5,
        .residu_code_m = 2.0,
        .residu_duree_s = 20.0,
        .residu_phase_m = 1.0,
        .retour_s = 20.0,
        .gel_max_s = 1800.0,
        .masque_deg = 15.0,
        .appris_fenetre_s = 7200.0,
        .appris_tranche_s = 60.0,
        .appris_tranches_min = 10,
        .multiple = {[VP_BR_A_SNR] = 3.0, [VP_BR_A_SAUTS] = 1.5, [VP_BR_A_BRUIT_CODE] = 3.0, [VP_BR_A_BRUIT_PHASE] = 3.0, [VP_BR_A_COMMUN] = 1.5,
                     [VP_BR_A_HORLOGE] = 3.0, [VP_BR_A_RES_CODE] = 5.0, [VP_BR_A_RES_PHASE] = 3.0},
        /* Les sauts et l'écart commun code − phase varient par bouffées ou lentement : leur niveau est pris en haut de
         * la fenêtre (95e centile, maximum), avec un multiple plus petit. */
        .retard_s = {[VP_BR_A_COMMUN] = 900.0, [VP_BR_A_RES_CODE] = 300.0},
        .rang = {[VP_BR_A_SNR] = 0.5, [VP_BR_A_SAUTS] = 0.95, [VP_BR_A_BRUIT_CODE] = 0.5, [VP_BR_A_BRUIT_PHASE] = 0.5, [VP_BR_A_COMMUN] = 1.0,
                 [VP_BR_A_HORLOGE] = 0.5, [VP_BR_A_RES_CODE] = 0.5, [VP_BR_A_RES_PHASE] = 0.5},
    };
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Médiane (le tableau est trié sur place) ; NAN si vide. */
static double mediane(double *v, size_t n)
{
    if (n == 0) return NAN;
    qsort(v, n, sizeof *v, cmp_double);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

/* Dispersion robuste (1,4826 × médiane des écarts absolus à la médiane) ; le tableau est modifié. */
static double dispersion(double *v, size_t n)
{
    if (n == 0) return NAN;
    double m = mediane(v, n);
    for (size_t i = 0; i < n; i++) v[i] = fabs(v[i] - m);
    return 1.4826 * mediane(v, n);
}

static void pousser(double *anneau, size_t cap, size_t *n, size_t *tete, double x)
{
    anneau[*tete] = x;
    *tete = (*tete + 1) % cap;
    if (*n < cap) (*n)++;
}

static double age(const double *anneau, size_t cap, size_t tete, size_t a) { return anneau[(tete + 2 * cap - 1 - a) % cap]; }

static void vider(cumul *c) { *c = (cumul){0}; }

/* Une ambiguïté a changé (saut de cycle, autre paire de signaux, trou) : les références qui la contiennent
 * (code − phase, résidu de code corrigé de l'ionosphère par la phase) repartent de zéro. */
static void oublier_cp(suivi *s)
{
    s->cp_n = s->cp_tete = s->cp_rn = s->cp_rt = 0;
    vider(&s->cp_c);
    s->res_n = s->res_tete = s->res_rn = s->res_rt = 0;
    vider(&s->res_c);
}

int vp_brouillage_creer(const vp_reglages_brouillage *r, const double pos[3], vp_brouillage **out)
{
    if (!r || !out) return GC_ERR_NULL;
    *out = nullptr;
    const double v[] = {r->snr_chute_db,  r->snr_duree_s,   r->pertes_part,   r->sauts_part,     r->sauts_fenetre_s, r->bruit_code_m,
                        r->bruit_phase_m, r->bruit_duree_s, r->cp_commun_m,   r->cp_duree_s,     r->horloge_saut_m,  r->residu_code_m,
                        r->residu_duree_s, r->residu_phase_m, r->retour_s,    r->gel_max_s,      r->masque_deg,      r->bruit_franc,
                        r->bruit_ensemble};
    for (size_t k = 0; k < sizeof v / sizeof v[0]; k++)
        if (!isfinite(v[k]) || v[k] < 0.0) return GC_ERR_ARG;
    if (!(r->pertes_part > 0.0) || r->pertes_part > 1.0 || !(r->sauts_part > 0.0) || r->sats_min == 0) return GC_ERR_ARG;
    if (pos && !(isfinite(pos[0]) && isfinite(pos[1]) && isfinite(pos[2]))) return GC_ERR_ARG;
    bool apprend = false;
    double retard_max = 0.0;
    for (int j = 0; j < VP_BR_N_APPRIS; j++) {
        if (!isfinite(r->multiple[j]) || r->multiple[j] < 0.0 || !(r->rang[j] >= 0.0) || r->rang[j] > 1.0 || !isfinite(r->retard_s[j]) || r->retard_s[j] < 0.0)
            return GC_ERR_ARG;
        if (r->multiple[j] > 0.0 && r->retard_s[j] > retard_max) retard_max = r->retard_s[j];
        if (r->multiple[j] > 0.0) apprend = true;
    }
    if (apprend && (!isfinite(r->appris_fenetre_s) || !isfinite(r->appris_tranche_s) || !(r->appris_tranche_s >= 1.0) ||
                    !(r->appris_fenetre_s >= r->appris_tranche_s) || r->appris_tranches_min == 0))
        return GC_ERR_ARG;
    vp_brouillage *b = calloc(1, sizeof *b);
    if (!b) return GC_ERR_NOMEM;
    b->r = *r;
    b->a_cap = apprend ? (size_t)((r->appris_fenetre_s + retard_max) / r->appris_tranche_s) : 1;
    if (b->a_cap > NA) b->a_cap = NA;
    size_t besoin = r->appris_tranches_min + (size_t)(retard_max / (r->appris_tranche_s > 0.0 ? r->appris_tranche_s : 1.0)) + 1;
    if (b->a_cap < besoin) {
        if (besoin > NA) {
            free(b);
            return GC_ERR_ARG; /* retard et minimum de tranches trop grands pour la fenêtre gardée */
        }
        b->a_cap = besoin;
    }
    b->a_propre = true;
    if (pos && pos[0] * pos[0] + pos[1] * pos[1] + pos[2] * pos[2] > 1e12) {
        b->has_pos = true;
        memcpy(b->pos, pos, sizeof b->pos);
        b->geo = ge_geodetic_from_ecef(pos);
        double zhd, zwd;
        ge_saastamoinen_zenith(&b->geo, 0.5, &zhd, &zwd);
        b->ztd = zhd + zwd;
    }
    *out = b;
    return GC_OK;
}

void vp_brouillage_liberer(vp_brouillage *b) { free(b); }

static suivi *place(vp_brouillage *b, gc_sat sat, ge_epoch t)
{
    suivi *libre = nullptr;
    for (size_t k = 0; k < NS; k++) {
        suivi *s = &b->s[k];
        if (s->actif && gc_sat_cmp(s->sat, sat) == 0) return s;
        if (s->actif && ge_epoch_diff(t, s->vu) > OUBLI_S) s->actif = false;
        if (!s->actif && !libre) libre = s;
    }
    if (libre) {
        memset(libre, 0, sizeof *libre);
        libre->actif = true;
        libre->sat = sat;
    }
    return libre;
}

/* Les deux premières fréquences (bandes différentes) qui portent code et phase ; rend leur nombre (0, 1 ou 2). */
static size_t frequences(const ge_sat_obs *o, const ge_obs_signal *sg[2], double f[2])
{
    size_t n = 0;
    for (size_t i = 0; i < o->n_signals && n < 2; i++) {
        const ge_obs_signal *x = &o->signals[i];
        if (!x->has_code || !x->has_phase || !isfinite(x->code) || !isfinite(x->phase)) continue;
        if (n == 1 && x->sig.band == sg[0]->sig.band) continue;
        double fr;
        if (gc_frequency(o->sat.sys, x->sig.band, o->has_glo_channel, o->glo_channel, &fr) != GC_OK || !(fr > 0.0)) continue;
        sg[n] = x;
        f[n] = fr;
        n++;
    }
    return n;
}

/* Distance calculée avec cette éphéméride (satellite à l'émission, rotation de la Terre), horloge du satellite et
 * troposphère du modèle retirées ; faux si le satellite est sous le masque. */
static bool distance_avec(const vp_brouillage *b, const ge_ephemeris *e, ge_epoch t, double code_m, double *modele)
{
    ge_epoch te = ge_epoch_add_secs(t, -code_m / GC_C);
    ge_sat_state x = ge_eph_state(e, te);
    te = ge_epoch_add_secs(te, -x.clk);
    x = ge_eph_state(e, te);
    if (!isfinite(x.pos[0]) || !isfinite(x.clk)) return false;
    double d = 0.0;
    for (int z = 0; z < 3; z++) d += (x.pos[z] - b->pos[z]) * (x.pos[z] - b->pos[z]);
    d = sqrt(d);
    /* Rotation de la Terre pendant le trajet. */
    double th = GE_OMEGA_E * d / GC_C, tourne[3] = {x.pos[0] + th * x.pos[1], x.pos[1] - th * x.pos[0], x.pos[2]};
    d = 0.0;
    for (int z = 0; z < 3; z++) d += (tourne[z] - b->pos[z]) * (tourne[z] - b->pos[z]);
    d = sqrt(d);
    double az, el;
    ge_azimuth_elevation(&b->geo, b->pos, tourne, &az, &el);
    if (!isfinite(el) || el < b->r.masque_deg * (3.14159265358979323846 / 180.0)) return false;
    double se = sin(el);
    *modele = d - GC_C * x.clk + b->ztd * 1.001 / sqrt(0.002001 + se * se);
    return isfinite(*modele);
}

/* La même, avec l'éphéméride en service ; faux si le satellite n'en a pas de saine. */
static bool distance_modele(const vp_brouillage *b, const ge_nav_store *nav, gc_sat sat, ge_epoch t, double code_m, double *modele, const ge_ephemeris **eph)
{
    const ge_ephemeris *e = ge_nav_store_select(nav, sat, ge_epoch_add_secs(t, -code_m / GC_C));
    if (!e || !ge_eph_healthy(e)) return false;
    *eph = e;
    return distance_avec(b, e, t, code_m, modele);
}

int vp_brouillage_epoque(vp_brouillage *b, ge_epoch t, const ge_epoch_obs *obs, const ge_nav_store *nav, vp_br_sortie *out)
{
    if (!b || !out) return GC_ERR_NULL;
    double dt = b->has_t ? ge_epoch_diff(t, b->t) : 0.0;
    if (b->has_t && !(dt > 0.0)) return GC_ERR_ARG;
    const vp_reglages_brouillage *r = &b->r;
    bool suite = b->has_t && dt <= TROU_S; /* cette époque se compare à la précédente */
    if (!b->has_t) dt = 1.0;
    bool gele = b->etat != VP_BR_SAIN && b->has_debut && ge_epoch_diff(t, b->debut) < r->gel_max_s;

    *out = (vp_br_sortie){.s_chute_db = NAN, .n_perdus_part = NAN, .n_sauts_part = NAN, .c_bruit_code_m = NAN, .c_bruit_phase_m = NAN,
                          .c_commun_m = NAN, .h_saut_m = NAN, .r_code_m = NAN, .r_phase_m = NAN};

    /* Fin de tranche : les moyennes de la tranche entrent dans les références (sauf gel) et dans les récents. */
    bool fin_tranche = false;
    if (!b->has_tranche) {
        b->tranche = t;
        b->has_tranche = true;
    } else if (ge_epoch_diff(t, b->tranche) >= PAS_REF_S) {
        fin_tranche = true;
        b->tranche = t;
    }
    if (fin_tranche) {
        for (size_t k = 0; k < NS; k++) {
            suivi *s = &b->s[k];
            if (!s->actif) continue;
            for (int q = 0; q < 2; q++) {
                if (s->cnr_c[q].n > 0 && !gele) pousser(s->cnr_ref[q], NH, &s->cnr_n[q], &s->cnr_tete[q], s->cnr_c[q].somme / (double)s->cnr_c[q].n);
                vider(&s->cnr_c[q]);
            }
            if (s->cp_c.n > 0) {
                double m = s->cp_c.somme / (double)s->cp_c.n;
                pousser(s->cp_rec, NREC, &s->cp_rn, &s->cp_rt, m);
                if (!gele) pousser(s->cp_ref, NCP, &s->cp_n, &s->cp_tete, m);
            }
            vider(&s->cp_c);
            if (s->res_c.n > 0) {
                double m = s->res_c.somme / (double)s->res_c.n;
                pousser(s->res_rec, NREC, &s->res_rn, &s->res_rt, m);
                if (!gele) pousser(s->res_ref, NH, &s->res_n, &s->res_tete, m);
            } else {
                s->res_rn = s->res_rt = 0; /* plus de résidu (satellite sous le masque, ou absent) */
            }
            vider(&s->res_c);
        }
        if (b->nb_c.n > 0 && !gele) pousser(b->nb_ref, NH, &b->nb_n, &b->nb_tete, b->nb_c.somme / (double)b->nb_c.n);
        vider(&b->nb_c);
    }

    /* Mesures de l'époque. */
    double dpl[NS], dgf[NS], dd[NS], ddc[NS], chutes[2 * NS], cps[NS], z[NS];
    suivi *dd_de[NS], *z_de[NS], *dl_de[NS];
    double dh[NS], dl_v[NS], dc_v[NS];
    bool dl_suit[NS]; /* la variation précédente existe et se compare (pas de saut de cycle, même pas de temps) */
    size_t n_dh = 0, n_dl = 0;
    bool regulier = suite && b->has_dt && fabs(dt - b->dt_prec) < 1e-3;
    size_t n_dpl = 0, n_dgf = 0, n_dd = 0, n_chutes = 0, n_cps = 0, n_z = 0, n_sats = 0, n_sig = 0, perdus = 0;
    bool present[NS] = {false};
    size_t n_obs = obs ? obs->n_sats : 0;
    for (size_t i = 0; i < n_obs; i++) {
        const ge_sat_obs *o = &obs->sats[i];
        const ge_obs_signal *sg[2];
        double f[2];
        /* Un satellite que le récepteur ne donne que sur une fréquence est suivi lui aussi (signal, pertes, sauts
         * annoncés, bruit du code, écart de phase aux autres, résidu de code) : un retard posé sur lui doit se voir.
         * Seuls l'écart commun code − phase et le saut de cycle vu sans annonce demandent deux fréquences. */
        size_t nf = frequences(o, sg, f);
        if (nf == 0) continue;
        bool deux = nf == 2;
        suivi *s = place(b, o->sat, t);
        if (!s) continue;
        size_t rang = (size_t)(s - b->s);
        /* Un satellite donné deux fois à la même époque : le premier compte, une fois (un par place dans les tableaux). */
        if (present[rang]) continue;
        present[rang] = true;
        n_sats++;
        n_sig += nf;
        double code[2] = {sg[0]->code, deux ? sg[1]->code : 0.0}, ph[2] = {sg[0]->phase * (GC_C / f[0]), deux ? sg[1]->phase * (GC_C / f[1]) : 0.0};
        if (s->has_prec && suite && nf < s->nf) perdus++; /* une fréquence perdue compte comme un signal perdu */
        bool meme = s->has_prec && suite && s->nf == nf && s->bande[0] == sg[0]->sig.band && (!deux || s->bande[1] == sg[1]->sig.band);
        bool saut = false;
        if (meme) {
            for (size_t q = 0; q < nf; q++)
                if (sg[q]->slip || (sg[q]->has_lock && s->has_lock[q] && sg[q]->lock_ms < s->lock_ms[q])) saut = true;
            double g = deux ? (ph[0] - ph[1]) - (s->phase_m[0] - s->phase_m[1]) : 0.0;
            double dl = ph[0] - s->phase_m[0];
            bool vu = fabs(g) > SAUT_GF_M;
            if (!saut && !vu) {
                dpl[n_dpl++] = (code[0] - ph[0]) - (s->code[0] - s->phase_m[0]);
                if (deux) dgf[n_dgf++] = g;
            }
            /* Un saut annoncé, ou vu sur la combinaison sans géométrie, est un saut de cycle : il compte dans les sauts
             * (N), pas dans l'écart de phase d'un satellite aux autres (R), réservé à ce qui déplace code et phase
             * ensemble. */
            dl_de[n_dl] = s;
            dl_v[n_dl] = dl;
            dc_v[n_dl] = code[0] - s->code[0];
            dl_suit[n_dl++] = s->has_dl && !saut && !vu && regulier;
            if (saut || vu) {
                s->saut = t;
                s->has_saut = true;
                oublier_cp(s);
            }
            /* La variation de cette époque contient le saut : elle ne servira pas de référence à la suivante. */
            s->has_dl = !(saut || vu);
        } else {
            /* Pas de continuité avec l'époque précédente (satellite nouveau ou revenu après une absence, autre paire
             * de signaux, trou dans les époques) : rien ne dit que l'ambiguïté est restée la même, les références
             * qui la contiennent repartent de zéro. */
            s->has_dl = false;
            oublier_cp(s);
        }
        /* Rapport signal/bruit. */
        for (size_t q = 0; q < nf; q++) {
            if (!sg[q]->has_cnr || !isfinite(sg[q]->cnr)) continue;
            if (s->cnr_n[q] >= REF_MIN) {
                double tmp[NH];
                memcpy(tmp, s->cnr_ref[q], s->cnr_n[q] * sizeof(double));
                chutes[n_chutes++] = sg[q]->cnr - mediane(tmp, s->cnr_n[q]);
            }
            s->cnr_c[q].somme += sg[q]->cnr;
            s->cnr_c[q].n++;
        }
        /* Code − phase sans ionosphère ni géométrie : code en voie étroite moins phase en voie large (combinaison
         * de Melbourne-Wübbena). Le code y est quatre fois moins bruité que dans le code sans ionosphère. */
        if (deux) {
            s->cp_c.somme += (f[0] * code[0] + f[1] * code[1]) / (f[0] + f[1]) - (f[0] * ph[0] - f[1] * ph[1]) / (f[0] - f[1]);
            s->cp_c.n++;
        }
        if (deux && s->cp_rn >= 3 && s->cp_n >= CP_AGE_MIN + CP_REF_MIN) {
            double rec = 0.0, ref = 0.0;
            size_t rn = s->cp_rn < CP_REC ? s->cp_rn : CP_REC;
            for (size_t k = 0; k < rn; k++) rec += age(s->cp_rec, NREC, s->cp_rt, k);
            for (size_t k = CP_AGE_MIN; k < s->cp_n; k++) ref += age(s->cp_ref, NCP, s->cp_tete, k);
            cps[n_cps++] = rec / (double)rn - ref / (double)(s->cp_n - CP_AGE_MIN);
        }
        /* Résidu de code : la part commune (horloge) est retirée plus bas, par constellation. */
        double modele;
        const ge_ephemeris *eph = nullptr;
        bool a_modele = b->has_pos && nav && distance_modele(b, nav, o->sat, t, code[0], &modele, &eph);
        if (a_modele && s->has_eph && !ge_eph_eq(eph, &s->eph)) {
            /* Autre éphéméride : la distance calculée fait une marche. Elle est mesurée (les deux éphémérides à la
             * même époque) et retirée : les références du satellite restent valables, et un retard posé au même
             * instant reste visible. Si l'ancienne ne se calcule plus, les références repartent. */
            double ancien;
            if (distance_avec(b, &s->eph, t, code[0], &ancien) && fabs(modele - ancien) < EPH_MARCHE_MAX_M) {
                s->eph_decal += modele - ancien;
            } else {
                s->has_pm = false;
                s->eph_decal = 0.0;
                s->res_n = s->res_tete = s->res_rn = s->res_rt = 0;
                vider(&s->res_c);
            }
        }
        if (a_modele) {
            modele -= s->eph_decal;
            /* Variation de l'horloge du récepteur vue par ce satellite : phase moins distance calculée. */
            if (s->has_pm && meme && !saut) {
                dh[n_dh++] = (ph[0] - modele) - s->pm;
            }
            s->pm = ph[0] - modele;
            s->has_pm = true;
            s->eph = *eph;
            s->has_eph = true;
            z_de[n_z] = s;
            /* Code de la première fréquence, son retard ionosphérique retiré par la phase (à une constante
             * près, que la référence absorbe) : le bruit reste celui d'un seul code. Sur une seule fréquence, la
             * demi-somme du code et de la phase : l'ionosphère s'y annule aussi, et un retard posé sur les deux
             * s'y retrouve entier. */
            if (deux) {
                double gamma = f[0] * f[0] / (f[1] * f[1]);
                z[n_z++] = code[0] - modele - (ph[0] - ph[1]) / (gamma - 1.0);
            } else {
                z[n_z++] = 0.5 * (code[0] + ph[0]) - modele;
            }
        }
        if (!a_modele) s->has_pm = false;
        s->has_prec = true;
        s->vu = t;
        s->nf = nf;
        for (size_t q = 0; q < nf; q++) {
            s->bande[q] = sg[q]->sig.band;
            s->f[q] = f[q];
            s->code[q] = code[q];
            s->phase_m[q] = ph[q];
            s->has_lock[q] = sg[q]->has_lock;
            s->lock_ms[q] = sg[q]->lock_ms;
        }
    }
    /* Satellites vus à l'époque précédente et absents de celle-ci. */
    for (size_t k = 0; k < NS; k++) {
        suivi *s = &b->s[k];
        if (!s->actif || present[k]) continue;
        if (s->has_prec && suite) perdus += s->nf;
        s->has_prec = false;
        s->has_dl = false;
    }
    out->n_sats = n_sats;

    /* Saut d'horloge d'une milliseconde entière, que des récepteurs font d'eux-mêmes. Il a deux effets :
     *  - un saut commun de 300 km sur la phase, le code, ou les deux : il se lit sur la variation d'une époque à
     *    l'autre, commune à tous les satellites et sans rapport avec leur vitesse (quelques kilomètres au plus) ;
     *  - l'instant de mesure se déplace d'une milliseconde : chaque satellite bouge de sa vitesse × 1 ms, jusqu'à
     *    près d'un mètre, code et phase ensemble. Vu sur les récepteurs réels (Septentrio, Leica, u-blox) ; certains
     *    fichiers gardent ce déplacement alors que le saut de 300 km en a été retiré.
     * Les deux sont retirés. Le déplacement de l'instant n'est retenu que s'il resserre nettement les satellites
     * entre eux (dispersion de la seconde différence de phase divisée par deux au moins, sauf quand le saut de
     * 300 km le désigne déjà). */
    double ms_p = 0.0, ms_c = 0.0, ms_i = 0.0;
    if (n_dl >= 5) {
        double tmp[NS];
        memcpy(tmp, dl_v, n_dl * sizeof(double));
        ms_p = round(mediane(tmp, n_dl) / MS_M);
        memcpy(tmp, dc_v, n_dl * sizeof(double));
        ms_c = round(mediane(tmp, n_dl) / MS_M);
        for (size_t k = 0; k < n_dl; k++) {
            dl_v[k] -= ms_p * MS_M;
            dc_v[k] -= ms_c * MS_M;
        }
        /* Déplacement de l'instant de mesure : celui que le saut de la phase désigne, ou ± 1 ms sans saut. */
        const double candidats[2] = {ms_p != 0.0 ? ms_p : 1.0, ms_p != 0.0 ? 0.0 : -1.0};
        double essai[NS], sans = 0.0, meilleur = INFINITY;
        size_t m = 0;
        for (size_t k = 0; k < n_dl; k++)
            if (dl_suit[k]) essai[m++] = dl_v[k] - dl_de[k]->dl;
        if (m >= 5) {
            sans = dispersion(essai, m);
            for (int c = 0; c < 2; c++) {
                if (candidats[c] == 0.0) continue;
                m = 0;
                for (size_t k = 0; k < n_dl; k++)
                    if (dl_suit[k]) essai[m++] = dl_v[k] / (1.0 + candidats[c] * 1e-3 / dt) - dl_de[k]->dl;
                double d = dispersion(essai, m);
                if (d < meilleur && (ms_p != 0.0 ? d <= sans : d < 0.5 * sans)) {
                    meilleur = d;
                    ms_i = candidats[c];
                }
            }
        } else if (ms_p != 0.0) {
            ms_i = ms_p; /* trop peu de satellites pour en juger : le cas des récepteurs réels */
        }
        if (ms_i != 0.0)
            for (size_t k = 0; k < n_dl; k++) {
                dl_v[k] /= 1.0 + ms_i * 1e-3 / dt;
                dc_v[k] /= 1.0 + ms_i * 1e-3 / dt;
            }
    }
    if (ms_p != ms_c) /* le code et la phase n'ont pas sauté ensemble : leurs références communes repartent */
        for (size_t k = 0; k < NS; k++)
            if (b->s[k].actif) oublier_cp(&b->s[k]);
    for (size_t k = 0; k < n_dl; k++) {
        suivi *s = dl_de[k];
        if (dl_suit[k]) {
            dd_de[n_dd] = s;
            ddc[n_dd] = dc_v[k] - s->dc;
            dd[n_dd++] = dl_v[k] - s->dl;
        }
        s->dl = dl_v[k];
        s->dc = dc_v[k];
    }
    /* H et R (phase) : part commune de la seconde différence, puis écart de chaque satellite. */
    size_t ecartes = 0;
    if (n_dd >= 5) {
        double tmp[NS];
        memcpy(tmp, dd, n_dd * sizeof(double));
        double h = mediane(tmp, n_dd);
        out->h_saut_m = h;
        /* Part commune de la seconde différence du code (l'horloge, vue par le code). */
        memcpy(tmp, ddc, n_dd * sizeof(double));
        double hc = mediane(tmp, n_dd);
        /* Dispersion des sauts de phase de l'époque. Un retard posé sur quelques satellites laisse les autres en
         * place ; un récepteur dont la position saute les déplace tous, chacun selon sa direction. */
        memcpy(tmp, dd, n_dd * sizeof(double));
        double etalement = dispersion(tmp, n_dd);
        double pire = 0.0;
        for (size_t k = 0; k < n_dd; k++) {
            double ep = dd[k] - h, e = fabs(ep);
            if (e > r->residu_phase_m) {
                /* La phase de ce satellite a sauté par rapport aux autres sans que la combinaison sans géométrie
                 * bouge. Si son code a sauté avec elle (à moitié près), c'est un retard posé sur le satellite :
                 * il compte pour l'indicateur R. Sinon c'est un saut de cycle que le récepteur n'a pas annoncé
                 * (phase réalignée sur les deux fréquences) : il compte dans les sauts. */
                double ec = ddc[k] - hc;
                dd_de[k]->has_dl = false;
                if (fabs(ec - ep) < 0.5 * e) {
                    /* Les références du satellite sont gardées : son résidu de code montre le retard tant qu'il
                     * dure, et l'alarme tient avec lui (si le retard dépasse le seuil du résidu de code). */
                    ecartes++;
                    if (e > pire) pire = e;
                    /* La taille du retard est notée s'il se détache nettement des autres satellites : elle dit ce
                     * que le code doit montrer tant qu'il dure. Un saut de sens contraire qui l'annule : le retard
                     * est reparti. */
                    suivi *sx = dd_de[k];
                    if (sx->has_retard || e > RETARD_NET * etalement) {
                        double total = (sx->has_retard ? sx->retard_m : 0.0) + ep;
                        sx->has_retard = fabs(total) > r->residu_phase_m;
                        sx->has_retard_vu = false;
                        sx->retard_m = total;
                        sx->retard_saut = t;
                    }
                } else {
                    dd_de[k]->saut = t;
                    dd_de[k]->has_saut = true;
                    oublier_cp(dd_de[k]);
                }
            } else if (e > pire) {
                pire = e;
            }
        }
        out->r_phase_m = pire;
    }
    /* Un saut d'une milliseconde entière est toléré s'il ne laisse rien derrière lui (à 30 m près). */
    out->h_milliseconde = (ms_p != 0.0 || ms_c != 0.0 || ms_i != 0.0) && !(fabs(out->h_saut_m) >= 30.0);
    /* C : bruits. */
    if (n_dpl >= 5) out->c_bruit_code_m = dispersion(dpl, n_dpl);
    if (n_dgf >= 5) out->c_bruit_phase_m = dispersion(dgf, n_dgf);
    /* S. */
    if (n_chutes >= 5) out->s_chute_db = mediane(chutes, n_chutes);
    /* C : écart commun. */
    if (n_cps >= 5) out->c_commun_m = mediane(cps, n_cps);
    /* R (code) : l'horloge du récepteur est suivie par la phase (médiane sur les satellites de la variation de
     * phase moins distance calculée) ; le résidu de code de chaque satellite, lissé, est comparé à sa référence.
     * Sans continuité (moins de quatre satellites suivis), l'horloge repart et les références de résidu aussi. */
    if (n_z > 0) {
        if (n_dh >= 4) {
            double tmp[NS];
            memcpy(tmp, dh, n_dh * sizeof(double));
            b->horloge += mediane(tmp, n_dh);
        } else {
            b->horloge = 0.0;
            for (size_t k = 0; k < NS; k++) {
                suivi *s = &b->s[k];
                s->res_n = s->res_tete = s->res_rn = s->res_rt = 0;
                vider(&s->res_c);
            }
        }
        for (size_t k = 0; k < n_z; k++) {
            z_de[k]->res_c.somme += z[k] - b->horloge;
            z_de[k]->res_c.n++;
        }
        /* Écart de chaque satellite à sa référence ; la part commune à tous (un code qui bouge d'un bloc : c'est
         * l'affaire de l'écart commun code − phase et de l'horloge, pas d'un satellite) est retirée. */
        double ecart[NS];
        suivi *ecart_de[NS];
        size_t n_e = 0;
        for (size_t k = 0; k < n_z; k++) {
            suivi *s = z_de[k];
            if (s->res_rn < 2 || s->res_n < RES_AGE_MIN + REF_MIN) continue;
            /* Médiane des trois dernières tranches de dix secondes : elle bascule dès que deux le font, à l'arrivée
             * d'un retard comme à son départ. */
            double rec[3], tmp[NH];
            size_t rn = s->res_rn < 3 ? s->res_rn : 3, m = 0;
            for (size_t q = 0; q < rn; q++) rec[q] = age(s->res_rec, NREC, s->res_rt, q);
            for (size_t q = RES_AGE_MIN; q < s->res_n; q++) tmp[m++] = age(s->res_ref, NH, s->res_tete, q);
            ecart_de[n_e] = s;
            ecart[n_e++] = mediane(rec, rn) - mediane(tmp, m);
        }
        double commun = 0.0;
        if (n_e >= 5) {
            double tmp[NS];
            memcpy(tmp, ecart, n_e * sizeof(double));
            commun = mediane(tmp, n_e);
        }
        double pire = NAN;
        for (size_t k = 0; k < n_e; k++) {
            suivi *s = ecart_de[k];
            if (s->has_retard && (ecart[k] - commun) * (s->retard_m > 0.0 ? 1.0 : -1.0) > RETARD_TENUE * fabs(s->retard_m)) {
                s->retard_vu = t;
                s->has_retard_vu = true;
            }
            double x = fabs(ecart[k] - commun);
            if (!(x <= pire)) {
                pire = x;
                out->r_code_a_sat = true;
                out->r_code_sat = ecart_de[k]->sat;
            }
        }
        out->r_code_m = pire;
    }
    /* Retards en cours : tenus tant que le résidu de code les montre (ses références sont gelées pendant l'alarme),
     * oubliés sinon. */
    bool retard_tenu = false;
    for (size_t k = 0; k < NS; k++) {
        suivi *s = &b->s[k];
        if (!s->actif || !s->has_retard) continue;
        if (ge_epoch_diff(t, s->retard_saut) < RETARD_ATTENTE_S || (s->has_retard_vu && ge_epoch_diff(t, s->retard_vu) < RETARD_OUBLI_S)) retard_tenu = true;
        else s->has_retard = false;
    }
    /* N : pertes et sauts. */
    double nb_ref = NAN;
    if (b->nb_n >= REF_MIN) {
        double tmp[NH];
        memcpy(tmp, b->nb_ref, b->nb_n * sizeof(double));
        nb_ref = mediane(tmp, b->nb_n);
    }
    if (suite && b->n_prec >= r->sats_min) out->n_perdus_part = (double)perdus / (double)b->n_prec;
    size_t en_saut = 0;
    for (size_t k = 0; k < NS; k++)
        if (b->s[k].actif && b->s[k].has_saut && ge_epoch_diff(t, b->s[k].saut) < r->sauts_fenetre_s) en_saut++;
    if (n_sats >= r->sats_min) out->n_sauts_part = (double)en_saut / (double)n_sats;
    b->nb_c.somme += (double)n_sig;
    b->nb_c.n++;

    /* Seuils en service : le minimum, ou le multiple du niveau propre de la station. */
    const double minimum[VP_BR_N_APPRIS] = {[VP_BR_A_SNR] = r->snr_chute_db,        [VP_BR_A_SAUTS] = r->sauts_part,       [VP_BR_A_BRUIT_CODE] = r->bruit_code_m,
                                            [VP_BR_A_BRUIT_PHASE] = r->bruit_phase_m, [VP_BR_A_COMMUN] = r->cp_commun_m,     [VP_BR_A_HORLOGE] = r->horloge_saut_m,
                                            [VP_BR_A_RES_CODE] = r->residu_code_m,    [VP_BR_A_RES_PHASE] = r->residu_phase_m};
    const double valeur[VP_BR_N_APPRIS] = {[VP_BR_A_SNR] = -out->s_chute_db,          [VP_BR_A_SAUTS] = out->n_sauts_part,   [VP_BR_A_BRUIT_CODE] = out->c_bruit_code_m,
                                           [VP_BR_A_BRUIT_PHASE] = out->c_bruit_phase_m, [VP_BR_A_COMMUN] = fabs(out->c_commun_m), [VP_BR_A_HORLOGE] = fabs(out->h_saut_m),
                                           [VP_BR_A_RES_CODE] = out->r_code_m,        [VP_BR_A_RES_PHASE] = out->r_phase_m};
    bool actif[VP_BR_N_APPRIS];
    for (int j = 0; j < VP_BR_N_APPRIS; j++) {
        out->seuil[j] = minimum[j];
        actif[j] = true;
        if (!(r->multiple[j] > 0.0)) continue;
        if (b->a_n[j] < r->appris_tranches_min) {
            /* Pas encore de niveau propre : pendant ces premières minutes, l'indicateur ne déclenche rien. */
            if (isfinite(valeur[j])) out->apprend = true;
            actif[j] = false;
            continue;
        }
        /* Tranches assez vieilles pour compter (voir `retard_s`). À la mise en route, le retard grandit avec le
         * nombre de tranches apprises : ce sont toujours les plus anciennes qui servent. */
        size_t saute = (size_t)(r->retard_s[j] / r->appris_tranche_s);
        if (saute > b->a_n[j] - r->appris_tranches_min) saute = b->a_n[j] - r->appris_tranches_min;
        size_t m = b->a_n[j] - saute;
        double tmp[NA];
        for (size_t q = 0; q < m; q++) tmp[q] = age(b->a_max[j], b->a_cap, b->a_tete[j], saute + q);
        qsort(tmp, m, sizeof tmp[0], cmp_double);
        double pos = r->rang[j] * (double)(m - 1);
        size_t bas = (size_t)pos;
        double niveau = bas + 1 < m ? tmp[bas] + (pos - (double)bas) * (tmp[bas + 1] - tmp[bas]) : tmp[m - 1];
        double s = r->multiple[j] * niveau;
        if (s > out->seuil[j]) out->seuil[j] = s;
    }
#define AU_DESSUS(j) (actif[j] && valeur[j] > out->seuil[j])
    /* Dépassements de cette époque. */
    bool dessus[VP_BR_N_CAUSES] = {false};
    dessus[VP_BR_SNR] = AU_DESSUS(VP_BR_A_SNR);
    dessus[VP_BR_PERTES] = out->n_perdus_part >= r->pertes_part || (isfinite(nb_ref) && (double)n_sig <= (1.0 - r->pertes_part) * nb_ref) ||
                           (isfinite(nb_ref) && n_sig < r->sats_min && nb_ref >= 2.0 * (double)r->sats_min);
    dessus[VP_BR_SAUTS] = actif[VP_BR_A_SAUTS] && valeur[VP_BR_A_SAUTS] >= out->seuil[VP_BR_A_SAUTS];
    dessus[VP_BR_BRUIT] = AU_DESSUS(VP_BR_A_BRUIT_CODE) || AU_DESSUS(VP_BR_A_BRUIT_PHASE);
    dessus[VP_BR_CODE_PHASE] = AU_DESSUS(VP_BR_A_COMMUN);
    dessus[VP_BR_HORLOGE] = AU_DESSUS(VP_BR_A_HORLOGE);
    bool phase_ecartee = AU_DESSUS(VP_BR_A_RES_PHASE) && ecartes > 0 && 2 * ecartes < n_dd;
#define FRANC(j) (r->bruit_franc > 0.0 && actif[j] && valeur[j] > r->bruit_franc * out->seuil[j])
#define ENSEMBLE(j) (actif[j] && valeur[j] > r->bruit_ensemble * out->seuil[j])
    /* Un brouilleur monte le bruit du code et celui de la phase à la même époque ; un trajet multiple, l'un sans l'autre. */
    bool bruit_franc = FRANC(VP_BR_A_BRUIT_CODE) || FRANC(VP_BR_A_BRUIT_PHASE) ||
                       (r->bruit_ensemble > 0.0 && ENSEMBLE(VP_BR_A_BRUIT_CODE) && ENSEMBLE(VP_BR_A_BRUIT_PHASE));
    dessus[VP_BR_RESIDUS] = AU_DESSUS(VP_BR_A_RES_CODE) || phase_ecartee;
    const double duree[VP_BR_N_CAUSES] = {[VP_BR_SNR] = r->snr_duree_s,         [VP_BR_BRUIT] = r->bruit_duree_s,
                                          [VP_BR_CODE_PHASE] = r->cp_duree_s,   [VP_BR_RESIDUS] = r->residu_duree_s};
    bool un = false;
    vp_br_cause declenche = VP_BR_AUCUNE;
    for (int c = 1; c < VP_BR_N_CAUSES; c++) {
        if (dessus[c]) {
            out->depassements |= 1u << c;
            un = true;
            b->dessus_s[c] += dt;
            /* Un écart de phase d'un satellite (R) et un saut d'horloge n'attendent pas : ils ne durent qu'une époque.
             * Un bruit franc non plus : une rafale fausse la position dès sa première époque. */
            bool immediat = (c == VP_BR_RESIDUS && !AU_DESSUS(VP_BR_A_RES_CODE)) || (c == VP_BR_BRUIT && bruit_franc);
            if (declenche == VP_BR_AUCUNE && (immediat || b->dessus_s[c] >= duree[c])) declenche = (vp_br_cause)c;
        } else {
            b->dessus_s[c] = 0.0;
        }
    }
    if (declenche != VP_BR_AUCUNE) {
        vp_br_etat e = declenche >= VP_BR_CODE_PHASE ? VP_BR_INCOHERENT : VP_BR_DEGRADE;
        if (b->etat == VP_BR_SAIN) {
            b->cause = declenche;
            b->debut = t;
            b->has_debut = true;
        }
        if (e > b->etat) b->etat = e;
    }
    /* L'écart commun code − phase varie lentement : une fois l'alarme donnée pour lui, elle tient tant qu'il n'est pas
     * redescendu nettement sous son seuil (sinon une seule excursion fait dix alarmes). */
    if (b->etat != VP_BR_SAIN && actif[VP_BR_A_COMMUN] && valeur[VP_BR_A_COMMUN] > CP_TENUE * out->seuil[VP_BR_A_COMMUN]) un = true;
    /* Un retard posé sur un satellite aussi : la phase l'a mesuré à son arrivée, le code le montre tant qu'il dure,
     * même sous le seuil du résidu de code de la station. */
    if (b->etat != VP_BR_SAIN && retard_tenu) un = true;
    b->calme_s = un ? 0.0 : b->calme_s + dt;
    if (b->etat != VP_BR_SAIN && b->calme_s >= r->retour_s) {
        b->etat = VP_BR_SAIN;
        b->cause = VP_BR_AUCUNE;
        b->has_debut = false;
    }
    /* Apprentissage du niveau propre de la station : le maximum de chaque indicateur sur une tranche qui n'a vu
     * que l'état sain entre dans la fenêtre. */
    if (!b->has_a_debut) {
        b->a_debut = t;
        b->has_a_debut = true;
    }
    if (b->etat != VP_BR_SAIN && gele) b->a_propre = false; /* au-delà de `gel_max_s`, la station réapprend */
    for (int j = 0; j < VP_BR_N_APPRIS; j++)
        if (isfinite(valeur[j]) && (!b->a_has[j] || valeur[j] > b->a_cours[j])) {
            b->a_cours[j] = valeur[j];
            b->a_has[j] = true;
        }
    if (ge_epoch_diff(t, b->a_debut) + dt >= r->appris_tranche_s) {
        for (int j = 0; j < VP_BR_N_APPRIS; j++) {
            if (b->a_propre && b->a_has[j] && r->multiple[j] > 0.0) pousser(b->a_max[j], b->a_cap, &b->a_n[j], &b->a_tete[j], b->a_cours[j]);
            b->a_has[j] = false;
        }
        b->a_propre = true;
        b->has_a_debut = false;
    }
#undef AU_DESSUS
#undef FRANC
#undef ENSEMBLE
    out->etat = b->etat;
    out->cause = b->cause;
    b->n_prec = n_sig;
    b->has_dt = b->has_t && suite;
    b->dt_prec = dt;
    b->t = t;
    b->has_t = true;
    return GC_OK;
}
