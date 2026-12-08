/* PPP-RTK régional : modèle d'atmosphère d'une époque (voir pr_modele.h). */
#include "ppp_rtk/pr_modele.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_engine/ge_atmo.h"

#define RAYON_KM 6371.0
#define PI 3.14159265358979323846
/* Incertitude ajoutée au retard humide par mètre de hauteur hors de celles des stations. */
#define ZWD_PAR_M 2.0e-5

void pr_reglages_modele_defaut(pr_reglages_modele *r)
{
    if (!r) return;
    *r = (pr_reglages_modele){
        .sigma_iono_m = 0.02 * PR_TECU_L1_M,
        .sigma_pente_iono_m_km = 0.03 * PR_TECU_L1_M,
        .sigma_zwd_m = 0.004,
        .sigma_pente_zwd_m_km = 0.001,
        .portee_zwd_km = 30.0,
        .rayon_residus_km = 5.0,
        .iono_base_m = 0.02 * PR_TECU_L1_M,
        .iono_par_km = 0.003 * PR_TECU_L1_M,
        .zwd_base_m = 0.005,
        .zwd_par_km = 0.0005,
        .iono_hors_par_km = 0.005 * PR_TECU_L1_M,
        .zwd_hors_par_km = 0.001,
        .zwd_station_max_m = 0.01,
        .rejet_sigma = 4.0,
        .rejet_min_m = 0.15 * PR_TECU_L1_M,
        .masque_deg = 10.0,
    };
}

double pr_plan_en(const pr_plan *p, double nord_km, double est_km) { return p->valeur + p->nord * nord_km + p->est * est_km; }

double pr_plan_variance(const pr_plan *p, double n, double e)
{
    const double *c = p->cov;
    return fmax(c[0] + 2.0 * c[1] * n + 2.0 * c[2] * e + c[3] * n * n + 2.0 * c[4] * n * e + c[5] * e * e, 0.0);
}

void pr_plan_local(double lat0, double lon0, double lat, double lon, double *nord_km, double *est_km)
{
    *nord_km = RAYON_KM * (lat - lat0);
    *est_km = RAYON_KM * cos(lat0) * (lon - lon0);
}

/* ---- Petite algèbre -------------------------------------------------------------------------- */

/* Résout a·x = b (ordre n, a en lignes) par élimination de Gauss à pivot partiel ; x dans b. */
static bool resoudre(double *a, double *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        size_t p = i;
        for (size_t k = i + 1; k < n; k++)
            if (fabs(a[k * n + i]) > fabs(a[p * n + i])) p = k;
        if (!(fabs(a[p * n + i]) > 1e-14)) return false;
        if (p != i) {
            for (size_t j = 0; j < n; j++) {
                double t = a[i * n + j];
                a[i * n + j] = a[p * n + j];
                a[p * n + j] = t;
            }
            double t = b[i];
            b[i] = b[p];
            b[p] = t;
        }
        for (size_t k = i + 1; k < n; k++) {
            double f = a[k * n + i] / a[i * n + i];
            if (f == 0.0) continue;
            for (size_t j = i; j < n; j++) a[k * n + j] -= f * a[i * n + j];
            b[k] -= f * b[i];
        }
    }
    for (size_t i = n; i-- > 0;) {
        double s = b[i];
        for (size_t j = i + 1; j < n; j++) s -= a[i * n + j] * b[j];
        b[i] = s / a[i * n + i];
    }
    return true;
}

/* Un point d'un champ : position (km), valeur, poids. */
typedef struct {
    double nord, est, y, w;
} point;

/* Plan pondéré passant au mieux par des points, avec un a priori nul sur les pentes. */
static bool ajuster_plan(const point *pts, size_t n, double sigma_pente, pr_plan *out)
{
    double m[9] = {0.0}, b[3] = {0.0};
    for (size_t k = 0; k < n; k++) {
        double h[3] = {1.0, pts[k].nord, pts[k].est};
        for (int i = 0; i < 3; i++) {
            for (int j = 0; j < 3; j++) m[i * 3 + j] += pts[k].w * h[i] * h[j];
            b[i] += pts[k].w * h[i] * pts[k].y;
        }
    }
    double wp = 1.0 / (sigma_pente * sigma_pente);
    m[4] += wp;
    m[8] += wp;
    double c[3][3];
    for (int k = 0; k < 3; k++) {
        double a[9], e[3] = {0.0, 0.0, 0.0};
        memcpy(a, m, sizeof a);
        e[k] = 1.0;
        if (!resoudre(a, e, 3)) return false;
        for (int i = 0; i < 3; i++) c[i][k] = e[i];
    }
    double x[3];
    for (int i = 0; i < 3; i++) x[i] = c[i][0] * b[0] + c[i][1] * b[1] + c[i][2] * b[2];
    *out = (pr_plan){.valeur = x[0], .nord = x[1], .est = x[2], .cov = {c[0][0], c[0][1], c[0][2], c[1][1], c[1][2], c[2][2]}};
    return true;
}

/* Interpolation en distance inverse de résidus. */
static double interpoler_residus(const point *res, size_t n, double nord, double est, double rayon_km)
{
    double num = 0.0, den = 0.0;
    for (size_t k = 0; k < n; k++) {
        double dn = res[k].nord - nord, de = res[k].est - est;
        double w = 1.0 / (dn * dn + de * de + rayon_km * rayon_km);
        num += w * res[k].y;
        den += w;
    }
    return den > 0.0 ? num / den : 0.0;
}

typedef struct {
    double sigma_pente, rayon_km, portee_km;
} predicteur;

/* Plan plus résidus interpolés : la prédiction de l'ionosphère en un point. */
static bool predire_iono(const point *pts, size_t n, double nord, double est, const predicteur *p, double *v)
{
    pr_plan plan;
    if (!ajuster_plan(pts, n, p->sigma_pente, &plan)) return false;
    point res[PR_MAX_STATIONS];
    for (size_t k = 0; k < n && k < PR_MAX_STATIONS; k++) res[k] = (point){pts[k].nord, pts[k].est, pts[k].y - pr_plan_en(&plan, pts[k].nord, pts[k].est), 1.0};
    *v = pr_plan_en(&plan, nord, est) + interpoler_residus(res, n < PR_MAX_STATIONS ? n : PR_MAX_STATIONS, nord, est, p->rayon_km);
    return true;
}

/* Plan local : les points proches pèsent le plus. La prédiction de la troposphère en un point. */
static bool predire_zwd(const point *pts, size_t n, double nord, double est, const predicteur *p, double *v)
{
    point pond[PR_MAX_STATIONS];
    if (n > PR_MAX_STATIONS) n = PR_MAX_STATIONS;
    for (size_t k = 0; k < n; k++) {
        double dn = pts[k].nord - nord, de = pts[k].est - est;
        pond[k] = pts[k];
        pond[k].w *= exp(-(dn * dn + de * de) / (2.0 * p->portee_km * p->portee_km)) + 1e-6;
    }
    pr_plan plan;
    if (!ajuster_plan(pond, n, p->sigma_pente, &plan)) return false;
    *v = pr_plan_en(&plan, nord, est);
    return true;
}

/* Écart quadratique de fermeture : chaque point est retiré et prédit par les autres. Faux avec moins de
 * quatre points, ou si une prédiction échoue. */
static bool fermeture(const point *pts, size_t n, bool (*predire)(const point *, size_t, double, double, const predicteur *, double *),
                      const predicteur *p, double *out)
{
    if (n < 4 || n > PR_MAX_STATIONS) return false;
    double somme = 0.0;
    point autres[PR_MAX_STATIONS];
    for (size_t i = 0; i < n; i++) {
        size_t m = 0;
        for (size_t j = 0; j < n; j++)
            if (j != i) autres[m++] = pts[j];
        double v;
        if (!predire(autres, m, pts[i].nord, pts[i].est, p, &v)) return false;
        somme += (pts[i].y - v) * (pts[i].y - v);
    }
    *out = sqrt(somme / (double)n);
    return true;
}

/* ---- Enveloppe convexe ------------------------------------------------------------------------ */

typedef struct {
    double x, y;
} pt2;

static int cmp_pt(const void *a, const void *b)
{
    const pt2 *p = a, *q = b;
    return p->x < q->x ? -1 : p->x > q->x ? 1 : p->y < q->y ? -1 : p->y > q->y ? 1 : 0;
}

static double croix(pt2 o, pt2 a, pt2 b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); }

double pr_hors_du_reseau_km(const double *nord_km, const double *est_km, size_t n, double nord, double est)
{
    if (!nord_km || !est_km || n == 0) return INFINITY;
    if (n > PR_MAX_STATIONS) n = PR_MAX_STATIONS;
    pt2 pts[PR_MAX_STATIONS], env[2 * PR_MAX_STATIONS + 2];
    for (size_t i = 0; i < n; i++) pts[i] = (pt2){nord_km[i], est_km[i]};
    qsort(pts, n, sizeof *pts, cmp_pt);
    size_t m = 0;
    for (size_t i = 0; i < n; i++)
        if (m == 0 || cmp_pt(&pts[m - 1], &pts[i]) != 0) pts[m++] = pts[i];
    /* Chaîne monotone d'Andrew, sommets dans le sens direct. */
    size_t k = 0;
    for (size_t i = 0; i < m; i++) {
        while (k >= 2 && croix(env[k - 2], env[k - 1], pts[i]) <= 0.0) k--;
        env[k++] = pts[i];
    }
    size_t bas = k + 1;
    for (size_t i = m; i-- > 1;) {
        while (k >= bas && croix(env[k - 2], env[k - 1], pts[i - 1]) <= 0.0) k--;
        env[k++] = pts[i - 1];
    }
    if (k > 1) k--;
    pt2 p = {nord, est};
    if (k >= 3) {
        bool dedans = true;
        for (size_t i = 0; i < k && dedans; i++)
            if (croix(env[i], env[(i + 1) % k], p) < 0.0) dedans = false;
        if (dedans) return 0.0;
    }
    double d = INFINITY;
    for (size_t i = 0; i < k; i++) {
        pt2 a = env[i], b = env[(i + 1) % k];
        double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy;
        double t = l2 > 0.0 ? fmin(fmax(((p.x - a.x) * dx + (p.y - a.y) * dy) / l2, 0.0), 1.0) : 0.0;
        d = fmin(d, hypot(p.x - a.x - t * dx, p.y - a.y - t * dy));
    }
    return d;
}

/* ---- Ajustement -------------------------------------------------------------------------------- */

typedef struct {
    size_t station;
    gc_sat sat;
    double nord, est, iono, poids;
    bool actif;
} obs_t;

/* Plans de tous les satellites d'une constellation et décalage de chaque station. `sats` (n_sats) : les
 * satellites actifs ; `plans` et `decalages` reçoivent la solution. */
static bool ajuster_constellation(const obs_t *obs, size_t n_obs, const gc_sat *sats, size_t n_sats, size_t n_stations,
                                  const pr_reglages_modele *r, pr_plan *plans, double *decalages)
{
    size_t n = 3 * n_sats + n_stations;
    double *a = calloc(n * n, sizeof *a), *b = calloc(n, sizeof *b);
    bool ok = a && b;
    if (ok) {
        double wp = 1.0 / (r->sigma_pente_iono_m_km * r->sigma_pente_iono_m_km);
        for (size_t k = 0; k < n_sats; k++) {
            a[(3 * k + 1) * n + 3 * k + 1] += wp;
            a[(3 * k + 2) * n + 3 * k + 2] += wp;
        }
        /* Décalages rappelés vers zéro très faiblement : leur part commune se confond avec les plans. */
        for (size_t s = 0; s < n_stations; s++) a[(3 * n_sats + s) * n + 3 * n_sats + s] += 1e-8 / (r->sigma_iono_m * r->sigma_iono_m);
        for (size_t q = 0; q < n_obs; q++) {
            const obs_t *o = &obs[q];
            if (!o->actif) continue;
            size_t k = 0;
            while (k < n_sats && gc_sat_cmp(sats[k], o->sat) != 0) k++;
            if (k == n_sats) continue;
            size_t idx[4] = {3 * k, 3 * k + 1, 3 * k + 2, 3 * n_sats + o->station};
            double h[4] = {1.0, o->nord, o->est, 1.0};
            for (int i = 0; i < 4; i++) {
                for (int j = 0; j < 4; j++) a[idx[i] * n + idx[j]] += o->poids * h[i] * h[j];
                b[idx[i]] += o->poids * h[i] * o->iono;
            }
        }
        ok = resoudre(a, b, n);
    }
    if (ok) {
        for (size_t s = 0; s < n_stations; s++) decalages[s] = b[3 * n_sats + s];
        /* Covariance de chaque plan, décalages des stations tenus pour connus. */
        for (size_t k = 0; k < n_sats && ok; k++) {
            point pts[PR_MAX_STATIONS];
            size_t m = 0;
            for (size_t q = 0; q < n_obs && m < PR_MAX_STATIONS; q++)
                if (obs[q].actif && gc_sat_cmp(obs[q].sat, sats[k]) == 0)
                    pts[m++] = (point){obs[q].nord, obs[q].est, obs[q].iono - decalages[obs[q].station], obs[q].poids};
            ok = ajuster_plan(pts, m, r->sigma_pente_iono_m_km, &plans[k]);
            plans[k].valeur = b[3 * k];
            plans[k].nord = b[3 * k + 1];
            plans[k].est = b[3 * k + 2];
        }
    }
    free(a);
    free(b);
    return ok;
}

static size_t satellites_actifs(const obs_t *obs, size_t n_obs, gc_sat *sats)
{
    size_t n = 0;
    for (size_t q = 0; q < n_obs; q++) {
        if (!obs[q].actif) continue;
        size_t k = 0;
        while (k < n && gc_sat_cmp(sats[k], obs[q].sat) != 0) k++;
        if (k == n && n < PR_MAX_SATS) sats[n++] = obs[q].sat;
    }
    return n;
}

int pr_modele_ajuster(const pr_station *stations, size_t n, const pr_reglages_modele *r, ge_epoch t, pr_corrections *out)
{
    if (!stations || !r || !out) return GC_ERR_NULL;
    if (n == 0) return GC_NONE;
    if (n > PR_MAX_STATIONS) return GC_ERR_ARG;
    memset(out, 0, sizeof *out);
    out->t = t;
    out->n_stations = n;
    for (size_t i = 0; i < n; i++) {
        out->lat0 += stations[i].lat / (double)n;
        out->lon0 += stations[i].lon / (double)n;
    }
    for (size_t i = 0; i < n; i++) pr_plan_local(out->lat0, out->lon0, stations[i].lat, stations[i].lon, &out->nord_km[i], &out->est_km[i]);
    double masque = r->masque_deg * PI / 180.0;
    size_t n_total = 0;
    for (size_t i = 0; i < n; i++) n_total += stations[i].n_obliques;
    obs_t *obs = calloc(n_total ? n_total : 1, sizeof *obs);
    pr_plan *plans = calloc(PR_MAX_SATS, sizeof *plans);
    if (!obs || !plans) {
        free(obs);
        free(plans);
        return GC_ERR_NOMEM;
    }
    predicteur pi = {.sigma_pente = r->sigma_pente_iono_m_km, .rayon_km = r->rayon_residus_km};
    /* Une constellation après l'autre : chacune a son décalage par station. */
    for (int sys = 0; sys <= (int)GC_NAVIC; sys++) {
        size_t n_obs = 0;
        for (size_t i = 0; i < n; i++)
            for (size_t q = 0; q < stations[i].n_obliques; q++) {
                const pr_oblique *o = &stations[i].obliques[q];
                if ((int)o->sat.sys != sys || !(o->el_rad >= masque) || !isfinite(o->iono_m)) continue;
                double sigma = r->sigma_iono_m / fmax(sin(o->el_rad), 0.1);
                obs[n_obs++] = (obs_t){.station = i, .sat = o->sat, .nord = out->nord_km[i], .est = out->est_km[i], .iono = o->iono_m,
                                       .poids = 1.0 / (sigma * sigma), .actif = true};
            }
        if (n_obs == 0) continue;
        gc_sat sats[PR_MAX_SATS];
        double decalages[PR_MAX_STATIONS];
        size_t n_sats = 0;
        bool ok = false;
        /* Ajustement, puis contrôle des résidus : quand un satellite ne ferme pas, la station fautive est
         * celle dont le retrait laisse les autres d'accord ; avec quatre stations ou moins on sait qu'il y a
         * une faute sans pouvoir dire où, et le satellite n'est pas servi. */
        for (int tour = 0; tour < 12; tour++) {
            n_sats = satellites_actifs(obs, n_obs, sats);
            if (n_sats == 0 || !ajuster_constellation(obs, n_obs, sats, n_sats, n, r, plans, decalages)) break;
            double pire = 0.0;
            size_t ipire = SIZE_MAX;
            for (size_t q = 0; q < n_obs; q++) {
                if (!obs[q].actif) continue;
                size_t k = 0;
                while (k < n_sats && gc_sat_cmp(sats[k], obs[q].sat) != 0) k++;
                if (k == n_sats) continue;
                double res = fabs(obs[q].iono - decalages[obs[q].station] - pr_plan_en(&plans[k], obs[q].nord, obs[q].est));
                double norme = res * sqrt(obs[q].poids);
                if (norme > pire && norme > r->rejet_sigma && res > r->rejet_min_m) {
                    pire = norme;
                    ipire = q;
                }
            }
            if (ipire == SIZE_MAX) {
                ok = true;
                break;
            }
            gc_sat fautif = obs[ipire].sat;
            size_t idx[PR_MAX_STATIONS], ni = 0;
            for (size_t q = 0; q < n_obs && ni < PR_MAX_STATIONS; q++)
                if (obs[q].actif && gc_sat_cmp(obs[q].sat, fautif) == 0) idx[ni++] = q;
            if (ni <= 4) {
                for (size_t z = 0; z < ni; z++) obs[idx[z]].actif = false;
                out->n_ecartes += ni;
            } else {
                size_t a_retirer = idx[0];
                double moindre = INFINITY;
                for (size_t z = 0; z < ni; z++) {
                    point pts[PR_MAX_STATIONS];
                    size_t m = 0;
                    for (size_t y = 0; y < ni; y++)
                        if (y != z) pts[m++] = (point){obs[idx[y]].nord, obs[idx[y]].est, obs[idx[y]].iono - decalages[obs[idx[y]].station], obs[idx[y]].poids};
                    pr_plan p;
                    double cout = INFINITY;
                    if (ajuster_plan(pts, m, r->sigma_pente_iono_m_km, &p)) {
                        cout = 0.0;
                        for (size_t y = 0; y < m; y++) {
                            double e = pts[y].y - pr_plan_en(&p, pts[y].nord, pts[y].est);
                            cout += pts[y].w * e * e;
                        }
                    }
                    if (cout < moindre) {
                        moindre = cout;
                        a_retirer = idx[z];
                    }
                }
                obs[a_retirer].actif = false;
                out->n_ecartes++;
            }
        }
        if (!ok) continue;
        for (size_t k = 0; k < n_sats && out->n_iono < PR_MAX_SATS; k++) {
            pr_iono_sat *c = &out->iono[out->n_iono];
            *c = (pr_iono_sat){.sat = sats[k], .plan = plans[k]};
            point pts[PR_MAX_STATIONS];
            for (size_t q = 0; q < n_obs && c->n < PR_MAX_STATIONS; q++) {
                if (!obs[q].actif || gc_sat_cmp(obs[q].sat, sats[k]) != 0) continue;
                double y = obs[q].iono - decalages[obs[q].station];
                pts[c->n] = (point){obs[q].nord, obs[q].est, y, obs[q].poids};
                c->station[c->n] = (uint16_t)obs[q].station;
                c->residu_m[c->n] = y - pr_plan_en(&plans[k], obs[q].nord, obs[q].est);
                c->n++;
            }
            if (c->n == 0) continue;
            c->has_fermeture = fermeture(pts, c->n, predire_iono, &pi, &c->fermeture_m);
            out->n_iono++;
        }
    }
    free(obs);
    free(plans);
    /* Troposphère : le retard humide de chaque station, ramené à la hauteur moyenne. */
    pr_tropo *tr = &out->tropo;
    double h0 = 0.0;
    size_t nz = 0;
    for (size_t i = 0; i < n; i++)
        if (stations[i].has_zwd && isfinite(stations[i].zwd_m) && stations[i].sigma_zwd_m <= r->zwd_station_max_m) {
            h0 += stations[i].h_m;
            nz++;
        }
    if (nz > 0) {
        h0 /= (double)nz;
        tr->h0_m = h0;
        tr->h_min_m = INFINITY;
        tr->h_max_m = -INFINITY;
        point pts[PR_MAX_STATIONS];
        for (size_t i = 0; i < n; i++) {
            if (!stations[i].has_zwd || !isfinite(stations[i].zwd_m) || stations[i].sigma_zwd_m > r->zwd_station_max_m) continue;
            double z = stations[i].zwd_m * exp((stations[i].h_m - h0) / GE_ZWD_SCALE_HEIGHT_M);
            double sz = fmax(stations[i].sigma_zwd_m, r->sigma_zwd_m);
            pts[tr->n] = (point){out->nord_km[i], out->est_km[i], z, 1.0 / (sz * sz)};
            tr->station[tr->n] = (uint16_t)i;
            tr->zwd_m[tr->n] = z;
            tr->h_min_m = fmin(tr->h_min_m, stations[i].h_m);
            tr->h_max_m = fmax(tr->h_max_m, stations[i].h_m);
            tr->n++;
        }
        predicteur pz = {.sigma_pente = r->sigma_pente_zwd_m_km, .portee_km = r->portee_zwd_km};
        tr->has_fermeture = fermeture(pts, tr->n, predire_zwd, &pz, &tr->fermeture_m);
        out->has_tropo = true;
    }
    return out->n_iono > 0 || out->has_tropo ? GC_OK : GC_NONE;
}

/* ---- Côté utilisateur --------------------------------------------------------------------------- */

/* Incertitude d'une correction au point : la fermeture, plafonnée par la loi de distance à la station la
 * plus proche ; sans fermeture, cette loi seule ; hors de l'enveloppe, ce qui s'ajoute par kilomètre. */
static double incertitude(bool has_fermeture, double ferm, double base, double par_km, double hors_par_km, double d_proche_km, double d_hors_km)
{
    double loi = hypot(base, par_km * d_proche_km);
    double s = has_fermeture ? fmin(ferm, loi) : loi;
    return hypot(s, hors_par_km * d_hors_km);
}

int pr_modele_iono(const pr_corrections *c, const pr_reglages_modele *r, gc_sat sat, double lat, double lon, double *iono_m,
                   double *sigma_m)
{
    if (!c || !r || !iono_m || !sigma_m) return GC_ERR_NULL;
    const pr_iono_sat *s = nullptr;
    for (size_t k = 0; k < c->n_iono; k++)
        if (gc_sat_cmp(c->iono[k].sat, sat) == 0) s = &c->iono[k];
    if (!s || s->n == 0) return GC_NONE;
    double nord, est;
    pr_plan_local(c->lat0, c->lon0, lat, lon, &nord, &est);
    point res[PR_MAX_STATIONS];
    double pn[PR_MAX_STATIONS], pe[PR_MAX_STATIONS], d_proche = INFINITY;
    size_t m = 0;
    for (size_t k = 0; k < s->n && k < PR_MAX_STATIONS; k++) {
        size_t i = s->station[k];
        if (i >= c->n_stations) continue;
        res[m] = (point){c->nord_km[i], c->est_km[i], s->residu_m[k], 1.0};
        pn[m] = c->nord_km[i];
        pe[m] = c->est_km[i];
        d_proche = fmin(d_proche, hypot(c->nord_km[i] - nord, c->est_km[i] - est));
        m++;
    }
    if (m == 0) return GC_NONE;
    *iono_m = pr_plan_en(&s->plan, nord, est) + interpoler_residus(res, m, nord, est, r->rayon_residus_km);
    *sigma_m = incertitude(s->has_fermeture, s->fermeture_m, r->iono_base_m, r->iono_par_km, r->iono_hors_par_km, d_proche,
                           pr_hors_du_reseau_km(pn, pe, m, nord, est));
    return isfinite(*iono_m) && isfinite(*sigma_m) ? GC_OK : GC_NONE;
}

int pr_modele_tropo(const pr_corrections *c, const pr_reglages_modele *r, double lat, double lon, double h_m, double *zwd_m,
                    double *sigma_m)
{
    if (!c || !r || !zwd_m || !sigma_m) return GC_ERR_NULL;
    if (!c->has_tropo || c->tropo.n == 0) return GC_NONE;
    const pr_tropo *tr = &c->tropo;
    double nord, est;
    pr_plan_local(c->lat0, c->lon0, lat, lon, &nord, &est);
    point pts[PR_MAX_STATIONS];
    double pn[PR_MAX_STATIONS], pe[PR_MAX_STATIONS], d_proche = INFINITY;
    size_t m = 0;
    for (size_t k = 0; k < tr->n && k < PR_MAX_STATIONS; k++) {
        size_t i = tr->station[k];
        if (i >= c->n_stations) continue;
        pts[m] = (point){c->nord_km[i], c->est_km[i], tr->zwd_m[k], 1.0 / (r->sigma_zwd_m * r->sigma_zwd_m)};
        pn[m] = c->nord_km[i];
        pe[m] = c->est_km[i];
        d_proche = fmin(d_proche, hypot(c->nord_km[i] - nord, c->est_km[i] - est));
        m++;
    }
    if (m == 0) return GC_NONE;
    predicteur pz = {.sigma_pente = r->sigma_pente_zwd_m_km, .portee_km = r->portee_zwd_km};
    double v;
    if (!predire_zwd(pts, m, nord, est, &pz, &v)) return GC_NONE;
    *zwd_m = v * exp(-(h_m - tr->h0_m) / GE_ZWD_SCALE_HEIGHT_M);
    double s = incertitude(tr->has_fermeture, tr->fermeture_m, r->zwd_base_m, r->zwd_par_km, r->zwd_hors_par_km, d_proche,
                           pr_hors_du_reseau_km(pn, pe, m, nord, est));
    double hors_h = h_m > tr->h_max_m ? h_m - tr->h_max_m : h_m < tr->h_min_m ? tr->h_min_m - h_m : 0.0;
    *sigma_m = hypot(s, ZWD_PAR_M * hors_h);
    return isfinite(*zwd_m) && isfinite(*sigma_m) ? GC_OK : GC_NONE;
}
