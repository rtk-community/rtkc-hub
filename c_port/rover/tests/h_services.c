/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Parité des parties pures des services (lot D) : gpsd, hub, api, backoff. Format :
 * oracle-rover/src/services.rs. */
#include <stdlib.h>
#include <string.h>

#include "gc_test/harness.h"
#include "rover/rv_services.h"

static void xj(sb_t *o, rj *v)
{
    size_t n;
    char *s = rj_to_string(v, &n);
    sb_x(o, s, n);
    free(s);
    rj_free(v);
}

static void xd(sb_t *o, ge_ds *d)
{
    sb_x(o, d->s ? d->s : "", d->len);
    ge_ds_free(d);
}

static bool h_gpsd_fixe(tr_t *in, sb_t *out)
{
    (void)tr_u(in);
    const int64_t ages[] = {0, 2000, 3000, 3001, 4000, -1};
    for (size_t i = 0; i < sizeof ages / sizeof ages[0]; i++) {
        rv_fix exemple = {.valid = true, .has_updated_ms = true, .updated_ms = 10000,
                          .has_lat = true, .lat = 45.75, .has_lon = true, .lon = 3.125,
                          .has_height_msl_m = true, .height_msl_m = 158.5};
        rv_gpsd_actualiser_validite(&exemple, 10000 + ages[i]);
        bool recente = ages[i] >= 0 && ages[i] <= 3000;
        if (exemple.valid != recente) return false;
        rj message = rv_gpsd_tpv(&exemple);
        const rj *lat = rj_get(&message, "lat"), *lon = rj_get(&message, "lon");
        double x, y;
        uint64_t mode;
        bool ok = rj_as_u64(rj_get(&message, "mode"), &mode) && mode == (recente ? 3u : 1u);
        if (recente)
            ok = ok && rj_as_f64(lat, &x) && x == exemple.lat && rj_as_f64(lon, &y) && y == exemple.lon;
        else
            // Un champ présent avec la valeur null reste un champ publié.
            ok = ok && !rj_remove(&message, "lat", 3) && !rj_remove(&message, "lon", 3);
        rj_free(&message);
        if (!ok) return false;
    }
    rj v = rv_gpsd_version();
    xj(out, &v);
    v = rv_gpsd_devices(false, 0);
    xj(out, &v);
    rv_fix f = {0};
    v = rv_gpsd_tpv(&f);
    xj(out, &v);
    if (rv_gpsd_sky(&f, &v))
        xj(out, &v);
    else
        sb_none(out);
    return true;
}

static bool h_iso(tr_t *in, sb_t *out)
{
    ge_ds d = {0};
    rv_iso_from_ms(&d, tr_i(in));
    xd(out, &d);
    return true;
}

static bool h_gpsd_tpv(tr_t *in, sb_t *out)
{
    rv_fix_tracker t;
    rv_fix_tracker_init(&t);
    size_t ne = (size_t)tr_u(in);
    for (size_t k = 0; k < ne; k++) {
        size_t nl = (size_t)tr_u(in);
        for (size_t l = 0; l < nl; l++) {
            size_t n;
            uint8_t *s = tr_x(in, &n);
            int64_t now = tr_i(in);
            (void)rv_fix_push_line(&t, (const char *)s, n, now);
        }
        int64_t at = tr_i(in);
        rv_fix f = rv_fix_snapshot(&t, at);
        rj v = rv_gpsd_tpv(&f);
        xj(out, &v);
        if (rv_gpsd_sky(&f, &v))
            xj(out, &v);
        else
            sb_none(out);
        rv_fix_free(&f);
    }
    rv_fix_tracker_free(&t);
    return true;
}

static bool h_watch(tr_t *in, sb_t *out)
{
    rv_watch w = {0};
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n; k++) {
        size_t an;
        uint8_t *a = tr_x(in, &an);
        rj v;
        if (!rj_parse((const char *)a, an, &v, nullptr)) v = rj_obj();
        rv_watch_apply(&w, &v);
        rj_free(&v);
        sb_b(out, w.enable);
        sb_b(out, w.json);
        sb_b(out, w.nmea);
    }
    return true;
}

static bool h_gpsd_cmd(tr_t *in, sb_t *out)
{
    ge_ds buf = {0};
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n; k++) {
        size_t cn;
        uint8_t *c = tr_x(in, &cn);
        ge_ds_catn(&buf, (const char *)c, cn);
        rv_cmd *cmds;
        size_t m = rv_take_commands(&buf, &cmds);
        sb_u(out, m);
        for (size_t i = 0; i < m; i++) {
            switch (cmds[i].k) {
            case RV_CMD_WATCH:
                sb_tok(out, "W");
                {
                    size_t jn;
                    char *js = rj_to_string(&cmds[i].args, &jn);
                    sb_x(out, js, jn);
                    free(js);
                }
                break;
            case RV_CMD_POLL: sb_tok(out, "P"); break;
            case RV_CMD_VERSION: sb_tok(out, "V"); break;
            case RV_CMD_DEVICES: sb_tok(out, "D"); break;
            case RV_CMD_UNKNOWN:
                sb_tok(out, "U");
                sb_x(out, cmds[i].name, strlen(cmds[i].name));
                break;
            }
        }
        rv_cmds_free(cmds, m);
        sb_x(out, buf.s ? buf.s : "", buf.len);
    }
    ge_ds_free(&buf);
    return true;
}

static bool h_hub_status(tr_t *in, sb_t *out)
{
    bool dis = tr_b(in);
    size_t n = (size_t)tr_u(in);
    rv_hub_status h;
    rv_hub_status_init(&h, dis ? "disabled" : "");
    for (size_t k = 0; k < n; k++) {
        size_t en;
        uint8_t *e = tr_x(in, &en);
        rj v;
        if (rj_parse((const char *)e, en, &v, nullptr)) {
            rv_hub_status_apply(&h, &v);
            rj_free(&v);
        }
    }
    rj j = rv_hub_status_json(&h);
    xj(out, &j);
    rv_hub_status_free(&h);
    return true;
}

static bool h_api_guard(tr_t *in, sb_t *out)
{
    size_t hn, on, hon;
    uint8_t *h = tr_x(in, &hn), *o = tr_x(in, &on);
    bool has_host = tr_b(in);
    uint8_t *host = tr_x(in, &hon);
    size_t na = (size_t)tr_u(in);
    char **al = calloc(na + 1, sizeof *al);
    size_t *aln = calloc(na + 1, sizeof *aln);
    for (size_t i = 0; i < na; i++) al[i] = (char *)tr_x(in, &aln[i]);
    sb_b(out, rv_host_allowed((const char *)h, hn));
    sb_b(out, rv_origin_allowed((const char *)o, on, (const char *)host, hon, has_host, al, aln, na));
    free(al);
    free(aln);
    return true;
}

static bool h_backoff(tr_t *in, sb_t *out)
{
    rv_backoff b = {0};
    size_t n = (size_t)tr_u(in);
    for (size_t k = 0; k < n; k++) {
        if (tr_is(in, "S")) {
            rv_backoff_session_ended(&b, tr_u(in), 0);
            continue;
        }
        if (!tr_is(in, "N")) return false;
        rv_cause c = (rv_cause)tr_u(in);
        double j = tr_f(in);
        rv_decision d = rv_backoff_next(&b, c, j);
        sb_u(out, d.wait_s);
        sb_u(out, d.wait_ns);
        sb_b(out, d.conflict_hint);
        sb_u(out, d.wait_s * 1000 + d.wait_ns / 1000000);
        sb_u(out, b.attempts);
    }
    return true;
}

static bool h_duration(tr_t *in, sb_t *out)
{
    uint64_t s;
    uint32_t ns;
    rv_duration_from_secs_f64(tr_f(in), &s, &ns);
    sb_u(out, s);
    sb_u(out, ns);
    return true;
}

const handler_t SERVICES_HANDLERS[] = {
    {"rv_gpsd_fixe", h_gpsd_fixe}, {"rv_iso", h_iso}, {"rv_gpsd_tpv", h_gpsd_tpv}, {"rv_watch", h_watch},
    {"rv_gpsd_cmd", h_gpsd_cmd}, {"rv_hub_status", h_hub_status}, {"rv_api_guard", h_api_guard},
    {"rv_backoff", h_backoff}, {"rv_duration", h_duration}, {nullptr, nullptr}};
