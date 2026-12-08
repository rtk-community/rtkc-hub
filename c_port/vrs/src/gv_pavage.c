/* Pavage hexagonal : port de crates/gnss-vrs/src/tuiles/pavage.rs. */
#include "gnss_vrs/gv_pavage.h"

#include <math.h>
#include <stdio.h>

#include "gnss_codec/gc_rs.h"

#define RACINE3 1.7320508075688772
#define PI_RS 3.141592653589793

static const int32_t DIRECTIONS[6][2] = {{1, 0}, {1, -1}, {0, -1}, {-1, 0}, {-1, 1}, {0, 1}};

/* Arithmétique i32 à repli. */
static int32_t wadd(int32_t a, int32_t b) { return (int32_t)((uint32_t)a + (uint32_t)b); }
static int32_t wsub(int32_t a, int32_t b) { return (int32_t)((uint32_t)a - (uint32_t)b); }
static int32_t wabs(int32_t a) { return a < 0 ? (int32_t)(0u - (uint32_t)a) : a; }
static int32_t rem_euclid32(int32_t a, int32_t b)
{
    int32_t r = a % b;
    return r < 0 ? r + b : r;
}

/* `f64 as i32` : saturant, NaN → 0. */
static int32_t as_i32(double x)
{
    if (isnan(x)) return 0;
    if (x <= -2147483648.0) return INT32_MIN;
    if (x >= 2147483647.0) return INT32_MAX;
    return (int32_t)x;
}

int gv_tuile_cmp(gv_tuile a, gv_tuile b)
{
    if (a.q != b.q) return a.q < b.q ? -1 : 1;
    if (a.r != b.r) return a.r < b.r ? -1 : 1;
    return 0;
}

void gv_tuile_voisines(gv_tuile t, gv_tuile out[6])
{
    for (int k = 0; k < 6; k++) out[k] = (gv_tuile){wadd(t.q, DIRECTIONS[k][0]), wadd(t.r, DIRECTIONS[k][1])};
}

int32_t gv_tuile_pas_vers(gv_tuile a, gv_tuile b)
{
    int32_t dq = wsub(a.q, b.q), dr = wsub(a.r, b.r);
    return wadd(wadd(wabs(dq), wabs(dr)), wabs(wadd(dq, dr))) / 2;
}

uint16_t gv_tuile_identifiant(gv_tuile t) { return (uint16_t)(rem_euclid32(t.q, 63) * 65 + rem_euclid32(t.r, 65) + 1); }

size_t gv_tuile_nom(gv_tuile t, char *out, size_t cap)
{
    int n = snprintf(out, cap, "T%+d%+d", (int)t.q, (int)t.r);
    return n < 0 ? 0 : (size_t)n;
}

int gv_pavage_nouveau(ge_geodetic origine, double rayon_m, gv_pavage *out)
{
    if (!out) return GC_ERR_NULL;
    if (!(isfinite(rayon_m) && rayon_m > 0.0) || !isfinite(origine.lat) || !isfinite(origine.lon)) return GC_NONE;
    out->origine = (ge_geodetic){origine.lat, origine.lon, 0.0};
    ge_geodetic_to_ecef(out->origine, out->origine_ecef);
    out->rayon_m = rayon_m;
    return GC_OK;
}

double gv_pavage_apotheme_m(const gv_pavage *p) { return p->rayon_m * RACINE3 / 2.0; }

double gv_pavage_surface_m2(const gv_pavage *p) { return 1.5 * RACINE3 * p->rayon_m * p->rayon_m; }

void gv_pavage_plan(const gv_pavage *p, const double ecef[3], double *est, double *nord)
{
    double d[3] = {ecef[0] - p->origine_ecef[0], ecef[1] - p->origine_ecef[1], ecef[2] - p->origine_ecef[2]};
    double e[3];
    ge_geodetic_to_enu(&p->origine, d, e);
    *est = e[0];
    *nord = e[1];
}

static gv_tuile arrondi_cubique(double qf, double rf)
{
    double sf = -qf - rf;
    double q = round(qf), r = round(rf), s = round(sf);
    double dq = fabs(q - qf), dr = fabs(r - rf), ds = fabs(s - sf);
    if (dq > dr && dq > ds)
        q = -r - s;
    else if (dr > ds)
        r = -q - s;
    return (gv_tuile){as_i32(q), as_i32(r)};
}

gv_tuile gv_pavage_tuile_plan(const gv_pavage *p, double est, double nord)
{
    double qf = (RACINE3 / 3.0 * est - nord / 3.0) / p->rayon_m;
    double rf = (2.0 / 3.0 * nord) / p->rayon_m;
    return arrondi_cubique(qf, rf);
}

gv_tuile gv_pavage_tuile(const gv_pavage *p, const double ecef[3])
{
    double e, n;
    gv_pavage_plan(p, ecef, &e, &n);
    return gv_pavage_tuile_plan(p, e, n);
}

void gv_pavage_centre_plan(const gv_pavage *p, gv_tuile t, double *est, double *nord)
{
    double q = (double)t.q, r = (double)t.r;
    *est = p->rayon_m * RACINE3 * (q + r / 2.0);
    *nord = p->rayon_m * 1.5 * r;
}

static void point_du_plan(const gv_pavage *p, double e0, double n0, double h_m, double out[3])
{
    double e = e0, n = n0;
    double pt[3] = {p->origine_ecef[0], p->origine_ecef[1], p->origine_ecef[2]};
    for (int k = 0; k < 6; k++) {
        double enu[3] = {e, n, 0.0}, d[3], brut[3];
        ge_geodetic_from_enu(&p->origine, enu, d);
        ge_add(p->origine_ecef, d, brut);
        ge_geodetic g = ge_geodetic_from_ecef(brut);
        g.h = h_m;
        ge_geodetic_to_ecef(g, pt);
        double e1, n1;
        gv_pavage_plan(p, pt, &e1, &n1);
        if (fabs(e0 - e1) < 1e-3 && fabs(n0 - n1) < 1e-3) break;
        e += e0 - e1;
        n += n0 - n1;
    }
    out[0] = pt[0];
    out[1] = pt[1];
    out[2] = pt[2];
}

void gv_pavage_centre(const gv_pavage *p, gv_tuile t, double h_m, double out[3])
{
    double e0, n0;
    gv_pavage_centre_plan(p, t, &e0, &n0);
    point_du_plan(p, e0, n0, h_m, out);
}

void gv_pavage_sommets_plan(const gv_pavage *p, gv_tuile t, double out[6][2])
{
    double ce, cn;
    gv_pavage_centre_plan(p, t, &ce, &cn);
    for (int k = 0; k < 6; k++) {
        double az = (60.0 * (double)k) * (PI_RS / 180.0);
        out[k][0] = ce + p->rayon_m * sin(az);
        out[k][1] = cn + p->rayon_m * cos(az);
    }
}

void gv_pavage_sommets(const gv_pavage *p, gv_tuile t, double out[6][2])
{
    double s[6][2];
    gv_pavage_sommets_plan(p, t, s);
    for (int k = 0; k < 6; k++) {
        double x[3];
        point_du_plan(p, s[k][0], s[k][1], 0.0, x);
        ge_geodetic g = ge_geodetic_from_ecef(x);
        out[k][0] = g.lat * (180.0 / PI_RS);
        out[k][1] = g.lon * (180.0 / PI_RS);
    }
}

double gv_pavage_norme_hex(const gv_pavage *p, gv_tuile t, double est, double nord)
{
    double ce, cn;
    gv_pavage_centre_plan(p, t, &ce, &cn);
    double x = est - ce, y = nord - cn;
    double a = fabs(x);
    double b = fabs(0.5 * x + RACINE3 / 2.0 * y);
    double c = fabs(-0.5 * x + RACINE3 / 2.0 * y);
    return fmax(fmax(a, b), c);
}

bool gv_pavage_dans(const gv_pavage *p, gv_tuile t, double est, double nord, double marge_m)
{
    return gv_pavage_norme_hex(p, t, est, nord) <= gv_pavage_apotheme_m(p) + fmax(marge_m, 0.0);
}

double gv_pavage_distance_centre_m(const gv_pavage *p, gv_tuile t, const double ecef[3])
{
    double e, n, ce, cn;
    gv_pavage_plan(p, ecef, &e, &n);
    gv_pavage_centre_plan(p, t, &ce, &cn);
    return hypot(e - ce, n - cn);
}

bool gv_affectation_suivre(gv_affectation *a, const gv_pavage *p, double est, double nord, double marge_m,
                           gv_tuile *ancienne, gv_tuile *nouvelle)
{
    if (!isfinite(est) || !isfinite(nord)) return false;
    if (!a->has_tuile) {
        a->has_tuile = true;
        a->tuile = gv_pavage_tuile_plan(p, est, nord);
        return false;
    }
    if (gv_pavage_dans(p, a->tuile, est, nord, marge_m)) return false;
    gv_tuile t = a->tuile, n = gv_pavage_tuile_plan(p, est, nord);
    a->tuile = n;
    a->changements++;
    if (ancienne) *ancienne = t;
    if (nouvelle) *nouvelle = n;
    return true;
}
