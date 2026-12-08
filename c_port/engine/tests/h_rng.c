/* Parité du générateur (include/c_port/rng.h) avec rand 0.8 / rand_distr 0.4. */
#include "ge_test/eng.h"

#include <string.h>

static bool h_prog(tr_t *in, sb_t *out)
{
    cp_stdrng r;
    const char *tok;
    size_t len;
    if (!tr_tok(in, &tok, &len) || len != 1) return false;
    if (tok[0] == 's') {
        size_t n;
        uint8_t *s = tr_x(in, &n);
        if (!s || n != 32) return false;
        cp_stdrng_from_seed(&r, s);
    } else {
        cp_stdrng_seed_from_u64(&r, tr_u(in));
    }
    while (!tr_done(in) && !in->err) {
        uint64_t op = tr_u(in);
        switch (op) {
        case 0: sb_u(out, cp_rng_next_u32(&r)); break;
        case 1: sb_u(out, cp_rng_next_u64(&r)); break;
        case 2: sb_f(out, cp_rng_gen_f64(&r)); break;
        case 3: sb_f(out, cp_rng_open01(&r)); break;
        case 4:
        case 5: {
            double lo = tr_f(in), hi = tr_f(in), v;
            int rc = op == 4 ? cp_rng_range_f64(&r, lo, hi, &v) : cp_rng_range_incl_f64(&r, lo, hi, &v);
            if (rc) return false;
            sb_f(out, v);
            break;
        }
        case 6:
        case 7: {
            int32_t lo = (int32_t)tr_i(in), hi = (int32_t)tr_i(in), v;
            int rc = op == 6 ? cp_rng_range_i32(&r, lo, hi, &v) : cp_rng_range_incl_i32(&r, lo, hi, &v);
            if (rc) return false;
            sb_i(out, v);
            break;
        }
        case 8:
        case 9: {
            int64_t lo = tr_i(in), hi = tr_i(in), v;
            int rc = op == 8 ? cp_rng_range_i64(&r, lo, hi, &v) : cp_rng_range_incl_i64(&r, lo, hi, &v);
            if (rc) return false;
            sb_i(out, v);
            break;
        }
        case 10:
        case 11: {
            uint64_t lo = tr_u(in), hi = tr_u(in), v;
            int rc = op == 10 ? cp_rng_range_u64(&r, lo, hi, &v) : cp_rng_range_incl_u64(&r, lo, hi, &v);
            if (rc) return false;
            sb_u(out, v);
            break;
        }
        case 12: {
            uint32_t lo = (uint32_t)tr_u(in), hi = (uint32_t)tr_u(in), v;
            if (cp_rng_range_u32(&r, lo, hi, &v)) return false;
            sb_u(out, v);
            if (cp_rng_range_incl_u32(&r, lo, hi, &v)) return false;
            sb_u(out, v);
            break;
        }
        case 13: {
            double p = tr_f(in);
            bool b;
            if (cp_rng_gen_bool(&r, p, &b)) return false;
            sb_b(out, b);
            break;
        }
        case 14: {
            size_t n = (size_t)tr_u(in), k;
            int rc = cp_rng_choose_index(&r, n, &k);
            if (rc == GC_OK)
                sb_u(out, k);
            else if (rc == GC_NONE)
                sb_none(out);
            else
                return false;
            uint64_t l = tr_u(in), v;
            if (cp_rng_range_u64(&r, 0, l, &v)) return false;
            sb_u(out, v);
            break;
        }
        default: {
            uint64_t k = tr_u(in);
            for (uint64_t j = 0; j < k; j++) sb_f(out, cp_rng_standard_normal(&r));
            double m = tr_f(in), s = tr_f(in), v;
            if (cp_rng_normal(&r, m, s, &v)) return false;
            sb_f(out, v);
            break;
        }
        }
    }
    return true;
}

static bool h_normal_series(tr_t *in, sb_t *out)
{
    cp_stdrng r;
    cp_stdrng_seed_from_u64(&r, tr_u(in));
    uint64_t n = tr_u(in), acc = 0;
    for (uint64_t k = 0; k < n; k++) {
        double v = cp_rng_standard_normal(&r);
        uint64_t b;
        memcpy(&b, &v, sizeof b);
        acc = (acc << 7 | acc >> 57) ^ b;
    }
    sb_u(out, acc);
    return true;
}

const handler_t RNG_HANDLERS[] = {
    {"rng_prog", h_prog},
    {"rng_normal_series", h_normal_series},
    {nullptr, nullptr},
};
