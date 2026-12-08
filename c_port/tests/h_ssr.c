/* Gestionnaires du corpus : ssr. */
#include "gc_test/harness.h"

#include <stdlib.h>
#include <string.h>

/* ---- Lecture / écriture d'un message (format de oracle/src/ssr_gen.rs) --------------------- */
static void opt_bool_read(tr_t *in, bool *has, bool *v)
{
    *has = !tr_none(in);
    *v = *has ? tr_b(in) : false;
}

static void hdr_read(tr_t *in, gc_ssr_header *h)
{
    memset(h, 0, sizeof *h);
    h->format.igs = tr_u(in) == 1;
    h->format.version = (uint8_t)tr_u(in);
    h->kind = (gc_ssr_kind)tr_u(in);
    h->constellation = cidx(tr_i(in));
    h->epoch_s = (uint32_t)tr_u(in);
    h->epoch_is_tod = tr_b(in);
    h->update_interval = (uint8_t)tr_u(in);
    h->multiple_message = tr_b(in);
    opt_bool_read(in, &h->has_regional_crs, &h->regional_crs);
    h->iod_ssr = (uint8_t)tr_u(in);
    h->provider_id = (uint16_t)tr_u(in);
    h->solution_id = (uint8_t)tr_u(in);
    opt_bool_read(in, &h->has_dispersive_bias_consistency, &h->dispersive_bias_consistency);
    opt_bool_read(in, &h->has_mw_consistency, &h->mw_consistency);
}

static void hdr_write(sb_t *out, const gc_ssr_header *h)
{
    sb_u(out, h->format.igs ? 1 : 0);
    sb_u(out, h->format.igs ? h->format.version : 0);
    sb_u(out, (uint64_t)h->kind);
    sb_i(out, (int64_t)h->constellation);
    sb_u(out, h->epoch_s);
    sb_b(out, h->epoch_is_tod);
    sb_u(out, h->update_interval);
    sb_b(out, h->multiple_message);
    sb_ob(out, h->has_regional_crs, h->regional_crs);
    sb_u(out, h->iod_ssr);
    sb_u(out, h->provider_id);
    sb_u(out, h->solution_id);
    sb_ob(out, h->has_dispersive_bias_consistency, h->dispersive_bias_consistency);
    sb_ob(out, h->has_mw_consistency, h->mw_consistency);
}

static void orbit_read(tr_t *in, gc_orbit_corr *o)
{
    o->prn = (uint8_t)tr_u(in);
    o->iod = (uint32_t)tr_u(in);
    o->has_iod_extra = !tr_none(in);
    o->iod_extra = o->has_iod_extra ? (uint32_t)tr_u(in) : 0;
    o->radial = tr_f(in);
    o->along = tr_f(in);
    o->cross = tr_f(in);
    o->dot_radial = tr_f(in);
    o->dot_along = tr_f(in);
    o->dot_cross = tr_f(in);
}

static void orbit_write(sb_t *out, const gc_orbit_corr *o)
{
    sb_u(out, o->prn);
    sb_u(out, o->iod);
    sb_ou(out, o->has_iod_extra, o->iod_extra);
    sb_f(out, o->radial);
    sb_f(out, o->along);
    sb_f(out, o->cross);
    sb_f(out, o->dot_radial);
    sb_f(out, o->dot_along);
    sb_f(out, o->dot_cross);
}

static void clock_read(tr_t *in, gc_clock_corr *c)
{
    c->prn = (uint8_t)tr_u(in);
    c->c0 = tr_f(in);
    c->c1 = tr_f(in);
    c->c2 = tr_f(in);
}

static void clock_write(sb_t *out, const gc_clock_corr *c)
{
    sb_u(out, c->prn);
    sb_f(out, c->c0);
    sb_f(out, c->c1);
    sb_f(out, c->c2);
}

static void sig_read(tr_t *in, bool *has, gc_signal *s)
{
    *has = !tr_none(in);
    if (*has) {
        s->band = (uint8_t)tr_u(in);
        s->attr = (uint32_t)tr_u(in);
    } else {
        s->band = 0;
        s->attr = 0;
    }
}

static void sig_write(sb_t *out, bool has, gc_signal s)
{
    if (has) {
        sb_u(out, s.band);
        sb_u(out, s.attr);
    } else {
        sb_none(out);
    }
}

static gc_f64_row *rows_read(tr_t *in, size_t *n)
{
    *n = (size_t)tr_u(in);
    if (*n > 1000) {
        in->err = true;
        *n = 0;
    }
    gc_f64_row *r = case_alloc(*n * sizeof *r);
    for (size_t k = 0; k < *n; k++) {
        r[k].n = (size_t)tr_u(in);
        if (r[k].n > 1000) {
            in->err = true;
            r[k].n = 0;
        }
        r[k].v = case_alloc(r[k].n * sizeof(double));
        for (size_t j = 0; j < r[k].n; j++) r[k].v[j] = tr_f(in);
    }
    return r;
}

static void rows_write(sb_t *out, const gc_f64_row *r, size_t n)
{
    sb_u(out, n);
    for (size_t k = 0; k < n; k++) {
        sb_u(out, r[k].n);
        for (size_t j = 0; j < r[k].n; j++) sb_f(out, r[k].v[j]);
    }
}

static size_t count_read(tr_t *in)
{
    uint64_t n = tr_u(in);
    if (n > 10000) {
        in->err = true;
        return 0;
    }
    return (size_t)n;
}

static void body_read(tr_t *in, gc_ssr_body *b)
{
    memset(b, 0, sizeof *b);
    b->kind = (gc_ssr_kind)tr_u(in);
    if (b->kind == GC_SSR_VTEC) {
        b->vtec.quality_tecu = tr_f(in);
        b->vtec.n_layers = count_read(in);
        b->vtec.layers = case_alloc(b->vtec.n_layers * sizeof *b->vtec.layers);
        for (size_t l = 0; l < b->vtec.n_layers; l++) {
            gc_vtec_layer *L = &b->vtec.layers[l];
            L->height_km = tr_f(in);
            L->degree = (uint8_t)tr_u(in);
            L->order = (uint8_t)tr_u(in);
            L->cos = rows_read(in, &L->n_cos);
            L->sin = rows_read(in, &L->n_sin);
        }
        return;
    }
    size_t n = count_read(in);
    b->n = n;
    switch (b->kind) {
    case GC_SSR_ORBIT:
        b->v.orbit = case_alloc(n * sizeof *b->v.orbit);
        for (size_t k = 0; k < n; k++) orbit_read(in, &b->v.orbit[k]);
        break;
    case GC_SSR_CLOCK:
        b->v.clock = case_alloc(n * sizeof *b->v.clock);
        for (size_t k = 0; k < n; k++) clock_read(in, &b->v.clock[k]);
        break;
    case GC_SSR_ORBIT_CLOCK:
        b->v.orbit_clock = case_alloc(n * sizeof *b->v.orbit_clock);
        for (size_t k = 0; k < n; k++) {
            orbit_read(in, &b->v.orbit_clock[k].orbit);
            clock_read(in, &b->v.orbit_clock[k].clock);
        }
        break;
    case GC_SSR_CODE_BIAS:
        b->v.code_bias = case_alloc(n * sizeof *b->v.code_bias);
        for (size_t k = 0; k < n; k++) {
            gc_code_bias_entry *e = &b->v.code_bias[k];
            e->prn = (uint8_t)tr_u(in);
            e->n_biases = count_read(in);
            e->biases = case_alloc(e->n_biases * sizeof *e->biases);
            for (size_t j = 0; j < e->n_biases; j++) {
                e->biases[j].indicator = (uint8_t)tr_u(in);
                sig_read(in, &e->biases[j].has_signal, &e->biases[j].signal);
                e->biases[j].bias = tr_f(in);
            }
        }
        break;
    case GC_SSR_PHASE_BIAS:
        b->v.phase_bias = case_alloc(n * sizeof *b->v.phase_bias);
        for (size_t k = 0; k < n; k++) {
            gc_phase_bias_entry *e = &b->v.phase_bias[k];
            e->prn = (uint8_t)tr_u(in);
            e->yaw_deg = tr_f(in);
            e->yaw_rate_deg_s = tr_f(in);
            e->n_biases = count_read(in);
            e->biases = case_alloc(e->n_biases * sizeof *e->biases);
            for (size_t j = 0; j < e->n_biases; j++) {
                gc_phase_bias *p = &e->biases[j];
                p->indicator = (uint8_t)tr_u(in);
                sig_read(in, &p->has_signal, &p->signal);
                p->integer_indicator = tr_b(in);
                p->wl_integer_indicator = (uint8_t)tr_u(in);
                p->discontinuity_counter = (uint8_t)tr_u(in);
                p->bias = tr_f(in);
            }
        }
        break;
    case GC_SSR_URA:
        b->v.ura = case_alloc(n * sizeof *b->v.ura);
        for (size_t k = 0; k < n; k++) {
            b->v.ura[k].prn = (uint8_t)tr_u(in);
            b->v.ura[k].ura_raw = (uint8_t)tr_u(in);
            b->v.ura[k].ura_m = tr_f(in);
        }
        break;
    case GC_SSR_HIGH_RATE_CLOCK:
        b->v.high_rate_clock = case_alloc(n * sizeof *b->v.high_rate_clock);
        for (size_t k = 0; k < n; k++) {
            b->v.high_rate_clock[k].prn = (uint8_t)tr_u(in);
            b->v.high_rate_clock[k].dclk = tr_f(in);
        }
        break;
    default: in->err = true; break;
    }
}

static void body_write(sb_t *out, const gc_ssr_body *b)
{
    sb_u(out, (uint64_t)gc_ssr_body_kind(b));
    if (b->kind == GC_SSR_VTEC) {
        sb_f(out, b->vtec.quality_tecu);
        sb_u(out, b->vtec.n_layers);
        for (size_t l = 0; l < b->vtec.n_layers; l++) {
            const gc_vtec_layer *L = &b->vtec.layers[l];
            sb_f(out, L->height_km);
            sb_u(out, L->degree);
            sb_u(out, L->order);
            rows_write(out, L->cos, L->n_cos);
            rows_write(out, L->sin, L->n_sin);
        }
        return;
    }
    sb_u(out, b->n);
    for (size_t k = 0; k < b->n; k++) {
        switch (b->kind) {
        case GC_SSR_ORBIT: orbit_write(out, &b->v.orbit[k]); break;
        case GC_SSR_CLOCK: clock_write(out, &b->v.clock[k]); break;
        case GC_SSR_ORBIT_CLOCK:
            orbit_write(out, &b->v.orbit_clock[k].orbit);
            clock_write(out, &b->v.orbit_clock[k].clock);
            break;
        case GC_SSR_CODE_BIAS: {
            const gc_code_bias_entry *e = &b->v.code_bias[k];
            sb_u(out, e->prn);
            sb_u(out, e->n_biases);
            for (size_t j = 0; j < e->n_biases; j++) {
                sb_u(out, e->biases[j].indicator);
                sig_write(out, e->biases[j].has_signal, e->biases[j].signal);
                sb_f(out, e->biases[j].bias);
            }
            break;
        }
        case GC_SSR_PHASE_BIAS: {
            const gc_phase_bias_entry *e = &b->v.phase_bias[k];
            sb_u(out, e->prn);
            sb_f(out, e->yaw_deg);
            sb_f(out, e->yaw_rate_deg_s);
            sb_u(out, e->n_biases);
            for (size_t j = 0; j < e->n_biases; j++) {
                const gc_phase_bias *p = &e->biases[j];
                sb_u(out, p->indicator);
                sig_write(out, p->has_signal, p->signal);
                sb_b(out, p->integer_indicator);
                sb_u(out, p->wl_integer_indicator);
                sb_u(out, p->discontinuity_counter);
                sb_f(out, p->bias);
            }
            break;
        }
        case GC_SSR_URA:
            sb_u(out, b->v.ura[k].prn);
            sb_u(out, b->v.ura[k].ura_raw);
            sb_f(out, b->v.ura[k].ura_m);
            break;
        case GC_SSR_HIGH_RATE_CLOCK:
            sb_u(out, b->v.high_rate_clock[k].prn);
            sb_f(out, b->v.high_rate_clock[k].dclk);
            break;
        default: break;
        }
    }
}

static void msg_read(tr_t *in, gc_ssr_message *m)
{
    hdr_read(in, &m->header);
    body_read(in, &m->body);
}

static void err_write(sb_t *out, const gc_ssr_encode_error *e)
{
    sb_tok(out, "E");
    sb_u(out, (uint64_t)e->kind);
    bool has_field = e->kind == GC_SSR_ENC_HEADER || e->kind == GC_SSR_ENC_OUT_OF_RANGE;
    if (has_field)
        sb_xs(out, e->field);
    else
        sb_none(out);
    sb_f(out, has_field ? e->value : 0.0);
    sb_u(out, (e->kind == GC_SSR_ENC_OUT_OF_RANGE || e->kind == GC_SSR_ENC_TOO_LONG) ? e->prn : 0);
    sb_u(out, e->kind == GC_SSR_ENC_TOO_MANY_SATS ? e->n : 0);
    sb_u(out, e->kind == GC_SSR_ENC_TOO_MANY_SATS ? e->max : 0);
    sb_u(out, e->kind == GC_SSR_ENC_TOO_LONG ? e->len : 0);
    uint8_t sat;
    int rc = gc_ssr_encode_error_satellite(e, &sat);
    sb_ou(out, rc == GC_OK, sat);
    char msg[1024];
    size_t n = gc_ssr_encode_error_format(e, msg, sizeof msg);
    sb_x(out, msg, n < sizeof msg ? n : sizeof msg - 1);
}

/* ---- Encodage ----------------------------------------------------------------------------- */
static int enc_rtcm_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    gc_ssr_encode_error e;
    return gc_encode_ssr_rtcm(ctx, out, cap, len, &e);
}

static int enc_igs_ctx(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    gc_ssr_encode_error e;
    return gc_encode_ssr_igs(ctx, out, cap, len, &e);
}

static bool enc_common(tr_t *in, sb_t *out, bool igs)
{
    gc_ssr_message *m = case_alloc(sizeof *m);
    msg_read(in, m);
    if (in->err) return false;
    uint8_t *buf = case_alloc(GC_SSR_MAX_LEN);
    size_t len;
    gc_ssr_encode_error e;
    int rc = igs ? gc_encode_ssr_igs(m, buf, GC_SSR_MAX_LEN, &len, &e)
                 : gc_encode_ssr_rtcm(m, buf, GC_SSR_MAX_LEN, &len, &e);
    if (rc == GC_OK) {
        sb_x(out, buf, len);
        check_caps(igs ? "encode_ssr_igs" : "encode_ssr_rtcm", igs ? enc_igs_ctx : enc_rtcm_ctx, m,
                   len);
    } else if (rc == GC_ERR_DOMAIN) {
        err_write(out, &e);
    } else {
        return false;
    }
    return true;
}

static bool h_enc_rtcm(tr_t *in, sb_t *out) { return enc_common(in, out, false); }
static bool h_enc_igs(tr_t *in, sb_t *out) { return enc_common(in, out, true); }

typedef struct {
    const gc_ssr_encoded *e;
} frames_ctx;

static int frames_fn(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return gc_ssr_encoded_frames(((const frames_ctx *)ctx)->e, out, cap, len);
}

static bool split_common(tr_t *in, sb_t *out, bool igs)
{
    gc_ssr_message *m = case_alloc(sizeof *m);
    msg_read(in, m);
    if (in->err) return false;
    gc_ssr_encoded r;
    int rc = igs ? gc_encode_ssr_igs_split(m, &r) : gc_encode_ssr_rtcm_split(m, &r);
    if (rc != GC_OK) return false;
    sb_u(out, r.n_payloads);
    size_t total = 0;
    for (size_t k = 0; k < r.n_payloads; k++) {
        sb_x(out, r.payloads[k], r.payload_lens[k]);
        C_CHECK(r.payload_lens[k] <= GC_MAX_PAYLOAD, "SSR découpé : charge <= 1 023 octets");
        total += r.payload_lens[k] + 6;
    }
    sb_u(out, r.n_skipped);
    for (size_t k = 0; k < r.n_skipped; k++) err_write(out, &r.skipped[k]);
    if (r.has_error)
        err_write(out, &r.error);
    else
        sb_none(out);
    uint8_t *fr = case_alloc(total);
    size_t flen;
    bool ok = gc_ssr_encoded_frames(&r, fr, total, &flen) == GC_OK;
    if (ok) {
        sb_x(out, fr, flen);
        frames_ctx c = {&r};
        check_caps("ssr_encoded_frames", frames_fn, &c, flen);
    }
    size_t np = gc_ssr_encoded_n_problems(&r);
    sb_u(out, np);
    C_CHECK(gc_ssr_encoded_problem(&r, np) == nullptr, "SSR problems : borne");
    gc_ssr_encoded_free(&r);
    return ok;
}

static bool h_split_rtcm(tr_t *in, sb_t *out) { return split_common(in, out, false); }
static bool h_split_igs(tr_t *in, sb_t *out) { return split_common(in, out, true); }

static bool h_body_select(tr_t *in, sb_t *out)
{
    gc_ssr_message *m = case_alloc(sizeof *m);
    msg_read(in, m);
    size_t n = count_read(in);
    size_t *idx = case_alloc(n * sizeof *idx);
    for (size_t k = 0; k < n; k++) idx[k] = (size_t)tr_u(in);
    gc_ssr_body b;
    if (in->err || gc_ssr_body_select(&m->body, n ? idx : nullptr, n, &b) != GC_OK) return false;
    body_write(out, &b);
    gc_ssr_body_free(&b);
    return true;
}

static bool h_body_info(tr_t *in, sb_t *out)
{
    gc_ssr_message *m = case_alloc(sizeof *m);
    msg_read(in, m);
    size_t j = (size_t)tr_u(in);
    uint8_t prn;
    int rc = gc_ssr_body_prn_at(&m->body, j, &prn);
    if (rc != GC_OK && rc != GC_NONE) return false;
    sb_ou(out, rc == GC_OK, prn);
    sb_u(out, gc_ssr_body_n_satellites(&m->body));
    sb_u(out, (uint64_t)gc_ssr_body_kind(&m->body));
    sb_f(out, gc_ssr_header_update_interval_s(&m->header));
    return true;
}

/* ---- Décodage ----------------------------------------------------------------------------- */
static bool h_decode_ssr(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_ssr_message m;
    int rc = gc_decode_ssr(d, n, &m);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    hdr_write(out, &m.header);
    body_write(out, &m.body);
    gc_ssr_message_free(&m);
    return true;
}

static bool h_decode_igs_hdr(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *d = tr_x(in, &n);
    gc_igs_ssr_header h;
    int rc = gc_decode_igs_ssr_header(d, n, &h);
    if (rc == GC_NONE) {
        sb_none(out);
        return true;
    }
    if (rc != GC_OK) return false;
    sb_u(out, h.version);
    sb_u(out, h.subtype);
    sb_i(out, (int64_t)h.constellation);
    sb_u(out, (uint64_t)h.kind);
    sb_u(out, h.epoch_s);
    sb_u(out, h.update_interval);
    sb_b(out, h.multiple_message);
    sb_ob(out, h.has_regional_crs, h.regional_crs);
    sb_u(out, h.iod_ssr);
    sb_u(out, h.provider_id);
    sb_u(out, h.solution_id);
    sb_ob(out, h.has_dispersive_bias_consistency, h.dispersive_bias_consistency);
    sb_ob(out, h.has_mw_consistency, h.mw_consistency);
    sb_ou(out, h.has_n_satellites, h.n_satellites);
    return true;
}

/* ---- Classement et tables ------------------------------------------------------------------ */
static bool h_rtcm_ssr_kind(tr_t *in, sb_t *out)
{
    gc_constellation c;
    gc_ssr_kind k;
    if (gc_rtcm_ssr_kind((uint16_t)tr_u(in), &c, &k) == GC_OK) {
        sb_i(out, (int64_t)c);
        sb_u(out, (uint64_t)k);
    } else {
        sb_none(out);
    }
    return true;
}

static bool h_igs_ssr_kind(tr_t *in, sb_t *out)
{
    gc_constellation c;
    gc_ssr_kind k;
    if (gc_igs_ssr_kind((uint8_t)tr_u(in), &c, &k) == GC_OK) {
        sb_i(out, (int64_t)c);
        sb_u(out, (uint64_t)k);
    } else {
        sb_none(out);
    }
    return true;
}

static bool h_rtcm_ssr_msg(tr_t *in, sb_t *out)
{
    gc_constellation c = cidx(tr_i(in));
    gc_ssr_kind k = (gc_ssr_kind)tr_u(in);
    uint16_t v;
    int rc = gc_rtcm_ssr_msg(c, k, &v);
    sb_ou(out, rc == GC_OK, v);
    return rc == GC_OK || rc == GC_NONE;
}

static bool h_igs_subtype(tr_t *in, sb_t *out)
{
    gc_constellation c = cidx(tr_i(in));
    gc_ssr_kind k = (gc_ssr_kind)tr_u(in);
    uint8_t v;
    int rc = gc_igs_ssr_subtype(c, k, &v);
    sb_ou(out, rc == GC_OK, v);
    return rc == GC_OK || rc == GC_NONE;
}

static bool h_ui_s(tr_t *in, sb_t *out)
{
    sb_f(out, gc_update_interval_s((uint8_t)tr_u(in)));
    return true;
}

static bool h_ui_index(tr_t *in, sb_t *out)
{
    sb_u(out, gc_update_interval_index(tr_f(in)));
    return true;
}

static bool h_ura_m(tr_t *in, sb_t *out)
{
    sb_f(out, gc_ssr_ura_m((uint8_t)tr_u(in)));
    return true;
}

static bool h_ura_index(tr_t *in, sb_t *out)
{
    sb_u(out, gc_ssr_ura_index(tr_f(in)));
    return true;
}

static bool sig_common(tr_t *in, sb_t *out, bool igs)
{
    gc_constellation c = (gc_constellation)tr_u(in);
    uint8_t i = (uint8_t)tr_u(in);
    gc_signal s;
    int rc = igs ? gc_igs_signal(c, i, &s) : gc_rtcm_signal(c, i, &s);
    sig_write(out, rc == GC_OK, s);
    return rc == GC_OK || rc == GC_NONE;
}

static bool h_rtcm_signal(tr_t *in, sb_t *out) { return sig_common(in, out, false); }
static bool h_igs_signal(tr_t *in, sb_t *out) { return sig_common(in, out, true); }

static bool ind_common(tr_t *in, sb_t *out, bool igs)
{
    gc_constellation c = (gc_constellation)tr_u(in);
    gc_signal s;
    s.band = (uint8_t)tr_u(in);
    s.attr = (uint32_t)tr_u(in);
    uint8_t v;
    int rc = igs ? gc_igs_signal_indicator(c, s, &v) : gc_rtcm_signal_indicator(c, s, &v);
    sb_ou(out, rc == GC_OK, v);
    return rc == GC_OK || rc == GC_NONE;
}

static bool h_rtcm_ind(tr_t *in, sb_t *out) { return ind_common(in, out, false); }
static bool h_igs_ind(tr_t *in, sb_t *out) { return ind_common(in, out, true); }

const handler_t SSR_HANDLERS[] = {
    {"rtcm_ssr_kind", h_rtcm_ssr_kind},
    {"igs_ssr_kind", h_igs_ssr_kind},
    {"rtcm_ssr_msg", h_rtcm_ssr_msg},
    {"igs_ssr_subtype", h_igs_subtype},
    {"update_interval_s", h_ui_s},
    {"update_interval_index", h_ui_index},
    {"ssr_ura_m", h_ura_m},
    {"ssr_ura_index", h_ura_index},
    {"rtcm_signal", h_rtcm_signal},
    {"igs_signal", h_igs_signal},
    {"rtcm_signal_indicator", h_rtcm_ind},
    {"igs_signal_indicator", h_igs_ind},
    {"decode_ssr", h_decode_ssr},
    {"decode_igs_ssr_header", h_decode_igs_hdr},
    {"encode_ssr_rtcm", h_enc_rtcm},
    {"encode_ssr_igs", h_enc_igs},
    {"encode_ssr_rtcm_split", h_split_rtcm},
    {"encode_ssr_igs_split", h_split_igs},
    {"body_select", h_body_select},
    {"body_info", h_body_info},
    {nullptr, nullptr},
};
