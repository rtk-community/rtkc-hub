/* VBS+ : veille de la hauteur des bases par le mode commun du réseau (voir vp_hauteur.h). */
#include "vbs_plus/vp_hauteur.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

#define PI 3.14159265358979323846
#define N_SYS 8  /* constellations distinctes d'une liaison */
#define N_INC (N_SYS + 2)

typedef struct {
    bool has_lisse, etablie, ecartee, vient, lue;
    double lisse, t_lisse;
    bool depasse;
    double t_depasse;
    vp_hauteur_base etat;
} base_t;

/* Référence d'une liaison : le niveau de sa hauteur apparente (écart troposphérique tenu, hauteurs
 * d'antenne), posé sur ses premières minutes puis suivi très lentement. Seul l'écart à ce niveau compte. */
typedef struct {
    bool has_ref, vue;
    double ref, somme, t_debut, t_vu;
    size_t n;
} lien_t;

struct vp_hauteur {
    vp_reglages_hauteur r;
    size_t n;
    FILE *diag;
    base_t *bases;
    lien_t *liens;
    size_t n_liens;
    double *nm, *inv, *rhs, *sol, *tri; /* ajustement du réseau : n × n, n × n, n, n, n */
    bool *vue;
    size_t *liaisons;
};

void vp_reglages_hauteur_defaut(vp_reglages_hauteur *r)
{
    if (!r) return;
    *r = (vp_reglages_hauteur){.masque_deg = 15.0,
                               .sats_min = 8,
                               .tropo_libre = true,
                               .lissage_s = 120.0,
                               .reference_s = 300.0,
                               .memoire_s = 3600.0,
                               .seuil_m = 0.045,
                               .duree_s = 30.0};
}

int vp_hauteur_creer(const vp_reglages_hauteur *r, size_t n_bases, FILE *diag, vp_hauteur **out)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    if (n_bases == 0 || n_bases > 4096) return GC_ERR_ARG;
    vp_hauteur *h = calloc(1, sizeof *h);
    if (!h) return GC_ERR_NOMEM;
    vp_reglages_hauteur_defaut(&h->r);
    if (r) h->r = *r;
    h->n = n_bases;
    h->diag = diag;
    h->bases = calloc(n_bases, sizeof *h->bases);
    h->nm = calloc(n_bases * n_bases, sizeof *h->nm);
    h->inv = calloc(n_bases * n_bases, sizeof *h->inv);
    h->rhs = calloc(n_bases, sizeof *h->rhs);
    h->sol = calloc(n_bases, sizeof *h->sol);
    h->tri = calloc(n_bases, sizeof *h->tri);
    h->vue = calloc(n_bases, sizeof *h->vue);
    h->liaisons = calloc(n_bases, sizeof *h->liaisons);
    if (!h->bases || !h->nm || !h->inv || !h->rhs || !h->sol || !h->tri || !h->vue || !h->liaisons) {
        vp_hauteur_liberer(h);
        return GC_ERR_NOMEM;
    }
    if (diag) fprintf(diag, "t_s,base,lue,brut_m,lisse_m,ecart_m,commun_m,sigma_m,liaisons,ecartee\n");
    *out = h;
    return GC_OK;
}

void vp_hauteur_liberer(vp_hauteur *h)
{
    if (!h) return;
    free(h->bases);
    free(h->liens);
    free(h->nm);
    free(h->inv);
    free(h->rhs);
    free(h->sol);
    free(h->tri);
    free(h->vue);
    free(h->liaisons);
    free(h);
}

bool vp_hauteur_ecartee(const vp_hauteur *h, size_t base) { return h && base < h->n && h->bases[base].ecartee; }
bool vp_hauteur_vient_d_ecarter(const vp_hauteur *h, size_t base) { return h && base < h->n && h->bases[base].vient; }

bool vp_hauteur_etat(const vp_hauteur *h, size_t base, vp_hauteur_base *out)
{
    if (!h || !out || base >= h->n) return false;
    *out = h->bases[base].etat;
    return true;
}

/* Résout a·x = b (ordre m ≤ N_INC) par élimination de Gauss à pivot partiel ; `inv_uu` reçoit le terme
 * diagonal de l'inverse pour l'inconnue `iu`. Faux si le système est mal posé. */
static bool resoudre_liaison(double a[N_INC][N_INC], double *b, size_t m, size_t iu, double *inv_uu)
{
    double c[N_INC][N_INC + 2];
    for (size_t i = 0; i < m; i++) {
        for (size_t j = 0; j < m; j++) c[i][j] = a[i][j];
        c[i][m] = b[i];
        c[i][m + 1] = i == iu ? 1.0 : 0.0;
    }
    double echelle = 0.0;
    for (size_t i = 0; i < m; i++) echelle = fmax(echelle, fabs(a[i][i]));
    if (!(echelle > 0.0)) return false;
    for (size_t k = 0; k < m; k++) {
        size_t piv = k;
        for (size_t i = k + 1; i < m; i++)
            if (fabs(c[i][k]) > fabs(c[piv][k])) piv = i;
        if (!(fabs(c[piv][k]) > 1e-10 * echelle)) return false;
        if (piv != k)
            for (size_t j = 0; j < m + 2; j++) {
                double t = c[k][j];
                c[k][j] = c[piv][j];
                c[piv][j] = t;
            }
        for (size_t i = 0; i < m; i++) {
            if (i == k) continue;
            double f = c[i][k] / c[k][k];
            if (f == 0.0) continue;
            for (size_t j = k; j < m + 2; j++) c[i][j] -= f * c[k][j];
        }
    }
    for (size_t i = 0; i < m; i++) b[i] = c[i][m] / c[i][i];
    *inv_uu = c[iu][m + 1] / c[iu][iu];
    return isfinite(*inv_uu) && *inv_uu > 0.0;
}

/* Hauteur apparente d'une liaison à cette époque : coefficient du sinus de l'élévation dans la part non
 * dispersive, une horloge par constellation et (réglage) l'écart troposphérique en plus. */
static bool hauteur_liaison(const vp_reglages_hauteur *r, const ge_link_epoch *le, double *u, double *var)
{
    gc_constellation sys[N_SYS];
    size_t n_sys = 0, n = 0;
    double masque = r->masque_deg;
    for (size_t i = 0; i < le->n_corr; i++) {
        const ge_sat_correction *s = &le->sats[i];
        if (!(s->el_deg >= masque) || !isfinite(s->nondisp_m)) continue;
        size_t k = 0;
        while (k < n_sys && sys[k] != s->sat.sys) k++;
        if (k == n_sys) {
            if (n_sys == N_SYS) continue;
            sys[n_sys++] = s->sat.sys;
        }
        n++;
    }
    size_t m = n_sys + (r->tropo_libre ? 2u : 1u), iu = m - 1, ia = n_sys;
    if (n < r->sats_min || n < m + 3) return false;
    double a[N_INC][N_INC] = {{0.0}}, b[N_INC] = {0.0};
    for (size_t i = 0; i < le->n_corr; i++) {
        const ge_sat_correction *s = &le->sats[i];
        if (!(s->el_deg >= masque) || !isfinite(s->nondisp_m)) continue;
        size_t k = 0;
        while (k < n_sys && sys[k] != s->sat.sys) k++;
        if (k == n_sys) continue;
        double se = sin(s->el_deg * PI / 180.0), ligne[N_INC] = {0.0};
        ligne[k] = 1.0;
        if (r->tropo_libre) ligne[ia] = 1.0 / se;
        ligne[iu] = se;
        double poids = se * se;
        for (size_t p = 0; p < m; p++) {
            b[p] += poids * ligne[p] * s->nondisp_m;
            for (size_t q = 0; q < m; q++) a[p][q] += poids * ligne[p] * ligne[q];
        }
    }
    double a0[N_INC][N_INC], b0[N_INC];
    memcpy(a0, a, sizeof a);
    memcpy(b0, b, sizeof b);
    double inv_uu = 0.0;
    if (!resoudre_liaison(a, b, m, iu, &inv_uu)) return false;
    /* Variance : résidus pondérés de l'ajustement, avec un plancher d'un millimètre au zénith. */
    double s2 = 0.0;
    for (size_t i = 0; i < le->n_corr; i++) {
        const ge_sat_correction *s = &le->sats[i];
        if (!(s->el_deg >= masque) || !isfinite(s->nondisp_m)) continue;
        size_t k = 0;
        while (k < n_sys && sys[k] != s->sat.sys) k++;
        if (k == n_sys) continue;
        double se = sin(s->el_deg * PI / 180.0);
        double modele = b[k] + (r->tropo_libre ? b[ia] / se : 0.0) + b[iu] * se;
        double res = s->nondisp_m - modele;
        s2 += se * se * res * res;
    }
    s2 = fmax(s2 / (double)(n - m), 1e-6);
    *u = b[iu];
    *var = inv_uu * s2;
    return isfinite(*u) && isfinite(*var);
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : x > y ? 1 : 0;
}

/* Inverse d'une matrice symétrique définie positive (ordre n) par élimination de Gauss-Jordan. */
static bool inverser(double *a, double *inv, size_t n)
{
    for (size_t i = 0; i < n; i++)
        for (size_t j = 0; j < n; j++) inv[i * n + j] = i == j ? 1.0 : 0.0;
    for (size_t k = 0; k < n; k++) {
        size_t piv = k;
        for (size_t i = k + 1; i < n; i++)
            if (fabs(a[i * n + k]) > fabs(a[piv * n + k])) piv = i;
        if (!(fabs(a[piv * n + k]) > 1e-300)) return false;
        if (piv != k)
            for (size_t j = 0; j < n; j++) {
                double t = a[k * n + j];
                a[k * n + j] = a[piv * n + j];
                a[piv * n + j] = t;
                t = inv[k * n + j];
                inv[k * n + j] = inv[piv * n + j];
                inv[piv * n + j] = t;
            }
        double d = a[k * n + k];
        for (size_t j = 0; j < n; j++) {
            a[k * n + j] /= d;
            inv[k * n + j] /= d;
        }
        for (size_t i = 0; i < n; i++) {
            if (i == k) continue;
            double f = a[i * n + k];
            if (f == 0.0) continue;
            for (size_t j = 0; j < n; j++) {
                a[i * n + j] -= f * a[k * n + j];
                inv[i * n + j] -= f * inv[k * n + j];
            }
        }
    }
    return true;
}

int vp_hauteur_epoque(vp_hauteur *h, const ge_net_core *core, const ge_net_epoch *ep, double t_s)
{
    if (!h || !core || !ep) return GC_ERR_NULL;
    size_t n = h->n;
    const vp_reglages_hauteur *r = &h->r;
    memset(h->nm, 0, n * n * sizeof *h->nm);
    memset(h->rhs, 0, n * sizeof *h->rhs);
    for (size_t i = 0; i < n; i++) {
        h->vue[i] = false;
        h->liaisons[i] = 0;
        h->bases[i].vient = false;
        h->bases[i].lue = false;
    }
    if (core->n_links > h->n_liens) {
        lien_t *p = realloc(h->liens, core->n_links * sizeof *p);
        if (!p) return GC_ERR_NOMEM;
        memset(p + h->n_liens, 0, (core->n_links - h->n_liens) * sizeof *p);
        h->liens = p;
        h->n_liens = core->n_links;
    }
    /* 1. Hauteur apparente de chaque liaison fixée ; son écart à sa référence entre dans l'ajustement
     * du réseau. Une liaison sans référence posée ne compte pas encore. */
    double poids_max = 0.0;
    for (size_t q = 0; q < ep->n_links; q++) {
        const ge_link_epoch *le = &ep->links[q];
        if (le->link >= core->n_links) continue;
        size_t a = core->links[le->link].a, b = core->links[le->link].b;
        if (a >= n || b >= n || a == b) continue;
        double u, var;
        if (!hauteur_liaison(r, le, &u, &var)) continue;
        lien_t *l = &h->liens[le->link];
        if (l->vue && t_s - l->t_vu > 10.0 * fmax(r->lissage_s, 60.0)) *l = (lien_t){0}; /* trop longtemps sans lecture : on repart */
        double dt = l->vue ? t_s - l->t_vu : 0.0;
        l->vue = true;
        l->t_vu = t_s;
        if (!l->has_ref) {
            if (l->n == 0) l->t_debut = t_s;
            l->somme += u;
            l->n++;
            if (t_s - l->t_debut < r->reference_s) continue;
            l->ref = l->somme / (double)l->n;
            l->has_ref = true;
        } else if (r->memoire_s > 0.0 && dt > 0.0 && !h->bases[a].ecartee && !h->bases[b].ecartee) {
            l->ref += (1.0 - exp(-dt / r->memoire_s)) * (u - l->ref);
        }
        double du = u - l->ref;
        double w = 1.0 / fmax(var, 1e-8);
        h->nm[a * n + a] += w;
        h->nm[b * n + b] += w;
        h->nm[a * n + b] -= w;
        h->nm[b * n + a] -= w;
        h->rhs[b] += w * du;
        h->rhs[a] -= w * du;
        h->vue[a] = h->vue[b] = true;
        h->liaisons[a]++;
        h->liaisons[b]++;
        poids_max = fmax(poids_max, w);
    }
    /* 2. Ajustement : écarts des bases à une constante près (somme nulle). Les bases sans liaison lue
     * sont tenues à zéro et ne comptent pas. */
    size_t lues = 0;
    for (size_t i = 0; i < n; i++) {
        if (h->vue[i]) {
            lues++;
            for (size_t j = 0; j < n; j++)
                if (h->vue[j]) h->nm[i * n + j] += poids_max;
            h->nm[i * n + i] += 1e-9 * poids_max;
        } else {
            h->nm[i * n + i] = 1.0;
        }
    }
    bool ok = lues >= 3 && inverser(h->nm, h->inv, n);
    if (ok)
        for (size_t i = 0; i < n; i++) {
            double x = 0.0;
            for (size_t j = 0; j < n; j++) x += h->inv[i * n + j] * h->rhs[j];
            h->sol[i] = x;
        }
    /* 3. Mode commun retiré : chaque base contre la médiane des autres bases en service. */
    for (size_t i = 0; i < n; i++) {
        base_t *b = &h->bases[i];
        b->etat = (vp_hauteur_base){.etablie = b->etablie, .ecartee = b->ecartee, .lisse_m = b->lisse, .ecart_m = b->lisse, .liaisons = h->liaisons[i]};
        if (!ok || !h->vue[i]) continue;
        size_t m = 0;
        for (size_t j = 0; j < n; j++)
            if (j != i && h->vue[j] && !h->bases[j].ecartee) h->tri[m++] = h->sol[j];
        if (m < 2) continue;
        qsort(h->tri, m, sizeof *h->tri, cmp_double);
        double commun = m % 2 ? h->tri[m / 2] : 0.5 * (h->tri[m / 2 - 1] + h->tri[m / 2]);
        double brut = h->sol[i] - commun;
        if (!isfinite(brut)) continue;
        b->lue = true;
        b->etablie = true;
        if (!b->has_lisse || t_s - b->t_lisse > 10.0 * fmax(r->lissage_s, 60.0)) {
            b->lisse = brut;
            b->has_lisse = true;
        } else {
            double alpha = r->lissage_s > 0.0 ? 1.0 - exp(-(t_s - b->t_lisse) / r->lissage_s) : 1.0;
            b->lisse += alpha * (brut - b->lisse);
        }
        b->t_lisse = t_s;
        if (!b->ecartee) {
            if (fabs(b->lisse) > r->seuil_m) {
                if (!b->depasse) {
                    b->depasse = true;
                    b->t_depasse = t_s;
                }
                if (t_s - b->t_depasse >= r->duree_s) {
                    b->ecartee = true;
                    b->vient = true;
                }
            } else {
                b->depasse = false;
            }
        }
        b->etat = (vp_hauteur_base){.lue = true,
                                    .etablie = true,
                                    .ecartee = b->ecartee,
                                    .brut_m = brut,
                                    .lisse_m = b->lisse,
                                    .ecart_m = b->lisse,
                                    .commun_m = commun,
                                    .sigma_m = sqrt(fmax(h->inv[i * n + i], 0.0)),
                                    .liaisons = h->liaisons[i]};
    }
    if (h->diag)
        for (size_t i = 0; i < n; i++) {
            const vp_hauteur_base *e = &h->bases[i].etat;
            fprintf(h->diag, "%.0f,%zu,%d,%.5f,%.5f,%.5f,%.5f,%.5f,%zu,%d\n", t_s, i, e->lue ? 1 : 0, e->brut_m, e->lisse_m, e->ecart_m,
                    e->commun_m, e->sigma_m, e->liaisons, e->ecartee ? 1 : 0);
        }
    return GC_OK;
}
