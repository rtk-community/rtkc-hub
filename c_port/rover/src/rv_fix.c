/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : fix.rs (voir rv_fix.h). */
#include "rover/rv_fix.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_nmea.h"
#include "gnss_codec/gc_rs.h"

static const double KNOT_MPS = 1852.0 / 3600.0;

rv_quality rv_quality_from_gga(uint8_t c) { return c <= 8 ? (rv_quality)c : RV_Q_UNKNOWN; }

bool rv_quality_is_position(rv_quality q)
{
    return q == RV_Q_AUTONOMOUS || q == RV_Q_DGNSS || q == RV_Q_PPS || q == RV_Q_FIXED || q == RV_Q_FLOAT ||
           q == RV_Q_DEAD_RECKONING;
}

const char *rv_quality_name(rv_quality q)
{
    static const char *const N[] = {"none", "autonomous", "dgnss", "pps", "fixed", "float", "dead_reckoning",
                                    "manual", "simulation", "unknown"};
    return N[q];
}

void rv_fix_free(rv_fix *f)
{
    free(f->satellites);
    f->satellites = nullptr;
    f->n_satellites = 0;
}

rv_fix rv_fix_clone(const rv_fix *f)
{
    rv_fix c = *f;
    if (f->n_satellites) {
        c.satellites = rv_xmalloc(f->n_satellites * sizeof *c.satellites);
        memcpy(c.satellites, f->satellites, f->n_satellites * sizeof *c.satellites);
    } else
        c.satellites = nullptr;
    return c;
}

static rj of(bool h, double v) { return h ? rj_f64(v) : rj_null(); }
static rj ou(bool h, uint64_t v) { return h ? rj_u64(v) : rj_null(); }

static rj by_const(const uint32_t *v, uint32_t mask)
{
    rj o = rj_obj();
    for (int c = 0; c < RV_NCONST; c++)
        if (mask >> c & 1) rj_set(&o, rv_const_name((rv_const)c), rj_u64(v[c]));
    return o;
}

rj rv_fix_json(const rv_fix *f)
{
    rj o = rj_obj();
    rj_set(&o, "valid", rj_bool(f->valid));
    rj_set(&o, "quality", rj_str(rv_quality_name(f->quality)));
    rj_set(&o, "quality_code", ou(f->has_quality_code, f->quality_code));
    rj_set(&o, "lat", of(f->has_lat, f->lat));
    rj_set(&o, "lon", of(f->has_lon, f->lon));
    rj_set(&o, "height_msl_m", of(f->has_height_msl_m, f->height_msl_m));
    rj_set(&o, "height_ellipsoidal_m", of(f->has_height_ellipsoidal_m, f->height_ellipsoidal_m));
    rj_set(&o, "geoid_separation_m", of(f->has_geoid_separation_m, f->geoid_separation_m));
    rj_set(&o, "sigma_lat_m", of(f->has_sigma_lat_m, f->sigma_lat_m));
    rj_set(&o, "sigma_lon_m", of(f->has_sigma_lon_m, f->sigma_lon_m));
    rj_set(&o, "sigma_height_m", of(f->has_sigma_height_m, f->sigma_height_m));
    rj_set(&o, "hdop", of(f->has_hdop, f->hdop));
    rj_set(&o, "pdop", of(f->has_pdop, f->pdop));
    rj_set(&o, "vdop", of(f->has_vdop, f->vdop));
    rj_set(&o, "correction_age_s", of(f->has_correction_age_s, f->correction_age_s));
    rj_set(&o, "reference_station_id", ou(f->has_reference_station_id, f->reference_station_id));
    rj_set(&o, "speed_mps", of(f->has_speed_mps, f->speed_mps));
    rj_set(&o, "course_deg", of(f->has_course_deg, f->course_deg));
    rj_set(&o, "utc_time", f->has_utc_time ? rj_str(f->utc_time) : rj_null());
    rj_set(&o, "utc_date", f->has_utc_date ? rj_str(f->utc_date) : rj_null());
    rj_set(&o, "satellites_used", ou(f->has_satellites_used, f->satellites_used));
    rj_set(&o, "satellites_used_by_constellation", by_const(f->used_by, f->used_mask));
    rj_set(&o, "satellites_in_view", ou(f->has_satellites_in_view, f->satellites_in_view));
    rj_set(&o, "satellites_in_view_by_constellation", by_const(f->view_by, f->view_mask));
    rj a = rj_arr();
    for (size_t i = 0; i < f->n_satellites; i++) {
        const rv_sat_in_view *s = &f->satellites[i];
        rj x = rj_obj();
        rj_set(&x, "constellation", rj_str(rv_const_name(s->constellation)));
        rj_set(&x, "prn", rj_u64(s->prn));
        rj_set(&x, "elevation_deg", s->has_elevation_deg ? rj_i64(s->elevation_deg) : rj_null());
        rj_set(&x, "azimuth_deg", ou(s->has_azimuth_deg, s->azimuth_deg));
        rj_set(&x, "snr_dbhz", ou(s->has_snr_dbhz, s->snr_dbhz));
        rj_set(&x, "used", rj_bool(s->used));
        rj_push(&a, x);
    }
    rj_set(&o, "satellites", a);
    rj_set(&o, "updated_ms", f->has_updated_ms ? rj_i64(f->updated_ms) : rj_null());
    return o;
}

bool rv_fix_caster_gga(const rv_fix *f, int64_t now_ms, ge_ds *d)
{
    if (!f->valid || !f->has_lat || !f->has_lon) return false;
    gc_gga_fields g = {0};
    g.lat = f->lat;
    g.lon = f->lon;
    if (f->has_utc) {
        g.utc_h = f->utc.hour;
        g.utc_m = f->utc.minute;
        g.utc_s = f->utc.second < 59.99 ? f->utc.second : 59.99;
    } else {
        int64_t day_ms = gc_rem_euclid(now_ms, 86400000);
        g.utc_h = (uint32_t)(day_ms / 3600000);
        g.utc_m = (uint32_t)(day_ms / 60000 % 60);
        g.utc_s = (double)(day_ms % 60000) / 1000.0;
    }
    g.alt_m = f->has_height_ellipsoidal_m ? f->height_ellipsoidal_m : f->has_height_msl_m ? f->height_msl_m : 0.0;
    g.quality = f->has_quality_code ? f->quality_code : 1;
    uint32_t ns = f->has_satellites_used ? f->satellites_used : 0;
    g.nsats = (uint8_t)(ns < 99 ? ns : 99);
    double h = f->has_hdop ? f->hdop : 1.0;
    g.hdop = h < 99.9 ? h : 99.9;
    g.has_diff_age = false;
    char buf[256];
    size_t n;
    if (gc_build_gga_full(&g, buf, sizeof buf, &n) != GC_OK) return false;
    ge_ds_catn(d, buf, n);
    return true;
}

/* ---- Suivi ---- */
static void set_free(rv_prnset *s)
{
    free(s->v);
    memset(s, 0, sizeof *s);
}

static void set_insert(rv_prnset *s, uint16_t p)
{
    size_t lo = 0, hi = s->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (s->v[m] == p) return;
        if (s->v[m] < p)
            lo = m + 1;
        else
            hi = m;
    }
    if (s->n == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 16;
        s->v = rv_xrealloc(s->v, s->cap * sizeof *s->v);
    }
    memmove(s->v + lo + 1, s->v + lo, (s->n - lo) * sizeof *s->v);
    s->v[lo] = p;
    s->n++;
}

static bool set_contains(const rv_prnset *s, uint16_t p)
{
    size_t lo = 0, hi = s->n;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        if (s->v[m] == p) return true;
        if (s->v[m] < p)
            lo = m + 1;
        else
            hi = m;
    }
    return false;
}

void rv_fix_tracker_init(rv_fix_tracker *t) { memset(t, 0, sizeof *t); }

void rv_fix_tracker_free(rv_fix_tracker *t)
{
    rv_fix_free(&t->fix);
    for (int c = 0; c < RV_NCONST; c++) {
        set_free(&t->gsa_building[c]);
        set_free(&t->gsa_used[c]);
    }
    free(t->gsv_building);
    free(t->gsv_sats);
    memset(t, 0, sizeof *t);
}

static void commit_gsa(rv_fix_tracker *t, int64_t now)
{
    if (!t->gsa_building_on) return;
    for (int c = 0; c < RV_NCONST; c++) {
        set_free(&t->gsa_used[c]);
        t->gsa_used[c] = t->gsa_building[c];
        memset(&t->gsa_building[c], 0, sizeof t->gsa_building[c]);
    }
    t->gsa_used_mask = t->gsa_building_mask;
    t->gsa_building_mask = 0;
    t->gsa_building_on = false;
    t->has_gsa_ms = true;
    t->gsa_ms = now;
}

static void commit_gsv(rv_fix_tracker *t, int64_t now)
{
    if (!t->gsv_building_on) return;
    memset(t->gsv_in_view, 0, sizeof t->gsv_in_view);
    t->gsv_in_view_mask = 0;
    for (size_t i = 0; i < t->n_gsv_building; i++) {
        rv_const c = t->gsv_building[i].constellation;
        t->gsv_in_view[c]++;
        t->gsv_in_view_mask |= 1u << c;
    }
    free(t->gsv_sats);
    t->gsv_sats = t->gsv_building;
    t->n_gsv_sats = t->n_gsv_building;
    t->gsv_building = nullptr;
    t->n_gsv_building = t->cap_gsv_building = 0;
    t->gsv_building_on = false;
    t->has_gsv_ms = true;
    t->gsv_ms = now;
}

static bool kind_is(const rv_sentence *s, const char *k) { return s->kind.n == strlen(k) && memcmp(s->kind.p, k, s->kind.n) == 0; }

static void apply_gga(rv_fix_tracker *t, const rv_gga *g, int64_t now)
{
    t->epochs++;
    rv_fix *f = &t->fix;
    f->quality = rv_quality_from_gga(g->quality);
    f->has_quality_code = true;
    f->quality_code = g->quality;
    f->has_lat = f->has_lon = g->has_pos;
    f->lat = g->lat;
    f->lon = g->lon;
    f->valid = rv_quality_is_position(f->quality) && g->has_pos;
    f->has_height_msl_m = g->has_alt_msl_m;
    f->height_msl_m = g->alt_msl_m;
    f->has_geoid_separation_m = g->has_geoid_sep_m;
    f->geoid_separation_m = g->geoid_sep_m;
    f->has_height_ellipsoidal_m = g->has_alt_msl_m && g->has_geoid_sep_m;
    f->height_ellipsoidal_m = f->has_height_ellipsoidal_m ? g->alt_msl_m + g->geoid_sep_m : 0.0;
    f->has_hdop = g->has_hdop;
    f->hdop = g->hdop;
    f->has_correction_age_s = g->has_diff_age_s;
    f->correction_age_s = g->diff_age_s;
    f->has_reference_station_id = g->has_diff_age_s && g->has_diff_station;
    f->reference_station_id = g->diff_station;
    f->has_utc = g->has_time;
    f->utc = g->time;
    f->has_utc_time = g->has_time;
    if (g->has_time) {
        ge_ds d = {0};
        rv_utc_display(&d, g->time);
        size_t n = d.len < sizeof f->utc_time - 1 ? d.len : sizeof f->utc_time - 1;
        memcpy(f->utc_time, d.s, n);
        f->utc_time[n] = 0;
        ge_ds_free(&d);
    }
    f->has_updated_ms = true;
    f->updated_ms = now;
    t->gga = *g;
}

/* Rang d'insertion de (c, prn) dans la série GSV en cours. */
static size_t gsv_find(const rv_fix_tracker *t, rv_const c, uint16_t prn, bool *found)
{
    size_t lo = 0, hi = t->n_gsv_building;
    while (lo < hi) {
        size_t m = (lo + hi) / 2;
        const rv_sat_in_view *s = &t->gsv_building[m];
        int cmp = s->constellation != c ? (s->constellation < c ? -1 : 1) : s->prn != prn ? (s->prn < prn ? -1 : 1) : 0;
        if (cmp == 0) {
            *found = true;
            return m;
        }
        if (cmp < 0)
            lo = m + 1;
        else
            hi = m;
    }
    *found = false;
    return lo;
}

bool rv_fix_push(rv_fix_tracker *t, const rv_sentence *s, int64_t now)
{
    if (!kind_is(s, "GSA")) commit_gsa(t, now);
    if (!kind_is(s, "GSV")) commit_gsv(t, now);
    rv_const hint = rv_const_from_talker(s->talker.p, s->talker.n);
    if (kind_is(s, "GGA")) {
        rv_gga g;
        if (!rv_gga_from(s, &g)) return false;
        apply_gga(t, &g, now);
        /* Le format réseau annonce des mètres. Une unité absente ou inattendue ne les établit pas. */
        t->gga.has_alt_msl_m &= s->n_fields > 9 && s->fields[9].n == 1 && s->fields[9].p[0] == 'M';
        t->gga.has_geoid_sep_m &= s->n_fields > 11 && s->fields[11].n == 1 && s->fields[11].p[0] == 'M';
        return true;
    }
    if (kind_is(s, "GST")) {
        rv_gst g;
        if (rv_gst_from(s, &g)) {
            t->fix.has_sigma_lat_m = g.has_sigma_lat_m;
            t->fix.sigma_lat_m = g.sigma_lat_m;
            t->fix.has_sigma_lon_m = g.has_sigma_lon_m;
            t->fix.sigma_lon_m = g.sigma_lon_m;
            t->fix.has_sigma_height_m = g.has_sigma_alt_m;
            t->fix.sigma_height_m = g.sigma_alt_m;
            t->has_gst_ms = true;
            t->gst_ms = now;
        }
    } else if (kind_is(s, "RMC")) {
        rv_rmc r;
        if (rv_rmc_from(s, &r)) {
            if (r.has_date) {
                ge_ds d = {0};
                rv_date_display(&d, r.date);
                size_t n = d.len < sizeof t->fix.utc_date - 1 ? d.len : sizeof t->fix.utc_date - 1;
                memcpy(t->fix.utc_date, d.s, n);
                t->fix.utc_date[n] = 0;
                t->fix.has_utc_date = true;
                ge_ds_free(&d);
            }
            if (r.valid) {
                t->fix.has_speed_mps = r.has_speed_knots;
                t->fix.speed_mps = r.has_speed_knots ? r.speed_knots * KNOT_MPS : 0.0;
                t->fix.has_course_deg = r.has_course_deg;
                t->fix.course_deg = r.course_deg;
            }
        }
    } else if (kind_is(s, "VTG")) {
        rv_vtg v;
        if (rv_vtg_from(s, &v)) {
            if (!(v.has_mode && v.mode == 'N')) {
                if (v.has_speed_kmh) {
                    t->fix.has_speed_mps = true;
                    t->fix.speed_mps = v.speed_kmh / 3.6;
                } else if (v.has_speed_knots) {
                    t->fix.has_speed_mps = true;
                    t->fix.speed_mps = v.speed_knots * KNOT_MPS;
                } else
                    t->fix.has_speed_mps = false;
                t->fix.has_course_deg = v.has_course_true_deg;
                t->fix.course_deg = v.course_true_deg;
            }
        }
    } else if (kind_is(s, "GSA")) {
        rv_gsa a;
        if (rv_gsa_from(s, &a)) {
            rv_const h = a.system != RV_CONST_NONE ? a.system : hint;
            t->gsa_building_on = true;
            for (size_t i = 0; i < a.n_prns; i++) {
                rv_const c = rv_const_classify(a.prns[i], h);
                set_insert(&t->gsa_building[c], a.prns[i]);
                t->gsa_building_mask |= 1u << c;
            }
            t->fix.has_pdop = a.has_pdop;
            t->fix.pdop = a.pdop;
            t->fix.has_vdop = a.has_vdop;
            t->fix.vdop = a.vdop;
            if (!t->fix.has_hdop) {
                t->fix.has_hdop = a.has_hdop;
                t->fix.hdop = a.hdop;
            }
            rv_gsa_free(&a);
        }
    } else if (kind_is(s, "GSV")) {
        rv_gsv v;
        if (rv_gsv_from(s, &v)) {
            t->gsv_building_on = true;
            for (size_t i = 0; i < v.n_sats; i++) {
                const rv_gsv_sat *st = &v.sats[i];
                rv_const c = rv_const_classify(st->prn, hint);
                bool found;
                size_t at = gsv_find(t, c, st->prn, &found);
                if (!found) {
                    if (t->n_gsv_building == t->cap_gsv_building) {
                        t->cap_gsv_building = t->cap_gsv_building ? t->cap_gsv_building * 2 : 16;
                        t->gsv_building = rv_xrealloc(t->gsv_building, t->cap_gsv_building * sizeof *t->gsv_building);
                    }
                    memmove(t->gsv_building + at + 1, t->gsv_building + at,
                            (t->n_gsv_building - at) * sizeof *t->gsv_building);
                    t->gsv_building[at] = (rv_sat_in_view){.constellation = c, .prn = st->prn};
                    t->n_gsv_building++;
                }
                rv_sat_in_view *e = &t->gsv_building[at];
                if (st->has_elevation_deg) {
                    e->has_elevation_deg = true;
                    e->elevation_deg = st->elevation_deg;
                }
                if (st->has_azimuth_deg) {
                    e->has_azimuth_deg = true;
                    e->azimuth_deg = st->azimuth_deg;
                }
                if (st->has_snr_dbhz) {
                    if (!e->has_snr_dbhz || st->snr_dbhz > e->snr_dbhz) e->snr_dbhz = st->snr_dbhz;
                    e->has_snr_dbhz = true;
                }
            }
            rv_gsv_free(&v);
        }
    }
    return false;
}

bool rv_fix_push_line(rv_fix_tracker *t, const char *line, size_t n, int64_t now)
{
    rv_sentence s;
    if (rv_parse_sentence(line, n, &s) != RV_NMEA_OK) return false;
    bool r = rv_fix_push(t, &s, now);
    rv_sentence_free(&s);
    return r;
}

static bool fresh(bool has, int64_t t, int64_t now, int64_t max)
{
    return has && (int64_t)((uint64_t)now - (uint64_t)t) <= max;
}

rv_fix rv_fix_snapshot(const rv_fix_tracker *t, int64_t now)
{
    rv_fix f = rv_fix_clone(&t->fix);
    if (!fresh(t->has_gst_ms, t->gst_ms, now, RV_GST_STALE_MS)) {
        f.has_sigma_lat_m = f.has_sigma_lon_m = f.has_sigma_height_m = false;
    }
    bool gsa = fresh(t->has_gsa_ms, t->gsa_ms, now, RV_GSA_STALE_MS);
    if (gsa) {
        uint32_t sum = 0;
        f.used_mask = t->gsa_used_mask;
        for (int c = 0; c < RV_NCONST; c++) {
            f.used_by[c] = (uint32_t)t->gsa_used[c].n;
            if (t->gsa_used_mask >> c & 1) sum += f.used_by[c];
        }
        f.has_satellites_used = true;
        f.satellites_used = sum;
    } else {
        f.has_satellites_used = t->gga.has_satellites;
        f.satellites_used = t->gga.satellites;
        f.has_pdop = f.has_vdop = false;
    }
    if (fresh(t->has_gsv_ms, t->gsv_ms, now, RV_GSV_STALE_MS)) {
        memcpy(f.view_by, t->gsv_in_view, sizeof f.view_by);
        f.view_mask = t->gsv_in_view_mask;
        uint32_t sum = 0;
        for (int c = 0; c < RV_NCONST; c++)
            if (t->gsv_in_view_mask >> c & 1) sum += t->gsv_in_view[c];
        f.has_satellites_in_view = true;
        f.satellites_in_view = sum;
        free(f.satellites);
        f.n_satellites = t->n_gsv_sats;
        f.satellites = rv_xmalloc((t->n_gsv_sats ? t->n_gsv_sats : 1) * sizeof *f.satellites);
        for (size_t i = 0; i < t->n_gsv_sats; i++) {
            f.satellites[i] = t->gsv_sats[i];
            rv_const c = t->gsv_sats[i].constellation;
            f.satellites[i].used = gsa && (t->gsa_used_mask >> c & 1) && set_contains(&t->gsa_used[c], t->gsv_sats[i].prn);
        }
    }
    return f;
}

bool rv_fix_fresh_position(const rv_fix_tracker *t, int64_t now, rv_fix *out)
{
    rv_fix f = rv_fix_snapshot(t, now);
    if (f.valid && fresh(f.has_updated_ms, f.updated_ms, now, RV_POSITION_FRESH_MS)) {
        *out = f;
        return true;
    }
    rv_fix_free(&f);
    return false;
}

bool rv_fix_tracker_caster_gga(const rv_fix_tracker *t, int64_t now, ge_ds *d)
{
    rv_fix f;
    if (!rv_fix_fresh_position(t, now, &f)) return false;
    bool r = rv_fix_caster_gga(&f, now, d);
    rv_fix_free(&f);
    return r;
}

/* Limite des champs décimaux pour respecter la taille de phrase acceptée par le hub.
 * Une valeur hors domaine reste absente sans empêcher l'envoi de la position. */
static bool gga_valeur(double v) { return isfinite(v) && fabs(v) < 1000000.0; }

bool rv_fix_tracker_ntrip_gga(const rv_fix_tracker *t, int64_t now, ge_ds *d)
{
    if (!t->fix.valid || t->fix.quality == RV_Q_DEAD_RECKONING || !t->fix.has_updated_ms ||
        t->fix.updated_ms > now || (uint64_t)now - (uint64_t)t->fix.updated_ms > RV_POSITION_FRESH_MS)
        return false;
    const rv_gga *g = &t->gga;
    gc_gga_observed o = {
        .champs = {
            .lat = g->lat,
            .lon = g->lon,
            .alt_m = g->alt_msl_m,
            .utc_h = g->time.hour,
            .utc_m = g->time.minute,
            .utc_s = fmin(g->time.second, 59.99),
            .quality = g->quality,
            .nsats = g->satellites,
            .hdop = g->hdop,
            .has_diff_age = g->has_diff_age_s && gga_valeur(g->diff_age_s),
            .diff_age_s = g->diff_age_s,
        },
        .has_utc = g->has_time,
        .has_nsats = g->has_satellites,
        .has_hdop = g->has_hdop && gga_valeur(g->hdop),
        .has_alt = g->has_alt_msl_m && gga_valeur(g->alt_msl_m),
        .has_geoid_sep = g->has_geoid_sep_m && gga_valeur(g->geoid_sep_m),
        .geoid_sep_m = g->geoid_sep_m,
        .has_station = g->has_diff_station,
        .station = g->diff_station,
    };
    /* 120 octets de phrase, plus CR LF et NUL. */
    char buf[123];
    size_t n;
    if (gc_build_gga_observed(&o, buf, sizeof buf, &n) != GC_OK) return false;
    ge_ds_catn(d, buf, n);
    return true;
}
