/* Parité de gnss_engine::models et gnss_engine::tides (lot 2c). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_models.h"
#include "gnss_engine/ge_tides.h"

/* ---- Lecture commune au lot 2c ------------------------------------------------------------ */
ge_epoch tr_epoch(tr_t *in)
{
    ge_epoch e;
    e.sec = tr_i(in);
    e.frac = tr_f(in);
    return e;
}
void tr_v3(tr_t *in, double v[3])
{
    for (int k = 0; k < 3; k++) v[k] = tr_f(in);
}
void sb_v3(sb_t *b, const double v[3])
{
    for (int k = 0; k < 3; k++) sb_fc(b, v[k]);
}
ge_geodetic tr_geo(tr_t *in)
{
    ge_geodetic g;
    g.lat = tr_f(in);
    g.lon = tr_f(in);
    g.h = tr_f(in);
    return g;
}
gc_constellation tr_sys(tr_t *in) { return cidx((int64_t)tr_u(in)); }

bool tr_vtec(tr_t *in, gc_vtec *v)
{
    v->quality_tecu = tr_f(in);
    v->n_layers = (size_t)tr_u(in);
    if (v->n_layers > 64) return false;
    v->layers = case_alloc((v->n_layers + 1) * sizeof *v->layers);
    for (size_t l = 0; l < v->n_layers; l++) {
        gc_vtec_layer *L = &v->layers[l];
        L->height_km = tr_f(in);
        L->degree = (uint8_t)tr_u(in);
        L->order = (uint8_t)tr_u(in);
        for (int w = 0; w < 2; w++) {
            size_t nr = (size_t)tr_u(in);
            if (nr > 4096) return false;
            gc_f64_row *rows = case_alloc((nr + 1) * sizeof *rows);
            for (size_t r = 0; r < nr; r++) {
                rows[r].n = (size_t)tr_u(in);
                if (rows[r].n > 4096) return false;
                rows[r].v = case_alloc((rows[r].n + 1) * sizeof(double));
                for (size_t k = 0; k < rows[r].n; k++) rows[r].v[k] = tr_f(in);
            }
            if (w == 0) {
                L->cos = rows;
                L->n_cos = nr;
            } else {
                L->sin = rows;
                L->n_sin = nr;
            }
        }
    }
    return !in->err;
}

/* Modèle d'antenne : à libérer par ge_antenna_model_free. */
bool tr_antenna(tr_t *in, ge_antenna_model *a)
{
    if (ge_antenna_model_init(a) != GC_OK) return false;
    size_t nl;
    uint8_t *name = tr_x(in, &nl);
    if (nl) {
        a->name.s = malloc(nl + 1);
        if (!a->name.s) return false;
        memcpy(a->name.s, name, nl);
        a->name.s[nl] = 0;
        a->name.len = nl;
    }
    size_t np = (size_t)tr_u(in);
    for (size_t i = 0; i < np && !in->err; i++) {
        ge_ant_key k = {(uint32_t)tr_u(in), (uint8_t)tr_u(in)};
        double v[3];
        tr_v3(in, v);
        if (ge_antenna_set_pco(a, k, v) != GC_OK) return false;
    }
    a->zen[0] = tr_f(in);
    a->zen[1] = tr_f(in);
    a->zen[2] = tr_f(in);
    a->dazi = tr_f(in);
    size_t nv = (size_t)tr_u(in);
    for (size_t i = 0; i < nv && !in->err; i++) {
        ge_ant_key k = {(uint32_t)tr_u(in), (uint8_t)tr_u(in)};
        ge_ant_pcv *p = ge_antenna_pcv_entry(a, k);
        if (!p) return false;
        size_t n = (size_t)tr_u(in);
        if (n > 100000) return false;
        double *v = case_alloc((n + 1) * sizeof *v);
        for (size_t j = 0; j < n; j++) v[j] = tr_f(in);
        if (ge_ant_pcv_set_noazi(p, v, n) != GC_OK) return false;
        size_t nr = (size_t)tr_u(in);
        for (size_t r = 0; r < nr && !in->err; r++) {
            size_t m = (size_t)tr_u(in);
            if (m > 100000) return false;
            double *w = case_alloc((m + 1) * sizeof *w);
            for (size_t j = 0; j < m; j++) w[j] = tr_f(in);
            if (ge_ant_pcv_push_azi(p, w, m) != GC_OK) return false;
        }
    }
    return !in->err;
}

/* ---- Gestionnaires ---------------------------------------------------------------------------- */
static bool h_vec(tr_t *in, sb_t *out)
{
    double a[3], b[3], r[3];
    tr_v3(in, a);
    tr_v3(in, b);
    double k = tr_f(in);
    sb_fc(out, ge_dot(a, b));
    sb_fc(out, ge_norm(a));
    ge_cross(a, b, r);
    sb_v3(out, r);
    ge_sub(a, b, r);
    sb_v3(out, r);
    ge_add(a, b, r);
    sb_v3(out, r);
    ge_scale(a, k, r);
    sb_v3(out, r);
    ge_unit(b, r);
    sb_v3(out, r);
    return true;
}

static bool h_geom(tr_t *in, sb_t *out)
{
    double p[3], s[3], r[3], e[3], n[3], u[3];
    tr_v3(in, p);
    ge_geodetic geo = tr_geo(in);
    tr_v3(in, s);
    double tau = tr_f(in);
    ge_geodetic fg = ge_geodetic_from_ecef(p);
    sb_fc(out, fg.lat);
    sb_fc(out, fg.lon);
    sb_fc(out, fg.h);
    ge_geodetic_to_ecef(geo, r);
    sb_v3(out, r);
    ge_geodetic_enu_axes(&geo, e, n, u);
    sb_v3(out, e);
    sb_v3(out, n);
    sb_v3(out, u);
    ge_geodetic_to_enu(&geo, s, r);
    sb_v3(out, r);
    ge_geodetic_from_enu(&geo, p, r);
    sb_v3(out, r);
    double az, el;
    ge_azimuth_elevation(&fg, p, s, &az, &el);
    sb_fc(out, az);
    sb_fc(out, el);
    ge_sagnac_rotate(s, tau, r);
    sb_v3(out, r);
    double sr[3];
    double rr = ge_geometric_range(p, s, e, sr);
    sb_fc(out, rr);
    sb_v3(out, e);
    sb_v3(out, sr);
    return true;
}

static bool h_atm(tr_t *in, sb_t *out)
{
    ge_geodetic geo = tr_geo(in);
    double rh = tr_f(in), el = tr_f(in), doy = tr_f(in), az = tr_f(in), hk = tr_f(in);
    double a, b, c;
    ge_saastamoinen_zenith(&geo, rh, &a, &b);
    sb_fc(out, a);
    sb_fc(out, b);
    ge_niell_mapping(&geo, el, doy, &a, &b);
    sb_fc(out, a);
    sb_fc(out, b);
    sb_fc(out, ge_gradient_mapping(el));
    ge_pierce_point(&geo, az, el, hk, &a, &b, &c);
    sb_fc(out, a);
    sb_fc(out, b);
    sb_fc(out, c);
    sb_fc(out, ge_iono_delay_m(rh * 50.0, 1.57542e9 + doy));
    return true;
}

static bool h_sun(tr_t *in, sb_t *out)
{
    ge_epoch t = tr_epoch(in);
    double st[3], v[3], s[3], m[3], r[3], ex[3], ey[3], ez[3];
    tr_v3(in, st);
    double theta = tr_f(in);
    tr_v3(in, v);
    sb_fc(out, ge_day_of_year(t));
    ge_sun_moon_ecef(t, s, m);
    sb_v3(out, s);
    sb_v3(out, m);
    ge_rotz(v, theta, r);
    sb_v3(out, r);
    ge_solid_tide_body(st, s, GE_GM_SUN, r);
    sb_v3(out, r);
    ge_solid_tide_body(st, m, GE_GM_MOON, r);
    sb_v3(out, r);
    ge_solid_tide(st, t, r);
    sb_v3(out, r);
    ge_satellite_axes(v, s, ex, ey, ez);
    sb_v3(out, ex);
    sb_v3(out, ey);
    sb_v3(out, ez);
    return true;
}

static bool h_windup(tr_t *in, sb_t *out)
{
    double st[3], sat[3], sun[3];
    tr_v3(in, st);
    ge_geodetic geo = tr_geo(in);
    tr_v3(in, sat);
    tr_v3(in, sun);
    bool has = !tr_none(in);
    double prev = has ? tr_f(in) : 0.0;
    sb_fc(out, ge_phase_windup(st, &geo, sat, sun, has, prev));
    return true;
}

static bool h_legendre(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    double x = tr_f(in);
    double *p;
    if (ge_legendre_normalized(n, x, &p) != GC_OK) return false;
    for (size_t i = 0; i < (n + 1) * (n + 1); i++) sb_fc(out, p[i]);
    free(p);
    return true;
}

static bool h_vtec(tr_t *in, sb_t *out)
{
    gc_vtec v;
    if (!tr_vtec(in, &v)) return false;
    double la = tr_f(in), lo = tr_f(in), sod = tr_f(in), r;
    int rc = ge_vtec_eval(&v, la, lo, sod, &r);
    if (rc == GC_NONE)
        sb_none(out);
    else if (rc == GC_OK)
        sb_fc(out, r);
    else
        return false;
    return true;
}

static void sb_fb(sb_t *out, const ge_antenna_fallback *f)
{
    sb_u(out, f->sys);
    sb_u(out, f->band);
    sb_u(out, f->used_sys);
    sb_u(out, f->used_band);
}

static bool h_antenna(tr_t *in, sb_t *out)
{
    ge_antenna_model a, copy;
    bool ok = tr_antenna(in, &a);
    if (!ok) {
        ge_antenna_model_free(&a);
        return false;
    }
    if (ge_antenna_model_clone(&copy, &a) != GC_OK) {
        ge_antenna_model_free(&a);
        return false;
    }
    sb_b(out, ge_antenna_model_eq(&copy, &a));
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; q < nq && !in->err; q++) {
        gc_constellation sys = tr_sys(in);
        uint8_t band = (uint8_t)tr_u(in);
        double az = tr_f(in), el = tr_f(in), sat[3], rcv[3], sun[3];
        tr_v3(in, sat);
        tr_v3(in, rcv);
        tr_v3(in, sun);
        ge_ant_key k;
        bool fb;
        if (ge_antenna_lookup(&a, sys, band, &k, &fb) == GC_OK) {
            sb_u(out, k.sys);
            sb_u(out, k.band);
            sb_b(out, fb);
        } else {
            sb_none(out);
        }
        ge_antenna_fallback f;
        if (ge_antenna_fallback_for(&a, sys, band, &f) == GC_OK)
            sb_fb(out, &f);
        else
            sb_none(out);
        sb_fc(out, ge_antenna_receiver_correction(&copy, sys, band, az, el));
        sb_fc(out, ge_antenna_satellite_correction(&a, sys, band, sat, rcv, sun));
    }
    ge_antenna_fallback used[70];
    size_t nu = ge_antenna_fallbacks_used(&a, used);
    sb_u(out, nu);
    for (size_t i = 0; i < nu; i++) sb_fb(out, &used[i]);
    ge_ant_key e[70];
    size_t ne = ge_fallback_log_entries(&copy, e);
    sb_u(out, ne);
    for (size_t i = 0; i < ne; i++) {
        sb_u(out, e[i].sys);
        sb_u(out, e[i].band);
    }
    ge_fallback_log_clear(&a);
    sb_u(out, ge_antenna_fallbacks_used(&copy, used));
    ge_antenna_model_free(&a);
    ge_antenna_model_free(&copy);
    return true;
}

static void sb_args(sb_t *out, const ge_arguments_maree *a)
{
    sb_fc(out, a->tau);
    sb_fc(out, a->s);
    sb_fc(out, a->s_date);
    sb_fc(out, a->h);
    sb_fc(out, a->p);
    sb_fc(out, a->n_prime);
    sb_fc(out, a->ps);
}

static bool h_iers(tr_t *in, sb_t *out)
{
    double h = tr_f(in), t = tr_f(in), st[3], sun[3], moon[3], r[3];
    tr_v3(in, st);
    tr_v3(in, sun);
    tr_v3(in, moon);
    double lat = tr_f(in);
    ge_arguments_maree a = ge_arguments_maree_new(h, t);
    sb_args(out, &a);
    ge_solid_tide_iers(st, sun, moon, h, t, r);
    sb_v3(out, r);
    ge_permanent_tide_enu(lat, r);
    sb_v3(out, r);
    double f[11], u[11];
    ge_corrections_nodales(lat * 3.0, f, u);
    for (int j = 0; j < 11; j++) {
        sb_fc(out, f[j]);
        sb_fc(out, u[j]);
    }
    return true;
}

static bool tr_ocean(tr_t *in, ge_ocean_loading *o)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    o->station.s = (char *)s;
    o->station.len = n;
    for (int c = 0; c < 3; c++)
        for (int j = 0; j < 11; j++) o->amp[c][j] = tr_f(in);
    for (int c = 0; c < 3; c++)
        for (int j = 0; j < 11; j++) o->phase_deg[c][j] = tr_f(in);
    o->nodal = tr_b(in);
    return !in->err;
}

static bool h_tepoch(tr_t *in, sb_t *out)
{
    ge_epoch t = tr_epoch(in);
    double st[3], r[3];
    tr_v3(in, st);
    ge_geodetic geo = tr_geo(in);
    double xp = tr_f(in), yp = tr_f(in), annee = tr_f(in);
    ge_ocean_loading oc;
    if (!tr_ocean(in, &oc)) return false;
    bool has_ocean = tr_b(in), has_pole = tr_b(in);
    ge_arguments_maree a = ge_arguments_maree_from_epoch(t);
    sb_args(out, &a);
    double args[11];
    ge_arguments_blq(t, args);
    for (int j = 0; j < 11; j++) sb_fc(out, args[j]);
    ge_tides_solid_tide(st, t, r);
    sb_v3(out, r);
    double xm, ym;
    ge_mean_pole_arcsec(annee, &xm, &ym);
    sb_fc(out, xm);
    sb_fc(out, ym);
    sb_fc(out, ge_annee_decimale(t));
    ge_pole_tide_enu(geo.lat, geo.lon, xp, yp, annee, r);
    sb_v3(out, r);
    ge_ocean_displacement_enu(&oc, t, r);
    sb_v3(out, r);
    ge_ocean_displacement(&oc, &geo, t, r);
    sb_v3(out, r);
    ge_station_tides stt = {has_ocean ? &oc : nullptr, has_pole, xp, yp};
    ge_station_tides_displacement(&stt, &geo, t, r);
    sb_v3(out, r);
    return true;
}

static bool h_blq(tr_t *in, sb_t *out)
{
    size_t n;
    char *text = (char *)tr_x(in, &n);
    ge_blq b;
    if (ge_parse_blq(text, n, &b) != GC_OK) return false;
    sb_u(out, b.n_stations);
    for (size_t i = 0; i < b.n_stations; i++) {
        const ge_ocean_loading *s = &b.stations[i];
        sb_x(out, s->station.s, s->station.len);
        for (int c = 0; c < 3; c++)
            for (int j = 0; j < 11; j++) sb_f(out, s->amp[c][j]);
        for (int c = 0; c < 3; c++)
            for (int j = 0; j < 11; j++) sb_f(out, s->phase_deg[c][j]);
        sb_b(out, s->nodal);
    }
    sb_u(out, b.n_rejets);
    for (size_t i = 0; i < b.n_rejets; i++) sb_x(out, b.rejets[i].s, b.rejets[i].len);
    size_t nq = (size_t)tr_u(in);
    for (size_t q = 0; q < nq && !in->err; q++) {
        size_t qn;
        char *qs = (char *)tr_x(in, &qn);
        const ge_ocean_loading *s = ge_blq_station(&b, qs, qn);
        if (s)
            sb_u(out, (uint64_t)(s - b.stations));
        else
            sb_none(out);
    }
    ge_blq_free(&b);
    return !in->err;
}

const handler_t MODELS_HANDLERS[] = {
    {"m_vec", h_vec},         {"m_geom", h_geom},     {"m_atm", h_atm},     {"m_sun", h_sun},
    {"m_windup", h_windup},   {"m_legendre", h_legendre}, {"m_vtec", h_vtec}, {"m_antenna", h_antenna},
    {"t_iers", h_iers},       {"t_epoch", h_tepoch},  {"t_blq", h_blq},     {nullptr, nullptr},
};
