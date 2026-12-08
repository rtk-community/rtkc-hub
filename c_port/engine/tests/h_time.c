/* Parité de gnss_engine::time (include/gnss_engine/ge_time.h). */
#include "ge_test/eng.h"
#include "gnss_engine/ge_time.h"

#include <string.h>

static ge_epoch ep_in(tr_t *in)
{
    ge_epoch e;
    e.sec = tr_i(in);
    e.frac = tr_f(in);
    return e;
}
static void ep_out(sb_t *o, ge_epoch e)
{
    sb_i(o, e.sec);
    sb_fc(o, e.frac);
}
static void civil_out(sb_t *o, ge_civil c)
{
    sb_i(o, c.y);
    sb_u(o, c.m);
    sb_u(o, c.d);
    sb_u(o, c.h);
    sb_u(o, c.min);
    sb_fc(o, c.s);
}

static bool h_days(tr_t *in, sb_t *out)
{
    int64_t y = tr_i(in);
    uint32_t m = (uint32_t)tr_u(in), d = (uint32_t)tr_u(in);
    sb_i(out, ge_days_from_civil(y, m, d));
    return true;
}

static bool h_civil(tr_t *in, sb_t *out)
{
    int64_t y;
    uint32_t m, d;
    ge_civil_from_days(tr_i(in), &y, &m, &d);
    sb_i(out, y);
    sb_u(out, m);
    sb_u(out, d);
    return true;
}

static bool h_table(tr_t *in, sb_t *out)
{
    int64_t s = tr_i(in);
    sb_i(out, ge_table_leap_seconds(s));
    sb_i(out, ge_leap_seconds(s));
    return true;
}

static bool h_resolve(tr_t *in, sb_t *out)
{
    int64_t tr = tr_i(in);
    uint32_t bits = (uint32_t)tr_u(in);
    int64_t near = tr_i(in);
    sb_i(out, ge_resolve_week(tr, bits, near));
    return true;
}

static bool h_fold(tr_t *in, sb_t *out)
{
    sb_f(out, ge_fold_week(tr_f(in)));
    return true;
}

static bool h_announce(tr_t *in, sb_t *out)
{
    int64_t wn = tr_i(in), dn = tr_i(in), af = tr_i(in);
    ge_leap_announcement a = ge_leap_announcement_from_week_day(wn, dn, af);
    sb_i(out, a.utc_nominal);
    sb_i(out, a.after_s);
    return true;
}

static void epoch_common(tr_t *in, sb_t *out, bool raw)
{
    ge_epoch e = ep_in(in);
    int64_t sec = tr_i(in);
    double frac = tr_f(in), dt = tr_f(in);
    ge_epoch other = ep_in(in);
    ep_out(out, ge_epoch_new(sec, frac));
    uint64_t mag = e.sec < 0 ? (uint64_t)0 - (uint64_t)e.sec : (uint64_t)e.sec;
    if (!raw || mag <= (UINT64_C(1) << 50)) {
        int64_t w;
        double t;
        ge_epoch_to_gps(e, &w, &t);
        sb_i(out, w);
        sb_fc(out, t);
        ge_epoch_to_bdt(e, &w, &t);
        sb_i(out, w);
        sb_fc(out, t);
        sb_fc(out, ge_epoch_to_unix_utc(e, nullptr));
        civil_out(out, ge_epoch_to_utc(e, nullptr));
        civil_out(out, ge_epoch_to_gps_civil(e));
        sb_fc(out, ge_epoch_to_glonass_tod(e, nullptr));
        sb_fc(out, ge_epoch_mjd_utc(e));
        sb_fc(out, ge_epoch_julian_centuries_tt(e));
        sb_fc(out, ge_epoch_gmst(e));
        char buf[512];
        size_t n = ge_epoch_format(e, buf, sizeof buf);
        sb_x(out, buf, n);
    }
    ep_out(out, ge_epoch_add_secs(e, dt));
    ep_out(out, ge_epoch_add_secs(e, dt));
    ep_out(out, ge_epoch_add_secs(e, -dt));
    sb_fc(out, ge_epoch_diff(e, other));
    int c = ge_epoch_partial_cmp(e, other);
    sb_u(out, c == -1 ? 0 : c == 0 ? 1 : c == 1 ? 2 : 3);
}

static bool h_epoch(tr_t *in, sb_t *out)
{
    epoch_common(in, out, false);
    return true;
}
static bool h_epoch_raw(tr_t *in, sb_t *out)
{
    epoch_common(in, out, true);
    return true;
}

static bool h_from(tr_t *in, sb_t *out)
{
    int64_t week = tr_i(in);
    double tow = tr_f(in), unix_s = tr_f(in);
    int64_t y = tr_i(in);
    uint32_t m = (uint32_t)tr_u(in), d = (uint32_t)tr_u(in), h = (uint32_t)tr_u(in), mi = (uint32_t)tr_u(in);
    double s = tr_f(in), tod = tr_f(in);
    ge_epoch near = ep_in(in);
    ep_out(out, ge_epoch_from_gps(week, tow));
    ep_out(out, ge_epoch_from_gst(week, tow));
    ep_out(out, ge_epoch_from_bdt(week, tow));
    ep_out(out, ge_epoch_from_unix_utc(unix_s, nullptr));
    ep_out(out, ge_epoch_from_utc(y, m, d, h, mi, s));
    ep_out(out, ge_epoch_from_gps_civil(y, m, d, h, mi, s));
    ep_out(out, ge_epoch_from_glonass_tod(tod, near, nullptr));
    return true;
}

static bool h_leapsrc(tr_t *in, sb_t *out)
{
    ge_leap_source src;
    ge_leap_source_init(&src);
    uint64_t n = tr_u(in);
    for (uint64_t k = 0; k < n && !in->err; k++) {
        ge_leap_observation o = {0};
        o.origin = (ge_leap_origin)tr_u(in);
        o.validated = tr_b(in);
        o.at = ep_in(in);
        o.current_s = tr_i(in);
        o.has_next = tr_u(in) == 1;
        if (o.has_next) {
            o.next.utc_nominal = tr_i(in);
            o.next.after_s = tr_i(in);
        }
        sb_b(out, ge_leap_observe(&src, &o));
    }
    ge_leap_status st;
    ge_leap_status_get(&src, &st);
    sb_u(out, st.n_signal_leaps);
    for (size_t k = 0; k < st.n_signal_leaps; k++) {
        sb_i(out, st.signal_start[k]);
        sb_i(out, st.signal_leap[k]);
    }
    sb_u(out, st.disagreements);
    sb_u(out, st.rejected);
    sb_b(out, ge_leap_disagrees(&src));
    if (st.has_last) {
        sb_i(out, st.last.current_s);
        sb_i(out, st.last.at.sec);
    } else {
        sb_none(out);
    }
    uint64_t nq = tr_u(in);
    for (uint64_t k = 0; k < nq && !in->err; k++) {
        ge_epoch e = ep_in(in);
        double unix_s = tr_f(in), tod = tr_f(in);
        sb_i(out, ge_leap_at_gps(&src, e.sec));
        sb_i(out, ge_leap_at_utc_nominal(&src, e.sec));
        ep_out(out, ge_epoch_from_unix_utc(unix_s, &src));
        sb_fc(out, ge_epoch_to_unix_utc(e, &src));
        civil_out(out, ge_epoch_to_utc(e, &src));
        ep_out(out, ge_epoch_from_glonass_tod(tod, e, &src));
        sb_fc(out, ge_epoch_to_glonass_tod(e, &src));
    }
    return true;
}

const handler_t TIME_HANDLERS[] = {
    {"time_days_from_civil", h_days}, {"time_civil_from_days", h_civil}, {"time_table_leap", h_table},
    {"time_resolve_week", h_resolve}, {"time_fold_week", h_fold},        {"time_announce", h_announce},
    {"time_epoch", h_epoch},          {"time_epoch_raw", h_epoch_raw},    {"time_from", h_from},
    {"time_leapsrc", h_leapsrc},      {nullptr, nullptr},
};
