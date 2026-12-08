/* Hauteur des bases avec une troposphère commune au réseau : voir vp_commune.h. */
#include "vbs_plus/vp_commune.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"

#define PI 3.14159265358979323846
#define N_SYS 8                           /* constellations distinctes d'une liaison */
#define N_INC (3 * VP_COMMUNE_MAX_BASES + 3) /* trois composantes par base, puis les trois termes de troposphère */

struct vp_commune {
    vp_reglages_commune r;
    size_t n;
    double enh[VP_COMMUNE_MAX_BASES][3];
    bool resolue, plan;
    bool lue[VP_COMMUNE_MAX_BASES];
    double x[VP_COMMUNE_MAX_BASES][3], sigma[VP_COMMUNE_MAX_BASES][3]; /* est, nord, hauteur */
    double pente[3];
    size_t mesures;
    double rms;
};

void vp_reglages_commune_defaut(vp_reglages_commune *r)
{
    if (!r) return;
    *r = (vp_reglages_commune){.masque_deg = 15.0, .sats_min = 6, .liaisons_min = 4, .altitude = true, .sans_tropo = false};
}

int vp_commune_creer(const vp_reglages_commune *r, size_t n_bases, const double (*enh_km)[3], vp_commune **out)
{
    if (!out) return GC_ERR_NULL;
    *out = nullptr;
    if (!enh_km) return GC_ERR_NULL;
    if (n_bases == 0 || n_bases > VP_COMMUNE_MAX_BASES) return GC_ERR_ARG;
    for (size_t b = 0; b < n_bases; b++)
        for (int z = 0; z < 3; z++)
            if (!isfinite(enh_km[b][z])) return GC_ERR_ARG;
    vp_commune *c = calloc(1, sizeof *c);
    if (!c) return GC_ERR_NOMEM;
    if (r) c->r = *r;
    else vp_reglages_commune_defaut(&c->r);
    c->n = n_bases;
    memcpy(c->enh, enh_km, n_bases * sizeof c->enh[0]);
    *out = c;
    return GC_OK;
}

void vp_commune_liberer(vp_commune *c) { free(c); }

/* Inverse d'une matrice symétrique définie positive m × m (pivot de Gauss-Jordan, pivot partiel). Faux si elle
 * n'est pas inversible. `a` est détruite. */
static bool inverser(double *a, double *inv, size_t m)
{
    for (size_t i = 0; i < m; i++)
        for (size_t j = 0; j < m; j++) inv[i * m + j] = i == j ? 1.0 : 0.0;
    for (size_t col = 0; col < m; col++) {
        size_t p = col;
        for (size_t i = col + 1; i < m; i++)
            if (fabs(a[i * m + col]) > fabs(a[p * m + col])) p = i;
        if (!(fabs(a[p * m + col]) > 1e-12) || !isfinite(a[p * m + col])) return false;
        if (p != col)
            for (size_t j = 0; j < m; j++) {
                double t = a[p * m + j];
                a[p * m + j] = a[col * m + j];
                a[col * m + j] = t;
                t = inv[p * m + j];
                inv[p * m + j] = inv[col * m + j];
                inv[col * m + j] = t;
            }
        double d = a[col * m + col];
        for (size_t j = 0; j < m; j++) {
            a[col * m + j] /= d;
            inv[col * m + j] /= d;
        }
        for (size_t i = 0; i < m; i++) {
            if (i == col) continue;
            double f = a[i * m + col];
            if (f == 0.0) continue;
            for (size_t j = 0; j < m; j++) {
                a[i * m + j] -= f * a[col * m + j];
                inv[i * m + j] -= f * inv[col * m + j];
            }
        }
    }
    return true;
}

/* Un satellite d'une liaison est-il utilisable ? */
static bool utilisable(const vp_commune *c, const ge_sat_correction *s)
{
    return s->el_deg >= c->r.masque_deg && s->el_deg <= 90.0 && isfinite(s->nondisp_m);
}

int vp_commune_epoque(vp_commune *c, const ge_net_core *core, const ge_net_epoch *ep, vp_commune_azimut azimut, void *ctx)
{
    if (!c || !core || !ep) return GC_ERR_NULL;
    /* Inconnues : 3 par base (est, nord, hauteur ; sans azimut, seule la hauteur est observée), puis la troposphère. */
    size_t n = c->n, nt = c->r.sans_tropo ? 0u : (c->r.altitude ? 3u : 2u), m = 3 * n + nt;
    size_t premier = azimut ? 0u : 2u; /* première composante observée */
    c->resolue = false;
    c->plan = false;
    for (size_t b = 0; b < n; b++) c->lue[b] = false;
    double *nm = calloc(2 * m * m + 2 * m, sizeof *nm);
    if (!nm) return GC_ERR_NOMEM;
    double *inv = nm + m * m, *rhs = inv + m * m, *x = rhs + m, yy = 0.0;
    size_t liaisons = 0, mesures = 0, horloges = 0;
    double azs[64];
    for (size_t q = 0; q < ep->n_links; q++) {
        const ge_link_epoch *le = &ep->links[q];
        if (le->link >= core->n_links || !le->sats) continue;
        size_t a = core->links[le->link].a, b = core->links[le->link].b;
        if (a >= n || b >= n || a == b) continue;
        size_t ns = le->n_corr < 64 ? le->n_corr : 64;
        /* Satellites retenus, par constellation : il en faut deux au moins par constellation (une horloge chacune). */
        gc_constellation sys[N_SYS];
        size_t par_sys[N_SYS] = {0}, n_sys = 0, retenus = 0;
        bool pris[64] = {false};
        for (size_t i = 0; i < ns; i++) {
            const ge_sat_correction *s = &le->sats[i];
            if (!utilisable(c, s)) continue;
            azs[i] = 0.0;
            if (azimut && (!azimut(ctx, b, s->sat, &azs[i]) || !isfinite(azs[i]))) continue;
            size_t k = 0;
            while (k < n_sys && sys[k] != s->sat.sys) k++;
            if (k == n_sys) {
                if (n_sys == N_SYS) continue;
                sys[n_sys++] = s->sat.sys;
            }
            par_sys[k]++;
            pris[i] = true;
        }
        for (size_t k = 0; k < n_sys; k++)
            if (par_sys[k] >= 2) retenus += par_sys[k];
        if (retenus < c->r.sats_min) continue;
        double d[3];
        for (int z = 0; z < 3; z++) d[z] = c->enh[b][z] - c->enh[a][z];
        bool lue = false;
        for (size_t k = 0; k < n_sys; k++) {
            if (par_sys[k] < 2) continue;
            /* Horloge de la liaison et de la constellation éliminée : chaque colonne et la mesure sont centrées sur
             * leur moyenne pondérée. Colonnes qui dépendent du satellite : la direction du satellite (est, nord,
             * hauteur) et 1 / sin e (troposphère). */
            double sw = 0.0, sl[3] = {0.0, 0.0, 0.0}, st = 0.0, sy = 0.0;
            for (size_t i = 0; i < ns; i++) {
                const ge_sat_correction *s = &le->sats[i];
                if (!pris[i] || s->sat.sys != sys[k]) continue;
                double el = s->el_deg * PI / 180.0, se = sin(el), ce = cos(el), w = se * se;
                double los[3] = {ce * sin(azs[i]), ce * cos(azs[i]), se};
                sw += w;
                for (int z = 0; z < 3; z++) sl[z] += w * los[z];
                st += w / se;
                sy += w * s->nondisp_m;
            }
            if (!(sw > 0.0)) continue;
            for (size_t i = 0; i < ns; i++) {
                const ge_sat_correction *s = &le->sats[i];
                if (!pris[i] || s->sat.sys != sys[k]) continue;
                double el = s->el_deg * PI / 180.0, se = sin(el), ce = cos(el), w = se * se;
                double los[3] = {ce * sin(azs[i]), ce * cos(azs[i]), se};
                double ct = 1.0 / se - st / sw, y = s->nondisp_m - sy / sw;
                /* Ligne : la direction centrée, en moins sur la base b et en plus sur la base a (une antenne qui avance
                 * vers le satellite raccourcit la distance : signe vérifié sur une panne injectée dans des mesures
                 * réelles) ; ct · d[z] sur chaque terme de troposphère. */
                size_t idx[6 + 3], nl = 0;
                double val[6 + 3];
                for (size_t z = premier; z < 3; z++) {
                    double cz = los[z] - sl[z] / sw;
                    idx[nl] = 3 * b + z;
                    val[nl++] = -cz;
                    idx[nl] = 3 * a + z;
                    val[nl++] = cz;
                }
                for (size_t z = 0; z < nt; z++) {
                    idx[nl] = 3 * n + z;
                    val[nl++] = ct * d[z];
                }
                for (size_t p = 0; p < nl; p++) {
                    rhs[idx[p]] += w * val[p] * y;
                    for (size_t r2 = 0; r2 < nl; r2++) nm[idx[p] * m + idx[r2]] += w * val[p] * val[r2];
                }
                yy += w * y * y;
                mesures++;
            }
            horloges++;
            lue = true;
        }
        if (lue) {
            c->lue[a] = true;
            c->lue[b] = true;
            liaisons++;
        }
    }
    size_t n_lues = 0;
    for (size_t b = 0; b < n; b++) n_lues += c->lue[b] ? 1u : 0u;
    size_t composantes = 3 - premier, inconnues = n_lues > 0 ? (n_lues - 1) * composantes + nt : nt;
    if (liaisons < c->r.liaisons_min || mesures <= inconnues + horloges) {
        free(nm);
        return GC_OK;
    }
    /* Repère : sur chaque composante, la moyenne des bases lues est nulle (seules les différences se lisent) ; une
     * base sans liaison lue, ou une composante non observée, reste à zéro, hors du système. Un terme de troposphère
     * sans levier (bases alignées, même altitude) est tenu à zéro par une très faible contrainte. */
    double echelle = 0.0;
    for (size_t i = 0; i < 3 * n; i++) echelle = fmax(echelle, nm[i * m + i]);
    if (!(echelle > 0.0)) {
        free(nm);
        return GC_OK;
    }
    for (size_t b = 0; b < n; b++)
        for (size_t z = 0; z < 3; z++) {
            size_t i = 3 * b + z;
            if (!c->lue[b] || z < premier) {
                nm[i * m + i] = echelle;
                continue;
            }
            for (size_t q = 0; q < n; q++)
                if (c->lue[q]) nm[i * m + 3 * q + z] += echelle;
        }
    for (size_t z = 0; z < nt; z++) nm[(3 * n + z) * m + 3 * n + z] += 1e-9 * echelle;
    double *travail = malloc(m * m * sizeof *travail);
    bool ok = travail != nullptr;
    if (ok) {
        memcpy(travail, nm, m * m * sizeof *travail);
        ok = inverser(travail, inv, m);
    }
    free(travail);
    if (!ok) {
        free(nm);
        return GC_OK;
    }
    for (size_t i = 0; i < m; i++) {
        x[i] = 0.0;
        for (size_t j = 0; j < m; j++) x[i] += inv[i * m + j] * rhs[j];
    }
    /* Variance des résidus (plancher d'un millimètre) : yᵀy − xᵀ·second membre, pour la solution des moindres carrés. */
    double xr = 0.0;
    for (size_t i = 0; i < m; i++) xr += x[i] * rhs[i];
    double s2 = fmax((yy - xr) / (double)(mesures - horloges - inconnues), 1e-6);
    /* Des mesures démesurées font déborder yᵀy : sans variance finie, pas de solution (sinon sigma vaudrait NaN). */
    ok = isfinite(s2);
    for (size_t i = 0; i < 3 * n && ok; i++) ok = isfinite(x[i]) && isfinite(inv[i * m + i]);
    if (ok) {
        for (size_t b = 0; b < n; b++)
            for (size_t z = 0; z < 3; z++) {
                c->x[b][z] = x[3 * b + z];
                c->sigma[b][z] = sqrt(fmax(inv[(3 * b + z) * m + 3 * b + z], 0.0) * s2);
            }
        for (size_t z = 0; z < 3; z++) c->pente[z] = z < nt ? x[3 * n + z] : 0.0;
        c->mesures = mesures;
        c->rms = sqrt(fmax(yy - xr, 0.0) / (double)mesures);
        c->resolue = true;
        c->plan = azimut != nullptr;
    }
    free(nm);
    return GC_OK;
}

bool vp_commune_resolue(const vp_commune *c) { return c && c->resolue; }

bool vp_commune_hauteur(const vp_commune *c, size_t base, double *h_m, double *sigma_m)
{
    if (!c || !c->resolue || base >= c->n || !c->lue[base]) return false;
    if (h_m) *h_m = c->x[base][2];
    if (sigma_m) *sigma_m = c->sigma[base][2];
    return true;
}

bool vp_commune_deplacement(const vp_commune *c, size_t base, double enu_m[3], double sigma_m[3])
{
    if (!c || !c->resolue || !c->plan || base >= c->n || !c->lue[base]) return false;
    if (enu_m) memcpy(enu_m, c->x[base], sizeof c->x[base]);
    if (sigma_m) memcpy(sigma_m, c->sigma[base], sizeof c->sigma[base]);
    return true;
}

bool vp_commune_tropo(const vp_commune *c, double pente[3], size_t *mesures, double *rms_m)
{
    if (!c || !c->resolue) return false;
    if (pente) memcpy(pente, c->pente, sizeof c->pente);
    if (mesures) *mesures = c->mesures;
    if (rms_m) *rms_m = c->rms;
    return true;
}
