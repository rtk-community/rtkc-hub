/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* releve : geodesie.rs, geoide.rs, implantation.rs, repere.rs et `position_fr` (lib.rs). Mêmes
 * opérations, dans le même ordre, que le Rust (libm de la glibc des deux côtés). */
#include "rover/rl_releve.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_geo.h"
#include "gnss_codec/gc_rs.h"

#define PI_ 0x1.921fb54442d18p+1
#define FRAC_PI_2_ 0x1.921fb54442d18p+0
#define FRAC_PI_4_ 0x1.921fb54442d18p-1

static double e2(void) { return RL_F * (2.0 - RL_F); }
static double e1(void) { return sqrt(e2()); }

/* ---- geodesie ------------------------------------------------------------------------------ */
bool rl_projection_parse(const char *s, size_t n, rl_projection *out)
{
    size_t a, b;
    gc_str_trim(s, n, &a, &b);
    char *u = rv_xmalloc(b - a + 1);
    size_t m = 0;
    for (size_t i = a; i < b; i++) {
        char c = s[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c == '-' || c == ' ' || c == '_') continue;
        u[m++] = c;
    }
    u[m] = 0;
    const char *p = u;
    size_t pn = m;
    if (pn >= 5 && memcmp(p, "EPSG:", 5) == 0) {
        p += 5;
        pn -= 5;
    }
    bool ok = false;
#define IS(lit) (pn == sizeof(lit) - 1 && memcmp(p, lit, pn) == 0)
    if (IS("L93") || IS("LAMBERT93") || IS("RGF93LAMBERT93") || IS("2154")) {
        *out = RL_L93;
        ok = true;
    } else {
        uint64_t z = 0;
        bool got;
        if (pn >= 2 && p[0] == 'C' && p[1] == 'C') {
            got = ge_parse_uint(ge_sv_of(p + 2, pn - 2), 255, &z);
        } else {
            uint64_t code;
            got = ge_parse_uint(ge_sv_of(p, pn), 65535, &code) && code >= 3900 && code - 3900 <= 255;
            if (got) z = code - 3900;
        }
        if (got && z >= 42 && z <= 50) {
            *out = (rl_projection){false, (uint8_t)z};
            ok = true;
        }
    }
#undef IS
    free(u);
    return ok;
}

void rl_projection_name(rl_projection p, char out[16])
{
    if (p.l93)
        memcpy(out, "Lambert-93", 11);
    else
        snprintf(out, 16, "CC%u", (unsigned)p.cc);
}

uint16_t rl_projection_epsg(rl_projection p) { return p.l93 ? 2154 : (uint16_t)(3900 + p.cc); }

rl_projection rl_projection_cc_for(double lat)
{
    return (rl_projection){false, gc_f64_as_u8(gc_clamp(round(lat), 42.0, 50.0))};
}

typedef struct {
    double lon0, x0, y0, n, af, rho0;
} lcc;

static double t_of(double phi)
{
    double es = e1() * sin(phi);
    return tan(FRAC_PI_4_ - phi / 2.0) / pow((1.0 - es) / (1.0 + es), e1() / 2.0);
}

static double m_of(double phi)
{
    double s = sin(phi);
    return cos(phi) / sqrt(1.0 - e2() * (s * s));
}

static lcc lcc_new(double lat0, double lon0, double lat1, double lat2, double x0, double y0)
{
    double p0 = gc_to_radians(lat0), p1 = gc_to_radians(lat1), p2 = gc_to_radians(lat2);
    double m1 = m_of(p1), m2 = m_of(p2);
    double t0 = t_of(p0), t1 = t_of(p1), t2 = t_of(p2);
    double n = (log(m1) - log(m2)) / (log(t1) - log(t2));
    double af = RL_A * m1 / (n * pow(t1, n));
    return (lcc){gc_to_radians(lon0), x0, y0, n, af, af * pow(t0, n)};
}

static lcc params(rl_projection p)
{
    if (p.l93) return lcc_new(46.5, 3.0, 49.0, 44.0, 700000.0, 6600000.0);
    double lat0 = (double)p.cc;
    return lcc_new(lat0, 3.0, lat0 - 0.75, lat0 + 0.75, 1700000.0, ((double)p.cc - 41.0) * 1000000.0 + 200000.0);
}

rl_plan rl_projection_forward(rl_projection p, double lat, double lon)
{
    lcc l = params(p);
    double phi = gc_to_radians(lat);
    double rho = l.af * pow(t_of(phi), l.n);
    double theta = l.n * (gc_to_radians(lon) - l.lon0);
    return (rl_plan){
        l.x0 + rho * sin(theta),
        l.y0 + l.rho0 - rho * cos(theta),
        rho * l.n / (RL_A * m_of(phi)),
        gc_to_degrees(theta),
    };
}

void rl_projection_inverse(rl_projection p, double x, double y, double *lat, double *lon)
{
    lcc l = params(p);
    double dx = x - l.x0;
    double dy = l.rho0 - (y - l.y0);
    double rho = copysign(hypot(dx, dy), l.n);
    double t = pow(rho / l.af, 1.0 / l.n);
    double theta = atan2(dx, dy);
    double lo = theta / l.n + l.lon0;
    double phi = FRAC_PI_2_ - 2.0 * atan(t);
    for (int k = 0; k < 30; k++) {
        double es = e1() * sin(phi);
        double next = FRAC_PI_2_ - 2.0 * atan(t * pow((1.0 - es) / (1.0 + es), e1() / 2.0));
        bool done = fabs(next - phi) < 1e-14;
        phi = next;
        if (done) break;
    }
    *lat = gc_to_degrees(phi);
    *lon = gc_to_degrees(lo);
}

/* ---- geoide -------------------------------------------------------------------------------- */
static double le_f64(const uint8_t *b)
{
    uint64_t u = 0;
    for (int k = 7; k >= 0; k--) u = (u << 8) | b[k];
    double d;
    memcpy(&d, &u, sizeof d);
    return d;
}

static uint32_t le_u32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

bool rl_grid_parse(const uint8_t *b, size_t n, rl_grid *g, const char **why)
{
    if (n < 48 || memcmp(b, "MGRD", 4) != 0 || b[4] != 1 || b[5] != 0) {
        *why = "grille : en-tête MGRD version 1 attendu";
        return false;
    }
    uint64_t cols = le_u32(b + 40), rows = le_u32(b + 44);
    /* `48 + 4 * cols * rows` en usize, à repli (profil release) */
    uint64_t want = 48u + 4u * cols * rows;
    if (cols < 2 || rows < 2 || (uint64_t)n != want) {
        *why = "grille : taille incohérente";
        return false;
    }
    size_t cnt = (n - 48) / 4;
    g->vals = rv_xmalloc(cnt * sizeof *g->vals);
    for (size_t i = 0; i < cnt; i++) {
        uint32_t u = le_u32(b + 48 + 4 * i);
        memcpy(&g->vals[i], &u, 4);
    }
    g->lon0 = le_f64(b + 8);
    g->lat0 = le_f64(b + 16);
    g->dlon = le_f64(b + 24);
    g->dlat = le_f64(b + 32);
    g->cols = (size_t)cols;
    g->rows = (size_t)rows;
    return true;
}

void rl_grid_free(rl_grid *g)
{
    free(g->vals);
    g->vals = nullptr;
}

bool rl_grid_value(const rl_grid *g, double lat, double lon, double *out)
{
    double x = (lon - g->lon0) / g->dlon;
    double y = (g->lat0 - lat) / g->dlat;
    double xmax = (double)(g->cols - 1), ymax = (double)(g->rows - 1);
    const double EPS = 1e-9;
    if (!(x > -EPS && y > -EPS && x < xmax + EPS && y < ymax + EPS)) return false;
    x = gc_clamp(x, 0.0, xmax);
    y = gc_clamp(y, 0.0, ymax);
    uint64_t i = gc_f64_as_u64(floor(x)), j = gc_f64_as_u64(floor(y));
    if (i > g->cols - 2) i = g->cols - 2;
    if (j > g->rows - 2) j = g->rows - 2;
    double fx = x - (double)i, fy = y - (double)j;
#define V(c, r) ((double)g->vals[(r) * g->cols + (c)])
    double top = V(i, j) * (1.0 - fx) + V(i + 1, j) * fx;
    double bottom = V(i, j + 1) * (1.0 - fx) + V(i + 1, j + 1) * fx;
#undef V
    *out = top * (1.0 - fy) + bottom * fy;
    return true;
}

/* Grilles embarquées : tableaux engendrés à la construction (rover/outils/bin2c.c). */
extern const unsigned char RL_RAF20_BIN[];
extern const size_t RL_RAF20_LEN;
extern const unsigned char RL_RAC23_BIN[];
extern const size_t RL_RAC23_LEN;

static rl_grid G_RAF20, G_RAC23;
static bool G_RAF20_OK, G_RAC23_OK;

static void must(const unsigned char *b, size_t n, rl_grid *g, bool *ok, const char *what)
{
    if (*ok) return;
    const char *why;
    if (!rl_grid_parse(b, n, g, &why)) {
        fprintf(stderr, "%s : %s\n", what, why);
        abort();
    }
    *ok = true;
    /* Libérées à la sortie du programme (valgrind) ; rl_grids_release reste appelable avant. */
    static bool registered;
    if (!registered) registered = atexit(rl_grids_release) == 0;
}

const rl_grid *rl_raf20(void)
{
    must(RL_RAF20_BIN, RL_RAF20_LEN, &G_RAF20, &G_RAF20_OK, "RAF20");
    return &G_RAF20;
}

const rl_grid *rl_rac23(void)
{
    must(RL_RAC23_BIN, RL_RAC23_LEN, &G_RAC23, &G_RAC23_OK, "RAC23");
    return &G_RAC23;
}

void rl_grids_release(void)
{
    if (G_RAF20_OK) rl_grid_free(&G_RAF20);
    if (G_RAC23_OK) rl_grid_free(&G_RAC23);
    G_RAF20_OK = G_RAC23_OK = false;
}

bool rl_altitude_ngf(double lat, double lon, bool has_h, double h_ell, rl_altitude *out)
{
    double n;
    if (rl_grid_value(rl_rac23(), lat, lon, &n)) {
        out->grille = "RAC23";
        out->systeme = "NGF-IGN78";
    } else if (rl_grid_value(rl_raf20(), lat, lon, &n)) {
        out->grille = "RAF20";
        out->systeme = "NGF-IGN69";
    } else
        return false;
    out->n = n;
    out->has_h = has_h;
    out->h = has_h ? h_ell - n : 0.0;
    return true;
}

static double r(double v, int d)
{
    double m = d == 3 ? 1000.0 : 10000.0;
    return round(v * m) / m;
}

rj rl_position_fr(double lat, double lon, bool has_h, double h_ell)
{
    if (!(lat >= 41.0 && lat <= 51.6) || !(lon >= -6.0 && lon <= 10.0)) return rj_null();
    rl_plan l93 = rl_projection_forward(RL_L93, lat, lon);
    rl_projection cc = rl_projection_cc_for(lat);
    rl_plan pc = rl_projection_forward(cc, lat, lon);
    rl_altitude a;
    bool ngf = rl_altitude_ngf(lat, lon, has_h, h_ell, &a);
    rj o = rj_obj();
    rj_set(&o, "repere", rj_str(RL_REPERE));
    rj l = rj_obj();
    rj_set(&l, "e", rj_f64(r(l93.e, 3)));
    rj_set(&l, "n", rj_f64(r(l93.n, 3)));
    rj_set(&o, "lambert93", l);
    rj c = rj_obj();
    char name[16];
    rl_projection_name(cc, name);
    rj_set(&c, "zone", rj_str(name));
    rj_set(&c, "epsg", rj_u64(rl_projection_epsg(cc)));
    rj_set(&c, "e", rj_f64(r(pc.e, 3)));
    rj_set(&c, "n", rj_f64(r(pc.n, 3)));
    rj_set(&o, "cc", c);
    if (ngf) {
        rj al = rj_obj();
        rj_set(&al, "h", a.has_h ? rj_f64(r(a.h, 3)) : rj_null());
        rj_set(&al, "n", rj_f64(r(a.n, 4)));
        rj_set(&al, "grille", rj_str(a.grille));
        rj_set(&al, "systeme", rj_str(a.systeme));
        rj_set(&o, "altitude", al);
    } else
        rj_set(&o, "altitude", rj_null());
    return o;
}

/* ---- implantation -------------------------------------------------------------------------- */
rl_vers_point rl_vers_point_de(rl_pt pos, rl_pt cible)
{
    double de = cible.e - pos.e, dn = cible.n - pos.n;
    double g = gc_to_degrees(atan2(de, dn));
    if (g < 0.0) g += 360.0;
    rl_vers_point v = {hypot(de, dn), g, de, dn, false, 0.0};
    if (pos.has_alt && cible.has_alt) {
        v.has_dalt = true;
        v.dalt_m = cible.alt - pos.alt;
    }
    return v;
}

bool rl_vers_ligne_de(rl_pt pos, rl_pt a, rl_pt b, rl_vers_ligne *out)
{
    double ux = b.e - a.e, uy = b.n - a.n;
    double l = hypot(ux, uy);
    if (l < 1e-6) return false;
    ux = ux / l;
    uy = uy / l;
    double px = pos.e - a.e, py = pos.n - a.n;
    double s = px * ux + py * uy;
    double d = px * uy - py * ux;
    double along = gc_clamp(s, 0.0, l);
    double dist = hypot(px - along * ux, py - along * uy);
    *out = (rl_vers_ligne){s, d, l, dist, false, 0.0};
    if (a.has_alt && b.has_alt) {
        out->has_alt_projet = true;
        out->alt_projet = a.alt + (b.alt - a.alt) * gc_clamp(s / l, 0.0, 1.0);
    }
    return true;
}

bool rl_intersection(rl_pt a1, rl_pt a2, rl_pt b1, rl_pt b2, rl_croisement *out)
{
    double dxa = a2.e - a1.e, dna = a2.n - a1.n;
    double dxb = b2.e - b1.e, dnb = b2.n - b1.n;
    double det = dxa * dnb - dna * dxb;
    double la = hypot(dxa, dna);
    double lb = hypot(dxb, dnb);
    if (la < 1e-6 || lb < 1e-6 || fabs(det) < 1e-3 * la * lb) return false;
    double t = ((b1.e - a1.e) * dnb - (b1.n - a1.n) * dxb) / det;
    double s = ((b1.e - a1.e) * dna - (b1.n - a1.n) * dxa) / det;
    double cs = (dxa * dxb + dna * dnb) / (la * lb);
    double angle = fabs(gc_to_degrees(atan2(det / (la * lb), cs)));
    out->point = (rl_pt){a1.e + t * dxa, a1.n + t * dna, false, 0.0};
    if (a1.has_alt && a2.has_alt) {
        out->point.has_alt = true;
        out->point.alt = a1.alt + (a2.alt - a1.alt) * t;
    }
    out->angle_deg = angle;
    out->t = t;
    out->s = s;
    return true;
}

rj rl_vers_point_json(const rl_vers_point *v)
{
    rj o = rj_obj();
    rj_set(&o, "distance_m", rj_f64(v->distance_m));
    rj_set(&o, "gisement_deg", rj_f64(v->gisement_deg));
    rj_set(&o, "de_m", rj_f64(v->de_m));
    rj_set(&o, "dn_m", rj_f64(v->dn_m));
    rj_set(&o, "dalt_m", v->has_dalt ? rj_f64(v->dalt_m) : rj_null());
    return o;
}

rj rl_vers_ligne_json(const rl_vers_ligne *v)
{
    rj o = rj_obj();
    rj_set(&o, "abscisse_m", rj_f64(v->abscisse_m));
    rj_set(&o, "ecart_m", rj_f64(v->ecart_m));
    rj_set(&o, "longueur_m", rj_f64(v->longueur_m));
    rj_set(&o, "distance_segment_m", rj_f64(v->distance_segment_m));
    rj_set(&o, "alt_projet", v->has_alt_projet ? rj_f64(v->alt_projet) : rj_null());
    return o;
}

/* ---- repere -------------------------------------------------------------------------------- */
static const double MAS = 1e-3 / 3600.0 * PI_ / 180.0;
static const double T0[3] = {0.0538, 0.0518, -0.0822};
static const double TD[3] = {0.0001, 0.0, -0.0017};
static const double R0[3] = {2.106, 12.740, -20.592};
static const double RD[3] = {0.081, 0.490, -0.792};
static const double D0 = 2.25, DD = 0.11, EPOCH0 = 2015.0;

bool rl_repere_parse(const char *s, size_t n, rl_repere *out)
{
    char k[64];
    size_t m = 0;
    bool too_long = false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        bool an = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!an) continue;
        if (m >= sizeof k - 1) {
            too_long = true;
            break;
        }
        k[m++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
    }
    if (too_long) return false;
    k[m] = 0;
    if (!strcmp(k, "ITRF2020") || !strcmp(k, "IGS20") || !strcmp(k, "ITRF")) {
        *out = RL_ITRF2020;
        return true;
    }
    if (!strcmp(k, "ETRF2000") || !strcmp(k, "ETRS89") || !strcmp(k, "RGF93") || !strcmp(k, "RGF93V2") ||
        !strcmp(k, "RGF93V2B")) {
        *out = RL_ETRF2000;
        return true;
    }
    return false;
}

void rl_geodesique_vers_xyz(double lat_deg, double lon_deg, double h, double out[3])
{
    double lat = gc_to_radians(lat_deg), lon = gc_to_radians(lon_deg);
    double n = RL_A / sqrt(1.0 - e2() * sin(lat) * sin(lat));
    out[0] = (n + h) * cos(lat) * cos(lon);
    out[1] = (n + h) * cos(lat) * sin(lon);
    out[2] = (n * (1.0 - e2()) + h) * sin(lat);
}

void rl_xyz_vers_geodesique(const double p[3], double *lat_o, double *lon_o, double *h_o)
{
    double x = p[0], y = p[1], z = p[2];
    double lon = atan2(y, x);
    double rho = hypot(x, y);
    double lat = atan2(z, rho * (1.0 - e2()));
    double h = 0.0;
    for (int k = 0; k < 10; k++) {
        double s = sin(lat);
        double n = RL_A / sqrt(1.0 - e2() * s * s);
        double c = cos(lat);
        if (fabs(c) < 1e-12) {
            h = fabs(z) - RL_A * (1.0 - RL_F);
            break;
        }
        h = rho / c - n;
        lat = atan2(z, rho * (1.0 - e2() * n / (n + h)));
    }
    *lat_o = gc_to_degrees(lat);
    *lon_o = gc_to_degrees(lon);
    *h_o = h;
}

static void helmert(const double p[3], const double t[3], const double r[3], double d, double o[3])
{
    o[0] = p[0] + t[0] + d * p[0] - r[2] * p[1] + r[1] * p[2];
    o[1] = p[1] + t[1] + r[2] * p[0] + d * p[1] - r[0] * p[2];
    o[2] = p[2] + t[2] - r[1] * p[0] + r[0] * p[1] + d * p[2];
}

void rl_itrf2020_vers_rgf93(const double p[3], double year, double out[3])
{
    double dt = year - EPOCH0;
    double t[3] = {T0[0] + TD[0] * dt, T0[1] + TD[1] * dt, T0[2] + TD[2] * dt};
    double r[3] = {(R0[0] + RD[0] * dt) * MAS, (R0[1] + RD[1] * dt) * MAS, (R0[2] + RD[2] * dt) * MAS};
    helmert(p, t, r, (D0 + DD * dt) * 1e-9, out);
}

void rl_rgf93_vers_itrf2020(const double p[3], double year, double out[3])
{
    double x[3] = {p[0], p[1], p[2]};
    for (int k = 0; k < 3; k++) {
        double y[3];
        rl_itrf2020_vers_rgf93(x, year, y);
        for (int i = 0; i < 3; i++) x[i] -= y[i] - p[i];
    }
    out[0] = x[0];
    out[1] = x[1];
    out[2] = x[2];
}

void rl_deplacer(double lat, double lon, double h, double year, rl_repere depuis, double *lat2, double *lon2,
                 double *h2, double *ecart)
{
    double xyz[3], out[3];
    rl_geodesique_vers_xyz(lat, lon, h, xyz);
    if (depuis == RL_ITRF2020)
        rl_itrf2020_vers_rgf93(xyz, year, out);
    else
        memcpy(out, xyz, sizeof out);
    rl_xyz_vers_geodesique(out, lat2, lon2, h2);
    double s = -0.0;
    for (int i = 0; i < 3; i++) {
        double d = out[i] - xyz[i];
        s += d * d;
    }
    *ecart = sqrt(s);
}

/* `s.get(a..b)` exact : None si b > len ou hors limite de caractère. */
static bool sget(ge_sv s, size_t a, size_t b, ge_sv *out)
{
    if (a > b || b > s.n) return false;
    ge_sv t;
    if (!ge_sv_get_from(s, a, &t) || !ge_sv_get_from(s, b, &t)) return false;
    *out = (ge_sv){s.p + a, b - a};
    return true;
}

static ge_sv sget_or_empty(ge_sv s, size_t a, size_t b)
{
    ge_sv o;
    return sget(s, a, b, &o) ? o : (ge_sv){"", 0};
}

static ge_sv sget_from_or_empty(ge_sv s, size_t a)
{
    ge_sv o;
    return ge_sv_get_from(s, a, &o) ? o : (ge_sv){"", 0};
}

static bool eq_upper(ge_sv a, ge_sv upper_b)
{
    if (a.n != upper_b.n) return false;
    for (size_t i = 0; i < a.n; i++) {
        char c = a.p[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c != upper_b.p[i]) return false;
    }
    return true;
}

bool rl_pco_antex(const char *texte, size_t tn, const char *antenne, size_t an, const char *radome, size_t rn,
                  const char *frequence, size_t fn, rl_pco *out)
{
    ge_sv ant = ge_sv_trim(ge_sv_of(antenne, an));
    ge_sv dem = ge_sv_trim(ge_sv_of(radome, rn));
    ge_sv rad = dem.n ? dem : ge_sv_of("NONE", 4);
    if (ant.n == 0) return false;
    ge_sv fr = ge_sv_trim(ge_sv_of(frequence, fn));
    char *voulu = rv_xstrndup(fr.p, fr.n);
    for (size_t i = 0; i < fr.n; i++)
        if (voulu[i] >= 'a' && voulu[i] <= 'z') voulu[i] = (char)(voulu[i] - 32);
    ge_sv vsv = {voulu, fr.n};
    bool bonne = false, dans = false, found = false;
    ge_lines it;
    ge_lines_init(&it, texte, tn);
    ge_sv ligne;
    while (ge_lines_next(&it, &ligne)) {
        ge_sv et = ge_sv_trim(sget_from_or_empty(ligne, 60));
        if (ge_sv_eq(et, "TYPE / SERIAL NO")) {
            ge_sv gauche = sget_or_empty(ligne, 0, 60);
            ge_sv type_lu = ge_sv_trim(sget_or_empty(gauche, 0, 16));
            ge_sv lu = ge_sv_trim(sget_or_empty(gauche, 16, 20));
            ge_sv radome_lu = lu.n ? lu : ge_sv_of("NONE", 4);
            bonne = ge_sv_eq_ignore_ascii_case(type_lu, ant) && ge_sv_eq_ignore_ascii_case(radome_lu, rad);
            dans = false;
        } else if (ge_sv_eq(et, "END OF ANTENNA")) {
            bonne = false;
            dans = false;
        } else if (bonne && ge_sv_eq(et, "START OF FREQUENCY")) {
            ge_sv nom = ge_sv_trim(sget_or_empty(ligne, 0, 60));
            dans = vsv.n == 0 || eq_upper(nom, vsv);
        } else if (ge_sv_eq(et, "END OF FREQUENCY")) {
            dans = false;
        } else if (bonne && dans && ge_sv_eq(et, "NORTH / EAST / UP")) {
            ge_ws_iter w = ge_ws(sget_or_empty(ligne, 0, 60));
            double v[3];
            int k = 0;
            ge_sv tok;
            while (k < 3 && ge_ws_next(&w, &tok)) {
                double x;
                if (ge_parse_f64(tok, &x) && isfinite(x)) v[k++] = x;
            }
            if (k == 3) {
                out->nord_m = v[0] / 1000.0;
                out->est_m = v[1] / 1000.0;
                out->haut_m = v[2] / 1000.0;
                found = true;
            }
            break; /* `?` sur un nombre manquant rend None, sinon retour : la boucle s'arrête */
        }
    }
    free(voulu);
    return found;
}

void rl_au_sol(double lat, double lon, double h_centre, double hauteur_arp, rl_pco pco, double *lat2, double *lon2,
               double *h2)
{
    double lat_r = gc_to_radians(lat);
    double s = sin(lat_r);
    double w2 = 1.0 - e2() * s * s;
    double n = RL_A / sqrt(w2);
    double m = RL_A * (1.0 - e2()) / pow(w2, 1.5);
    double dlat = fabs(m) < 1.0 ? 0.0 : gc_to_degrees(-pco.nord_m / m);
    double c = cos(lat_r);
    double dlon = (fabs(c) < 1e-8 || fabs(n) < 1.0) ? 0.0 : gc_to_degrees(-pco.est_m / (n * c));
    double arp = fmax(hauteur_arp, 0.0);
    *lat2 = lat + dlat;
    *lon2 = lon + dlon;
    *h2 = h_centre - arp - pco.haut_m;
}
