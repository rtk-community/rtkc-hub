/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parité du port de releve (lot D) : géodésie, géoïde, implantation, moyenne, repères, `fr`,
 * opérations JSON. Format du corpus : oracle-rover/src/releve.rs. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "rover/rl_releve.h"

static rl_projection zone_in(tr_t *in)
{
    const char *t;
    size_t n;
    if (tr_peek(in, &t, &n) && n == 1 && t[0] == 'L') {
        (void)tr_tok(in, &t, &n);
        return RL_L93;
    }
    return (rl_projection){false, (uint8_t)tr_u(in)};
}

static void zone_out(sb_t *o, rl_projection p)
{
    if (p.l93)
        sb_tok(o, "L");
    else
        sb_u(o, p.cc);
}

static void x_str(sb_t *o, const char *s, size_t n) { sb_x(o, s, n); }

static void x_rj(sb_t *o, const rj *v)
{
    size_t n;
    char *s = rj_to_string(v, &n);
    sb_x(o, s, n);
    free(s);
}

static bool h_proj_parse(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    rl_projection p;
    if (rl_projection_parse((const char *)s, n, &p)) {
        zone_out(out, p);
        char b[16];
        rl_projection_name(p, b);
        x_str(out, b, strlen(b));
        sb_u(out, rl_projection_epsg(p));
    } else
        sb_none(out);
    return true;
}

static bool h_cc_for(tr_t *in, sb_t *out)
{
    zone_out(out, rl_projection_cc_for(tr_f(in)));
    return true;
}

static bool h_forward(tr_t *in, sb_t *out)
{
    rl_projection p = zone_in(in);
    double lat = tr_f(in), lon = tr_f(in);
    rl_plan pl = rl_projection_forward(p, lat, lon);
    sb_fc(out, pl.e);
    sb_fc(out, pl.n);
    sb_fc(out, pl.k);
    sb_fc(out, pl.convergence_deg);
    return true;
}

static bool h_inverse(tr_t *in, sb_t *out)
{
    rl_projection p = zone_in(in);
    double e = tr_f(in), n = tr_f(in), lat, lon;
    rl_projection_inverse(p, e, n, &lat, &lon);
    sb_fc(out, lat);
    sb_fc(out, lon);
    return true;
}

static bool h_grid(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *b = tr_x(in, &n);
    size_t np = (size_t)tr_u(in);
    rl_grid g;
    const char *why;
    if (!rl_grid_parse(b, n, &g, &why)) {
        sb_tok(out, "E");
        x_str(out, why, strlen(why));
        return true;
    }
    sb_tok(out, "G");
    sb_f(out, g.lon0);
    sb_f(out, g.lat0);
    sb_f(out, g.dlon);
    sb_f(out, g.dlat);
    sb_u(out, g.cols);
    sb_u(out, g.rows);
    for (size_t k = 0; k < np; k++) {
        double lat = tr_f(in), lon = tr_f(in), v;
        bool ok = rl_grid_value(&g, lat, lon, &v);
        if (ok && isnan(v)) v = NAN;
        sb_of(out, ok, v);
    }
    rl_grid_free(&g);
    return true;
}

static bool h_altitude(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), h = 0;
    bool hh = !tr_none(in);
    if (hh) h = tr_f(in);
    rl_altitude a;
    if (!rl_altitude_ngf(lat, lon, hh, h, &a)) {
        sb_none(out);
        return true;
    }
    x_str(out, a.grille, strlen(a.grille));
    x_str(out, a.systeme, strlen(a.systeme));
    sb_fc(out, a.n);
    if (a.has_h)
        sb_fc(out, a.h);
    else
        sb_none(out);
    return true;
}

static bool h_position_fr(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), h = 0;
    bool hh = !tr_none(in);
    if (hh) h = tr_f(in);
    rj v = rl_position_fr(lat, lon, hh, h);
    x_rj(out, &v);
    rj_free(&v);
    return true;
}

static rl_pt pt_in(tr_t *in)
{
    rl_pt p = {0};
    p.e = tr_f(in);
    p.n = tr_f(in);
    p.has_alt = !tr_none(in);
    if (p.has_alt) p.alt = tr_f(in);
    return p;
}

static void ofc(sb_t *o, bool has, double v)
{
    if (has)
        sb_fc(o, v);
    else
        sb_none(o);
}

static bool h_vers_point(tr_t *in, sb_t *out)
{
    rl_pt a = pt_in(in), b = pt_in(in);
    rl_vers_point v = rl_vers_point_de(a, b);
    sb_fc(out, v.distance_m);
    sb_fc(out, v.gisement_deg);
    sb_fc(out, v.de_m);
    sb_fc(out, v.dn_m);
    ofc(out, v.has_dalt, v.dalt_m);
    rj j = rl_vers_point_json(&v);
    x_rj(out, &j);
    rj_free(&j);
    return true;
}

static bool h_vers_ligne(tr_t *in, sb_t *out)
{
    rl_pt p = pt_in(in), a = pt_in(in), b = pt_in(in);
    /* Le Rust panique quand la longueur est NaN (`clamp`), voir le README. */
    if (isnan(hypot(b.e - a.e, b.n - a.n))) {
        sb_tok(out, "P");
        return true;
    }
    rl_vers_ligne l;
    if (!rl_vers_ligne_de(p, a, b, &l)) {
        sb_none(out);
        return true;
    }
    sb_fc(out, l.abscisse_m);
    sb_fc(out, l.ecart_m);
    sb_fc(out, l.longueur_m);
    sb_fc(out, l.distance_segment_m);
    ofc(out, l.has_alt_projet, l.alt_projet);
    rj j = rl_vers_ligne_json(&l);
    x_rj(out, &j);
    rj_free(&j);
    return true;
}

static bool h_intersection(tr_t *in, sb_t *out)
{
    rl_pt a = pt_in(in), b = pt_in(in), c = pt_in(in), d = pt_in(in);
    rl_croisement k;
    if (!rl_intersection(a, b, c, d, &k)) {
        sb_none(out);
        return true;
    }
    sb_fc(out, k.point.e);
    sb_fc(out, k.point.n);
    ofc(out, k.point.has_alt, k.point.alt);
    sb_fc(out, k.angle_deg);
    sb_fc(out, k.t);
    sb_fc(out, k.s);
    return true;
}

static bool opt_f(tr_t *in, double *v)
{
    if (tr_none(in)) return false;
    *v = tr_f(in);
    return true;
}

static bool h_moyenne(tr_t *in, sb_t *out)
{
    size_t n = (size_t)tr_u(in);
    rl_epoque *ep = calloc(n ? n : 1, sizeof *ep);
    for (size_t i = 0; i < n; i++) {
        rl_epoque *e = &ep[i];
        e->lat = tr_f(in);
        e->lon = tr_f(in);
        e->has_h = opt_f(in, &e->h);
        size_t qn;
        uint8_t *q = tr_x(in, &qn);
        e->qualite = rv_xstrndup((const char *)q, qn);
        e->qualite_n = qn;
        e->has_sigma_lat = opt_f(in, &e->sigma_lat);
        e->has_sigma_lon = opt_f(in, &e->sigma_lon);
        e->has_sigma_h = opt_f(in, &e->sigma_h);
        e->has_age = opt_f(in, &e->age);
        e->has_satellites = !tr_none(in);
        if (e->has_satellites) e->satellites = (uint32_t)tr_u(in);
    }
    rl_regles r;
    r.fixe_seulement = tr_b(in);
    r.epoques_min = tr_u(in);
    r.has_dispersion_max_m = opt_f(in, &r.dispersion_max_m);
    r.has_age_max_s = opt_f(in, &r.age_max_s);
    double hi = tr_f(in);
    rl_moyenne m;
    if (!rl_moyenne_de(ep, n, hi, &r, &m)) {
        sb_none(out);
    } else {
        sb_fc(out, m.lat);
        sb_fc(out, m.lon);
        ofc(out, m.has_h, m.h);
        sb_fc(out, m.hauteur_instrument);
        sb_u(out, m.epoques_recues);
        sb_u(out, m.epoques);
        sb_fc(out, m.part_fixe);
        x_str(out, m.qualite, m.qualite_n);
        ofc(out, m.has_ecart_e, m.ecart_e);
        ofc(out, m.has_ecart_n, m.ecart_n);
        ofc(out, m.has_ecart_u, m.ecart_u);
        ofc(out, m.has_sigma_h, m.sigma_h);
        ofc(out, m.has_sigma_v, m.sigma_v);
        ofc(out, m.has_age_max_s, m.age_max_s);
        ofc(out, m.has_satellites, m.satellites);
        sb_u(out, m.n_refus);
        for (size_t i = 0; i < m.n_refus; i++) x_str(out, m.refus[i], strlen(m.refus[i]));
        rj j = rl_moyenne_json(&m);
        x_rj(out, &j);
        rj_free(&j);
        rl_moyenne_free(&m);
    }
    rl_epoques_free(ep, n);
    return true;
}

static bool h_repere_parse(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *s = tr_x(in, &n);
    rl_repere r;
    if (rl_repere_parse((const char *)s, n, &r))
        sb_u(out, r == RL_ITRF2020 ? 0 : 1);
    else
        sb_none(out);
    return true;
}

static bool h_xyz(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), h = tr_f(in), o[3];
    rl_geodesique_vers_xyz(lat, lon, h, o);
    for (int k = 0; k < 3; k++) sb_fc(out, o[k]);
    return true;
}

static bool h_geod(tr_t *in, sb_t *out)
{
    double p[3] = {tr_f(in), tr_f(in), tr_f(in)}, a, b, c;
    rl_xyz_vers_geodesique(p, &a, &b, &c);
    sb_fc(out, a);
    sb_fc(out, b);
    sb_fc(out, c);
    return true;
}

static bool h_helmert(tr_t *in, sb_t *out)
{
    double p[3], year;
    p[0] = tr_f(in);
    p[1] = tr_f(in);
    p[2] = tr_f(in);
    year = tr_f(in);
    double q[3], r[3];
    rl_itrf2020_vers_rgf93(p, year, q);
    rl_rgf93_vers_itrf2020(p, year, r);
    for (int k = 0; k < 3; k++) sb_fc(out, q[k]);
    for (int k = 0; k < 3; k++) sb_fc(out, r[k]);
    return true;
}

static bool h_deplacer(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), h = tr_f(in), year = tr_f(in);
    rl_repere dep = tr_u(in) == 0 ? RL_ITRF2020 : RL_ETRF2000;
    double a, b, c, e;
    rl_deplacer(lat, lon, h, year, dep, &a, &b, &c, &e);
    sb_fc(out, a);
    sb_fc(out, b);
    sb_fc(out, c);
    sb_fc(out, e);
    return true;
}

static bool h_au_sol(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), h = tr_f(in), arp = tr_f(in);
    rl_pco p;
    p.nord_m = tr_f(in);
    p.est_m = tr_f(in);
    p.haut_m = tr_f(in);
    double a, b, c;
    rl_au_sol(lat, lon, h, arp, p, &a, &b, &c);
    sb_fc(out, a);
    sb_fc(out, b);
    sb_fc(out, c);
    return true;
}

static bool h_pco_antex(tr_t *in, sb_t *out)
{
    size_t tn, an, rn, fn;
    uint8_t *t = tr_x(in, &tn), *a = tr_x(in, &an), *r = tr_x(in, &rn), *f = tr_x(in, &fn);
    rl_pco p;
    if (rl_pco_antex((const char *)t, tn, (const char *)a, an, (const char *)r, rn, (const char *)f, fn, &p)) {
        sb_f(out, p.nord_m);
        sb_f(out, p.est_m);
        sb_f(out, p.haut_m);
    } else
        sb_none(out);
    return true;
}

static bool h_call(tr_t *in, sb_t *out)
{
    size_t n, rn;
    uint8_t *s = tr_x(in, &n);
    char *r = rl_call((const char *)s, n, &rn);
    sb_x(out, r, rn);
    free(r);
    return true;
}

const handler_t RELEVE_HANDLERS[] = {
    {"rl_proj_parse", h_proj_parse}, {"rl_cc_for", h_cc_for}, {"rl_proj_forward", h_forward},
    {"rl_proj_inverse", h_inverse}, {"rl_grid", h_grid}, {"rl_altitude", h_altitude},
    {"rl_position_fr", h_position_fr}, {"rl_vers_point", h_vers_point}, {"rl_vers_ligne", h_vers_ligne},
    {"rl_intersection", h_intersection}, {"rl_moyenne", h_moyenne}, {"rl_repere_parse", h_repere_parse},
    {"rl_xyz", h_xyz}, {"rl_geod", h_geod}, {"rl_helmert", h_helmert}, {"rl_deplacer", h_deplacer},
    {"rl_au_sol", h_au_sol}, {"rl_pco_antex", h_pco_antex}, {"rl_call", h_call}, {nullptr, nullptr}};
