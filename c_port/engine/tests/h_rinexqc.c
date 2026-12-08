/* Parité de gnss_engine::rinexqc. */
#include "ge_test/eng.h"
#include "gnss_engine/ge_rinexqc.h"

static void sx(sb_t *o, ge_string s) { sb_x(o, s.s ? s.s : "", s.len); }

static void cp_out(sb_t *o, uint32_t cp)
{
    uint8_t b[4];
    size_t n = gc_utf8_encode(cp, b);
    sb_x(o, b, n);
}

static bool h_rinexqc(tr_t *in, sb_t *out)
{
    size_t n;
    const char *text = (const char *)tr_x(in, &n);
    ge_obs_report r = {0};
    if (ge_check_obs(text ? text : "", n, &r) != GC_OK) return false;
    sx(out, r.version);
    sx(out, r.marker);
    sx(out, r.receiver);
    sx(out, r.antenna);
    sb_u(out, r.epochs);
    if (r.has_first) sx(out, r.first); else sb_none(out);
    if (r.has_last) sx(out, r.last); else sb_none(out);
    if (r.has_interval) sb_f(out, r.interval_s); else sb_none(out);
    sb_u(out, r.gaps);
    sb_u(out, r.missing_epochs);
    sb_u(out, r.n_systems);
    for (size_t k = 0; k < r.n_systems; k++) cp_out(out, r.obs_types[k].sys);
    sb_u(out, r.n_systems);
    for (size_t k = 0; k < r.n_systems; k++) {
        cp_out(out, r.obs_types[k].sys);
        sb_u(out, r.obs_types[k].n_types);
        for (size_t j = 0; j < r.obs_types[k].n_types; j++) sx(out, r.obs_types[k].types[j]);
    }
    sb_u(out, r.errors);
    sb_u(out, r.warnings);
    sb_u(out, r.n_findings);
    for (size_t k = 0; k < r.n_findings; k++) {
        sb_u(out, r.findings[k].level == GE_LEVEL_WARNING);
        sb_u(out, r.findings[k].line);
        sx(out, r.findings[k].message);
    }
    sb_u(out, r.n_sats);
    for (size_t k = 0; k < r.n_sats; k++) {
        ge_sat_report *s = &r.sats[k];
        sx(out, s->sat);
        sb_u(out, s->epochs);
        sb_f(out, s->presence);
        sb_u(out, s->n_obs);
        for (size_t j = 0; j < s->n_obs; j++) {
            sx(out, s->obs[j].type);
            sb_u(out, s->obs[j].count);
        }
        sb_u(out, s->slips);
    }
    sb_b(out, r.conform);
    ge_obs_report_free(&r);
    return true;
}

const handler_t RINEXQC_HANDLERS[] = {
    {"rinexqc", h_rinexqc},
    {nullptr, nullptr},
};
