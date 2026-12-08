/* Parité de gnss_engine::frames::rtcm (lot 2d). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_frames_rtcm.h"

static void h1021_out(sb_t *o, const gc_helmert1021 *m)
{
    sb_x(o, m->source_name, m->source_name_len);
    sb_x(o, m->target_name, m->target_name_len);
    sb_u(o, m->system_id);
    sb_u(o, m->utilized_msgs);
    sb_u(o, m->plate_number);
    sb_u(o, m->computation);
    sb_u(o, m->height_indicator);
    const double v[11] = {m->validity_lat_deg, m->validity_lon_deg, m->validity_dlat_deg, m->validity_dlon_deg,
                          m->dx_m, m->dy_m, m->dz_m, m->r1_arcsec, m->r2_arcsec, m->r3_arcsec, m->ds_ppm};
    for (int k = 0; k < 11; k++) sb_fc(o, v[k]);
    sb_of(o, m->has_source_a_m, m->source_a_m);
    sb_of(o, m->has_source_b_m, m->source_b_m);
    sb_of(o, m->has_target_a_m, m->target_a_m);
    sb_of(o, m->has_target_b_m, m->target_b_m);
    sb_u(o, m->hor_quality);
    sb_u(o, m->ver_quality);
    uint8_t buf[GC_TRANSFO_MAX_LEN];
    size_t len;
    gc_transfo_error e;
    if (gc_encode_1021(m, buf, sizeof buf, &len, &e) == GC_OK) {
        sb_x(o, buf, len);
    } else {
        char t[512];
        size_t n = gc_transfo_error_format(&e, t, sizeof t);
        sb_tok(o, "E");
        sb_x(o, t, n);
    }
}

static void res1023_out(sb_t *o, const gc_residuals1023 *m)
{
    sb_u(o, m->system_id);
    sb_b(o, m->horizontal_shift);
    sb_b(o, m->vertical_shift);
    const double v[7] = {m->origin_lat_deg, m->origin_lon_deg, m->spacing_lat_deg, m->spacing_lon_deg,
                         m->mean_dlat_arcsec, m->mean_dlon_arcsec, m->mean_dh_m};
    for (int k = 0; k < 7; k++) sb_fc(o, v[k]);
    for (int k = 0; k < GC_POINTS_GRILLE; k++) {
        sb_fc(o, m->points[k].dlat_arcsec);
        sb_fc(o, m->points[k].dlon_arcsec);
        sb_fc(o, m->points[k].dh_m);
    }
    sb_u(o, m->hor_interp);
    sb_u(o, m->ver_interp);
    sb_u(o, m->hor_quality);
    sb_u(o, m->ver_quality);
    sb_u(o, m->mjd);
}

static void of_rc(sb_t *o, int rc, double v)
{
    if (rc == GC_OK)
        sb_f(o, v);
    else
        sb_none(o);
}

static bool h_parse(tr_t *in, sb_t *out)
{
    size_t n;
    const char *s = (const char *)tr_x(in, &n);
    uint8_t sid = (uint8_t)tr_u(in);
    if (in->err) return false;
    ge_convention_rotation cv;
    if (ge_convention_rotation_parse(s, n, &cv) == GC_OK)
        sb_b(out, cv == GE_ROT_ROTATION_REPERE);
    else
        sb_none(out);
    ge_projection_france p;
    int rc = ge_projection_france_parse(s, n, &p);
    if (rc == GC_OK) {
        sb_u(out, ge_projection_france_epsg(p));
        gc_lcc2sp1026 l;
        ge_projection_france_lcc_1026(p, sid, &l);
        sb_u(out, l.system_id);
        sb_u(out, l.projection_type);
        const double v[6] = {l.lat_false_origin_deg, l.lon_false_origin_deg, l.lat_sp1_deg, l.lat_sp2_deg,
                             l.easting_false_origin_m, l.northing_false_origin_m};
        for (int k = 0; k < 6; k++) sb_f(out, v[k]);
    } else if (rc == GC_NONE) {
        sb_none(out);
    } else
        return false;
    return true;
}

static bool h_lcc(tr_t *in, sb_t *out)
{
    gc_lcc2sp1026 p = {0};
    p.lat_false_origin_deg = tr_f(in);
    p.lon_false_origin_deg = tr_f(in);
    p.lat_sp1_deg = tr_f(in);
    p.lat_sp2_deg = tr_f(in);
    p.easting_false_origin_m = tr_f(in);
    p.northing_false_origin_m = tr_f(in);
    ge_lcc l = ge_lcc_from_1026(&p);
    uint64_t n = tr_u(in);
    for (uint64_t k = 0; k < n && !in->err; k++) {
        double lat = tr_f(in), lon = tr_f(in), e, nn, a, b;
        ge_lcc_forward(&l, lat, lon, &e, &nn);
        sb_fc(out, e);
        sb_fc(out, nn);
        ge_lcc_inverse(&l, e, nn, &a, &b);
        sb_fc(out, a);
        sb_fc(out, b);
        double e2 = tr_f(in), n2 = tr_f(in);
        ge_lcc_inverse(&l, e2, n2, &a, &b);
        sb_fc(out, a);
        sb_fc(out, b);
    }
    return !in->err;
}

static bool h_1021(tr_t *in, sb_t *out)
{
    ge_repere_base rep = tr_b(in) ? GE_REPERE_ITRF2020 : ge_repere_base_of(GE_FRAME_ETRF2000);
    double annee = tr_f(in);
    ge_convention_rotation cv = tr_b(in) ? GE_ROT_ROTATION_REPERE : GE_ROT_VECTEUR_POSITION;
    uint8_t sid = (uint8_t)tr_u(in);
    double lat = tr_f(in), lon = tr_f(in), d = tr_f(in);
    bool avec = tr_b(in);
    double p[3];
    tr_v3(in, p);
    if (in->err) return false;
    ge_zone z = ge_zone_robuste(lat, lon, d);
    sb_fc(out, z.lat_origine);
    sb_fc(out, z.lon_origine);
    sb_fc(out, z.dlat);
    sb_fc(out, z.dlon);
    gc_helmert1021 m;
    ge_helmert_1021(rep, annee, cv, sid, z, avec, &m);
    h1021_out(out, &m);
    double q[3];
    ge_appliquer_1021(&m, GE_ROT_VECTEUR_POSITION, p, q);
    sb_v3(out, q);
    ge_appliquer_1021(&m, GE_ROT_ROTATION_REPERE, p, q);
    sb_v3(out, q);
    return true;
}

static bool h_grille(tr_t *in, sb_t *out)
{
    uint64_t how = tr_u(in);
    ge_grille_reguliere g;
    ge_string err = {0};
    int rc;
    if (how == 0) {
        double lat = tr_f(in), lon = tr_f(in), dlat = tr_f(in), dlon = tr_f(in);
        size_t cols = (size_t)tr_u(in), rows = (size_t)tr_u(in), nv = (size_t)tr_u(in);
        if (in->err || nv > 1000000) return false;
        double *v = case_alloc((nv ? nv : 1) * sizeof *v);
        for (size_t k = 0; k < nv; k++) v[k] = tr_f(in);
        rc = ge_grille_new(lat, lon, dlat, dlon, cols, rows, v, nv, &g, &err);
    } else if (how == 1) {
        size_t n;
        const uint8_t *b = tr_x(in, &n);
        rc = ge_grille_parse_mgrd(b, n, &g, &err);
    } else if (how == 2) {
        size_t n;
        const char *s = (const char *)tr_x(in, &n);
        rc = ge_grille_parse_texte(s, n, &g, &err);
    } else {
        uint64_t k = tr_u(in);
        size_t n;
        const uint8_t *b = tr_x(in, &n);
        const char *path = k == 3 ? "build/inexistant/grille.bin" : k == 4 ? "build" : "build/c-grille.tmp";
        if (k < 3) {
            FILE *f = fopen(path, "wb");
            if (!f) return false;
            bool w = n == 0 || fwrite(b, 1, n, f) == n;
            if (fclose(f) != 0 || !w) return false;
        }
        rc = ge_grille_charger(path, &g, &err);
        if (k < 3) remove(path);
    }
    if (in->err) {
        if (rc == GC_OK) ge_grille_free(&g);
        ge_string_free(&err);
        return false;
    }
    uint64_t nq = tr_u(in);
    if (rc == GC_ERR_DOMAIN) {
        sb_tok(out, "E");
        sb_x(out, err.s, err.len);
        ge_string_free(&err);
        return nq == 0 && !in->err;
    }
    if (rc != GC_OK) return false;
    sb_u(out, 0);
    bool ok = true;
    for (uint64_t k = 0; k < nq && !in->err; k++) {
        double lat = tr_f(in), lon = tr_f(in), v = 0;
        int r = ge_grille_ondulation(&g, lat, lon, &v);
        if (r != GC_OK && r != GC_NONE) ok = false;
        of_rc(out, r, v);
    }
    /* 1023 */
    double clat = tr_f(in), clon = tr_f(in), elat = tr_f(in), elon = tr_f(in);
    uint8_t sid = (uint8_t)tr_u(in);
    uint16_t mjd = (uint16_t)tr_u(in);
    ge_grille_geoide gg = ge_grille_as(&g);
    ge_hauteurs1023 h;
    ge_erreur_grille e;
    rc = ge_residus_1023(&gg, clat, clon, elat, elon, sid, mjd, &h, &e);
    uint64_t n2 = tr_u(in);
    if (rc == GC_OK) {
        sb_u(out, 0);
        sb_fc(out, h.ecart_crete_m);
        res1023_out(out, &h.message);
        uint8_t buf[GC_TRANSFO_MAX_LEN];
        size_t len;
        gc_transfo_error te;
        if (gc_encode_1023(&h.message, buf, sizeof buf, &len, &te) != GC_OK) ok = false;
        sb_x(out, buf, len);
        gc_residuals1023 back;
        if (gc_decode_1023(buf, len, &back, &te) != GC_OK) ok = false;
        for (uint64_t k = 0; k < n2 && !in->err; k++) {
            double la = tr_f(in), lo = tr_f(in), v = 0;
            int r1 = ge_dh_interpole(&back, la, lo, &v);
            of_rc(out, r1, v);
            r1 = ge_dh_interpole(&h.message, la, lo, &v);
            of_rc(out, r1, v);
        }
    } else if (rc == GC_ERR_DOMAIN) {
        char t[512];
        size_t n = ge_erreur_grille_format(&e, t, sizeof t);
        sb_tok(out, "E");
        sb_x(out, t, n);
        ok = ok && n2 == 0;
    } else
        ok = false;
    ge_grille_free(&g);
    return ok && !in->err;
}

static bool h_dh(tr_t *in, sb_t *out)
{
    gc_residuals1023 m = {0};
    m.vertical_shift = true;
    m.origin_lat_deg = tr_f(in);
    m.origin_lon_deg = tr_f(in);
    m.spacing_lat_deg = tr_f(in);
    m.spacing_lon_deg = tr_f(in);
    m.mean_dh_m = tr_f(in);
    for (int k = 0; k < GC_POINTS_GRILLE; k++) m.points[k].dh_m = tr_f(in);
    for (size_t k = 0; k < 16; k++) {
        double a, b;
        ge_noeud_grille(m.origin_lat_deg, m.origin_lon_deg, m.spacing_lat_deg, m.spacing_lon_deg, k, &a, &b);
        sb_fc(out, a);
        sb_fc(out, b);
    }
    uint64_t n = tr_u(in);
    for (uint64_t k = 0; k < n && !in->err; k++) {
        double la = tr_f(in), lo = tr_f(in), v = 0;
        int r1 = ge_dh_interpole(&m, la, lo, &v);
        of_rc(out, r1, v);
    }
    return !in->err;
}

const handler_t FRAMES_RTCM_HANDLERS[] = {{"fr_parse", h_parse}, {"fr_lcc", h_lcc}, {"fr_1021", h_1021},
                                          {"fr_grille", h_grille}, {"fr_dh", h_dh}, {nullptr, nullptr}};
