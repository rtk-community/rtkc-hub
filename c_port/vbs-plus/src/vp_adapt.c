/* Veille à seuils adaptatifs : voir vp_adapt.h. */
#include "vbs_plus/vp_adapt.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

#define MAD_SIGMA 1.4826 /* médiane des écarts absolus -> écart-type, pour une loi normale */

typedef struct {
    double *x[3]; /* anneau de `cap` échantillons par composante (NAN : pas de mesure), commun à toutes les bases par son rang */
    vp_adapt_base etat;
    bool vient, revient;
    double somme[3]; /* époques reçues depuis le dernier échantillon : leur somme et leur nombre */
    size_t n_somme;
    double calme_s; /* base signalée : durée passée sous la marge, sans interruption */
    double niveau_gele[3], sigma_gele[3]; /* base signalée : le niveau et le bruit d'avant, gardés tels quels */
} base;

struct vp_adapt {
    vp_reglages_adapt rg;
    size_t n_bases;
    size_t cap;       /* échantillons gardés : fenêtre plus retard */
    size_t retard;    /* échantillons les plus récents laissés hors de la fenêtre */
    size_t etabli;    /* échantillons qu'il faut dans la fenêtre pour juger */
    size_t tete, n;   /* prochain rang écrit, échantillons écrits (au plus cap) */
    bool has_t;
    double t_dernier; /* instant du dernier échantillon pris */
    double *tri, *ecarts; /* espace de travail : cap valeurs chacun */
    base b[VP_ADAPT_MAX_BASES];
};

void vp_reglages_adapt_defaut(vp_reglages_adapt *r)
{
    if (!r) return;
    /* Réglages gelés de la mission « réel, partie 2 » (docs/reel/protocole-2-D.md), fixés sur l'Alsace du 14 novembre :
     * un échantillon de cinq minutes, fenêtre de six heures arrêtée une heure avant l'instant jugé, jugement après trois
     * heures, marge de six écarts-types, cumul de 600 écarts-types × secondes, retour après trente minutes ; le plan
     * seul (la hauteur a son détecteur, marge de huit : VP_ADAPT_KAPPA_HAUT). */
    *r = (vp_reglages_adapt){.pas_s = 300.0, .fenetre_s = 21600.0, .retard_s = 3600.0, .etabli_s = 7200.0, .plancher_m = 0.002, .kappa = 6.0, .seuil = 600.0, .retour_s = 1800.0,
                             .voisines_min = 3, .plan = true, .haut = false};
}

static int comparer(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* Médiane de n valeurs (n > 0) ; `v` est trié en place. */
static double mediane(double *v, size_t n)
{
    qsort(v, n, sizeof *v, comparer);
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

int vp_adapt_creer(const vp_reglages_adapt *r, size_t n_bases, vp_adapt **out)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    vp_reglages_adapt rg;
    if (r) rg = *r;
    else vp_reglages_adapt_defaut(&rg);
    if (n_bases == 0 || n_bases > VP_ADAPT_MAX_BASES || !(rg.pas_s > 0.0) || !(rg.fenetre_s >= 2.0 * rg.pas_s) || !(rg.retard_s >= 0.0) || !(rg.etabli_s >= 0.0) ||
        rg.etabli_s > rg.fenetre_s || !(rg.plancher_m > 0.0) || !(rg.kappa > 0.0) || !(rg.seuil > 0.0) || !(rg.retour_s >= 0.0) || !isfinite(rg.fenetre_s) || !isfinite(rg.retard_s) ||
        (rg.fenetre_s + rg.retard_s) / rg.pas_s > 1e6)
        return GC_ERR_ARG;
    vp_adapt *a = calloc(1, sizeof *a);
    if (!a) return GC_ERR_NOMEM;
    a->rg = rg;
    a->n_bases = n_bases;
    size_t fenetre = (size_t)(rg.fenetre_s / rg.pas_s);
    a->retard = (size_t)(rg.retard_s / rg.pas_s);
    a->cap = fenetre + a->retard;
    a->etabli = (size_t)ceil(rg.etabli_s / rg.pas_s);
    if (a->etabli < 2) a->etabli = 2;
    if (a->etabli > fenetre) a->etabli = fenetre;
    a->tri = malloc(a->cap * sizeof *a->tri);
    a->ecarts = malloc(a->cap * sizeof *a->ecarts);
    bool ok = a->tri != nullptr && a->ecarts != nullptr;
    for (size_t k = 0; k < n_bases && ok; k++)
        for (int c = 0; c < 3; c++) {
            a->b[k].x[c] = malloc(a->cap * sizeof(double));
            if (!a->b[k].x[c]) ok = false;
            for (size_t i = 0; a->b[k].x[c] && i < a->cap; i++) a->b[k].x[c][i] = NAN;
        }
    if (!ok) {
        vp_adapt_liberer(a);
        return GC_ERR_NOMEM;
    }
    *out = a;
    return GC_OK;
}

void vp_adapt_liberer(vp_adapt *a)
{
    if (!a) return;
    for (size_t k = 0; k < a->n_bases; k++)
        for (int c = 0; c < 3; c++) free(a->b[k].x[c]);
    free(a->tri);
    free(a->ecarts);
    free(a);
}

void vp_adapt_oublier(vp_adapt *a, size_t k)
{
    if (!a || k >= a->n_bases) return;
    base *b = &a->b[k];
    for (int c = 0; c < 3; c++)
        for (size_t i = 0; i < a->cap; i++) b->x[c][i] = NAN;
    b->vient = false;
    b->revient = false;
    b->calme_s = 0.0;
    b->n_somme = 0;
    b->somme[0] = b->somme[1] = b->somme[2] = 0.0;
    memset(&b->etat, 0, sizeof b->etat);
}

/* Fenêtre d'une composante d'une base : les échantillons gardés, moins les `retard` plus récents, moins ceux sans
 * mesure. Rend leur nombre ; s'il y en a, leur niveau (médiane) et leur bruit (écart-type robuste, au moins le
 * plancher). */
static size_t fenetre_de(vp_adapt *a, const base *b, int c, double *niveau, double *sigma)
{
    size_t n = 0;
    if (a->n > a->retard) {
        size_t vieux = a->n - a->retard;                        /* échantillons assez anciens */
        size_t debut = (a->tete + a->cap - a->n) % a->cap;      /* rang du plus ancien */
        for (size_t i = 0; i < vieux; i++) {
            double v = b->x[c][(debut + i) % a->cap];
            if (isfinite(v)) a->tri[n++] = v;
        }
    }
    if (n == 0) return 0;
    memcpy(a->ecarts, a->tri, n * sizeof(double));
    *niveau = mediane(a->tri, n);
    for (size_t i = 0; i < n; i++) a->ecarts[i] = fabs(a->ecarts[i] - *niveau);
    double s = MAD_SIGMA * mediane(a->ecarts, n);
    *sigma = s > a->rg.plancher_m ? s : a->rg.plancher_m;
    return n;
}

/* Écrit un échantillon (NAN : sans mesure) au rang courant de l'anneau de chaque base, puis avance. */
static void pousser(vp_adapt *a, const double (*x)[3], const bool *garde)
{
    for (size_t k = 0; k < a->n_bases; k++)
        for (int c = 0; c < 3; c++) a->b[k].x[c][a->tete] = x && garde[k] ? x[k][c] : NAN;
    a->tete = (a->tete + 1) % a->cap;
    if (a->n < a->cap) a->n++;
}

int vp_adapt_epoque(vp_adapt *a, double t_s, const double (*enu)[3], const bool *lue, size_t *nouvelles)
{
    if (nouvelles) *nouvelles = 0;
    if (!a || !enu || !lue) return GC_ERR_NULL;
    for (size_t k = 0; k < a->n_bases; k++) {
        a->b[k].vient = false;
        a->b[k].revient = false;
    }
    if (!isfinite(t_s)) return GC_OK;
    /* Chaque époque reçue entre dans la moyenne du pas en cours : le bruit d'une époque à l'autre s'y efface. */
    for (size_t k = 0; k < a->n_bases; k++) {
        if (!lue[k] || !isfinite(enu[k][0]) || !isfinite(enu[k][1]) || !isfinite(enu[k][2])) continue;
        for (int c = 0; c < 3; c++) a->b[k].somme[c] += enu[k][c];
        a->b[k].n_somme++;
    }
    /* Un échantillon par pas. */
    if (a->has_t && t_s >= a->t_dernier && t_s - a->t_dernier < a->rg.pas_s) return GC_OK;
    if (a->has_t && t_s > a->t_dernier) {
        /* Un trou de mesures : les pas manqués comptent pour des échantillons sans mesure (le retard est un temps). */
        double manques = floor((t_s - a->t_dernier) / a->rg.pas_s) - 1.0;
        for (size_t i = 0; manques >= 1.0 && i < a->cap && (double)i < manques; i++) pousser(a, nullptr, nullptr);
    }
    a->has_t = true;
    a->t_dernier = t_s;

    bool vue[VP_ADAPT_MAX_BASES], garde[VP_ADAPT_MAX_BASES];
    double x[VP_ADAPT_MAX_BASES][3], moy[VP_ADAPT_MAX_BASES][3];
    for (size_t k = 0; k < a->n_bases; k++) {
        base *b = &a->b[k];
        vue[k] = b->n_somme > 0;
        for (int c = 0; c < 3; c++) {
            moy[k][c] = vue[k] ? b->somme[c] / (double)b->n_somme : 0.0;
            b->somme[c] = 0.0;
        }
        b->n_somme = 0;
        if (vue[k] && !(isfinite(moy[k][0]) && isfinite(moy[k][1]) && isfinite(moy[k][2]))) vue[k] = false; /* somme qui déborde */
    }
    for (size_t k = 0; k < a->n_bases; k++) {
        base *b = &a->b[k];
        b->etat.lue = vue[k];
        garde[k] = vue[k] && !b->etat.signalee;
        if (!vue[k]) continue;
        /* Mouvement commun : médiane des autres bases lues et non signalées. */
        double autres[VP_ADAPT_MAX_BASES];
        for (int c = 0; c < 3; c++) {
            size_t na = 0;
            for (size_t q = 0; q < a->n_bases; q++)
                if (q != k && vue[q] && !a->b[q].etat.signalee) autres[na++] = moy[q][c];
            b->etat.commun_m[c] = na >= a->rg.voisines_min && na > 0 ? mediane(autres, na) : 0.0;
            x[k][c] = moy[k][c] - b->etat.commun_m[c];
        }
        double niveau[3], sigma[3];
        if (b->etat.signalee) {
            /* Signalée : elle reste jugée contre son niveau d'avant, qui ne bouge plus (elle ne revient que si elle y
             * revient). */
            memcpy(niveau, b->niveau_gele, sizeof niveau);
            memcpy(sigma, b->sigma_gele, sizeof sigma);
        } else {
            size_t n = SIZE_MAX;
            for (int c = 0; c < 3; c++) {
                size_t nc = fenetre_de(a, b, c, &niveau[c], &sigma[c]);
                if (nc < n) n = nc;
            }
            b->etat.echantillons = n;
            b->etat.etablie = n >= a->etabli;
            if (!b->etat.etablie) continue;
        }
        double r[3];
        for (int c = 0; c < 3; c++) {
            b->etat.sigma_m[c] = sigma[c];
            b->etat.ecart_m[c] = x[k][c] - niveau[c];
            r[c] = b->etat.ecart_m[c] / sigma[c];
        }
        b->etat.r_plan = hypot(r[0], r[1]);
        b->etat.r_haut = fabs(r[2]);
        if (b->etat.signalee) {
            /* Retour : l'écart est resté sous la marge assez longtemps. La fenêtre d'avant reprend là où elle
             * s'était arrêtée (si elle est encore dans l'anneau ; sinon la base se rétablit d'abord). */
            bool calme = (!a->rg.plan || b->etat.r_plan <= a->rg.kappa) && (!a->rg.haut || b->etat.r_haut <= a->rg.kappa);
            b->calme_s = calme ? b->calme_s + a->rg.pas_s : 0.0;
            if (a->rg.retour_s > 0.0 && b->calme_s >= a->rg.retour_s) {
                b->etat.signalee = false;
                b->etat.cause = VP_ADAPT_RIEN;
                b->etat.cumul_plan = 0.0;
                b->etat.cumul_haut = 0.0;
                b->calme_s = 0.0;
                b->revient = true;
                garde[k] = true;
            }
            continue;
        }
        if (a->rg.plan) {
            b->etat.cumul_plan += (b->etat.r_plan - a->rg.kappa) * a->rg.pas_s;
            if (b->etat.cumul_plan < 0.0) b->etat.cumul_plan = 0.0;
        }
        if (a->rg.haut) {
            b->etat.cumul_haut += (b->etat.r_haut - a->rg.kappa) * a->rg.pas_s;
            if (b->etat.cumul_haut < 0.0) b->etat.cumul_haut = 0.0;
        }
        vp_adapt_cause cause = VP_ADAPT_RIEN;
        if (a->rg.plan && b->etat.cumul_plan >= a->rg.seuil) cause = VP_ADAPT_PLAN;
        else if (a->rg.haut && b->etat.cumul_haut >= a->rg.seuil) cause = VP_ADAPT_HAUT;
        if (cause != VP_ADAPT_RIEN) {
            b->etat.signalee = true;
            b->etat.cause = cause;
            b->vient = true;
            garde[k] = false;
            b->calme_s = 0.0;
            memcpy(b->niveau_gele, niveau, sizeof niveau);
            memcpy(b->sigma_gele, sigma, sizeof sigma);
            if (nouvelles) (*nouvelles)++;
        }
    }
    pousser(a, (const double (*)[3])x, garde);
    return GC_OK;
}

bool vp_adapt_etat(const vp_adapt *a, size_t k, vp_adapt_base *out)
{
    if (!a || !out || k >= a->n_bases) return false;
    *out = a->b[k].etat;
    return true;
}

bool vp_adapt_vient_de_signaler(const vp_adapt *a, size_t k)
{
    return a && k < a->n_bases && a->b[k].vient;
}

bool vp_adapt_vient_de_revenir(const vp_adapt *a, size_t k)
{
    return a && k < a->n_bases && a->b[k].revient;
}
