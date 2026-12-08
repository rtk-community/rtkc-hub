/* Parité de gnss_engine::eph (partie calcul). */
#include "ge_test/eng.h"
#include "gnss_engine/ge_eph.h"

#include <string.h>

static ge_epoch ep_in(tr_t *in)
{
    ge_epoch e;
    e.sec = tr_i(in);
    e.frac = tr_f(in);
    return e;
}

static void kep_in(tr_t *in, ge_kepler_eph *k)
{
    memset(k, 0, sizeof *k);
    k->sat.sys = (gc_constellation)tr_u(in);
    k->sat.prn = (uint8_t)tr_u(in);
    k->source = (ge_eph_source)tr_u(in);
    k->iode = (uint32_t)tr_u(in);
    k->iodc = (uint32_t)tr_u(in);
    k->toe = ep_in(in);
    k->toc = ep_in(in);
    double *f[20] = {&k->sqrt_a, &k->e,   &k->i0,  &k->omega0, &k->omega,  &k->m0,    &k->delta_n,
                     &k->omega_dot, &k->idot, &k->cuc, &k->cus,    &k->crc,    &k->crs,   &k->cic,
                     &k->cis,    &k->af0, &k->af1, &k->af2,    &k->tgd[0], &k->tgd[1]};
    for (int i = 0; i < 20; i++) *f[i] = tr_f(in);
    k->ura_index = (uint8_t)tr_u(in);
    k->health = (uint32_t)tr_u(in);
    k->healthy = tr_b(in);
}

static void glo_in(tr_t *in, ge_glo_eph *g)
{
    memset(g, 0, sizeof *g);
    g->sat.sys = (gc_constellation)tr_u(in);
    g->sat.prn = (uint8_t)tr_u(in);
    g->channel = (int8_t)tr_i(in);
    g->iode = (uint32_t)tr_u(in);
    g->toe = ep_in(in);
    for (int i = 0; i < 3; i++) g->pos[i] = tr_f(in);
    for (int i = 0; i < 3; i++) g->vel[i] = tr_f(in);
    for (int i = 0; i < 3; i++) g->acc[i] = tr_f(in);
    g->taun = tr_f(in);
    g->gamn = tr_f(in);
    g->dtaun = tr_f(in);
    g->age_days = (uint32_t)tr_u(in);
    g->healthy = tr_b(in);
}

static void eph_in(tr_t *in, ge_ephemeris *e)
{
    memset(e, 0, sizeof *e);
    e->glonass = tr_u(in) == 1;
    if (e->glonass)
        glo_in(in, &e->g);
    else
        kep_in(in, &e->k);
}

static void state_out(sb_t *o, ge_sat_state s)
{
    for (int i = 0; i < 3; i++) sb_fc(o, s.pos[i]);
    for (int i = 0; i < 3; i++) sb_fc(o, s.vel[i]);
    sb_fc(o, s.clk);
    sb_fc(o, s.clk_drift);
    sb_fc(o, s.var);
    sb_u(o, s.iode);
}

static bool h_variance(tr_t *in, sb_t *out)
{
    uint8_t idx = (uint8_t)tr_u(in);
    sb_f(out, ge_ura_variance(idx));
    sb_f(out, ge_sisa_variance(idx));
    return true;
}

static bool h_kepler_e(tr_t *in, sb_t *out)
{
    double m = tr_f(in), e = tr_f(in);
    sb_fc(out, ge_kepler_e(m, e));
    return true;
}

static bool h_kepler(tr_t *in, sb_t *out)
{
    ge_ephemeris e = {0};
    kep_in(in, &e.k);
    uint64_t nt = tr_u(in);
    for (uint64_t q = 0; q < nt && !in->err; q++) {
        ge_epoch t = ep_in(in);
        double p[3], ek;
        ge_kepler_position(&e.k, t, p, &ek);
        for (int i = 0; i < 3; i++) sb_fc(out, p[i]);
        sb_fc(out, ek);
        sb_fc(out, ge_kepler_clock(&e.k, t));
        state_out(out, ge_kepler_state(&e.k, t));
        sb_fc(out, ge_eph_clock(&e, t));
        sb_fc(out, ge_eph_max_age(&e));
        state_out(out, ge_eph_state(&e, t));
    }
    return true;
}

static bool h_glonass(tr_t *in, sb_t *out)
{
    ge_ephemeris e = {0};
    e.glonass = true;
    glo_in(in, &e.g);
    ge_epoch t = ep_in(in);
    double x[6];
    ge_glo_integrate(&e.g, t, x);
    for (int i = 0; i < 6; i++) sb_fc(out, x[i]);
    sb_fc(out, ge_glo_clock(&e.g, t));
    state_out(out, ge_glo_state(&e.g, t));
    sb_fc(out, ge_eph_max_age(&e));
    sb_fc(out, ge_eph_clock(&e, t));
    return true;
}

static bool h_resolve(tr_t *in, sb_t *out)
{
    int64_t raw = tr_i(in);
    uint32_t bits = (uint32_t)tr_u(in);
    ge_epoch near = ep_in(in);
    sb_i(out, ge_eph_resolve_week(raw, bits, near));
    return true;
}

static void brief(sb_t *o, const ge_ephemeris *e)
{
    if (!e) {
        sb_none(o);
        return;
    }
    gc_sat s = ge_eph_sat(e);
    ge_epoch toe = ge_eph_toe(e);
    sb_u(o, (uint64_t)s.sys);
    sb_u(o, s.prn);
    sb_u(o, (uint64_t)ge_eph_source_of(e));
    sb_i(o, toe.sec);
    sb_f(o, toe.frac);
    sb_u(o, ge_eph_iode(e));
    sb_b(o, ge_eph_healthy(e));
    if (e->glonass) {
        sb_f(o, e->g.pos[0]);
        sb_i(o, e->g.channel);
    } else {
        sb_f(o, e->k.m0);
        sb_f(o, e->k.af0);
    }
}

static bool h_navstore(tr_t *in, sb_t *out)
{
    ge_nav_store st[3];
    ge_nav_store_new(&st[0]);
    ge_nav_store_unbounded(&st[1]);
    ge_nav_store_default(&st[2]);
    uint64_t nops = tr_u(in);
    bool ok = true;
    for (uint64_t q = 0; q < nops && ok && !in->err; q++) {
        uint64_t op = tr_u(in), si = tr_u(in);
        if (si > 2) {
            ok = false;
            break;
        }
        if (op <= 4) {
            ge_ephemeris e;
            eph_in(in, &e);
            bool added;
            if (ge_nav_store_insert(&st[si], &e, &added) != GC_OK) ok = false;
            sb_b(out, added);
        } else if (op == 5) {
            uint64_t sj = tr_u(in);
            if (sj > 2) {
                ok = false;
                break;
            }
            /* merge depuis une copie (le Rust clone l'autre magasin) */
            ge_nav_store other;
            ge_nav_store_default(&other);
            other.gal_prefer_inav = st[sj].gal_prefer_inav;
            other.retention_s = st[sj].retention_s;
            if (ge_nav_store_merge(&other, &st[sj]) != GC_OK) ok = false;
            other.retention_s = st[sj].retention_s;
            if (ok && ge_nav_store_merge(&st[si], &other) != GC_OK) ok = false;
            ge_nav_store_free(&other);
            sb_u(out, ge_nav_store_len(&st[si]));
        } else {
            gc_sat sat;
            sat.sys = (gc_constellation)tr_u(in);
            sat.prn = (uint8_t)tr_u(in);
            ge_epoch t = ep_in(in);
            uint32_t iode = (uint32_t)tr_u(in);
            const ge_nav_store *s = &st[si];
            brief(out, ge_nav_store_select(s, sat, t));
            brief(out, ge_nav_store_select_iode(s, sat, iode, t));
            int8_t ch;
            if (ge_nav_store_glo_channel(s, sat, &ch) == GC_OK)
                sb_i(out, ch);
            else
                sb_none(out);
            size_t na = 0;
            while (ge_nav_store_all(s, sat, na)) na++;
            sb_u(out, na);
            for (size_t k = 0; k < na; k++) brief(out, ge_nav_store_all(s, sat, k));
            size_t len = ge_nav_store_len(s);
            sb_u(out, len);
            sb_b(out, len == 0);
            size_t total;
            (void)ge_nav_store_sats(s, nullptr, 0, &total);
            gc_sat *v = case_alloc((total + 1) * sizeof *v);
            size_t w = ge_nav_store_sats(s, v, total, &total);
            sb_u(out, w);
            for (size_t k = 0; k < w; k++) {
                sb_u(out, (uint64_t)v[k].sys);
                sb_u(out, v[k].prn);
            }
        }
    }
    for (int k = 0; k < 3; k++) ge_nav_store_free(&st[k]);
    return ok;
}

/* ---- Partie RTCM ------------------------------------------------------------------------------ */
static void ep_out(sb_t *o, ge_epoch e)
{
    sb_i(o, e.sec);
    sb_f(o, e.frac);
}

/* Éphéméride complète, au format d'entrée (`eph_in` de l'oracle). */
static void eph_out(sb_t *o, const ge_ephemeris *e)
{
    if (e->glonass) {
        const ge_glo_eph *g = &e->g;
        sb_u(o, 1);
        sb_u(o, (uint64_t)g->sat.sys);
        sb_u(o, g->sat.prn);
        sb_i(o, g->channel);
        sb_u(o, g->iode);
        ep_out(o, g->toe);
        for (int i = 0; i < 3; i++) sb_f(o, g->pos[i]);
        for (int i = 0; i < 3; i++) sb_f(o, g->vel[i]);
        for (int i = 0; i < 3; i++) sb_f(o, g->acc[i]);
        sb_f(o, g->taun);
        sb_f(o, g->gamn);
        sb_f(o, g->dtaun);
        sb_u(o, g->age_days);
        sb_b(o, g->healthy);
        return;
    }
    const ge_kepler_eph *k = &e->k;
    sb_u(o, 0);
    sb_u(o, (uint64_t)k->sat.sys);
    sb_u(o, k->sat.prn);
    sb_u(o, (uint64_t)k->source);
    sb_u(o, k->iode);
    sb_u(o, k->iodc);
    ep_out(o, k->toe);
    ep_out(o, k->toc);
    const double f[20] = {k->sqrt_a, k->e,   k->i0,  k->omega0, k->omega,  k->m0,    k->delta_n,
                          k->omega_dot, k->idot, k->cuc, k->cus,    k->crc,    k->crs,   k->cic,
                          k->cis,    k->af0, k->af1, k->af2,    k->tgd[0], k->tgd[1]};
    for (int i = 0; i < 20; i++) sb_f(o, f[i]);
    sb_u(o, k->ura_index);
    sb_u(o, k->health);
    sb_b(o, k->healthy);
}

static void decode_out(sb_t *o, const uint8_t *p, size_t n, ge_epoch now)
{
    ge_ephemeris e;
    int rc = ge_eph_from_rtcm(p, n, now, &e);
    if (rc == GC_OK)
        eph_out(o, &e);
    else
        sb_none(o);
}

static int enc_kep(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return ge_eph_to_rtcm(ctx, out, cap, len);
}
static int enc_glo(const void *ctx, uint8_t *out, size_t cap, size_t *len)
{
    return ge_eph_to_rtcm_glonass(ctx, out, cap, len);
}

static bool h_to_rtcm(tr_t *in, sb_t *out)
{
    ge_kepler_eph k;
    kep_in(in, &k);
    ge_epoch now = ep_in(in);
    uint8_t buf[GE_EPH_RTCM_MAX_LEN];
    size_t n = 0;
    int rc = ge_eph_to_rtcm(&k, buf, sizeof buf, &n);
    if (rc == GC_OK) {
        sb_x(out, buf, n);
        decode_out(out, buf, n, now);
        check_caps("eph_to_rtcm (capacité)", enc_kep, &k, n);
    } else {
        C_CHECK(rc == GC_NONE, "eph_to_rtcm : GC_NONE");
        sb_none(out);
    }
    return true;
}

static bool h_to_rtcm_glo(tr_t *in, sb_t *out)
{
    ge_glo_eph g;
    glo_in(in, &g);
    ge_epoch now = ep_in(in);
    uint8_t buf[GE_EPH_RTCM_MAX_LEN];
    size_t n = 0;
    int rc = ge_eph_to_rtcm_glonass(&g, buf, sizeof buf, &n);
    if (rc == GC_OK) {
        sb_x(out, buf, n);
        decode_out(out, buf, n, now);
        check_caps("eph_to_rtcm_glonass (capacité)", enc_glo, &g, n);
    } else {
        C_CHECK(rc == GC_NONE, "eph_to_rtcm_glonass : GC_NONE");
        sb_none(out);
    }
    return true;
}

static bool h_from_rtcm(tr_t *in, sb_t *out)
{
    size_t n;
    uint8_t *p = tr_x(in, &n);
    ge_epoch now = ep_in(in);
    decode_out(out, p, n, now);
    return true;
}

const handler_t EPH_HANDLERS[] = {
    {"eph_to_rtcm", h_to_rtcm}, {"eph_to_rtcm_glo", h_to_rtcm_glo}, {"eph_from_rtcm", h_from_rtcm},
    {"eph_variance", h_variance}, {"eph_kepler_e", h_kepler_e}, {"eph_kepler", h_kepler},
    {"eph_glonass", h_glonass},   {"eph_resolve_week", h_resolve}, {"eph_navstore", h_navstore},
    {nullptr, nullptr},
};
