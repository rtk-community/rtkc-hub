/* Parité de gnss_engine::combine et gnss_engine::stream (lot 2c). */
#include <stdlib.h>
#include <string.h>

#include "ge_test/eng.h"
#include "gnss_engine/ge_combine.h"
#include "gnss_engine/ge_stream.h"

static void sb_sat(sb_t *o, gc_sat s)
{
    sb_u(o, (uint64_t)s.sys);
    sb_u(o, s.prn);
}

void sb_ssr_messages(sb_t *o, const ge_ssr_messages *m)
{
    sb_u(o, m->n);
    uint8_t *buf = case_alloc(GC_SSR_MAX_LEN);
    for (size_t i = 0; i < m->n; i++) {
        sb_b(o, m->v[i].header.multiple_message);
        sb_u(o, gc_ssr_body_n_satellites(&m->v[i].body));
        size_t len = 0;
        gc_ssr_encode_error err;
        int rc = gc_encode_ssr_igs(&m->v[i], buf, GC_SSR_MAX_LEN, &len, &err);
        if (rc == GC_OK) {
            sb_x(o, buf, len);
        } else {
            char t[512];
            size_t n = gc_ssr_encode_error_format(&err, t, sizeof t);
            sb_tok(o, "E");
            sb_x(o, t, n < sizeof t ? n : sizeof t - 1);
        }
    }
}

static bool h_corr(tr_t *in, sb_t *out)
{
    ge_sat_state s[2];
    memset(s, 0, sizeof s);
    for (int k = 0; k < 2; k++) {
        tr_v3(in, s[k].pos);
        tr_v3(in, s[k].vel);
        s[k].clk = tr_f(in);
    }
    double d[3], dc;
    ge_corrections_from_state(&s[1], &s[0], d, &dc);
    sb_v3(out, d);
    sb_fc(out, dc);
    return true;
}

static bool h_combine(tr_t *in, sb_t *out)
{
    ge_epoch base = tr_epoch(in);
    ge_ssr_options opts;
    ge_ssr_options_default(&opts);
    opts.max_age_orbit_s = 1e6;
    opts.max_age_clock_s = 1e6;
    opts.max_age_bias_s = tr_f(in);
    size_t ne = (size_t)tr_u(in);
    ge_nav_store nav;
    ge_nav_store_new(&nav);
    bool ok = true;
    for (size_t k = 0; k < ne && !in->err; k++) {
        ge_ephemeris e;
        tr_eph(in, &e);
        bool added;
        if (ge_nav_store_insert(&nav, &e, &added) != GC_OK) ok = false;
    }
    size_t np = (size_t)tr_u(in);
    if (np > 16) return false;
    ge_ssr_store st[16];
    ge_provider_input inputs[16];
    for (size_t p = 0; p < np; p++) ge_ssr_store_init(&st[p], &opts);
    for (size_t p = 0; p < np && !in->err; p++) {
        size_t nl;
        inputs[p].name = (const char *)tr_x(in, &nl);
        inputs[p].name_len = nl;
        inputs[p].weight = tr_f(in);
        inputs[p].store = &st[p];
        size_t nm = (size_t)tr_u(in);
        for (size_t m = 0; m < nm && !in->err; m++) {
            size_t pl;
            uint8_t *pay = tr_x(in, &pl);
            gc_ssr_message msg;
            if (gc_decode_ssr(pay, pl, &msg) == GC_OK) {
                size_t nu;
                if (ge_ssr_ingest(&st[p], &msg, base, &nu) == GC_ERR_NOMEM) ok = false;
                gc_ssr_message_free(&msg);
            }
        }
    }
    ge_combine_config cfg;
    ge_combine_config_default(&cfg);
    cfg.max_clock_dev_m = tr_f(in);
    cfg.max_orbit_dev_m = tr_f(in);
    cfg.min_providers = (size_t)tr_u(in);
    cfg.has_phase_bias_from = !tr_none(in);
    if (cfg.has_phase_bias_from) cfg.phase_bias_from = (size_t)tr_u(in);
    cfg.update_interval_s = tr_f(in);
    cfg.provider_id = (uint16_t)tr_u(in);
    cfg.solution_id = (uint8_t)tr_u(in);
    double max_dev = tr_f(in);
    uint8_t iod_ssr = (uint8_t)tr_u(in);
    ge_epoch t = tr_epoch(in);
    ge_combine_result res;
    ge_code_biases code = {0};
    ge_phase_entries phase = {0};
    ge_ssr_messages msgs = {0};
    ge_ssr_store cs;
    ge_ssr_store_init(&cs, nullptr);
    if (ok && ge_combine(t, &nav, inputs, np, &cfg, &res) == GC_OK) {
        sb_u(out, res.n_sats);
        for (size_t k = 0; k < res.n_sats; k++) {
            const ge_combined_sat *s = &res.sats[k];
            sb_sat(out, s->sat);
            sb_v3(out, s->pos);
            sb_fc(out, s->clk);
            sb_v3(out, s->pos2);
            sb_fc(out, s->clk2);
            sb_u(out, s->n_providers);
            sb_fc(out, s->spread_orbit);
            sb_fc(out, s->spread_clock);
            sb_u(out, s->iode);
        }
        for (size_t p = 0; p < res.n_providers; p++) {
            const ge_provider_stat *ps = &res.providers[p];
            sb_x(out, ps->name.s, ps->name.len);
            sb_u(out, ps->n_sats);
            sb_u(out, ps->n_used);
            sb_u(out, ps->n_rejected);
            sb_u(out, ps->n_compared);
            sb_u(out, ps->n_clock_offset);
            for (size_t k = 0; k < ps->n_clock_offset; k++) {
                sb_u(out, (uint64_t)ps->clock_offset_m[k].sys);
                sb_fc(out, ps->clock_offset_m[k].value);
            }
            for (int k = 0; k < 4; k++) sb_fc(out, ps->rms[k]);
        }
        if (ge_combine_biases(t, inputs, np, &cfg, max_dev, &code, &phase) != GC_OK) ok = false;
        if (ok) {
            sb_u(out, code.n);
            for (size_t k = 0; k < code.n; k++) {
                sb_sat(out, code.v[k].sat);
                sb_u(out, code.v[k].sig.band);
                sb_u(out, code.v[k].sig.attr);
                sb_fc(out, code.v[k].bias);
            }
            sb_u(out, phase.n);
            for (size_t k = 0; k < phase.n; k++) {
                sb_sat(out, phase.v[k].sat);
                sb_f(out, phase.v[k].e.yaw_deg);
                sb_f(out, phase.v[k].e.yaw_rate_deg_s);
                sb_u(out, phase.v[k].e.n_biases);
                for (size_t j = 0; j < phase.v[k].e.n_biases; j++) {
                    sb_f(out, phase.v[k].e.biases[j].bias);
                    sb_b(out, phase.v[k].e.biases[j].integer_indicator);
                }
            }
        }
        if (ok && ge_combine_to_messages(&res, &nav, &code, &phase, &cfg, iod_ssr, &msgs) != GC_OK) ok = false;
        if (ok) sb_ssr_messages(out, &msgs);
        if (ok && ge_combine_result_to_store(&res, &nav, &cfg, &cs) != GC_OK) ok = false;
        for (size_t k = 0; ok && k < res.n_sats; k++) {
            ge_sat_state s;
            int rc = ge_ssr_precise_state(&cs, &nav, res.sats[k].sat, ge_epoch_add_secs(t, 1.0), &s);
            sb_state(out, rc, &s);
        }
        ge_combine_result_free(&res);
    } else {
        ok = false;
    }
    ge_code_biases_free(&code);
    ge_phase_entries_free(&phase);
    ge_ssr_messages_free(&msgs);
    ge_ssr_store_free(&cs);
    for (size_t p = 0; p < np; p++) ge_ssr_store_free(&st[p]);
    ge_nav_store_free(&nav);
    return ok;
}

static bool h_feed(tr_t *in, sb_t *out)
{
    bool replay = tr_b(in), keep = tr_b(in);
    ge_feeder f;
    if (replay)
        ge_feeder_replay(&f);
    else
        ge_feeder_new(&f);
    f.keep_fresh = keep;
    size_t cuts = (size_t)tr_u(in);
    bool ok = true;
    for (size_t q = 0; q < cuts && ok && !in->err; q++) {
        size_t n;
        uint8_t *b = tr_x(in, &n);
        ge_epoch now = tr_epoch(in);
        ge_epoch_obs *eps;
        size_t ne;
        if (ge_feeder_push(&f, b, n, now, &eps, &ne) != GC_OK) ok = false;
        sb_u(out, ne);
        for (size_t k = 0; k < ne; k++) {
            sb_epoch_obs(out, &eps[k]);
            ge_epoch_obs_free(&eps[k]);
        }
        free(eps);
        const ge_feed_stats *s = &f.stats;
        sb_u(out, s->frames);
        sb_u(out, s->ephemerides);
        sb_u(out, s->ssr);
        sb_u(out, s->msm);
        sb_u(out, s->msm_rejected);
        sb_u(out, s->epochs);
        sb_u(out, s->unknown);
        sb_u(out, s->mixed_station_ids);
        ge_ephemeris *fr;
        size_t nf;
        ge_feeder_take_new_ephemerides(&f, &fr, &nf);
        sb_u(out, nf);
        free(fr);
        if (tr_u(in)) ge_feeder_reset_framing(&f);
    }
    ge_epoch_obs e;
    if (ge_feeder_flush(&f, &e)) {
        sb_epoch_obs(out, &e);
        ge_epoch_obs_free(&e);
    } else {
        sb_none(out);
    }
    ge_string sum;
    if (ge_feeder_summary(&f, &sum) != GC_OK) ok = false;
    else {
        sb_x(out, sum.s, sum.len);
        free(sum.s);
    }
    sb_u(out, ge_nav_store_len(&f.nav));
    sb_u(out, f.ssr.messages);
    ge_feeder_free(&f);
    return ok;
}

const handler_t COMBINE_HANDLERS[] = {
    {"cb_corr", h_corr}, {"cb_combine", h_combine}, {"st_feed", h_feed}, {nullptr, nullptr}};
