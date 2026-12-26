/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* rover-core : parties pures de gpsd.rs, hub.rs, api.rs, et backoff.rs de station-core (voir
 * rv_services.h). */
#include "rover/rv_services.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_net.h"

/* ---- gpsd ------------------------------------------------------------------------------- */
rj rv_gpsd_version(void)
{
    rj o = rj_obj();
    rj_set(&o, "class", rj_str("VERSION"));
    rj_set(&o, "release", rj_str("3.25 (Rover de RTK Community " RV_VERSION ")"));
    rj_set(&o, "rev", rj_str(RV_VERSION));
    rj_set(&o, "proto_major", rj_u64(3));
    rj_set(&o, "proto_minor", rj_u64(15));
    return o;
}

static void civil(int64_t z, int64_t *y, uint32_t *m, uint32_t *d)
{
    z += 719468;
    int64_t era = gc_div_euclid(z, 146097);
    int64_t doe = gc_rem_euclid(z, 146097);
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    *d = (uint32_t)(doy - (153 * mp + 2) / 5 + 1);
    *m = (uint32_t)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2);
}

void rv_iso_from_ms(ge_ds *d, int64_t ms)
{
    int64_t days = gc_div_euclid(ms, 86400000), rem = gc_rem_euclid(ms, 86400000), y;
    uint32_t m, dd;
    civil(days, &y, &m, &dd);
    ge_ds_int(d, y, 4, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, m, 2, true);
    ge_ds_ch(d, '-');
    ge_ds_uint(d, dd, 2, true);
    ge_ds_ch(d, 'T');
    ge_ds_int(d, rem / 3600000, 2, true);
    ge_ds_ch(d, ':');
    ge_ds_int(d, rem / 60000 % 60, 2, true);
    ge_ds_ch(d, ':');
    ge_ds_int(d, rem / 1000 % 60, 2, true);
    ge_ds_ch(d, '.');
    ge_ds_int(d, rem % 1000, 3, true);
    ge_ds_ch(d, 'Z');
}

static rj iso(int64_t ms)
{
    ge_ds d = {0};
    rv_iso_from_ms(&d, ms);
    size_t n;
    char *s = rv_ds_take(&d, &n);
    rj v = rj_strn(s, n);
    free(s);
    return v;
}

rj rv_gpsd_devices(bool active, int64_t now)
{
    rj dev = rj_obj();
    rj_set(&dev, "class", rj_str("DEVICE"));
    rj_set(&dev, "path", rj_str(RV_GPSD_DEVICE));
    rj_set(&dev, "driver", rj_str("NMEA0183"));
    if (active) rj_set(&dev, "activated", iso(now));
    rj a = rj_arr();
    rj_push(&a, dev);
    rj o = rj_obj();
    rj_set(&o, "class", rj_str("DEVICES"));
    rj_set(&o, "devices", a);
    return o;
}

static bool fix_time(const rv_fix *f, rj *out)
{
    if (f->has_utc_date && f->has_utc_time) {
        const char *t = f->utc_time;
        const char *dot = strchr(t, '.');
        size_t hl = dot ? (size_t)(dot - t) : strlen(t);
        const char *frac = dot ? dot + 1 : "";
        ge_ds d = {0};
        ge_ds_cat(&d, f->utc_date);
        ge_ds_ch(&d, 'T');
        ge_ds_catn(&d, t, hl);
        ge_ds_ch(&d, '.');
        /* frac.chars().chain("000").take(3) */
        ge_sv fs = ge_sv_cstr(frac);
        size_t nc = ge_sv_chars(fs);
        ge_sv tk = ge_sv_take_chars(fs, 3);
        ge_ds_catn(&d, tk.p, tk.n);
        for (size_t k = nc; k < 3; k++) ge_ds_ch(&d, '0');
        ge_ds_ch(&d, 'Z');
        size_t n;
        char *s = rv_ds_take(&d, &n);
        *out = rj_strn(s, n);
        free(s);
        return true;
    }
    if (f->has_updated_ms) {
        *out = iso(f->updated_ms);
        return true;
    }
    return false;
}

static uint8_t mode(const rv_fix *f)
{
    if (!f->valid || !f->has_lat || !f->has_lon) return 1;
    if (f->has_height_ellipsoidal_m || f->has_height_msl_m) return 3;
    return 2;
}

static bool status_of(rv_quality q, uint8_t *s)
{
    switch (q) {
    case RV_Q_AUTONOMOUS:
    case RV_Q_PPS: *s = 1; return true;
    case RV_Q_DGNSS: *s = 2; return true;
    case RV_Q_FIXED: *s = 3; return true;
    case RV_Q_FLOAT: *s = 4; return true;
    case RV_Q_DEAD_RECKONING: *s = 5; return true;
    case RV_Q_SIMULATION: *s = 8; return true;
    default: return false;
    }
}

static void put(rj *m, const char *k, bool has, double v)
{
    if (has && isfinite(v)) rj_set(m, k, rj_f64(v));
}

rj rv_gpsd_tpv(const rv_fix *f)
{
    rj m = rj_obj();
    rj_set(&m, "class", rj_str("TPV"));
    rj_set(&m, "device", rj_str(RV_GPSD_DEVICE));
    rj_set(&m, "mode", rj_u64(mode(f)));
    uint8_t s;
    if (status_of(f->quality, &s) && f->valid) rj_set(&m, "status", rj_u64(s));
    rj t;
    if (fix_time(f, &t)) rj_set(&m, "time", t);
    if (f->valid) {
        put(&m, "lat", f->has_lat, f->lat);
        put(&m, "lon", f->has_lon, f->lon);
        put(&m, "altHAE", f->has_height_ellipsoidal_m, f->height_ellipsoidal_m);
        put(&m, "altMSL", f->has_height_msl_m, f->height_msl_m);
        if (f->has_height_msl_m)
            put(&m, "alt", true, f->height_msl_m);
        else
            put(&m, "alt", f->has_height_ellipsoidal_m, f->height_ellipsoidal_m);
        put(&m, "geoidSep", f->has_geoid_separation_m, f->geoid_separation_m);
        put(&m, "epy", f->has_sigma_lat_m, 2.0 * f->sigma_lat_m);
        put(&m, "epx", f->has_sigma_lon_m, 2.0 * f->sigma_lon_m);
        put(&m, "epv", f->has_sigma_height_m, 2.0 * f->sigma_height_m);
        if (f->has_sigma_lat_m && f->has_sigma_lon_m)
            put(&m, "eph", true, 2.0 * sqrt(f->sigma_lat_m * f->sigma_lat_m + f->sigma_lon_m * f->sigma_lon_m));
        put(&m, "speed", f->has_speed_mps, f->speed_mps);
        put(&m, "track", f->has_course_deg, f->course_deg);
        put(&m, "dgpsAge", f->has_correction_age_s, f->correction_age_s);
        if (f->has_reference_station_id) rj_set(&m, "dgpsSta", rj_u64(f->reference_station_id));
    }
    return m;
}

static bool gnssid(rv_const c, uint8_t *g)
{
    static const int G[RV_NCONST] = {0, 6, 2, 3, 5, 7, 1, -1};
    if (G[c] < 0) return false;
    *g = (uint8_t)G[c];
    return true;
}

bool rv_gpsd_sky(const rv_fix *f, rj *out)
{
    if (f->n_satellites == 0 && !f->has_hdop && !f->has_pdop) return false;
    rj m = rj_obj();
    rj_set(&m, "class", rj_str("SKY"));
    rj_set(&m, "device", rj_str(RV_GPSD_DEVICE));
    rj t;
    if (fix_time(f, &t)) rj_set(&m, "time", t);
    put(&m, "hdop", f->has_hdop, f->hdop);
    put(&m, "pdop", f->has_pdop, f->pdop);
    put(&m, "vdop", f->has_vdop, f->vdop);
    rj sats = rj_arr();
    size_t used = 0;
    for (size_t i = 0; i < f->n_satellites; i++) {
        const rv_sat_in_view *s = &f->satellites[i];
        rj o = rj_obj();
        rj_set(&o, "PRN", rj_u64(s->prn));
        uint8_t g;
        if (gnssid(s->constellation, &g)) rj_set(&o, "gnssid", rj_u64(g));
        rj_set(&o, "svid", rj_u64(s->prn));
        if (s->has_elevation_deg) rj_set(&o, "el", rj_i64(s->elevation_deg));
        if (s->has_azimuth_deg) rj_set(&o, "az", rj_u64(s->azimuth_deg));
        if (s->has_snr_dbhz) rj_set(&o, "ss", rj_u64(s->snr_dbhz));
        rj_set(&o, "used", rj_bool(s->used));
        used += s->used;
        rj_push(&sats, o);
    }
    rj_set(&m, "nSat", rj_u64(f->n_satellites));
    rj_set(&m, "uSat", rj_u64(f->has_satellites_used ? f->satellites_used : used));
    rj_set(&m, "satellites", sats);
    *out = m;
    return true;
}

void rv_watch_apply(rv_watch *w, const rj *args)
{
    bool b;
    const rj *e = rj_get(args, "enable");
    w->enable = rj_as_bool(e, &b) ? b : true;
    if (rj_as_bool(rj_get(args, "json"), &b)) w->json = b;
    if (rj_as_bool(rj_get(args, "nmea"), &b)) w->nmea = b;
    /* `args.get("raw")` : présent même s'il vaut null */
    bool has_raw = false;
    for (size_t i = 0; args->k == RJ_OBJ && i < args->o.n; i++)
        if (args->o.kv[i].kn == 3 && memcmp(args->o.kv[i].k, "raw", 3) == 0) has_raw = true;
    if (has_raw) {
        const rj *r = rj_get(args, "raw");
        uint64_t u;
        if ((rj_as_u64(r, &u) && u >= 1) || (rj_as_bool(r, &b) && b)) w->nmea = true;
    }
    bool has_json = false;
    for (size_t i = 0; args->k == RJ_OBJ && i < args->o.n; i++)
        if (args->o.kv[i].kn == 4 && memcmp(args->o.kv[i].k, "json", 4) == 0) has_json = true;
    if (w->enable && !w->json && !w->nmea && !has_json) w->json = true;
}

rj rv_watch_json(rv_watch w)
{
    rj o = rj_obj();
    rj_set(&o, "class", rj_str("WATCH"));
    rj_set(&o, "enable", rj_bool(w.enable));
    rj_set(&o, "json", rj_bool(w.json));
    rj_set(&o, "nmea", rj_bool(w.nmea));
    rj_set(&o, "raw", rj_u64(0));
    rj_set(&o, "scaled", rj_bool(false));
    rj_set(&o, "timing", rj_bool(false));
    rj_set(&o, "split24", rj_bool(false));
    rj_set(&o, "pps", rj_bool(false));
    return o;
}

static rv_cmd parse_command(ge_sv c)
{
    rv_cmd r = {.k = RV_CMD_UNKNOWN, .args = rj_null()};
    const char *eq = memchr(c.p, '=', c.n);
    ge_sv name = c, args = {nullptr, 0};
    bool has_args = false;
    if (eq) {
        name = ge_sv_trim((ge_sv){c.p, (size_t)(eq - c.p)});
        args = ge_sv_trim((ge_sv){eq + 1, c.n - (size_t)(eq - c.p) - 1});
        has_args = true;
    }
    if (ge_sv_eq(name, "?WATCH")) {
        r.k = RV_CMD_WATCH;
        rj v;
        if (has_args && rj_parse(args.p ? args.p : "", args.n, &v, nullptr))
            r.args = v;
        else
            r.args = rj_obj();
    } else if (ge_sv_eq(name, "?POLL"))
        r.k = RV_CMD_POLL;
    else if (ge_sv_eq(name, "?VERSION"))
        r.k = RV_CMD_VERSION;
    else if (ge_sv_eq(name, "?DEVICES"))
        r.k = RV_CMD_DEVICES;
    else {
        ge_sv t = ge_sv_take_chars(name, 32);
        r.name = rv_xstrndup(t.p, t.n);
    }
    return r;
}

size_t rv_take_commands(ge_ds *buf, rv_cmd **out)
{
    size_t n = 0, cap = 0;
    *out = nullptr;
    size_t start = 0;
    for (;;) {
        size_t i = start;
        while (i < buf->len && buf->s[i] != ';' && buf->s[i] != '\n') i++;
        if (i >= buf->len) break;
        ge_sv raw = {buf->s + start, i + 1 - start};
        start = i + 1;
        while (raw.n && (raw.p[raw.n - 1] == ';' || raw.p[raw.n - 1] == '\n' || raw.p[raw.n - 1] == '\r')) raw.n--;
        ge_sv c = ge_sv_trim(raw);
        if (c.n == 0) continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 4;
            *out = rv_xrealloc(*out, cap * sizeof **out);
        }
        (*out)[n++] = parse_command(c);
    }
    if (start) {
        memmove(buf->s, buf->s + start, buf->len - start);
        buf->len -= start;
        buf->s[buf->len] = 0;
    }
    return n;
}

void rv_cmds_free(rv_cmd *c, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        rj_free(&c[i].args);
        free(c[i].name);
    }
    free(c);
}

/* ---- hub ---------------------------------------------------------------------------------- */
void rv_hub_status_init(rv_hub_status *h, const char *state)
{
    memset(h, 0, sizeof *h);
    h->state = state;
    h->alerts = rj_arr();
    h->operator_message = rj_null();
    h->recent = rj_arr();
    h->active = rj_obj();
}

void rv_hub_status_free(rv_hub_status *h)
{
    free(h->label);
    free(h->last_error);
    free(h->hub_instance_id);
    rj_free(&h->alerts);
    rj_free(&h->operator_message);
    rj_free(&h->recent);
    rj_free(&h->active);
    memset(h, 0, sizeof *h);
}

void rv_hub_set_str(char **dst, bool *has, const char *s, size_t n)
{
    free(*dst);
    *dst = s ? rv_xstrndup(s, n) : nullptr;
    *has = s != nullptr;
}

static bool str_is(const rj *v, const char *lit)
{
    const char *p;
    size_t n;
    return rj_as_str(v, &p, &n) && n == strlen(lit) && memcmp(p, lit, n) == 0;
}

/* Les alertes courantes ne valent que pour la liaison qui les a produites. */
void rv_hub_nouvelle_session(rv_hub_status *h)
{
    rj_free(&h->active);
    h->active = rj_obj();
    rj_free(&h->alerts);
    h->alerts = rj_arr();
}

void rv_hub_status_apply(rv_hub_status *h, const rj *ev)
{
    const char *mp = "";
    size_t mpn = 0;
    if (!rj_as_str(rj_get(ev, "mountpoint"), &mp, &mpn)) mpn = 0;
    const rj *type = rj_get(ev, "type");
    if (str_is(type, "base_degraded") || str_is(type, "base_quarantined"))
        rj_setn(&h->active, mp, mpn, rj_clone(ev));
    else if (str_is(type, "base_restored"))
        (void)rj_remove(&h->active, mp, mpn);
    else if (str_is(type, "base_switched")) {
        const char *from;
        size_t fn;
        if (rj_as_str(rj_get(ev, "from"), &from, &fn)) (void)rj_remove(&h->active, from, fn);
        (void)rj_remove(&h->active, "@coverage", 9);
    } else if (str_is(type, "out_of_coverage"))
        rj_set(&h->active, "@coverage", rj_clone(ev));
    else if (str_is(type, "operator_message")) {
        rj_free(&h->operator_message);
        h->operator_message = rj_clone(ev);
    }
    rj_free(&h->alerts);
    h->alerts = rj_arr();
    for (size_t i = 0; i < h->active.o.n; i++) rj_push(&h->alerts, rj_clone(&h->active.o.kv[i].v));
    uint64_t s;
    if (rj_as_u64(rj_get(ev, "seq"), &s)) {
        h->last_seq = h->has_last_seq && h->last_seq > s ? h->last_seq : s;
        h->has_last_seq = true;
    }
    rj_push(&h->recent, rj_clone(ev));
    while (h->recent.a.n > 20) {
        rj_free(&h->recent.a.v[0]);
        memmove(h->recent.a.v, h->recent.a.v + 1, (h->recent.a.n - 1) * sizeof *h->recent.a.v);
        h->recent.a.n--;
    }
    h->events_total++;
}

static rj ostr(bool has, const char *s) { return has ? rj_str(s) : rj_null(); }

rj rv_hub_status_json(const rv_hub_status *h)
{
    rj o = rj_obj();
    rj_set(&o, "state", rj_str(h->state ? h->state : ""));
    rj_set(&o, "label", ostr(h->has_label, h->label));
    rj_set(&o, "last_error", ostr(h->has_last_error, h->last_error));
    rj_set(&o, "last_seq", h->has_last_seq ? rj_u64(h->last_seq) : rj_null());
    rj_set(&o, "hub_instance_id", ostr(h->has_hub_instance_id, h->hub_instance_id));
    rj_set(&o, "alerts", rj_clone(&h->alerts));
    rj_set(&o, "operator_message", rj_clone(&h->operator_message));
    rj_set(&o, "recent", rj_clone(&h->recent));
    rj_set(&o, "events_total", rj_u64(h->events_total));
    return o;
}

/* ---- api ---------------------------------------------------------------------------------- */
static ge_sv hostname(ge_sv hp)
{
    if (hp.n && hp.p[0] == '[') {
        ge_sv r = {hp.p + 1, hp.n - 1};
        const char *e = memchr(r.p, ']', r.n);
        return e ? (ge_sv){r.p, (size_t)(e - r.p)} : r;
    }
    size_t colons = 0;
    for (size_t i = 0; i < hp.n; i++) colons += hp.p[i] == ':';
    if (colons > 1) return hp;
    const char *e = memchr(hp.p, ':', hp.n);
    return e ? (ge_sv){hp.p, (size_t)(e - hp.p)} : hp;
}

static bool eq_ic(ge_sv a, const char *b, size_t bn) { return ge_sv_eq_ignore_ascii_case(a, (ge_sv){b, bn}); }

static bool is_ip(ge_sv h)
{
    rv_sockaddr a;
    return rv_ip_parse(h.p ? h.p : "", h.n, &a);
}

static bool is_loopback(ge_sv h)
{
    if (eq_ic(h, "localhost", 9)) return true;
    rv_sockaddr a;
    return rv_ip_parse(h.p ? h.p : "", h.n, &a) && rv_ip_is_loopback(&a);
}

bool rv_host_allowed(const char *host, size_t n)
{
    ge_sv h = hostname((ge_sv){host, n});
    return is_ip(h) || eq_ic(h, "localhost", 9);
}

bool rv_origin_allowed(const char *origin, size_t on, const char *host, size_t hn, bool has_host, char *const *allowed,
                       const size_t *allowed_n, size_t n_allowed)
{
    ge_sv o = {origin, on};
    for (size_t i = 0; i < n_allowed; i++)
        if (eq_ic((ge_sv){allowed[i], allowed_n[i]}, origin, on)) return true;
    ge_sv hp;
    if (ge_sv_starts_with(o, "http://"))
        hp = (ge_sv){origin + 7, on - 7};
    else if (ge_sv_starts_with(o, "https://"))
        hp = (ge_sv){origin + 8, on - 8};
    else
        return false;
    if (has_host && eq_ic(hp, host, hn)) return true;
    return is_loopback(hostname(hp));
}

/* ---- backoff ------------------------------------------------------------------------------ */
void rv_duration_from_secs_f64(double x, uint64_t *s, uint32_t *ns)
{
    *s = 0;
    *ns = 0;
    if (!(x >= 0.0) || isinf(x)) return; /* le Rust panique : appelants hors de ce cas */
    uint64_t bits;
    memcpy(&bits, &x, 8);
    uint64_t mant = (bits & ((UINT64_C(1) << 52) - 1)) | (UINT64_C(1) << 52);
    int exp = (int)((bits >> 52) & 0x7FF) - 1023;
    if (exp < -31) return;
    if (exp >= 52) {
        *s = exp < 64 ? mant << (exp - 52) : UINT64_MAX;
        return;
    }
    unsigned shift = (unsigned)(52 - exp);
    unsigned _BitInt(128) num = (unsigned _BitInt(128))mant * 1000000000u;
    unsigned _BitInt(128) q = num >> shift;
    unsigned _BitInt(128) rem = num & (((unsigned _BitInt(128))1 << shift) - 1);
    unsigned _BitInt(128) half = (unsigned _BitInt(128))1 << (shift - 1);
    if (rem > half || (rem == half && (q & 1))) q++;
    *s = (uint64_t)(q / 1000000000u);
    *ns = (uint32_t)(q % 1000000000u);
}

void rv_backoff_session_ended(rv_backoff *b, uint64_t s, uint32_t ns)
{
    (void)ns;
    if (s >= 60) b->attempts = 0;
    b->conflict_s = 0;
    b->conflict_ns = 0;
}

rv_decision rv_backoff_next(rv_backoff *b, rv_cause cause, double jitter)
{
    jitter = gc_clamp(jitter, 0.5, 1.0);
    double mn, base, cap;
    switch (cause) {
    case RV_CAUSE_DISCONNECT: mn = 5.0, base = 5.0, cap = 120.0; break;
    case RV_CAUSE_CONFLICT: mn = 15.0, base = 15.0, cap = 120.0; break;
    case RV_CAUSE_UNAUTHORIZED: mn = 600.0, base = 600.0, cap = 600.0; break;
    default: mn = 300.0, base = 300.0, cap = 300.0; break;
    }
    uint32_t a = b->attempts < 16 ? b->attempts : 16;
    double exp = base * ldexp(1.0, (int)a);
    double c = exp < cap ? exp : cap;
    double w = c * jitter;
    if (w < mn) w = mn;
    if (b->attempts != UINT32_MAX) b->attempts++;
    rv_decision d = {0};
    rv_duration_from_secs_f64(w, &d.wait_s, &d.wait_ns);
    if (cause == RV_CAUSE_CONFLICT) {
        uint64_t ns = (uint64_t)b->conflict_ns + d.wait_ns;
        b->conflict_s += d.wait_s + ns / 1000000000u;
        b->conflict_ns = (uint32_t)(ns % 1000000000u);
    } else {
        b->conflict_s = 0;
        b->conflict_ns = 0;
    }
    d.conflict_hint = cause == RV_CAUSE_CONFLICT && b->conflict_s >= 75;
    return d;
}

double rv_jitter(void)
{
    /* rand::thread_rng().gen_range(0.5..=1.0) : uniforme ; le générateur diffère (écart voulu). */
    uint64_t r = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (f) {
        if (fread(&r, sizeof r, 1, f) != 1) r = 0;
        fclose(f);
    }
    return 0.5 + 0.5 * ((double)(r >> 11) / (double)(UINT64_C(1) << 53));
}
