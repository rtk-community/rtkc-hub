/* Banc VBS+ : second rover d'évaluation (doubles différences, entiers et portes propres). Voir vp_rover2.h. */
#include "vp_rover2.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_common.h"
#include "gnss_codec/gc_sat.h"

#define PI 3.14159265358979323846
#define OMEGA_TERRE 7.2921151467e-5
#define TRAJET_MAX_S 10.0 /* au-delà, la pseudo-distance ou l'horloge du satellite n'est pas une mesure */
#define NSLOT 40
#define NF 2
#define I_POS 0
#define NSYS 4  /* GPS, Galileo, BeiDou, GLONASS */
#define I_CLK 3 /* 16 horloges : [constellation][fréquence][code, phase] */
#define N_CLK (4 * NSYS)
#define I_TROPO (I_CLK + N_CLK)
#define I_IONO (I_TROPO + 1)
#define I_AMB (I_IONO + NSLOT)
#define NS (I_AMB + NF * NSLOT)
#define VAR_POS 1.0e4
#define VAR_CLK 1.0e4

/* Bandes suivies : GPS L1 et L2, Galileo E1 et E5b, BeiDou B1I et B3I, GLONASS L1 et L2 (les deux fréquences du
 * rover du banc). */
static const uint8_t BANDES[NSYS][NF] = {{1, 2}, {1, 7}, {2, 6}, {1, 2}};
#define SYS_GLONASS 3

/* Rang d'une constellation dans les tableaux ; −1 : pas suivie. */
static int rang_sys(gc_constellation sys)
{
    return sys == GC_GPS ? 0 : sys == GC_GALILEO ? 1 : sys == GC_BEIDOU ? 2 : sys == GC_GLONASS ? 3 : -1;
}

/* BeiDou géostationnaire (C01 à C05, C59 à C63) : presque immobile dans le ciel, son ambiguïté se sépare mal. */
static bool beidou_geo(gc_sat sat) { return sat.sys == GC_BEIDOU && (sat.prn <= 5 || sat.prn >= 59); }

typedef struct {
    bool utilise, present;
    gc_sat sat;
    size_t vu;             /* dernière époque où le satellite était là */
    bool amb[NF];          /* ambiguïté posée */
    size_t arc[NF];        /* époques de phase continue */
    bool suspect[NF];      /* résidu trop grand à l'époque précédente : à reposer */
    bool tenu[NF];         /* entier tenu… */
    double k[NF];          /* …sa valeur, à une constante près par constellation et par fréquence */
    bool has_gf;
    double gf;             /* combinaison sans géométrie de l'époque précédente (m) */
    double el;
} creneau;

struct vp_rover2 {
    vp_rover2_reglages rg;
    double x[NS];
    double *p; /* NS × NS */
    creneau c[NSLOT];
    size_t epoque;
    bool has_t;
    ge_epoch t;
    bool has_x0;
    double x0[3];
};

void vp_rover2_reglages_defaut(vp_rover2_reglages *r)
{
    if (!r) return;
    *r = (vp_rover2_reglages){.masque_deg = 10.0,
                              .masque_fix_deg = 15.0,
                              .sigma_code_m = 0.5,
                              .sigma_phase_m = 0.005,
                              .iono_sigma0_m = 0.005,
                              .iono_sigma_km_m = 0.001,
                              .iono_tau_s = 300.0,
                              .ratio_min = 3.0,
                              .succes_min = 0.99,
                              .sats_min = 6,
                              .arc_min = 5,
                              .tenir = true,
                              .residu_fixe_m = 0.02,
                              .amb_q_cycles2_s = 1.0e-5,
                              .residu_sigmas = 4.0,
                              .saut_gf_m = 0.03,
                              .tropo_residuelle = false,
                              .tropo_sigma_m = 0.02,
                              .glonass_code_facteur = 2.0,
                              .beidou_entiers = true,
                              .beidou_geo_entiers = false,
                              .beidou_repli = true};
}

int vp_rover2_new(const vp_rover2_reglages *rg, vp_rover2 **out)
{
    if (!out) return GC_ERR_NULL;
    vp_rover2 *r = calloc(1, sizeof *r);
    if (!r) return GC_ERR_NOMEM;
    r->p = calloc((size_t)NS * NS, sizeof *r->p);
    if (!r->p) {
        free(r);
        return GC_ERR_NOMEM;
    }
    if (rg) r->rg = *rg;
    else vp_rover2_reglages_defaut(&r->rg);
    *out = r;
    return GC_OK;
}

void vp_rover2_free(vp_rover2 *r)
{
    if (!r) return;
    free(r->p);
    free(r);
}

void vp_rover2_oublier(vp_rover2 *r)
{
    if (!r) return;
    memset(r->x, 0, sizeof r->x);
    memset(r->p, 0, (size_t)NS * NS * sizeof *r->p);
    memset(r->c, 0, sizeof r->c);
    r->has_t = false;
    r->has_x0 = false;
}

/* ---- Géométrie et troposphère (écrites ici : pas celles du premier rover) -------------------- */

static void geodesique(const double p[3], double *lat, double *lon, double *h)
{
    const double a = 6378137.0, f = 1.0 / 298.257223563, e2 = f * (2.0 - f);
    double rxy = hypot(p[0], p[1]);
    *lon = atan2(p[1], p[0]);
    double la = atan2(p[2], rxy * (1.0 - e2)), n = a;
    for (int i = 0; i < 6; i++) {
        n = a / sqrt(1.0 - e2 * sin(la) * sin(la));
        double hh = rxy / cos(la) - n;
        la = atan2(p[2], rxy * (1.0 - e2 * n / (n + hh)));
    }
    *lat = la;
    *h = rxy / cos(la) - n;
}

/* Retard troposphérique oblique (m) : atmosphère standard à l'altitude du point (Saastamoinen), projection en
 * 1/sin corrigée de la courbure. */
static double troposphere(double lat, double h, double el)
{
    if (h < -500.0) h = -500.0;
    if (h > 9000.0) h = 9000.0;
    double pression = 1013.25 * pow(1.0 - 2.2557e-5 * h, 5.2568);
    double temp = 15.0 - 6.5e-3 * h + 273.15;
    double vapeur = 6.108 * 0.5 * exp((17.15 * temp - 4684.0) / (temp - 38.45));
    double sec = 0.0022768 * pression / (1.0 - 0.00266 * cos(2.0 * lat) - 0.00028 * h / 1000.0);
    double humide = 0.002277 * (1255.0 / temp + 0.05) * vapeur;
    double c = cos(el) / 1.001;
    return (sec + humide) / sqrt(1.0 - c * c);
}

static double projection(double el)
{
    double c = cos(el) / 1.001;
    return 1.0 / sqrt(1.0 - c * c);
}

/* Distance du point au satellite à l'instant d'émission (tiré de la pseudo-distance), rotation de la Terre
 * pendant le trajet comprise ; `e` : direction du point vers le satellite. */
static bool distance_sat(const ge_nav_store *nav, gc_sat sat, ge_epoch t, const double pos[3], double pseudo, double *rho, double e[3])
{
    const ge_ephemeris *eph = ge_nav_store_select(nav, sat, t);
    if (!eph || !ge_eph_healthy(eph)) return false;
    /* Une pseudo-distance démesurée (mesure abîmée) mettrait l'instant d'émission à des années de l'éphéméride :
     * l'orbite GLONASS, intégrée pas à pas depuis son instant de référence, n'en reviendrait pas. */
    double trajet0 = pseudo / GC_C;
    if (!isfinite(trajet0) || fabs(trajet0) > TRAJET_MAX_S) return false;
    ge_epoch te = ge_epoch_add_secs(t, -trajet0);
    double horloge = ge_eph_clock(eph, te);
    if (!isfinite(horloge) || fabs(horloge) > TRAJET_MAX_S) return false;
    te = ge_epoch_add_secs(te, -horloge);
    ge_sat_state st = ge_eph_state(eph, te);
    double d[3] = {st.pos[0] - pos[0], st.pos[1] - pos[1], st.pos[2] - pos[2]};
    double trajet = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) / GC_C;
    double a = OMEGA_TERRE * trajet, ca = cos(a), sa = sin(a);
    double s[3] = {ca * st.pos[0] + sa * st.pos[1], -sa * st.pos[0] + ca * st.pos[1], st.pos[2]};
    for (int k = 0; k < 3; k++) d[k] = s[k] - pos[k];
    double r = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (!(r > 1.0e6)) return false;
    *rho = r;
    for (int k = 0; k < 3; k++) e[k] = d[k] / r;
    return true;
}

static double elevation(const double e[3], double lat, double lon)
{
    double haut[3] = {cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat)};
    double s = e[0] * haut[0] + e[1] * haut[1] + e[2] * haut[2];
    return asin(s > 1.0 ? 1.0 : (s < -1.0 ? -1.0 : s));
}

/* ---- Filtre : mise à jour scalaire sur les inconnues actives --------------------------------- */

typedef struct {
    size_t i[8];
    double h[8];
    size_t n;
} ligne;

typedef struct {
    size_t idx[NS];
    size_t n;
} actifs;

static void remettre(vp_rover2 *r, size_t i, double valeur, double variance)
{
    for (size_t j = 0; j < NS; j++) r->p[i * NS + j] = r->p[j * NS + i] = 0.0;
    r->p[i * NS + i] = variance;
    r->x[i] = valeur;
}

/* Innovation et sa variance, sans rien changer. */
static void innovation(const vp_rover2 *r, const ligne *l, double z, double var, double *nu, double *s)
{
    double zc = 0.0, ss = var;
    for (size_t a = 0; a < l->n; a++) {
        zc += l->h[a] * r->x[l->i[a]];
        for (size_t b = 0; b < l->n; b++) ss += l->h[a] * r->p[l->i[a] * NS + l->i[b]] * l->h[b];
    }
    *nu = z - zc;
    *s = ss;
}

static void mettre_a_jour(vp_rover2 *r, const actifs *act, const ligne *l, double z, double var)
{
    double nu, s;
    innovation(r, l, z, var, &nu, &s);
    if (!(s > 0.0) || !isfinite(nu)) return;
    double ph[NS];
    for (size_t a = 0; a < act->n; a++) {
        size_t i = act->idx[a];
        double v = 0.0;
        for (size_t b = 0; b < l->n; b++) v += r->p[i * NS + l->i[b]] * l->h[b];
        ph[a] = v;
    }
    for (size_t a = 0; a < act->n; a++) {
        size_t i = act->idx[a];
        double k = ph[a] / s;
        r->x[i] += k * nu;
        for (size_t b = 0; b < act->n; b++) r->p[i * NS + act->idx[b]] -= k * ph[b];
    }
}

/* ---- Entiers : décorrélation et recherche ---------------------------------------------------- */

typedef struct {
    size_t n;
    const double *l, *d, *zs;
    double z[VP_R2_AMB_MAX], zb[VP_R2_AMB_MAX];
    double meilleur[2][VP_R2_AMB_MAX], omega[2];
    size_t trouves, noeuds;
    bool abandon;
} recherche;

static void niveau(recherche *q, size_t i, double dist)
{
    if (q->abandon) return;
    if (++q->noeuds > 400000) {
        q->abandon = true;
        return;
    }
    size_t n = q->n;
    double zb = q->zs[i];
    for (size_t j = i + 1; j < n; j++) zb += (q->z[j] - q->zb[j]) * q->l[j * n + i];
    q->zb[i] = zb;
    /* Candidats du plus proche au plus lointain (zigzag de Schnorr et Euchner) : la distance ne fait que croître,
     * donc le premier dépassement de la borne arrête le niveau. La borne se resserre à chaque candidat trouvé. */
    double z = round(zb);
    int sens = zb >= z ? 1 : -1;
    for (int pas = 1;; pas++) {
        double y = z - zb, dn = dist + y * y / q->d[i];
        double borne = q->trouves >= 2 ? q->omega[1] : INFINITY;
        if (!(dn < borne)) break;
        q->z[i] = z;
        if (i == 0) {
            if (q->trouves == 0) {
                memcpy(q->meilleur[0], q->z, n * sizeof(double));
                q->omega[0] = dn;
            } else if (dn < q->omega[0]) {
                memcpy(q->meilleur[1], q->meilleur[0], n * sizeof(double));
                q->omega[1] = q->omega[0];
                memcpy(q->meilleur[0], q->z, n * sizeof(double));
                q->omega[0] = dn;
            } else {
                memcpy(q->meilleur[1], q->z, n * sizeof(double));
                q->omega[1] = dn;
            }
            if (q->trouves < 2) q->trouves++;
        } else {
            niveau(q, i - 1, dn);
            if (q->abandon) return;
        }
        z += (double)(sens * pas);
        sens = -sens;
    }
}

int vp_rover2_entiers(size_t n, const double *a, const double *qm, double *z1, double *z2, double omega[2], double *succes)
{
    if (!a || !qm || !z1 || !z2 || !omega) return GC_ERR_NULL;
    if (n == 0 || n > VP_R2_AMB_MAX) return GC_ERR_ARG;
    double *w = malloc((4 * n * n + 3 * n) * sizeof *w);
    if (!w) return GC_ERR_NOMEM;
    double *l = w, *zt = w + n * n, *m = w + 2 * n * n, *copie = w + 3 * n * n, *d = w + 4 * n * n, *zs = d + n, *x = zs + n;
    memcpy(copie, qm, n * n * sizeof *copie);
    memset(l, 0, n * n * sizeof *l);
    int rc = GC_OK;
    /* Factorisation Q = Lᵀ D L (L triangulaire inférieure, diagonale unité). */
    for (size_t ii = n; ii-- > 0 && rc == GC_OK;) {
        d[ii] = copie[ii * n + ii];
        if (!(d[ii] > 0.0) || !isfinite(d[ii])) {
            rc = GC_NONE;
            break;
        }
        double racine = sqrt(d[ii]);
        for (size_t j = 0; j <= ii; j++) l[ii * n + j] = copie[ii * n + j] / racine;
        for (size_t j = 0; j < ii; j++)
            for (size_t k = 0; k <= j; k++) copie[j * n + k] -= l[ii * n + k] * l[ii * n + j];
        for (size_t j = 0; j <= ii; j++) l[ii * n + j] /= l[ii * n + ii];
    }
    if (rc != GC_OK) {
        free(w);
        return rc;
    }
    /* Décorrélation : transformations entières (Z) et permutations, jusqu'à ce que les variances conditionnelles
     * soient rangées. z = Zᵀ a. */
    for (size_t i = 0; i < n * n; i++) zt[i] = 0.0;
    for (size_t i = 0; i < n; i++) zt[i * n + i] = 1.0;
    if (n >= 2) {
        size_t j = n - 2, k = n - 2;
        size_t tours = 0;
        for (;;) {
            if (j <= k)
                for (size_t i = j + 1; i < n; i++) {
                    double mu = round(l[i * n + j]);
                    if (mu != 0.0) {
                        for (size_t q = i; q < n; q++) l[q * n + j] -= mu * l[q * n + i];
                        for (size_t q = 0; q < n; q++) zt[q * n + j] -= mu * zt[q * n + i];
                    }
                }
            double del = d[j] + l[(j + 1) * n + j] * l[(j + 1) * n + j] * d[j + 1];
            if (del + 1e-9 < d[j + 1] && ++tours < 100000) {
                double eta = d[j] / del, lam = d[j + 1] * l[(j + 1) * n + j] / del;
                d[j] = eta * d[j + 1];
                d[j + 1] = del;
                for (size_t q = 0; q < j; q++) {
                    double a0 = l[j * n + q], a1 = l[(j + 1) * n + q];
                    l[j * n + q] = -l[(j + 1) * n + j] * a0 + a1;
                    l[(j + 1) * n + q] = eta * a0 + lam * a1;
                }
                l[(j + 1) * n + j] = lam;
                for (size_t q = j + 2; q < n; q++) {
                    double tmp = l[q * n + j];
                    l[q * n + j] = l[q * n + j + 1];
                    l[q * n + j + 1] = tmp;
                }
                for (size_t q = 0; q < n; q++) {
                    double tmp = zt[q * n + j];
                    zt[q * n + j] = zt[q * n + j + 1];
                    zt[q * n + j + 1] = tmp;
                }
                k = j;
                j = n - 2;
            } else {
                if (j == 0) break;
                j--;
            }
        }
    }
    for (size_t i = 0; i < n; i++) {
        zs[i] = 0.0;
        for (size_t q = 0; q < n; q++) zs[i] += zt[q * n + i] * a[q];
    }
    if (succes) {
        double ps = 1.0;
        for (size_t i = 0; i < n; i++) ps *= erf(0.5 / sqrt(2.0 * d[i]));
        *succes = ps;
    }
    recherche *rch = calloc(1, sizeof *rch);
    if (!rch) {
        free(w);
        return GC_ERR_NOMEM;
    }
    rch->n = n;
    rch->l = l;
    rch->d = d;
    rch->zs = zs;
    niveau(rch, n - 1, 0.0);
    if (rch->abandon || rch->trouves < 2) rc = GC_NONE;
    /* Retour dans l'espace d'origine : Zᵀ x = z, par élimination (Z est entière, de déterminant ±1). */
    for (int cand = 0; cand < 2 && rc == GC_OK; cand++) {
        for (size_t i = 0; i < n; i++) {
            for (size_t q = 0; q < n; q++) m[i * n + q] = zt[q * n + i];
            x[i] = rch->meilleur[cand][i];
        }
        for (size_t col = 0; col < n && rc == GC_OK; col++) {
            size_t piv = col;
            for (size_t i = col + 1; i < n; i++)
                if (fabs(m[i * n + col]) > fabs(m[piv * n + col])) piv = i;
            if (fabs(m[piv * n + col]) < 1e-9) {
                rc = GC_NONE;
                break;
            }
            if (piv != col) {
                for (size_t q = 0; q < n; q++) {
                    double tmp = m[col * n + q];
                    m[col * n + q] = m[piv * n + q];
                    m[piv * n + q] = tmp;
                }
                double tmp = x[col];
                x[col] = x[piv];
                x[piv] = tmp;
            }
            for (size_t i = 0; i < n; i++) {
                if (i == col) continue;
                double fct = m[i * n + col] / m[col * n + col];
                if (fct == 0.0) continue;
                for (size_t q = col; q < n; q++) m[i * n + q] -= fct * m[col * n + q];
                x[i] -= fct * x[col];
            }
        }
        for (size_t i = 0; i < n && rc == GC_OK; i++) (cand ? z2 : z1)[i] = round(x[i] / m[i * n + i]);
    }
    if (rc == GC_OK) {
        omega[0] = rch->omega[0];
        omega[1] = rch->omega[1];
    }
    free(rch);
    free(w);
    return rc;
}

/* Résout Q y = b par Cholesky (Q : n × n, symétrique définie positive ; `nb` seconds membres, en colonnes de b). */
static bool resoudre(size_t n, const double *q, double *b, size_t nb)
{
    double *c = malloc(n * n * sizeof *c);
    if (!c) return false;
    bool ok = true;
    for (size_t i = 0; i < n && ok; i++)
        for (size_t j = 0; j <= i; j++) {
            double s = q[i * n + j];
            for (size_t k = 0; k < j; k++) s -= c[i * n + k] * c[j * n + k];
            if (i == j) {
                if (!(s > 0.0)) {
                    ok = false;
                    break;
                }
                c[i * n + i] = sqrt(s);
            } else {
                c[i * n + j] = s / c[j * n + j];
            }
        }
    for (size_t col = 0; col < nb && ok; col++) {
        double *v = b + col * n;
        for (size_t i = 0; i < n; i++) {
            double s = v[i];
            for (size_t k = 0; k < i; k++) s -= c[i * n + k] * v[k];
            v[i] = s / c[i * n + i];
        }
        for (size_t i = n; i-- > 0;) {
            double s = v[i];
            for (size_t k = i + 1; k < n; k++) s -= c[k * n + i] * v[k];
            v[i] = s / c[i * n + i];
        }
    }
    free(c);
    return ok;
}

/* ---- Une époque ------------------------------------------------------------------------------ */

static const ge_obs_signal *signal_bande(const ge_sat_obs *s, uint8_t bande)
{
    for (size_t q = 0; q < s->n_signals; q++)
        if (s->signals[q].sig.band == bande) return &s->signals[q];
    return nullptr;
}

static int comparer(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

typedef struct {
    gc_sat sat;
    int sys;
    size_t creneau;
    double rho_c, rho_r, e[3], el, el_c, td, pseudo_r, pseudo_c;
    bool has_code[NF], has_phase[NF], saut[NF];
    double code[NF], phase[NF]; /* rover moins station servie, en mètres, distances calculées et troposphère retirées */
    double lambda[NF], mu[NF];
    bool has_canal; /* GLONASS : canal de fréquence du satellite */
    int8_t canal;
} mesure;

/* Ambiguïté candidate à la fixation : rang de son inconnue et de celle de son pivot. */
typedef struct {
    size_t i, pivot, creneau, f, creneau_pivot;
} candidat;

/* État conditionné par des entiers `fixes` sur les candidats `cand` : position, ses écarts-types (ENU), et tout l'état
 * fixé (`xfix`, pour les inconnues actives) qui sert à la porte des résidus. */
static bool conditionner(const vp_rover2 *r, const actifs *act, const candidat *cand, size_t n, const double *aflot, const double *q, const double *fixes,
                         double pos[3], double sigma_enu[3], double *xfix)
{
    double *b = malloc(4 * n * sizeof *b);
    if (!b) return false;
    for (size_t c = 0; c < n; c++) b[c] = aflot[c] - fixes[c];
    for (int k = 0; k < 3; k++)
        for (size_t c = 0; c < n; c++) b[(size_t)(k + 1) * n + c] = r->p[(size_t)k * NS + cand[c].i] - r->p[(size_t)k * NS + cand[c].pivot];
    bool ok = resoudre(n, q, b, 4);
    if (ok) {
        for (size_t a = 0; a < act->n; a++) {
            size_t i = act->idx[a];
            double dx = 0.0;
            for (size_t c = 0; c < n; c++) dx += (r->p[i * NS + cand[c].i] - r->p[i * NS + cand[c].pivot]) * b[c];
            xfix[i] = r->x[i] - dx;
        }
        double cov[3][3];
        for (int k = 0; k < 3; k++) {
            pos[k] = xfix[k];
            for (int m = 0; m < 3; m++) {
                double v = r->p[(size_t)k * NS + (size_t)m];
                for (size_t c = 0; c < n; c++) v -= (r->p[(size_t)k * NS + cand[c].i] - r->p[(size_t)k * NS + cand[c].pivot]) * b[(size_t)(m + 1) * n + c];
                cov[k][m] = v;
            }
        }
        double lat, lon, h;
        geodesique(pos, &lat, &lon, &h);
        double axes[3][3] = {{-sin(lon), cos(lon), 0.0}, {-sin(lat) * cos(lon), -sin(lat) * sin(lon), cos(lat)}, {cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat)}};
        for (int a = 0; a < 3; a++) {
            double v = 0.0;
            for (int k = 0; k < 3; k++)
                for (int m = 0; m < 3; m++) v += axes[a][k] * cov[k][m] * axes[a][m];
            sigma_enu[a] = sqrt(v > 0.0 ? v : 0.0);
        }
    }
    free(b);
    return ok;
}

/* Écart quadratique moyen (m) des phases des ambiguïtés candidates à l'état fixé. */
static double residu_fixe(const vp_rover2 *r, const mesure *ms, size_t n, const candidat *cand, size_t nc, const double x0[3], const double *xfix)
{
    double somme = 0.0;
    size_t nb = 0;
    for (size_t i = 0; i < n; i++) {
        const mesure *m = &ms[i];
        if (m->creneau == SIZE_MAX) continue;
        for (size_t f = 0; f < NF; f++) {
            if (!m->has_phase[f] || !r->c[m->creneau].amb[f]) continue;
            bool est = false;
            for (size_t c = 0; c < nc && !est; c++) est = (cand[c].f == f && (cand[c].creneau == m->creneau || cand[c].creneau_pivot == m->creneau));
            if (!est) continue;
            double calc = xfix[I_CLK + (size_t)(4 * m->sys) + 2 * f + 1] - m->mu[f] * xfix[I_IONO + m->creneau] + m->lambda[f] * xfix[I_AMB + NF * m->creneau + f];
            for (size_t k = 0; k < 3; k++) calc += -m->e[k] * (xfix[k] - x0[k]);
            if (r->rg.tropo_residuelle) calc += projection(m->el) * xfix[I_TROPO];
            double res = m->phase[f] - calc;
            somme += res * res;
            nb++;
        }
    }
    return nb ? sqrt(somme / (double)nb) : INFINITY;
}

/* Un essai de fixation : les candidats, la recherche des entiers et les portes. */
typedef struct {
    candidat cand[VP_R2_AMB_MAX];
    size_t nc, n_beidou;
    bool suffisant; /* assez d'ambiguïtés et de satellites pour chercher */
    double af[VP_R2_AMB_MAX], z1[VP_R2_AMB_MAX], z2[VP_R2_AMB_MAX], om[2], ps, ratio;
    double *q;      /* nc × nc, à libérer */
    int re;         /* code de la recherche */
    bool valide;    /* ratio, taux de succès et résidus des phases à la solution fixée */
    double pos[3], sg[3];
} essai;

/* Candidats par constellation et par fréquence, pivot = le satellite le plus haut. GLONASS n'est jamais candidat :
 * ses fréquences diffèrent d'un satellite à l'autre et ses biais entre marques de récepteurs ne sont pas entiers ;
 * ses ambiguïtés restent flottantes. `avec_beidou` : les ambiguïtés BeiDou sont candidates. GC_OK ; GC_ERR_NOMEM. */
[[nodiscard]] static int essayer(const vp_rover2 *r, const actifs *act, const mesure *ms, size_t n, const double x0[3], bool avec_beidou, essai *e)
{
    const vp_rover2_reglages *rg = &r->rg;
    memset(e, 0, sizeof *e);
    size_t nc = 0, sats_cand = 0;
    bool sat_cand[NSLOT] = {false};
    double masque_fix = rg->masque_fix_deg * PI / 180.0;
    for (int sys = 0; sys < SYS_GLONASS; sys++) {
        if (sys == 2 && !avec_beidou) continue;
        for (size_t f = 0; f < NF; f++) {
            size_t pivot = SIZE_MAX;
            for (size_t q = 0; q < NSLOT; q++) {
                const creneau *c = &r->c[q];
                if (!c->utilise || !c->present || rang_sys(c->sat.sys) != sys) continue;
                if (beidou_geo(c->sat) && !rg->beidou_geo_entiers) continue;
                if (!c->amb[f] || c->suspect[f] || c->arc[f] < rg->arc_min || c->el < masque_fix) continue;
                if (pivot == SIZE_MAX || c->el > r->c[pivot].el) pivot = q;
            }
            if (pivot == SIZE_MAX) continue;
            for (size_t q = 0; q < NSLOT && nc < VP_R2_AMB_MAX; q++) {
                const creneau *c = &r->c[q];
                if (q == pivot || !c->utilise || !c->present || rang_sys(c->sat.sys) != sys) continue;
                if (beidou_geo(c->sat) && !rg->beidou_geo_entiers) continue;
                if (!c->amb[f] || c->suspect[f] || c->arc[f] < rg->arc_min || c->el < masque_fix) continue;
                e->cand[nc++] = (candidat){.i = I_AMB + NF * q + f, .pivot = I_AMB + NF * pivot + f, .creneau = q, .f = f, .creneau_pivot = pivot};
                if (sys == 2) e->n_beidou++;
                if (!sat_cand[q]) {
                    sat_cand[q] = true;
                    sats_cand++;
                }
                if (!sat_cand[pivot]) {
                    sat_cand[pivot] = true;
                    sats_cand++;
                }
            }
        }
    }
    e->nc = nc;
    if (nc < 4 || sats_cand < rg->sats_min) return GC_OK;
    e->suffisant = true;
    e->q = malloc(nc * nc * sizeof *e->q);
    if (!e->q) return GC_ERR_NOMEM;
    const candidat *cand = e->cand;
    double *q = e->q;
    for (size_t a = 0; a < nc; a++) {
        e->af[a] = r->x[cand[a].i] - r->x[cand[a].pivot];
        for (size_t b = 0; b < nc; b++)
            q[a * nc + b] = r->p[cand[a].i * NS + cand[b].i] - r->p[cand[a].i * NS + cand[b].pivot] - r->p[cand[a].pivot * NS + cand[b].i] +
                            r->p[cand[a].pivot * NS + cand[b].pivot];
    }
    e->re = vp_rover2_entiers(nc, e->af, q, e->z1, e->z2, e->om, &e->ps);
    bool valide = false;
    if (e->re == GC_OK) {
        e->ratio = e->om[0] > 0.0 ? e->om[1] / e->om[0] : 999.0;
        valide = e->ratio >= rg->ratio_min && e->ps >= rg->succes_min;
    } else {
        e->ps = 0.0;
    }
    double xfix[NS];
    if (valide && !(conditionner(r, act, cand, nc, e->af, q, e->z1, e->pos, e->sg, xfix) && residu_fixe(r, ms, n, cand, nc, x0, xfix) <= rg->residu_fixe_m)) valide = false;
    e->valide = valide;
    return GC_OK;
}

/* Tenue : les entiers validés avant, pour les ambiguïtés encore continues parmi les candidats de l'essai, s'ils
 * restent le meilleur candidat et restent compatibles avec la solution flottante. Remplit `out` si la tenue passe ;
 * `*meme` devient faux si le meilleur candidat de l'essai n'est plus le jeu tenu. */
static void tenir_entiers(const vp_rover2 *r, const actifs *act, const mesure *ms, size_t n, const double x0[3], const essai *e, vp_rover2_solution *out,
                          bool *meme)
{
    const vp_rover2_reglages *rg = &r->rg;
    const candidat *cand = e->cand;
    size_t nc = e->nc;
    candidat tc[VP_R2_AMB_MAX];
    double ta[VP_R2_AMB_MAX], tf[VP_R2_AMB_MAX];
    size_t rang[VP_R2_AMB_MAX], nt = 0, sats_t = 0;
    bool sat_t[NSLOT] = {false};
    for (size_t a = 0; a < nc; a++) {
        const creneau *c = &r->c[cand[a].creneau], *cp = &r->c[cand[a].creneau_pivot];
        if (!c->tenu[cand[a].f] || !cp->tenu[cand[a].f]) continue;
        tc[nt] = cand[a];
        ta[nt] = e->af[a];
        tf[nt] = c->k[cand[a].f] - cp->k[cand[a].f];
        rang[nt] = a;
        if (e->re == GC_OK && e->z1[a] != tf[nt]) *meme = false;
        nt++;
        if (!sat_t[cand[a].creneau]) {
            sat_t[cand[a].creneau] = true;
            sats_t++;
        }
        if (!sat_t[cand[a].creneau_pivot]) {
            sat_t[cand[a].creneau_pivot] = true;
            sats_t++;
        }
    }
    if (nt >= 4 && sats_t >= rg->sats_min && *meme) {
        double *qt = malloc(nt * nt * sizeof *qt);
        if (qt) {
            double xfix[NS], pos[3], sg[3];
            for (size_t a = 0; a < nt; a++)
                for (size_t b = 0; b < nt; b++) qt[a * nt + b] = e->q[rang[a] * nc + rang[b]];
            if (conditionner(r, act, tc, nt, ta, qt, tf, pos, sg, xfix) && residu_fixe(r, ms, n, tc, nt, x0, xfix) <= rg->residu_fixe_m) {
                out->fixe = true;
                out->tenue = true;
                memcpy(out->pos, pos, sizeof pos);
                memcpy(out->sigma_enu, sg, sizeof sg);
            }
            free(qt);
        }
    }
}

int vp_rover2_epoque(vp_rover2 *r, const ge_epoch_obs *corr, const double pos_corr[3], const ge_epoch_obs *rover, const ge_nav_store *nav, ge_epoch t,
                     vp_rover2_solution *out)
{
    if (!r || !corr || !pos_corr || !rover || !nav || !out) return GC_ERR_NULL;
    memset(out, 0, sizeof *out);
    const vp_rover2_reglages *rg = &r->rg;
    double dt = r->has_t ? ge_epoch_diff(t, r->t) : 0.0;
    if (r->has_t && (!(dt > 0.0) || dt > 10.0)) {
        /* Trou ou retour en arrière : rien de ce qui précède ne tient. */
        bool x0 = r->has_x0;
        double garde[3] = {r->x0[0], r->x0[1], r->x0[2]};
        vp_rover2_oublier(r);
        r->has_x0 = x0;
        memcpy(r->x0, garde, sizeof garde);
        dt = 0.0;
    }
    r->t = t;
    r->has_t = true;
    r->epoque++;

    /* 1. Satellites communs, et la station servie (distance, élévation). */
    mesure ms[NSLOT];
    size_t n = 0;
    double lat_c, lon_c, h_c;
    geodesique(pos_corr, &lat_c, &lon_c, &h_c);
    const ge_sat_obs *paires[NSLOT][2];
    for (size_t i = 0; i < rover->n_sats && n < NSLOT; i++) {
        const ge_sat_obs *sr = &rover->sats[i];
        int sys = rang_sys(sr->sat.sys);
        if (sys < 0) continue;
        const ge_sat_obs *sc = ge_epoch_obs_sat(corr, sr->sat);
        if (!sc) continue;
        /* GLONASS : il faut le canal de fréquence du satellite (du rover, sinon de la station servie). */
        bool has_canal = sr->has_glo_channel || sc->has_glo_channel;
        if (sys == SYS_GLONASS && !has_canal) continue;
        const ge_obs_signal *cr = signal_bande(sr, BANDES[sys][0]), *cc = signal_bande(sc, BANDES[sys][0]);
        if (!cr || !cc || !cr->has_code || !cc->has_code) continue;
        mesure *m = &ms[n];
        memset(m, 0, sizeof *m);
        m->sat = sr->sat;
        m->sys = sys;
        m->has_canal = has_canal;
        m->canal = sr->has_glo_channel ? sr->glo_channel : (sc->has_glo_channel ? sc->glo_channel : 0);
        m->pseudo_r = cr->code;
        m->pseudo_c = cc->code;
        double ec[3];
        if (!distance_sat(nav, m->sat, t, pos_corr, m->pseudo_c, &m->rho_c, ec)) continue;
        m->el_c = elevation(ec, lat_c, lon_c);
        paires[n][0] = sr;
        paires[n][1] = sc;
        n++;
    }
    if (n < 5) return GC_OK;

    /* 2. Position de départ par le code seul (moindres carrés, une horloge par constellation). */
    double x0[3];
    memcpy(x0, r->has_x0 ? r->x0 : pos_corr, sizeof x0);
    for (int iter = 0; iter < (r->has_x0 ? 3 : 8); iter++) {
        double lat, lon, h, na[3 + NSYS][4 + NSYS] = {{0.0}};
        geodesique(x0, &lat, &lon, &h);
        size_t utiles = 0;
        bool sys_vu[NSYS] = {false};
        for (size_t i = 0; i < n; i++) {
            mesure *m = &ms[i];
            if (!distance_sat(nav, m->sat, t, x0, m->pseudo_r, &m->rho_r, m->e)) {
                m->el = -1.0;
                continue;
            }
            m->el = elevation(m->e, lat, lon);
            if (m->el < rg->masque_deg * PI / 180.0) continue;
            m->td = troposphere(lat, h, m->el) - troposphere(lat_c, h_c, m->el_c > 0.05 ? m->el_c : 0.05);
            double z = (m->pseudo_r - m->rho_r) - (m->pseudo_c - m->rho_c) - m->td;
            double hl[3 + NSYS] = {-m->e[0], -m->e[1], -m->e[2]};
            hl[3 + m->sys] = 1.0;
            double w = sin(m->el) * sin(m->el);
            for (int a = 0; a < 3 + NSYS; a++) {
                for (int b = 0; b < 3 + NSYS; b++) na[a][b] += w * hl[a] * hl[b];
                na[a][3 + NSYS] += w * hl[a] * z;
            }
            sys_vu[m->sys] = true;
            utiles++;
        }
        size_t n_sys_vus = 0;
        for (int s = 0; s < NSYS; s++) {
            if (!sys_vu[s]) na[3 + s][3 + s] = 1.0; /* constellation absente : inconnue tenue à zéro */
            else n_sys_vus++;
        }
        if (utiles < 3 + (n_sys_vus > 1 ? n_sys_vus : 1)) return GC_OK; /* trois coordonnées et une horloge par constellation vue */
        bool ok = true;
        for (int col = 0; col < 3 + NSYS && ok; col++) {
            int piv = col;
            for (int i = col + 1; i < 3 + NSYS; i++)
                if (fabs(na[i][col]) > fabs(na[piv][col])) piv = i;
            if (fabs(na[piv][col]) < 1e-12) {
                ok = false;
                break;
            }
            for (int q = 0; q < 4 + NSYS; q++) {
                double tmp = na[col][q];
                na[col][q] = na[piv][q];
                na[piv][q] = tmp;
            }
            for (int i = 0; i < 3 + NSYS; i++) {
                if (i == col) continue;
                double fct = na[i][col] / na[col][col];
                for (int q = col; q < 4 + NSYS; q++) na[i][q] -= fct * na[col][q];
            }
        }
        if (!ok) return GC_OK;
        double pas = 0.0;
        for (int k = 0; k < 3; k++) {
            double dx = na[k][3 + NSYS] / na[k][k];
            x0[k] += dx;
            pas += dx * dx;
        }
        if (pas < 1e-6) break;
    }
    memcpy(r->x0, x0, sizeof x0);
    r->has_x0 = true;

    /* 3. Mesures différenciées au point de linéarisation, horloge approchée retirée par constellation. */
    double lat, lon, h;
    geodesique(x0, &lat, &lon, &h);
    double base_km = sqrt((x0[0] - pos_corr[0]) * (x0[0] - pos_corr[0]) + (x0[1] - pos_corr[1]) * (x0[1] - pos_corr[1]) +
                          (x0[2] - pos_corr[2]) * (x0[2] - pos_corr[2])) / 1000.0;
    double horloge[NSYS] = {0.0};
    bool sys_present[NSYS] = {false};
    for (int sys = 0; sys < NSYS; sys++) {
        double v[NSLOT];
        size_t nv = 0;
        for (size_t i = 0; i < n; i++) {
            mesure *m = &ms[i];
            if (m->sys != sys) continue;
            if (!distance_sat(nav, m->sat, t, x0, m->pseudo_r, &m->rho_r, m->e)) {
                m->el = -1.0;
                continue;
            }
            m->el = elevation(m->e, lat, lon);
            if (m->el < rg->masque_deg * PI / 180.0) continue;
            m->td = troposphere(lat, h, m->el) - troposphere(lat_c, h_c, m->el_c > 0.05 ? m->el_c : 0.05);
            v[nv++] = (m->pseudo_r - m->rho_r) - (m->pseudo_c - m->rho_c) - m->td;
        }
        if (nv) {
            qsort(v, nv, sizeof *v, comparer);
            horloge[sys] = v[nv / 2];
        }
    }
    double masque = rg->masque_deg * PI / 180.0;
    size_t n_sat = 0;
    for (size_t i = 0; i < NSLOT; i++) r->c[i].present = false;
    for (size_t i = 0; i < n; i++) {
        mesure *m = &ms[i];
        m->creneau = SIZE_MAX;
        if (!(m->el >= masque)) continue;
        /* Créneau du satellite. */
        size_t libre = SIZE_MAX, vieux = SIZE_MAX;
        for (size_t q = 0; q < NSLOT; q++) {
            if (r->c[q].utilise && gc_sat_cmp(r->c[q].sat, m->sat) == 0) {
                m->creneau = q;
                break;
            }
            if (!r->c[q].utilise && libre == SIZE_MAX) libre = q;
            if (r->c[q].utilise && !r->c[q].present && (vieux == SIZE_MAX || r->c[q].vu < r->c[vieux].vu)) vieux = q;
        }
        if (m->creneau == SIZE_MAX) {
            size_t q = libre != SIZE_MAX ? libre : vieux;
            if (q == SIZE_MAX) continue;
            memset(&r->c[q], 0, sizeof r->c[q]);
            r->c[q].utilise = true;
            r->c[q].sat = m->sat;
            double si = rg->iono_sigma0_m + rg->iono_sigma_km_m * base_km;
            remettre(r, I_IONO + q, 0.0, si * si);
            for (size_t f = 0; f < NF; f++) remettre(r, I_AMB + NF * q + f, 0.0, 0.0);
            m->creneau = q;
        }
        creneau *c = &r->c[m->creneau];
        if (c->vu + 1 != r->epoque) {
            /* Le satellite revient après une absence : ses ambiguïtés sont à reposer. */
            for (size_t f = 0; f < NF; f++) {
                c->amb[f] = false;
                c->arc[f] = 0;
                c->tenu[f] = false;
            }
            c->has_gf = false;
        }
        c->present = true;
        c->vu = r->epoque;
        c->el = m->el;
        const ge_sat_obs *sr = paires[i][0], *sc = paires[i][1];
        for (size_t f = 0; f < NF; f++) {
            const ge_obs_signal *xr = signal_bande(sr, BANDES[m->sys][f]), *xc = signal_bande(sc, BANDES[m->sys][f]);
            double lambda;
            if (!xr || !xc || gc_wavelength(m->sat.sys, BANDES[m->sys][f], m->has_canal, m->canal, &lambda) != GC_OK) continue;
            double l1;
            if (gc_wavelength(m->sat.sys, BANDES[m->sys][0], m->has_canal, m->canal, &l1) != GC_OK) continue;
            m->lambda[f] = lambda;
            m->mu[f] = (lambda / l1) * (lambda / l1);
            double modele = (m->rho_r - m->rho_c) + m->td + horloge[m->sys];
            if (xr->has_code && xc->has_code) {
                m->has_code[f] = true;
                m->code[f] = xr->code - xc->code - modele;
            }
            if (xr->has_phase && xc->has_phase) {
                m->has_phase[f] = true;
                m->phase[f] = lambda * (xr->phase - xc->phase) - modele;
                m->saut[f] = xr->slip || xc->slip || (xc->has_lock && xc->lock_ms == 0) || (xr->has_lock && xr->lock_ms == 0);
            }
        }
        /* Saut de cycle vu sur la combinaison sans géométrie, d'une époque à la suivante. */
        if (m->has_phase[0] && m->has_phase[1]) {
            double gf = m->phase[0] - m->phase[1];
            if (c->has_gf && !m->saut[0] && !m->saut[1] && fabs(gf - c->gf) > rg->saut_gf_m) m->saut[0] = m->saut[1] = true;
            c->gf = gf;
            c->has_gf = true;
        } else {
            c->has_gf = false;
        }
        sys_present[m->sys] = true;
        n_sat++;
    }
    out->n_sat = n_sat;
    if (n_sat < 5) return GC_OK;

    /* 4. Prédiction : position et horloges libres ; ionosphère de Gauss-Markov ; ambiguïtés constantes. */
    for (size_t k = 0; k < 3; k++) remettre(r, I_POS + k, x0[k], VAR_POS);
    for (size_t k = 0; k < N_CLK; k++) remettre(r, I_CLK + k, 0.0, VAR_CLK);
    if (rg->tropo_residuelle) {
        if (r->p[I_TROPO * NS + I_TROPO] == 0.0) remettre(r, I_TROPO, 0.0, rg->tropo_sigma_m * rg->tropo_sigma_m);
        else r->p[I_TROPO * NS + I_TROPO] += 1e-9 * dt;
    }
    double si = rg->iono_sigma0_m + rg->iono_sigma_km_m * base_km, phi = rg->iono_tau_s > 0.0 ? exp(-dt / rg->iono_tau_s) : 0.0;
    actifs act = {.n = 0};
    /* Horloges actives : celles du GPS et de Galileo toujours (comme avant l'arrivée de BeiDou et de GLONASS),
     * celles des deux autres constellations quand elles sont là. */
    for (size_t k = 0; k < I_CLK + 8; k++) act.idx[act.n++] = k;
    for (size_t sy = 2; sy < NSYS; sy++)
        if (sys_present[sy])
            for (size_t k = 0; k < 4; k++) act.idx[act.n++] = I_CLK + 4 * sy + k;
    if (rg->tropo_residuelle) act.idx[act.n++] = I_TROPO;
    for (size_t q = 0; q < NSLOT; q++) {
        if (!r->c[q].utilise || !r->c[q].present) continue;
        act.idx[act.n++] = I_IONO + q;
        for (size_t f = 0; f < NF; f++) act.idx[act.n++] = I_AMB + NF * q + f;
    }
    for (size_t q = 0; q < NSLOT; q++) {
        if (!r->c[q].utilise || !r->c[q].present) continue;
        for (size_t f = 0; f < NF; f++)
            if (r->c[q].amb[f]) r->p[(I_AMB + NF * q + f) * NS + I_AMB + NF * q + f] += rg->amb_q_cycles2_s * dt;
        size_t ii = I_IONO + q;
        /* I ← φ I + bruit : la variance stationnaire reste si². */
        r->x[ii] *= phi;
        for (size_t a = 0; a < act.n; a++) {
            size_t j = act.idx[a];
            if (j == ii) continue;
            r->p[ii * NS + j] *= phi;
            r->p[j * NS + ii] *= phi;
        }
        r->p[ii * NS + ii] = phi * phi * r->p[ii * NS + ii] + si * si * (1.0 - phi * phi);
    }

    /* 5. Ambiguïtés à poser ou à reposer. */
    for (size_t i = 0; i < n; i++) {
        mesure *m = &ms[i];
        if (m->creneau == SIZE_MAX) continue;
        creneau *c = &r->c[m->creneau];
        for (size_t f = 0; f < NF; f++) {
            size_t ia = I_AMB + NF * m->creneau + f;
            if (!m->has_phase[f]) {
                c->amb[f] = false;
                c->arc[f] = 0;
                c->tenu[f] = false;
                continue;
            }
            if (c->amb[f] && (m->saut[f] || c->suspect[f])) {
                c->amb[f] = false;
                c->tenu[f] = false;
                c->arc[f] = 0;
            }
            c->suspect[f] = false;
            if (!c->amb[f]) {
                if (!m->has_code[f]) continue;
                double sc = 2.0 * rg->sigma_code_m / sin(m->el) / m->lambda[f];
                remettre(r, ia, (m->phase[f] - m->code[f]) / m->lambda[f], sc * sc + 4.0);
                c->amb[f] = true;
                c->arc[f] = 0;
            }
            c->arc[f]++;
        }
    }

    /* 6. Mesures : code puis phase. */
    for (int passe = 0; passe < 2; passe++)
        for (size_t i = 0; i < n; i++) {
            mesure *m = &ms[i];
            if (m->creneau == SIZE_MAX) continue;
            creneau *c = &r->c[m->creneau];
            double se = sin(m->el);
            for (size_t f = 0; f < NF; f++) {
                ligne l = {.n = 0};
                for (size_t k = 0; k < 3; k++) {
                    l.i[l.n] = I_POS + k;
                    l.h[l.n++] = -m->e[k];
                }
                l.i[l.n] = I_CLK + (size_t)(4 * m->sys) + 2 * f + (size_t)passe;
                l.h[l.n++] = 1.0;
                l.i[l.n] = I_IONO + m->creneau;
                l.h[l.n++] = passe == 0 ? m->mu[f] : -m->mu[f];
                if (rg->tropo_residuelle) {
                    /* Troposphère résiduelle au zénith, mise au compte du rover. */
                    l.i[l.n] = I_TROPO;
                    l.h[l.n++] = projection(m->el);
                }
                /* Le point de linéarisation est l'état lui-même : z = mesure + ce que la ligne retire à x0. */
                double z0 = 0.0;
                for (size_t k = 0; k < 3; k++) z0 += -m->e[k] * x0[k];
                if (passe == 0) {
                    if (!m->has_code[f]) continue;
                    double s = rg->sigma_code_m / se;
                    /* GLONASS : le code porte des biais entre canaux de fréquence, différents d'un récepteur à l'autre. */
                    if (m->sys == SYS_GLONASS) s *= rg->glonass_code_facteur > 0.0 ? rg->glonass_code_facteur : 1.0;
                    mettre_a_jour(r, &act, &l, m->code[f] + z0, s * s);
                } else {
                    if (!m->has_phase[f] || !c->amb[f]) continue;
                    l.i[l.n] = I_AMB + NF * m->creneau + f;
                    l.h[l.n++] = m->lambda[f];
                    double s = rg->sigma_phase_m / se;
                    mettre_a_jour(r, &act, &l, m->phase[f] + z0, s * s);
                }
            }
        }
    out->has_pos = true;
    for (int k = 0; k < 3; k++) out->pos[k] = out->flot[k] = r->x[k];
    memcpy(r->x0, r->x, 3 * sizeof(double));
    {
        double axes[3][3] = {{-sin(lon), cos(lon), 0.0}, {-sin(lat) * cos(lon), -sin(lat) * sin(lon), cos(lat)}, {cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat)}};
        for (int a = 0; a < 3; a++) {
            double v = 0.0;
            for (int k = 0; k < 3; k++)
                for (int q = 0; q < 3; q++) v += axes[a][k] * r->p[(size_t)k * NS + (size_t)q] * axes[a][q];
            out->sigma_enu[a] = sqrt(v > 0.0 ? v : 0.0);
        }
    }

    /* 7. Résidus de phase après ajustement : un résidu trop grand trahit un saut non annoncé (ambiguïté reposée à
     * l'époque suivante, et hors de la fixation à celle-ci). */
    for (size_t i = 0; i < n; i++) {
        mesure *m = &ms[i];
        if (m->creneau == SIZE_MAX) continue;
        creneau *c = &r->c[m->creneau];
        for (size_t f = 0; f < NF; f++) {
            if (!m->has_phase[f] || !c->amb[f]) continue;
            double calc = r->x[I_CLK + (size_t)(4 * m->sys) + 2 * f + 1] - m->mu[f] * r->x[I_IONO + m->creneau] + m->lambda[f] * r->x[I_AMB + NF * m->creneau + f];
            for (size_t k = 0; k < 3; k++) calc += -m->e[k] * (r->x[k] - x0[k]);
            double res = m->phase[f] - calc, s = rg->sigma_phase_m / sin(m->el);
            if (fabs(res) > rg->residu_sigmas * s && fabs(res) > 0.03) c->suspect[f] = true;
        }
    }

    /* 8. Entiers : candidats par constellation et par fréquence, pivot = le satellite le plus haut. Premier essai
     * avec toutes les constellations dont les entiers se cherchent ; s'il ne passe pas les portes et qu'il portait
     * des ambiguïtés BeiDou, second essai sans elles (les mêmes candidats qu'un rover GPS + Galileo) : une
     * constellation de plus ne doit pas faire fixer moins. */
    essai *e = malloc(sizeof *e), *e2 = nullptr;
    if (!e) return GC_ERR_NOMEM;
    int rc = essayer(r, &act, ms, n, x0, rg->beidou_entiers, e);
    out->n_amb = e->nc;
    if (rc != GC_OK || !e->suffisant) {
        free(e->q);
        free(e);
        return rc;
    }
    out->ratio = e->ratio;
    out->succes = e->ps;
    if (!e->valide && e->n_beidou > 0 && rg->beidou_repli) {
        e2 = malloc(sizeof *e2);
        if (!e2) {
            free(e->q);
            free(e);
            return GC_ERR_NOMEM;
        }
        rc = essayer(r, &act, ms, n, x0, false, e2);
        if (rc != GC_OK) {
            free(e2->q);
            free(e2);
            free(e->q);
            free(e);
            return rc;
        }
        if (e2->suffisant && e2->valide) {
            /* Le second essai devient l'essai retenu. */
            free(e->q);
            free(e);
            e = e2;
            e2 = nullptr;
            out->ratio = e->ratio;
            out->succes = e->ps;
        }
    }
    if (e->valide) {
        out->fixe = true;
        memcpy(out->pos, e->pos, sizeof e->pos);
        memcpy(out->sigma_enu, e->sg, sizeof e->sg);
        /* Les entiers validés deviennent les entiers tenus (à une constante près par groupe : le pivot vaut zéro). */
        for (size_t s = 0; s < NSLOT; s++)
            for (size_t f = 0; f < NF; f++) r->c[s].tenu[f] = false;
        for (size_t a = 0; a < e->nc; a++) {
            const candidat *c = &e->cand[a];
            r->c[c->creneau_pivot].tenu[c->f] = true;
            r->c[c->creneau_pivot].k[c->f] = 0.0;
            r->c[c->creneau].tenu[c->f] = true;
            r->c[c->creneau].k[c->f] = e->z1[a];
        }
    } else if (rg->tenir) {
        /* Tenue, sur les candidats du premier essai ; si elle ne passe pas et qu'un second essai (sans BeiDou) a
         * été fait, sur les siens. */
        bool meme = true;
        tenir_entiers(r, &act, ms, n, x0, e, out, &meme);
        if (!out->fixe && e2 && e2->suffisant) {
            bool meme2 = true;
            tenir_entiers(r, &act, ms, n, x0, e2, out, &meme2);
            if (out->fixe) meme = true;
        }
        if (!out->fixe && !meme) {
            for (size_t s = 0; s < NSLOT; s++)
                for (size_t f = 0; f < NF; f++) r->c[s].tenu[f] = false;
        }
    }
    if (e2) {
        free(e2->q);
        free(e2);
    }
    free(e->q);
    free(e);
    return GC_OK;
}
