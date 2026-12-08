/* Gestionnaires du corpus : bits, frame, nmea, geo, time, sat, msm, station, classify, eph,
 * crs. Chaque gestionnaire relit l'entrée, appelle la fonction C et écrit la sortie dans le
 * format de l'oracle. */
#include "gc_test/harness.h"

#include <stdlib.h>
#include <string.h>

#define TRY_IN(cond)                                                                           \
    do {                                                                                       \
        if (!(cond)) return false;                                                             \
    } while (0)

/* ---- bits ---------------------------------------------------------------------------------- */
static bool h_br(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_bitreader r;
    gc_br_init(&r, n ? d : nullptr, n);
    while (!tr_done(in) && !in->err) {
        if (tr_is(in, "u")) {
            uint64_t v;
            size_t k = (size_t)tr_u(in);
            if (gc_br_u(&r, k, &v))
                sb_u(out, v);
            else
                sb_none(out);
        } else if (tr_is(in, "i")) {
            int64_t v;
            size_t k = (size_t)tr_u(in);
            if (gc_br_i(&r, k, &v))
                sb_i(out, v);
            else
                sb_none(out);
        } else if (tr_is(in, "b")) {
            bool v;
            if (gc_br_bool(&r, &v))
                sb_b(out, v);
            else
                sb_none(out);
        } else if (tr_is(in, "s")) {
            sb_b(out, gc_br_skip(&r, (size_t)tr_u(in)));
        } else if (tr_is(in, "y")) {
            size_t k = (size_t)tr_u(in);
            uint8_t *buf = case_alloc(k);
            if (gc_br_bytes(&r, k, buf))
                sb_x(out, buf, k);
            else
                sb_none(out);
        } else if (tr_is(in, "p")) {
            sb_u(out, gc_br_pos(&r));
        } else if (tr_is(in, "r")) {
            sb_u(out, gc_br_remaining(&r));
        } else {
            return false;
        }
        sb_u(out, gc_br_pos(&r));
    }
    return true;
}

typedef struct {
    char op;
    uint64_t v;
    size_t n;
} bw_op;

static void bw_apply(gc_bitwriter *w, const bw_op *ops, size_t nops)
{
    for (size_t k = 0; k < nops; k++) {
        if (ops[k].op == 'u') gc_bw_u(w, ops[k].v, ops[k].n);
        if (ops[k].op == 'i') gc_bw_i(w, (int64_t)ops[k].v, ops[k].n);
        if (ops[k].op == 'b') gc_bw_bool(w, ops[k].v != 0);
    }
}

static bool h_bw(tr_t *in, sb_t *out)
{
    bw_op ops[64];
    size_t nops = 0;
    while (!tr_done(in) && !in->err && nops < 64) {
        bw_op o = {0, 0, 0};
        if (tr_is(in, "u")) {
            o.op = 'u';
            o.v = tr_u(in);
            o.n = (size_t)tr_u(in);
        } else if (tr_is(in, "i")) {
            o.op = 'i';
            o.v = (uint64_t)tr_i(in);
            o.n = (size_t)tr_u(in);
        } else if (tr_is(in, "b")) {
            o.op = 'b';
            o.v = tr_b(in);
        } else {
            return false;
        }
        ops[nops++] = o;
    }
    uint8_t buf[1024];
    gc_bitwriter w;
    gc_bw_init(&w, buf, sizeof buf);
    bw_apply(&w, ops, nops);
    sb_u(out, gc_bw_len_bits(&w));
    sb_x(out, buf, gc_bw_len_bytes(&w));
    /* Tampon trop petit : drapeau levé, rien d'écrit au-delà. */
    size_t len = gc_bw_len_bytes(&w);
    if (len) {
        uint8_t small[1024 + 8];
        memset(small, 0xA5, sizeof small);
        gc_bitwriter s;
        gc_bw_init(&s, small, len - 1);
        bw_apply(&s, ops, nops);
        bool guard = true;
        for (size_t g = len - 1; g < len - 1 + 8; g++)
            if (small[g] != 0xA5) guard = false;
        C_CHECK(s.overflow && guard && gc_bw_len_bits(&s) == gc_bw_len_bits(&w) &&
                    memcmp(small, buf, len - 1) == 0,
                "BitWriter tampon trop petit");
    }
    return true;
}

/* ---- frame --------------------------------------------------------------------------------- */
static bool h_crc(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    sb_u(out, gc_crc24q(d, n));
    return true;
}

static bool h_msg_type(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    sb_u(out, gc_msg_type(d, n));
    return true;
}

typedef struct {
    const uint8_t *p;
    size_t n;
} bytes_ctx;

static int enc_frame_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    const bytes_ctx *c = ctx;
    gc_frame_error e;
    return gc_try_encode_frame(c->p, c->n, out, cap, len, &e);
}

static bool h_try_encode_frame(tr_t *in, sb_t *out)
{
    size_t n, len;
    uint8_t *d = tr_x(in, &n);
    uint8_t *buf = case_alloc(GC_MAX_FRAME);
    gc_frame_error e;
    int rc = gc_try_encode_frame(d, n, buf, GC_MAX_FRAME, &len, &e);
    if (rc == GC_OK) {
        sb_x(out, buf, len);
        bytes_ctx c = {d, n};
        check_caps("try_encode_frame", enc_frame_ctx, &c, len);
    } else if (rc == GC_ERR_DOMAIN) {
        sb_tok(out, "E");
        sb_u(out, e.payload_len);
    } else {
        return false;
    }
    return true;
}

static bool h_encode_frame(tr_t *in, sb_t *out)
{
    size_t n, len;
    uint8_t *d = tr_x(in, &n);
    uint8_t *buf = case_alloc(GC_MAX_FRAME);
    if (gc_encode_frame(d, n, buf, GC_MAX_FRAME, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    return true;
}

static bool h_frame_payload(tr_t *in, sb_t *out)
{
    size_t n, off, pl;
    uint8_t *d = tr_x(in, &n);
    gc_frame_payload(d, n, &off, &pl);
    sb_x(out, d + off, pl);
    sb_u(out, gc_frame_msg_type(d, n));
    sb_u(out, n);
    sb_b(out, n == 0);
    return true;
}

static void framer_counters(sb_t *out, const gc_framer *f)
{
    sb_u(out, f->discarded);
    sb_u(out, f->crc_errors);
}

static bool h_framer(tr_t *in, sb_t *out)
{
    gc_framer f;
    gc_framer_init(&f);
    gc_frame fr;
    bool ok = true;
    while (ok && !tr_done(in) && !in->err) {
        if (tr_is(in, "P")) {
            size_t n;
            uint8_t *d = tr_x(in, &n);
            if (gc_framer_push(&f, d, n) != GC_OK) ok = false;
            C_CHECK(gc_framer_pending(&f) <= 64 * 1024 + 32 * 1024, "Framer : mémoire bornée");
            framer_counters(out, &f);
        } else if (tr_is(in, "N")) {
            int rc = gc_framer_next_frame(&f, &fr);
            if (rc == GC_OK)
                sb_x(out, fr.raw, fr.len);
            else if (rc == GC_NONE)
                sb_none(out);
            else
                ok = false;
            framer_counters(out, &f);
        } else if (tr_is(in, "D")) {
            /* drain_frames : toutes les trames disponibles. */
            sb_t frames = {0};
            size_t count = 0;
            int rc;
            while ((rc = gc_framer_next_frame(&f, &fr)) == GC_OK) {
                sb_x(&frames, fr.raw, fr.len);
                count++;
            }
            if (rc != GC_NONE) ok = false;
            sb_u(out, count);
            if (frames.n) sb_tok(out, frames.s);
            free(frames.s);
            framer_counters(out, &f);
        } else {
            ok = false;
        }
    }
    gc_framer_free(&f);
    return ok;
}

/* ---- nmea ---------------------------------------------------------------------------------- */
/* Longueur nécessaire NUL compris, pour check_caps. */
static int gga_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    size_t l = 0;
    int rc = gc_build_gga_full(ctx, (char *)out, cap, &l);
    *len = l + 1;
    return rc;
}

static void gga_emit(sb_t *out, const gc_gga_fields *g)
{
    size_t len;
    char *buf = case_alloc(4096);
    if (gc_build_gga_full(g, buf, 4096, &len) != GC_OK) {
        sb_tok(out, "ERREUR");
        return;
    }
    sb_x(out, buf, len);
    C_CHECK(buf[len] == 0, "GGA terminée par NUL");
    /* Capacité len + 1 (NUL compris) suffit ; len, len - 1… rendent GC_ERR_BUF. */
    check_caps("build_gga", gga_ctx, g, len + 1);
}

static bool h_build_gga(tr_t *in, sb_t *out)
{
    double lat = tr_f(in), lon = tr_f(in), alt = tr_f(in);
    uint32_t h = (uint32_t)tr_u(in), m = (uint32_t)tr_u(in);
    double s = tr_f(in);
    size_t len;
    char *buf = case_alloc(4096);
    if (gc_build_gga(lat, lon, alt, h, m, s, buf, 4096, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    return true;
}

static bool h_build_gga_full(tr_t *in, sb_t *out)
{
    gc_gga_fields g;
    g.lat = tr_f(in);
    g.lon = tr_f(in);
    g.alt_m = tr_f(in);
    g.utc_h = (uint32_t)tr_u(in);
    g.utc_m = (uint32_t)tr_u(in);
    g.utc_s = tr_f(in);
    g.quality = (uint8_t)tr_u(in);
    g.nsats = (uint8_t)tr_u(in);
    g.hdop = tr_f(in);
    g.has_diff_age = !tr_none(in);
    g.diff_age_s = g.has_diff_age ? tr_f(in) : 0.0;
    gga_emit(out, &g);
    return true;
}

static bool h_parse_gga(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_gga g;
    int rc = gc_parse_gga((const char *)d, n, &g);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_f(out, g.lat);
    sb_f(out, g.lon);
    sb_u(out, g.quality);
    sb_u(out, g.satellites);
    sb_of(out, g.has_hdop, g.hdop);
    sb_of(out, g.has_alt, g.alt_m);
    return true;
}

/* ---- geo ----------------------------------------------------------------------------------- */
static bool h_llh_to_ecef(tr_t *in, sb_t *out)
{
    gc_llh p;
    p.lat = tr_f(in);
    p.lon = tr_f(in);
    p.h = tr_f(in);
    gc_ecef e = gc_llh_to_ecef(p);
    sb_fc(out, e.x);
    sb_fc(out, e.y);
    sb_fc(out, e.z);
    return true;
}

static bool h_ecef_to_llh(tr_t *in, sb_t *out)
{
    gc_ecef p;
    p.x = tr_f(in);
    p.y = tr_f(in);
    p.z = tr_f(in);
    gc_llh l = gc_ecef_to_llh(p);
    sb_fc(out, l.lat);
    sb_fc(out, l.lon);
    sb_fc(out, l.h);
    return true;
}

static void read_pair(tr_t *in, gc_ecef *a, gc_ecef *b)
{
    a->x = tr_f(in);
    a->y = tr_f(in);
    a->z = tr_f(in);
    b->x = tr_f(in);
    b->y = tr_f(in);
    b->z = tr_f(in);
}

static bool h_ecef_distance(tr_t *in, sb_t *out)
{
    gc_ecef a, b;
    read_pair(in, &a, &b);
    sb_fc(out, gc_ecef_distance(a, b));
    return true;
}

static bool h_enu_delta(tr_t *in, sb_t *out)
{
    gc_ecef a, b;
    double e, n, u;
    read_pair(in, &a, &b);
    gc_enu_delta(a, b, &e, &n, &u);
    sb_fc(out, e);
    sb_fc(out, n);
    sb_fc(out, u);
    return true;
}

static bool h_haversine(tr_t *in, sb_t *out)
{
    double a = tr_f(in), b = tr_f(in), c = tr_f(in), d = tr_f(in);
    sb_fc(out, gc_haversine_km(a, b, c, d));
    return true;
}

static bool h_to_degrees(tr_t *in, sb_t *out)
{
    sb_fc(out, gc_to_degrees(tr_f(in)));
    return true;
}

static bool h_to_radians(tr_t *in, sb_t *out)
{
    sb_fc(out, gc_to_radians(tr_f(in)));
    return true;
}

/* ---- time ---------------------------------------------------------------------------------- */
static bool h_set_leaps(tr_t *in, sb_t *out)
{
    (void)out;
    size_t n = (size_t)tr_u(in);
    if (n > 1000) return false;
    gc_leap *v = case_alloc(n * sizeof *v + 1);
    for (size_t k = 0; k < n; k++) {
        v[k].start_unix_s = tr_i(in);
        v[k].leap_s = tr_i(in);
    }
    return gc_set_signal_leaps(n ? v : nullptr, n) == GC_OK;
}

static bool h_leap(tr_t *in, sb_t *out)
{
    sb_i(out, gc_gps_utc_leap_s(tr_i(in)));
    return true;
}

static bool h_tow(tr_t *in, sb_t *out)
{
    sb_i(out, gc_gps_tow_ms(tr_i(in)));
    return true;
}

static bool h_week(tr_t *in, sb_t *out)
{
    sb_i(out, gc_gps_week(tr_i(in)));
    return true;
}

static bool h_latency(tr_t *in, sb_t *out)
{
    gc_msm_epoch e;
    memset(&e, 0, sizeof e);
    uint64_t kind = tr_u(in), a = tr_u(in), b = tr_u(in);
    int64_t now = tr_i(in);
    e.kind = (gc_epoch_kind)kind;
    if (kind == 2) {
        e.day = (uint8_t)a;
        e.tod_ms = (uint32_t)b;
    } else {
        e.tow = (uint32_t)a;
    }
    int64_t lat;
    if (gc_latency_ms(&e, now, &lat) != GC_OK) return false;
    sb_i(out, lat);
    return true;
}

/* ---- sat ----------------------------------------------------------------------------------- */
static bool h_sat_parse(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_sat s;
    int rc = gc_sat_parse((const char *)d, n, &s);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, (uint64_t)s.sys);
    sb_u(out, s.prn);
    return true;
}

static bool h_signal_parse(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_signal s;
    int rc = gc_signal_parse((const char *)d, n, &s);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, s.band);
    sb_u(out, s.attr);
    return true;
}

static bool h_sat_display(tr_t *in, sb_t *out)
{
    gc_sat s;
    s.sys = (gc_constellation)tr_u(in);
    s.prn = (uint8_t)tr_u(in);
    char buf[16];
    size_t n = gc_sat_format(s, buf, sizeof buf);
    sb_x(out, buf, n);
    char tiny[2];
    size_t m = gc_sat_format(s, tiny, sizeof tiny);
    C_CHECK(m == n && tiny[1] == 0, "Sat : tampon trop petit tronqué");
    return true;
}

static bool h_sat_cmp(tr_t *in, sb_t *out)
{
    gc_sat a, b;
    a.sys = (gc_constellation)tr_u(in);
    a.prn = (uint8_t)tr_u(in);
    b.sys = (gc_constellation)tr_u(in);
    b.prn = (uint8_t)tr_u(in);
    sb_i(out, gc_sat_cmp(a, b));
    return true;
}

static bool h_signal_display(tr_t *in, sb_t *out)
{
    gc_signal s;
    s.band = (uint8_t)tr_u(in);
    s.attr = (uint32_t)tr_u(in);
    char buf[16];
    size_t n = gc_signal_format(s, buf, sizeof buf);
    sb_x(out, buf, n);
    char tiny[3];
    size_t m = gc_signal_format(s, tiny, sizeof tiny);
    C_CHECK(m == n && tiny[2] == 0, "Signal : tampon trop petit tronqué");
    return true;
}

static bool h_signal_cmp(tr_t *in, sb_t *out)
{
    gc_signal a, b;
    a.band = (uint8_t)tr_u(in);
    a.attr = (uint32_t)tr_u(in);
    b.band = (uint8_t)tr_u(in);
    b.attr = (uint32_t)tr_u(in);
    sb_i(out, gc_signal_cmp(a, b));
    C_CHECK(gc_signal_eq(a, b) == (gc_signal_cmp(a, b) == 0), "Signal : égalité");
    return true;
}

static bool h_sys_letter(tr_t *in, sb_t *out)
{
    sb_u(out, (unsigned char)gc_sys_letter((gc_constellation)tr_u(in)));
    return true;
}

static bool h_sys_from_letter(tr_t *in, sb_t *out)
{
    gc_constellation c;
    if (gc_sys_from_letter((uint32_t)tr_u(in), &c) == GC_OK)
        sb_u(out, (uint64_t)c);
    else
        sb_none(out);
    return true;
}

static bool freq_common(tr_t *in, sb_t *out, bool wl)
{
    gc_constellation c = (gc_constellation)tr_u(in);
    uint8_t band = (uint8_t)tr_u(in);
    bool has = !tr_none(in);
    int8_t ch = has ? (int8_t)tr_i(in) : 0;
    double f;
    int rc = wl ? gc_wavelength(c, band, has, ch, &f) : gc_frequency(c, band, has, ch, &f);
    sb_of(out, rc == GC_OK, f);
    return rc == GC_OK || rc == GC_NONE;
}

static bool h_frequency(tr_t *in, sb_t *out) { return freq_common(in, out, false); }
static bool h_wavelength(tr_t *in, sb_t *out) { return freq_common(in, out, true); }

/* ---- msm ----------------------------------------------------------------------------------- */
static bool h_const_code(tr_t *in, sb_t *out)
{
    const char *s = gc_constellation_code((gc_constellation)tr_u(in));
    if (!s) return false;
    sb_xs(out, s);
    return true;
}

static bool h_msm_kind(tr_t *in, sb_t *out)
{
    gc_constellation c;
    uint8_t lv;
    if (gc_msm_kind((uint16_t)tr_u(in), &c, &lv) == GC_OK) {
        sb_u(out, (uint64_t)c);
        sb_u(out, lv);
    } else {
        sb_none(out);
    }
    return true;
}

static bool h_signal_band(tr_t *in, sb_t *out)
{
    gc_constellation c = (gc_constellation)tr_u(in);
    const char *b = gc_signal_band(c, (uint8_t)tr_u(in));
    if (b)
        sb_xs(out, b);
    else
        sb_none(out);
    return true;
}

static bool h_msm_header(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_msm_header h;
    int rc = gc_decode_msm_header(d, n, &h);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, h.msg_type);
    sb_u(out, (uint64_t)h.constellation);
    sb_u(out, h.level);
    sb_u(out, h.station_id);
    sb_u(out, (uint64_t)h.epoch.kind);
    if (h.epoch.kind == GC_EPOCH_GLONASS) {
        sb_u(out, h.epoch.day);
        sb_u(out, h.epoch.tod_ms);
    } else {
        sb_u(out, h.epoch.tow);
        sb_u(out, 0);
    }
    sb_b(out, h.multiple_message);
    sb_u(out, h.n_satellites);
    for (size_t k = 0; k < h.n_satellites; k++) sb_u(out, h.satellites[k]);
    sb_u(out, h.n_signals);
    for (size_t k = 0; k < h.n_signals; k++) sb_u(out, h.signals[k]);
    sb_u(out, h.cells);
    const char *bands[32];
    size_t nb;
    if (gc_msm_bands(&h, bands, &nb) != GC_OK) return false;
    sb_u(out, nb);
    for (size_t k = 0; k < nb; k++) sb_xs(out, bands[k]);
    return true;
}

/* ---- station ------------------------------------------------------------------------------- */
static void sp_read(tr_t *in, gc_station_position *p)
{
    memset(p, 0, sizeof *p);
    p->msg_type = (uint16_t)tr_u(in);
    p->station_id = (uint16_t)tr_u(in);
    p->itrf_year = (uint8_t)tr_u(in);
    p->gps = tr_b(in);
    p->glonass = tr_b(in);
    p->galileo = tr_b(in);
    p->non_physical = tr_b(in);
    p->single_oscillator = tr_b(in);
    p->quarter_cycle = (uint8_t)tr_u(in);
    p->x = tr_f(in);
    p->y = tr_f(in);
    p->z = tr_f(in);
    p->has_antenna_height = !tr_none(in);
    if (p->has_antenna_height) p->antenna_height = tr_f(in);
}

static void sp_write(sb_t *out, const gc_station_position *p)
{
    sb_u(out, p->msg_type);
    sb_u(out, p->station_id);
    sb_u(out, p->itrf_year);
    sb_b(out, p->gps);
    sb_b(out, p->glonass);
    sb_b(out, p->galileo);
    sb_b(out, p->non_physical);
    sb_b(out, p->single_oscillator);
    sb_u(out, p->quarter_cycle);
    sb_f(out, p->x);
    sb_f(out, p->y);
    sb_f(out, p->z);
    sb_of(out, p->has_antenna_height, p->antenna_height);
}

static int enc1005_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return gc_encode_1005(ctx, out, cap, len);
}

static bool h_encode_1005(tr_t *in, sb_t *out)
{
    gc_station_position p;
    sp_read(in, &p);
    uint8_t buf[GC_1005_MAX_LEN];
    size_t len;
    if (gc_encode_1005(&p, buf, sizeof buf, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    check_caps("encode_1005", enc1005_ctx, &p, len);
    return true;
}

static bool h_decode_1005(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_station_position p;
    int rc = gc_decode_1005(d, n, &p);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sp_write(out, &p);
    return true;
}

static bool h_rewrite_1005(tr_t *in, sb_t *out)
{
    size_t n, len;
    uint8_t *d = tr_x(in, &n);
    double x = tr_f(in), y = tr_f(in), z = tr_f(in);
    uint8_t buf[GC_1005_MAX_LEN];
    int rc = gc_rewrite_1005(d, n, x, y, z, buf, sizeof buf, &len);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_x(out, buf, len);
    return true;
}

static void ri_read_str(tr_t *in, gc_rtcm_str *s)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    if (n > GC_RTCM_STR_CAP - 1) in->err = true;
    gc_rtcm_str_set(s, (const char *)d, n);
}

static int enc1033_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return gc_encode_1033(ctx, out, cap, len);
}

static bool h_encode_1033(tr_t *in, sb_t *out)
{
    gc_receiver_info *i = case_alloc(sizeof *i);
    i->station_id = (uint16_t)tr_u(in);
    ri_read_str(in, &i->antenna);
    i->antenna_setup_id = (uint8_t)tr_u(in);
    ri_read_str(in, &i->antenna_serial);
    ri_read_str(in, &i->receiver);
    ri_read_str(in, &i->firmware);
    ri_read_str(in, &i->receiver_serial);
    uint8_t buf[GC_1033_MAX_LEN];
    size_t len;
    if (gc_encode_1033(i, buf, sizeof buf, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    check_caps("encode_1033", enc1033_ctx, i, len);
    return true;
}

static bool h_decode_1033(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_receiver_info *i = case_alloc(sizeof *i);
    int rc = gc_decode_1033(d, n, i);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, i->station_id);
    sb_x(out, i->antenna.s, i->antenna.len);
    sb_u(out, i->antenna_setup_id);
    sb_x(out, i->antenna_serial.s, i->antenna_serial.len);
    sb_x(out, i->receiver.s, i->receiver.len);
    sb_x(out, i->firmware.s, i->firmware.len);
    sb_x(out, i->receiver_serial.s, i->receiver_serial.len);
    return true;
}

static void gb_read(tr_t *in, gc_glonass_bias *b)
{
    memset(b, 0, sizeof *b);
    b->station_id = (uint16_t)tr_u(in);
    b->aligned = tr_b(in);
    bool *has[4] = {&b->has_l1ca, &b->has_l1p, &b->has_l2ca, &b->has_l2p};
    double *val[4] = {&b->l1ca, &b->l1p, &b->l2ca, &b->l2p};
    for (int k = 0; k < 4; k++) {
        *has[k] = !tr_none(in);
        if (*has[k]) *val[k] = tr_f(in);
    }
}

static void gb_write(sb_t *out, const gc_glonass_bias *b)
{
    sb_u(out, b->station_id);
    sb_b(out, b->aligned);
    sb_of(out, b->has_l1ca, b->l1ca);
    sb_of(out, b->has_l1p, b->l1p);
    sb_of(out, b->has_l2ca, b->l2ca);
    sb_of(out, b->has_l2p, b->l2p);
}

static int enc1230_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return gc_encode_1230(ctx, out, cap, len);
}

static bool h_encode_1230(tr_t *in, sb_t *out)
{
    gc_glonass_bias b;
    gb_read(in, &b);
    uint8_t buf[GC_1230_MAX_LEN];
    size_t len;
    if (gc_encode_1230(&b, buf, sizeof buf, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    check_caps("encode_1230", enc1230_ctx, &b, len);
    return true;
}

static bool h_decode_1230(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_glonass_bias b;
    int rc = gc_decode_1230(d, n, &b);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    gb_write(out, &b);
    return true;
}

/* ---- classify, eph, crs -------------------------------------------------------------------- */
static bool h_family(tr_t *in, sb_t *out)
{
    const char *s = gc_family_name(gc_family_of((uint16_t)tr_u(in)));
    if (!s) return false;
    sb_xs(out, s);
    return true;
}

static bool h_is_eph(tr_t *in, sb_t *out)
{
    sb_b(out, gc_is_ephemeris((uint16_t)tr_u(in)));
    return true;
}

static bool h_validity(tr_t *in, sb_t *out)
{
    sb_u(out, gc_validity_s((uint16_t)tr_u(in)));
    return true;
}

static bool h_eph_id(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_eph_id id;
    int rc = gc_ephemeris_id(d, n, &id);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, id.msg_type);
    sb_u(out, (unsigned char)id.sys);
    sb_u(out, id.prn);
    sb_u(out, id.issue);
    return true;
}

static bool h_decode_crs(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_announced_crs a;
    int rc = gc_decode_crs(d, n, &a);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, a.msg_type);
    sb_x(out, a.name, a.name_len);
    sb_ou(out, a.has_coord_epoch_raw, a.coord_epoch_raw);
    sb_ob(out, a.has_plate_fixed, a.plate_fixed);
    sb_ou(out, a.has_plate, a.plate);
    return true;
}

static bool h_crs_family(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    sb_u(out, (uint64_t)gc_crs_family_of((const char *)d, n));
    return true;
}

typedef struct {
    const char *name;
    size_t n;
    uint16_t ep;
} scrs_ctx;

static int scrs_fn(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    const scrs_ctx *c = ctx;
    return gc_encode_service_crs(c->name, c->n, c->ep, out, cap, len);
}

static bool h_encode_service_crs(tr_t *in, sb_t *out)
{
    size_t n, len;
    uint8_t *d = tr_x(in, &n);
    uint16_t ep = (uint16_t)tr_u(in);
    uint8_t buf[GC_SERVICE_CRS_MAX_LEN];
    if (gc_encode_service_crs((const char *)d, n, ep, buf, sizeof buf, &len) != GC_OK) return false;
    sb_x(out, buf, len);
    scrs_ctx c = {(const char *)d, n, ep};
    check_caps("encode_service_crs", scrs_fn, &c, len);
    return true;
}

const handler_t BASIC_HANDLERS[] = {
    {"br", h_br},
    {"bw", h_bw},
    {"crc", h_crc},
    {"msg_type", h_msg_type},
    {"try_encode_frame", h_try_encode_frame},
    {"encode_frame", h_encode_frame},
    {"frame_payload", h_frame_payload},
    {"framer", h_framer},
    {"build_gga", h_build_gga},
    {"build_gga_full", h_build_gga_full},
    {"parse_gga", h_parse_gga},
    {"llh_to_ecef", h_llh_to_ecef},
    {"ecef_to_llh", h_ecef_to_llh},
    {"ecef_distance", h_ecef_distance},
    {"enu_delta", h_enu_delta},
    {"haversine_km", h_haversine},
    {"to_degrees", h_to_degrees},
    {"to_radians", h_to_radians},
    {"set_leaps", h_set_leaps},
    {"gps_utc_leap_s", h_leap},
    {"gps_tow_ms", h_tow},
    {"gps_week", h_week},
    {"latency_ms", h_latency},
    {"sat_parse", h_sat_parse},
    {"signal_parse", h_signal_parse},
    {"sat_display", h_sat_display},
    {"sat_cmp", h_sat_cmp},
    {"signal_display", h_signal_display},
    {"signal_cmp", h_signal_cmp},
    {"sys_letter", h_sys_letter},
    {"sys_from_letter", h_sys_from_letter},
    {"frequency", h_frequency},
    {"wavelength", h_wavelength},
    {"constellation_code", h_const_code},
    {"msm_kind", h_msm_kind},
    {"signal_band", h_signal_band},
    {"decode_msm_header", h_msm_header},
    {"encode_1005", h_encode_1005},
    {"decode_1005", h_decode_1005},
    {"rewrite_1005", h_rewrite_1005},
    {"encode_1033", h_encode_1033},
    {"decode_1033", h_decode_1033},
    {"encode_1230", h_encode_1230},
    {"decode_1230", h_decode_1230},
    {"family", h_family},
    {"is_ephemeris", h_is_eph},
    {"validity_s", h_validity},
    {"ephemeris_id", h_eph_id},
    {"decode_crs", h_decode_crs},
    {"crs_family", h_crs_family},
    {"encode_service_crs", h_encode_service_crs},
    {nullptr, nullptr},
};
