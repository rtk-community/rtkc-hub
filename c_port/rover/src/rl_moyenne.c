/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* releve : moyenne.rs (point moyenné, règles de qualité), avec la lecture serde des époques et
 * des règles depuis une `Value` (`serde_json::from_value`, dérivation de `Deserialize`). */
#include "rover/rl_releve.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"

#define PI_ 0x1.921fb54442d18p+1

rl_regles rl_regles_default(void) { return (rl_regles){true, 5, true, true, 0.03, 10.0}; }

static int rang(const char *q, size_t n)
{
#define IS(l) (n == sizeof(l) - 1 && memcmp(q, l, n) == 0)
    if (IS("fixed")) return 5;
    if (IS("float")) return 4;
    if (IS("dgnss")) return 3;
    if (IS("autonomous")) return 2;
    return 1;
#undef IS
}

/* `f64::max` tel que le compile LLVM sur x86-64 (`maxsd` après le test des NaN) : un NaN est
 * ignoré ; à égalité (+0 et −0), le second argument est rendu. */
static double rs_max(double a, double b)
{
    if (isnan(a)) return b;
    if (isnan(b)) return a;
    return a > b ? a : b;
}

static bool is_fixed(const rl_epoque *e) { return e->qualite_n == 5 && memcmp(e->qualite, "fixed", 5) == 0; }

static double sum(const double *v, size_t n)
{
    double s = -0.0;
    for (size_t i = 0; i < n; i++) s += v[i];
    return s;
}

static bool ecart_type(const double *v, size_t n, double *out)
{
    if (n < 2) return false;
    double s = -0.0;
    for (size_t i = 0; i < n; i++) s += v[i] * v[i];
    *out = sqrt(s / (double)(n - 1));
    return true;
}

static bool moy(const double *v, size_t n, double *out)
{
    if (!n) return false;
    *out = sum(v, n) / (double)n;
    return true;
}

static void cm(ge_ds *d, double v)
{
    size_t from = d->len;
    ge_ds_fixed(d, v * 100.0, 0, 1);
    for (size_t i = from; i < d->len; i++)
        if (d->s[i] == '.') d->s[i] = ',';
    ge_ds_cat(d, " cm");
}

static void add_refus(rl_moyenne *m, ge_ds *d)
{
    m->refus = rv_xrealloc(m->refus, (m->n_refus + 1) * sizeof *m->refus);
    m->refus[m->n_refus++] = rv_ds_take(d, nullptr);
}

bool rl_moyenne_de(const rl_epoque *ep, size_t n, double hi, const rl_regles *r, rl_moyenne *out)
{
    memset(out, 0, sizeof *out);
    if (n == 0) return false;
    size_t fixes = 0;
    for (size_t i = 0; i < n; i++) fixes += is_fixed(&ep[i]);
    const rl_epoque **kept = rv_xmalloc(n * sizeof *kept);
    size_t nk = 0;
    for (size_t i = 0; i < n; i++)
        if (!r->fixe_seulement || is_fixed(&ep[i])) kept[nk++] = &ep[i];
    const rl_epoque **base = rv_xmalloc(n * sizeof *base);
    size_t nb = 0;
    if (nk == 0)
        for (size_t i = 0; i < n; i++) base[nb++] = &ep[i];
    else
        for (size_t i = 0; i < nk; i++) base[nb++] = kept[i];
    double *buf = rv_xmalloc(nb * sizeof *buf);
    double nf = (double)nb;
    for (size_t i = 0; i < nb; i++) buf[i] = base[i]->lat;
    double lat = sum(buf, nb) / nf;
    for (size_t i = 0; i < nb; i++) buf[i] = base[i]->lon;
    double lon = sum(buf, nb) / nf;
    double *hs = rv_xmalloc(nb * sizeof *hs);
    size_t nh = 0;
    for (size_t i = 0; i < nb; i++)
        if (base[i]->has_h) hs[nh++] = base[i]->h;
    bool has_h = nh > 0;
    double h = has_h ? sum(hs, nh) / (double)nh : 0.0;
    double rad = PI_ / 180.0, rayon = RL_A;
    double *ee = rv_xmalloc(nb * sizeof *ee), *nn = rv_xmalloc(nb * sizeof *nn);
    for (size_t i = 0; i < nb; i++) {
        ee[i] = (base[i]->lon - lon) * rad * rayon * cos(lat * rad);
        nn[i] = (base[i]->lat - lat) * rad * rayon;
    }
    double *uu = rv_xmalloc((nh ? nh : 1) * sizeof *uu);
    size_t nu = 0;
    if (has_h)
        for (size_t i = 0; i < nh; i++) uu[nu++] = hs[i] - h;
    out->has_ecart_e = ecart_type(ee, nb, &out->ecart_e);
    out->has_ecart_n = ecart_type(nn, nb, &out->ecart_n);
    out->has_ecart_u = ecart_type(uu, nu, &out->ecart_u);
    size_t k = 0;
    for (size_t i = 0; i < nb; i++)
        if (base[i]->has_sigma_lat && base[i]->has_sigma_lon) buf[k++] = hypot(base[i]->sigma_lat, base[i]->sigma_lon);
    out->has_sigma_h = moy(buf, k, &out->sigma_h);
    k = 0;
    for (size_t i = 0; i < nb; i++)
        if (base[i]->has_sigma_h) buf[k++] = base[i]->sigma_h;
    out->has_sigma_v = moy(buf, k, &out->sigma_v);
    bool has_age = false;
    double age_max = 0.0;
    for (size_t i = 0; i < nb; i++)
        if (base[i]->has_age) {
            age_max = has_age ? rs_max(age_max, base[i]->age) : base[i]->age;
            has_age = true;
        }
    k = 0;
    for (size_t i = 0; i < nb; i++)
        if (base[i]->has_satellites) buf[k++] = (double)base[i]->satellites;
    out->has_satellites = moy(buf, k, &out->satellites);
    const rl_epoque *qmin = base[0];
    for (size_t i = 1; i < nb; i++)
        if (rang(base[i]->qualite, base[i]->qualite_n) < rang(qmin->qualite, qmin->qualite_n)) qmin = base[i];
    out->qualite = rv_xstrndup(qmin->qualite, qmin->qualite_n);
    out->qualite_n = qmin->qualite_n;

    ge_ds d = {0};
    if (nk == 0) {
        ge_ds_cat(&d, "aucune époque en RTK fixe sur ");
        ge_ds_uint(&d, n, 0, false);
        ge_ds_cat(&d, " (qualité : ");
        ge_ds_catn(&d, out->qualite, out->qualite_n);
        ge_ds_ch(&d, ')');
        add_refus(out, &d);
    } else if (nk < r->epoques_min) {
        ge_ds_cat(&d, "trop peu d'époques");
        if (r->fixe_seulement) ge_ds_cat(&d, " fixes");
        ge_ds_cat(&d, " : ");
        ge_ds_uint(&d, nk, 0, false);
        ge_ds_cat(&d, " sur ");
        ge_ds_uint(&d, r->epoques_min, 0, false);
        ge_ds_cat(&d, " demandées");
        add_refus(out, &d);
    }
    if (r->has_dispersion_max_m && out->has_ecart_e && out->has_ecart_n) {
        double dd = hypot(out->ecart_e, out->ecart_n);
        if (dd > r->dispersion_max_m) {
            ge_ds_cat(&d, "dispersion ");
            cm(&d, dd);
            ge_ds_cat(&d, " au-delà de ");
            cm(&d, r->dispersion_max_m);
            add_refus(out, &d);
        }
    }
    if (r->has_age_max_s && has_age && age_max > r->age_max_s) {
        ge_ds_cat(&d, "corrections vieilles de ");
        ge_ds_fixed(&d, age_max, 0, 0);
        ge_ds_cat(&d, " s (au plus ");
        ge_ds_fixed(&d, r->age_max_s, 0, 0);
        ge_ds_cat(&d, " s)");
        add_refus(out, &d);
    }
    out->lat = lat;
    out->lon = lon;
    out->has_h = has_h;
    out->h = has_h ? h - hi : 0.0;
    out->hauteur_instrument = hi;
    out->epoques_recues = n;
    out->epoques = nb;
    out->part_fixe = (double)fixes / (double)n;
    out->has_age_max_s = has_age;
    out->age_max_s = age_max;
    free(kept);
    free(base);
    free(buf);
    free(hs);
    free(ee);
    free(nn);
    free(uu);
    return true;
}

void rl_moyenne_free(rl_moyenne *m)
{
    free(m->qualite);
    for (size_t i = 0; i < m->n_refus; i++) free(m->refus[i]);
    free(m->refus);
    memset(m, 0, sizeof *m);
}

static rj of(bool has, double v) { return has ? rj_f64(v) : rj_null(); }

rj rl_moyenne_json(const rl_moyenne *m)
{
    rj o = rj_obj();
    rj_set(&o, "lat", rj_f64(m->lat));
    rj_set(&o, "lon", rj_f64(m->lon));
    rj_set(&o, "h", of(m->has_h, m->h));
    rj_set(&o, "hauteur_instrument", rj_f64(m->hauteur_instrument));
    rj_set(&o, "epoques_recues", rj_u64(m->epoques_recues));
    rj_set(&o, "epoques", rj_u64(m->epoques));
    rj_set(&o, "part_fixe", rj_f64(m->part_fixe));
    rj_set(&o, "qualite", rj_strn(m->qualite, m->qualite_n));
    rj_set(&o, "ecart_e", of(m->has_ecart_e, m->ecart_e));
    rj_set(&o, "ecart_n", of(m->has_ecart_n, m->ecart_n));
    rj_set(&o, "ecart_u", of(m->has_ecart_u, m->ecart_u));
    rj_set(&o, "sigma_h", of(m->has_sigma_h, m->sigma_h));
    rj_set(&o, "sigma_v", of(m->has_sigma_v, m->sigma_v));
    rj_set(&o, "age_max_s", of(m->has_age_max_s, m->age_max_s));
    rj_set(&o, "satellites", of(m->has_satellites, m->satellites));
    rj a = rj_arr();
    for (size_t i = 0; i < m->n_refus; i++) rj_push(&a, rj_str(m->refus[i]));
    rj_set(&o, "refus", a);
    return o;
}

/* ---- Lecture serde ------------------------------------------------------------------------- */
static bool invalid_type(const rj *v, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid type: ");
    rj_unexpected(e, v);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

static bool invalid_length(size_t len, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid length ");
    ge_ds_uint(e, len, 0, false);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

static bool missing(const char *f, ge_ds *e)
{
    ge_ds_cat(e, "missing field `");
    ge_ds_cat(e, f);
    ge_ds_ch(e, '`');
    return false;
}

/* Option<f64> : null → None. */
static bool opt_f64(const rj *v, bool *has, double *out, ge_ds *e)
{
    if (v->k == RJ_NULL) {
        *has = false;
        return true;
    }
    *has = true;
    return rj_de_f64(v, out, e);
}

/* Champs d'Epoque, dans l'ordre de déclaration. */
enum { F_LAT, F_LON, F_H, F_QUALITE, F_SLAT, F_SLON, F_SH, F_AGE, F_SATS, F_N };
static const char *const EP_FIELDS[F_N] = {"lat", "lon", "h", "qualite", "sigma_lat", "sigma_lon", "sigma_h", "age",
                                           "satellites"};

static bool ep_field(rl_epoque *o, int f, const rj *v, ge_ds *e)
{
    switch (f) {
    case F_LAT: return rj_de_f64(v, &o->lat, e);
    case F_LON: return rj_de_f64(v, &o->lon, e);
    case F_H: return opt_f64(v, &o->has_h, &o->h, e);
    case F_QUALITE: {
        const char *p;
        size_t n;
        if (!rj_de_str(v, &p, &n, e)) return false;
        free(o->qualite);
        o->qualite = rv_xstrndup(p, n);
        o->qualite_n = n;
        return true;
    }
    case F_SLAT: return opt_f64(v, &o->has_sigma_lat, &o->sigma_lat, e);
    case F_SLON: return opt_f64(v, &o->has_sigma_lon, &o->sigma_lon, e);
    case F_SH: return opt_f64(v, &o->has_sigma_h, &o->sigma_h, e);
    case F_AGE: return opt_f64(v, &o->has_age, &o->age, e);
    case F_SATS: {
        if (v->k == RJ_NULL) {
            o->has_satellites = false;
            return true;
        }
        uint64_t u;
        if (!rj_de_uint(v, UINT32_MAX, "u32", &u, e)) return false;
        o->has_satellites = true;
        o->satellites = (uint32_t)u;
        return true;
    }
    }
    return false;
}

static bool epoque_from(const rj *v, rl_epoque *o, ge_ds *e)
{
    memset(o, 0, sizeof *o);
    if (v->k == RJ_OBJ) {
        bool seen[F_N] = {false};
        for (size_t i = 0; i < v->o.n; i++) {
            int f = -1;
            for (int k = 0; k < F_N; k++)
                if (strlen(EP_FIELDS[k]) == v->o.kv[i].kn && memcmp(EP_FIELDS[k], v->o.kv[i].k, v->o.kv[i].kn) == 0) f = k;
            if (f < 0) continue;
            if (!ep_field(o, f, &v->o.kv[i].v, e)) return false;
            seen[f] = true;
        }
        if (!seen[F_LAT]) return missing("lat", e);
        if (!seen[F_LON]) return missing("lon", e);
        if (!seen[F_QUALITE]) return missing("qualite", e);
        return true;
    }
    if (v->k == RJ_ARR) {
        for (int f = 0; f < F_N; f++) {
            if ((size_t)f >= v->a.n) {
                if (f == F_LAT || f == F_LON || f == F_QUALITE)
                    return invalid_length((size_t)f, "struct Epoque with 9 elements", e);
                continue;
            }
            if (!ep_field(o, f, &v->a.v[f], e)) return false;
        }
        if (v->a.n > F_N) return invalid_length(v->a.n, "fewer elements in array", e);
        return true;
    }
    return invalid_type(v, "struct Epoque", e);
}

void rl_epoques_free(rl_epoque *ep, size_t n)
{
    for (size_t i = 0; i < n; i++) free(ep[i].qualite);
    free(ep);
}

bool rl_epoques_from_json(const rj *v, rl_epoque **out, size_t *n, ge_ds *e)
{
    *out = nullptr;
    *n = 0;
    if (v->k != RJ_ARR) return invalid_type(v, "a sequence", e);
    rl_epoque *ep = rv_xmalloc((v->a.n ? v->a.n : 1) * sizeof *ep);
    for (size_t i = 0; i < v->a.n; i++) {
        if (!epoque_from(&v->a.v[i], &ep[i], e)) {
            free(ep[i].qualite);
            rl_epoques_free(ep, i);
            return false;
        }
    }
    *out = ep;
    *n = v->a.n;
    return true;
}

enum { R_FIXE, R_MIN, R_DISP, R_AGE, R_N };
static const char *const RG_FIELDS[R_N] = {"fixe_seulement", "epoques_min", "dispersion_max_m", "age_max_s"};

static bool rg_field(rl_regles *o, int f, const rj *v, ge_ds *e)
{
    switch (f) {
    case R_FIXE: return rj_de_bool(v, &o->fixe_seulement, e);
    case R_MIN: return rj_de_uint(v, UINT64_MAX, "usize", &o->epoques_min, e);
    case R_DISP: return opt_f64(v, &o->has_dispersion_max_m, &o->dispersion_max_m, e);
    case R_AGE: return opt_f64(v, &o->has_age_max_s, &o->age_max_s, e);
    }
    return false;
}

bool rl_regles_from_json(const rj *v, rl_regles *o, ge_ds *e)
{
    *o = rl_regles_default();
    if (v->k == RJ_OBJ) {
        for (size_t i = 0; i < v->o.n; i++)
            for (int k = 0; k < R_N; k++)
                if (strlen(RG_FIELDS[k]) == v->o.kv[i].kn && memcmp(RG_FIELDS[k], v->o.kv[i].k, v->o.kv[i].kn) == 0 &&
                    !rg_field(o, k, &v->o.kv[i].v, e))
                    return false;
        return true;
    }
    if (v->k == RJ_ARR) {
        for (int f = 0; f < R_N && (size_t)f < v->a.n; f++)
            if (!rg_field(o, f, &v->a.v[f], e)) return false;
        if (v->a.n > R_N) return invalid_length(v->a.n, "fewer elements in array", e);
        return true;
    }
    return invalid_type(v, "struct Regles", e);
}
