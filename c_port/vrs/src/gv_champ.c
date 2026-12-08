/* Champ d'erreurs du réseau, par satellite : port de crates/gnss-vrs/src/champ.rs. */
#include "gnss_vrs/gv_champ.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "c_port/linalg.h"
#include "gnss_codec/gc_rs.h"
#include "gnss_vrs/gv_geometrie.h"

void gv_resultat_free(gv_resultat *r)
{
    if (!r) return;
    free(r->satellites);
    r->satellites = nullptr;
    r->n_satellites = 0;
}

/* Simple différence dirigée le long d'une arête. */
typedef struct {
    double iono, nondisp, si, sn;
} vd_t;

static bool valeurs_finies(const ge_sat_correction *c)
{
    return isfinite(c->iono_m) && isfinite(c->nondisp_m) && isfinite(c->tropo_model_m);
}

static const ge_link_epoch *lien(const ge_net_epoch *e, size_t index)
{
    for (size_t i = 0; i < e->n_links; i++)
        if (e->links[i].link == index) return &e->links[i];
    return nullptr;
}

static bool sat_eq(gc_sat a, gc_sat b) { return a.sys == b.sys && a.prn == b.prn; }

static bool dirige(const ge_sat_correction *c, int8_t sign, vd_t *v)
{
    double s;
    if (sign == 1)
        s = 1.0;
    else if (sign == -1)
        s = -1.0;
    else
        return false;
    if (!valeurs_finies(c)) return false;
    v->iono = s * c->iono_m;
    v->nondisp = s * (c->nondisp_m + c->tropo_model_m);
    v->si = fabs(c->sigma_iono_m);
    v->sn = fabs(c->sigma_nondisp_m);
    return true;
}

static vd_t ajouter(vd_t a, vd_t b)
{
    return (vd_t){a.iono + b.iono, a.nondisp + b.nondisp, hypot(a.si, b.si), hypot(a.sn, b.sn)};
}

static void fondre(double a, double sa, double b, double sb, double *v, double *s)
{
    double wa = 1.0 / cp_powi(fmax(fabs(sa), 1e-6), 2);
    double wb = 1.0 / cp_powi(fmax(fabs(sb), 1e-6), 2);
    *v = (wa * a + wb * b) / (wa + wb);
    *s = sqrt(1.0 / (wa + wb));
}

static vd_t fusion(vd_t a, vd_t b)
{
    vd_t r;
    fondre(a.iono, a.si, b.iono, b.si, &r.iono, &r.si);
    fondre(a.nondisp, a.sn, b.nondisp, b.sn, &r.nondisp, &r.sn);
    return r;
}

static int cmp_f64(const void *x, const void *y) { return gc_total_cmp(*(const double *)x, *(const double *)y); }

static double mediane(double *v, size_t n)
{
    if (n == 0) return 0.0;
    qsort(v, n, sizeof *v, cmp_f64);
    if (n % 2 == 1) return v[n / 2];
    return 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

typedef struct {
    gc_sat sat;
    vd_t d[3];
} brute_t;

static gv_erreur_sommet en_sommet(size_t station, vd_t v)
{
    return (gv_erreur_sommet){station, v.iono, v.nondisp, v.si, v.sn};
}

int gv_erreurs_triangle(const ge_net_core *core, const ge_net_epoch *epoch, size_t triangle, gv_erreur_triangle **out,
                        size_t *n)
{
    if (!core || !epoch || !out || !n) return GC_ERR_NULL;
    *out = nullptr;
    *n = 0;
    if (triangle >= core->n_triangles) {
        *out = malloc(sizeof **out);
        return *out ? GC_OK : GC_ERR_NOMEM;
    }
    const ge_triangle *tri = &core->triangles[triangle];
    const ge_link_epoch *premiere = lien(epoch, tri->link[0]);
    size_t np = premiere ? premiere->n_corr : 0;
    brute_t *br = malloc((np ? np : 1) * sizeof *br);
    double *tmp = malloc((np ? np : 1) * sizeof *tmp);
    gv_erreur_triangle *res = malloc((np ? np : 1) * sizeof *res);
    if (!br || !tmp || !res) {
        free(br);
        free(tmp);
        free(res);
        return GC_ERR_NOMEM;
    }
    size_t nb = 0;
    for (size_t q = 0; q < np; q++) {
        const ge_sat_correction *s = &premiere->sats[q];
        if (!s->closed) continue;
        /* satellites_communs */
        bool tous = true;
        for (int z = 0; z < 3 && tous; z++) {
            int8_t sg = tri->sign[z];
            const ge_link_epoch *l = lien(epoch, tri->link[z]);
            bool any = false;
            if ((sg == 1 || sg == -1) && l)
                for (size_t k = 0; k < l->n_corr && !any; k++)
                    if (sat_eq(l->sats[k].sat, s->sat) && l->sats[k].closed && valeurs_finies(&l->sats[k])) any = true;
            tous = any;
        }
        if (!tous) continue;
        /* directions */
        bool ok = true;
        for (int z = 0; z < 3 && ok; z++) {
            const ge_link_epoch *l = lien(epoch, tri->link[z]);
            const ge_sat_correction *c = nullptr;
            for (size_t k = 0; l && k < l->n_corr && !c; k++)
                if (sat_eq(l->sats[k].sat, s->sat)) c = &l->sats[k];
            ok = c && dirige(c, tri->sign[z], &br[nb].d[z]);
        }
        if (!ok) continue;
        br[nb].sat = s->sat;
        nb++;
    }
    /* Constante de fermeture par constellation (médiane des sommes). */
    bool has_k[GC_N_CONSTELLATIONS] = {false};
    double k_iono[GC_N_CONSTELLATIONS] = {0}, k_nd[GC_N_CONSTELLATIONS] = {0};
    for (size_t i = 0; i < nb; i++) {
        int sy = br[i].sat.sys;
        if (sy < 0 || sy >= GC_N_CONSTELLATIONS || has_k[sy]) continue;
        size_t m = 0;
        for (size_t j = 0; j < nb; j++)
            if (br[j].sat.sys == br[i].sat.sys) tmp[m++] = br[j].d[0].iono + br[j].d[1].iono + br[j].d[2].iono;
        k_iono[sy] = mediane(tmp, m);
        m = 0;
        for (size_t j = 0; j < nb; j++)
            if (br[j].sat.sys == br[i].sat.sys) tmp[m++] = br[j].d[0].nondisp + br[j].d[1].nondisp + br[j].d[2].nondisp;
        k_nd[sy] = mediane(tmp, m);
        has_k[sy] = true;
    }
    for (size_t i = 0; i < nb; i++) {
        int sy = br[i].sat.sys;
        double k0 = 0.0, k1 = 0.0;
        if (sy >= 0 && sy < GC_N_CONSTELLATIONS && has_k[sy]) {
            k0 = k_iono[sy];
            k1 = k_nd[sy];
        }
        const vd_t *d = br[i].d;
        vd_t lg = ajouter(d[0], d[1]);
        lg.iono -= k0;
        lg.nondisp -= k1;
        vd_t neg2 = {-d[2].iono, -d[2].nondisp, d[2].si, d[2].sn};
        vd_t v2 = fusion(lg, neg2);
        vd_t nul = {0.0, 0.0, 0.0, 0.0};
        gv_erreur_triangle *e = &res[i];
        e->sat = br[i].sat;
        e->sommets[0] = en_sommet(tri->stations[0], nul);
        e->sommets[1] = en_sommet(tri->stations[1], d[0]);
        e->sommets[2] = en_sommet(tri->stations[2], v2);
        e->fermeture_iono_m = d[0].iono + d[1].iono + d[2].iono - k0;
        e->fermeture_nondisp_m = d[0].nondisp + d[1].nondisp + d[2].nondisp - k1;
    }
    /* sort_by_key(sat), stable. */
    for (size_t i = 1; i < nb; i++) {
        gv_erreur_triangle x = res[i];
        size_t j = i;
        while (j > 0 && gc_sat_cmp(res[j - 1].sat, x.sat) > 0) {
            res[j] = res[j - 1];
            j--;
        }
        res[j] = x;
    }
    free(br);
    free(tmp);
    *out = res;
    *n = nb;
    return GC_OK;
}

static double dist2(const double *a, const double *b)
{
    double de = a[0] - b[0], dn = a[1] - b[1];
    return de * de + dn * dn;
}

static void vide(gv_resultat *r, gv_methode m)
{
    memset(r, 0, sizeof *r);
    r->methode = m;
}

typedef struct {
    bool ok;
    size_t index;
    double poids[3];
    bool interieur;
} choix_t;

static choix_t choisir_triangle(const ge_net_core *core, const double *coords, size_t nc, const double p[2])
{
    choix_t dedans = {0}, dehors = {0};
    double s_dedans = 0.0, s_dehors = 0.0;
    for (size_t index = 0; index < core->n_triangles; index++) {
        const size_t *s = core->triangles[index].stations;
        if (s[0] >= nc || s[1] >= nc || s[2] >= nc) continue;
        double w[3];
        if (gv_poids_barycentriques(&coords[2 * s[0]], &coords[2 * s[1]], &coords[2 * s[2]], p, w) != GC_OK) continue;
        double score = DBL_MAX;
        for (int z = 0; z < 3; z++) score = fmin(score, w[z]);
        choix_t c = {true, index, {w[0], w[1], w[2]}, gv_dans_le_triangle(w)};
        choix_t *g = c.interieur ? &dedans : &dehors;
        double *gs = c.interieur ? &s_dedans : &s_dehors;
        if (g->ok && score <= *gs) continue;
        *g = c;
        *gs = score;
    }
    return dedans.ok ? dedans : dehors;
}

static int lineaire(const ge_net_core *core, const ge_net_epoch *epoch, const double *coords, const double p[2], choix_t ch,
                    gv_resultat *out)
{
    vide(out, GV_LINEAIRE);
    if (!ch.ok) return GC_OK;
    const size_t *stations = core->triangles[ch.index].stations;
    size_t k = 0;
    double meilleur = DBL_MAX;
    for (int i = 0; i < 3; i++) {
        double d = dist2(&coords[2 * stations[i]], p);
        if (d < meilleur) {
            meilleur = d;
            k = (size_t)i;
        }
    }
    gv_erreur_triangle *et;
    size_t ne;
    int rc = gv_erreurs_triangle(core, epoch, ch.index, &et, &ne);
    if (rc != GC_OK) return rc;
    gv_erreur_point *sats = malloc((ne ? ne : 1) * sizeof *sats);
    if (!sats) {
        free(et);
        return GC_ERR_NOMEM;
    }
    size_t ns = 0;
    for (size_t q = 0; q < ne; q++) {
        const gv_erreur_triangle *e = &et[q];
        gv_erreur_sommet base = e->sommets[k];
        double iono = 0.0, nondisp = 0.0, vi = 0.0, vn = 0.0;
        for (size_t i = 0; i < 3; i++) {
            double w = ch.poids[i];
            double di = e->sommets[i].iono_m - base.iono_m;
            double dn = e->sommets[i].nondisp_m - base.nondisp_m;
            iono += w * di;
            nondisp += w * dn;
            double si = 0.0, sn = 0.0;
            if (i != k) {
                si = hypot(e->sommets[i].sigma_iono_m, base.sigma_iono_m);
                sn = hypot(e->sommets[i].sigma_nondisp_m, base.sigma_nondisp_m);
            }
            vi += w * w * si * si;
            vn += w * w * sn * sn;
        }
        if (isfinite(iono) && isfinite(nondisp)) sats[ns++] = (gv_erreur_point){e->sat, iono, nondisp, sqrt(vi), sqrt(vn)};
    }
    free(et);
    /* Déjà trié par satellite (erreurs_triangle). */
    out->has_ancrage = true;
    out->ancrage = stations[k];
    out->has_triangle = true;
    out->triangle = ch.index;
    memcpy(out->poids, ch.poids, sizeof out->poids);
    out->interieur = ch.interieur;
    out->satellites = sats;
    out->n_satellites = ns;
    return GC_OK;
}

typedef struct {
    gc_sat sat;
    size_t ordre;
    double m_iono[4], m_nd[4];
} mesure_t;

static int mesure_cmp(const void *x, const void *y)
{
    const mesure_t *a = x, *b = y;
    int c = gc_sat_cmp(a->sat, b->sat);
    if (c) return c;
    return a->ordre < b->ordre ? -1 : a->ordre > b->ordre;
}

static int surface(const ge_net_core *core, const ge_net_epoch *epoch, const double *coords, size_t nc, const double p[2],
                   choix_t ch, gv_resultat *out)
{
    vide(out, GV_MOINDRES_CARRES);
    bool has = false;
    size_t ancrage = 0;
    double best = 0.0;
    for (size_t i = 0; i < nc; i++) {
        double d = dist2(&coords[2 * i], p);
        if (!isfinite(d)) continue;
        if (has && d >= best) continue;
        has = true;
        ancrage = i;
        best = d;
    }
    if (!has) return GC_OK;
    const double *ancre = &coords[2 * ancrage];
    ge_base_corrections *bc;
    size_t nbc;
    int rc = ge_net_core_corrections_from(core, ancrage, epoch, true, &bc, &nbc);
    if (rc != GC_OK) return rc;
    size_t total = 0;
    for (size_t i = 0; i < nbc; i++) total += bc[i].n_sats;
    mesure_t *m = malloc((total ? total : 1) * sizeof *m);
    gv_erreur_point *sats = malloc((total ? total : 1) * sizeof *sats);
    double (*vi)[4] = malloc((total ? total : 1) * sizeof *vi);
    double (*vn)[4] = malloc((total ? total : 1) * sizeof *vn);
    if (!m || !sats || !vi || !vn) {
        free(m);
        free(sats);
        free(vi);
        free(vn);
        ge_base_corrections_free(bc, nbc);
        return GC_ERR_NOMEM;
    }
    size_t nm = 0;
    for (size_t i = 0; i < nbc; i++) {
        if (bc[i].station >= nc) continue;
        double est = coords[2 * bc[i].station], nord = coords[2 * bc[i].station + 1];
        for (size_t k = 0; k < bc[i].n_sats; k++) {
            const ge_sat_correction *s = &bc[i].sats[k];
            double nondisp = s->nondisp_m + s->tropo_model_m;
            if (!s->closed || !isfinite(s->iono_m) || !isfinite(nondisp)) continue;
            m[nm] = (mesure_t){s->sat, nm, {est, nord, s->iono_m, s->sigma_iono_m}, {est, nord, nondisp, s->sigma_nondisp_m}};
            nm++;
        }
    }
    ge_base_corrections_free(bc, nbc);
    qsort(m, nm, sizeof *m, mesure_cmp);
    size_t ns = 0;
    for (size_t a = 0; a < nm;) {
        size_t b = a;
        while (b < nm && gc_sat_cmp(m[b].sat, m[a].sat) == 0) b++;
        if (b - a >= 2) {
            for (size_t q = a; q < b; q++) {
                memcpy(vi[q - a], m[q].m_iono, sizeof vi[0]);
                memcpy(vn[q - a], m[q].m_nd, sizeof vn[0]);
            }
            gv_ajustement ai, an;
            if (gv_surface_ancree(ancre, (const double (*)[4])vi, b - a, &ai) == GC_OK &&
                gv_surface_ancree(ancre, (const double (*)[4])vn, b - a, &an) == GC_OK) {
                gv_erreur_point e = {.sat = m[a].sat};
                gv_ajustement_predire(&ai, p[0] - ancre[0], p[1] - ancre[1], &e.iono_m, &e.sigma_iono_m);
                gv_ajustement_predire(&an, p[0] - ancre[0], p[1] - ancre[1], &e.nondisp_m, &e.sigma_nondisp_m);
                if (isfinite(e.iono_m) && isfinite(e.nondisp_m)) sats[ns++] = e;
            }
        }
        a = b;
    }
    free(m);
    free(vi);
    free(vn);
    out->has_ancrage = true;
    out->ancrage = ancrage;
    if (ch.ok) {
        out->has_triangle = true;
        out->triangle = ch.index;
        memcpy(out->poids, ch.poids, sizeof out->poids);
        out->interieur = ch.interieur;
    }
    out->satellites = sats;
    out->n_satellites = ns;
    return GC_OK;
}

int gv_interpoler(const ge_net_core *core, const ge_net_epoch *epoch, double est_m, double nord_m, const double *coords,
                  size_t n_coords, gv_methode methode, gv_resultat *out)
{
    if (!core || !epoch || !out || (!coords && n_coords)) return GC_ERR_NULL;
    vide(out, methode);
    if (n_coords != core->n_stations || !isfinite(est_m) || !isfinite(nord_m)) return GC_OK;
    for (size_t i = 0; i < 2 * n_coords; i++)
        if (!isfinite(coords[i])) return GC_OK;
    double p[2] = {est_m, nord_m};
    choix_t ch = choisir_triangle(core, coords, n_coords, p);
    if (methode == GV_LINEAIRE) return lineaire(core, epoch, coords, p, ch, out);
    return surface(core, epoch, coords, n_coords, p, ch, out);
}
