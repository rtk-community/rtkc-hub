/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Générateur des entrées du corpus de gnss-codec, sans Rust (gel de la parité, sortie du Rust :
 * c_port/gel/LISEZ-MOI.md). Refait, octet pour octet, la colonne des entrées qu'écrit l'oracle
 * Rust (c_port/oracle/src : basic.rs, transfo_gen.rs, ssr_gen.rs), dans le même ordre, avec le
 * même générateur (splitmix64, tok.rs) et les mêmes tirages.
 *
 * Quand une entrée de l'oracle est la sortie d'une fonction du codec (phrase GGA construite puis
 * relue, trame 1005, 1033, 1230, 1021…1027 ou SSR encodée puis décodée), elle est calculée ici
 * par le C (gestionnaire du programme d'essai, gel_appeler, ou fonction du codec) : le C est
 * identique au Rust sur ces fonctions (parité du 16/12/2026), et les sommes figées
 * (gel/corpus.sommes.tsv) vérifient, fonction par fonction, que les entrées refaites sont bien
 * celles de l'oracle et que les sorties du C sont bien celles du Rust.
 *
 *   GC_GEL_GENERER=build/gel/entrees.txt build/test_parity /dev/null
 *
 * Chaque cas est écrit « nom<TAB>entrée<TAB> » (colonne des sorties vide). Les commentaires
 * « Rust : » renvoient à la fonction de l'oracle reproduite. */
#include "gc_test/harness.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- Générateur (tok.rs, Rng : splitmix64) -------------------------------------------------- */
typedef struct {
    uint64_t s;
} rng_t;

static uint64_t rn(rng_t *r)
{
    r->s += 0x9E3779B97F4A7C15ull;
    uint64_t z = r->s;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}
static uint64_t below(rng_t *r, uint64_t n) { return n == 0 ? 0 : rn(r) % n; }
static int64_t range_i(rng_t *r, int64_t lo, int64_t hi)
{
    return (int64_t)((uint64_t)lo + below(r, (uint64_t)(hi - lo + 1)));
}
static bool chance(rng_t *r, uint64_t num, uint64_t den) { return below(r, den) < num; }
#define PICK(r, tab) ((tab)[below((r), sizeof(tab) / sizeof((tab)[0]))])

static double f64_bits(uint64_t b)
{
    double d;
    memcpy(&d, &b, 8);
    return d;
}
#define F_NAN f64_bits(0x7ff8000000000000ull)
#define F_INF f64_bits(0x7ff0000000000000ull)
#define F_NINF f64_bits(0xfff0000000000000ull)

/* `f64::powi` (compiler-rt __powidf2). */
static double powi(double x, int n)
{
    bool recip = n < 0;
    double r = 1.0;
    long long b = n;
    if (b < 0) b = -b;
    for (;;) {
        if (b & 1) r *= x;
        b /= 2;
        if (b == 0) break;
        x *= x;
    }
    return recip ? 1.0 / r : r;
}

static double f64_any(rng_t *r)
{
    const double special[22] = {0.0, -0.0, 1.0, -1.0, 0.5, 2.5, 1e-300, f64_bits(1), f64_bits(0x8000000000000001ull),
                                f64_bits(0x7fefffffffffffffull), f64_bits(0xffefffffffffffffull),
                                f64_bits(0x0010000000000000ull), F_INF, F_NINF, F_NAN, 1e20, -1e20,
                                9.223372036854775807e18, -9.223372036854775808e18, 4294967296.0, 123.456, 0.1};
    switch (below(r, 5)) {
    case 0: return PICK(r, special);
    case 1: return f64_bits(rn(r));
    case 2: return (double)(int64_t)rn(r) / 1e9;
    case 3: {
        int64_t e = range_i(r, -12, 12);
        return ((double)(int64_t)rn(r) / (double)INT64_MAX) * powi(10.0, (int)e);
    }
    default: return (double)range_i(r, -1000, 1000) * 0.25;
    }
}
static double f64_in(rng_t *r, double m) { return ((double)(int64_t)rn(r) / (double)INT64_MAX) * m; }

/* ---- Octets (chaînes UTF-8 avec NUL possibles, charges binaires) ------------------------------ */
typedef struct {
    uint8_t *p;
    size_t n, cap;
} buf_t;

static void b_put(buf_t *b, const void *s, size_t n)
{
    if (b->n + n > b->cap) {
        size_t nc = b->cap ? b->cap : 64;
        while (nc < b->n + n) nc *= 2;
        uint8_t *q = realloc(b->p, nc);
        if (!q) {
            fprintf(stderr, "mémoire épuisée\n");
            exit(2);
        }
        b->p = q;
        b->cap = nc;
    }
    if (n) memcpy(b->p + b->n, s, n);
    b->n += n;
}
static void b_s(buf_t *b, const char *s) { b_put(b, s, strlen(s)); }
static void b_c(buf_t *b, uint8_t c) { b_put(b, &c, 1); }
static void b_clear(buf_t *b) { b->n = 0; }
static void b_free(buf_t *b)
{
    free(b->p);
    *b = (buf_t){0};
}
static void b_bytes(buf_t *b, rng_t *r, size_t n)
{
    b_clear(b);
    for (size_t k = 0; k < n; k++) b_c(b, (uint8_t)rn(r));
}
/* Chaîne d'un jeu de morceaux (les morceaux sont des chaînes C : aucun ne contient de NUL, sauf
 * le morceau « \0 » de la Station, traité par longueur explicite plus bas). */
typedef struct {
    const char *s;
    size_t n;
} piece_t;
#define PC(lit) {lit, sizeof(lit) - 1}

static void rand_str(buf_t *b, rng_t *r, const piece_t *p, size_t np, uint64_t max)
{
    b_clear(b);
    uint64_t n = below(r, max + 1);
    for (uint64_t k = 0; k < n; k++) {
        const piece_t *x = &p[below(r, np)];
        b_put(b, x->s, x->n);
    }
}

/* ---- Écriture du corpus ------------------------------------------------------------------------ */
static FILE *OUT;
static unsigned long long NCAS;
static bool ERREUR;

static void cas(const char *nom, const sb_t *in)
{
    fputs(nom, OUT);
    fputc('\t', OUT);
    if (in->n) fwrite(in->s, 1, in->n, OUT);
    fputs("\t\n", OUT);
    NCAS++;
}
static void cas_x(const char *nom, const void *d, size_t n)
{
    sb_t i = {0};
    sb_x(&i, d, n);
    cas(nom, &i);
    free(i.s);
}
static void cas_u(const char *nom, uint64_t v)
{
    sb_t i = {0};
    sb_u(&i, v);
    cas(nom, &i);
    free(i.s);
}
static void reset(sb_t *b)
{
    b->n = 0;
    if (b->s) b->s[0] = 0;
}

/* Sortie d'un gestionnaire, lue comme les octets « x… » (sinon : absente, *ok faux). */
static bool appel_x(const char *nom, const sb_t *in, buf_t *res)
{
    sb_t o = {0};
    bool ok = gel_appeler(nom, in->s ? in->s : "", in->n, &o);
    b_clear(res);
    if (!ok) {
        fprintf(stderr, "générateur : %s n'a pas pu calculer\n", nom);
        ERREUR = true;
        free(o.s);
        return false;
    }
    if (o.n == 0 || o.s[0] != 'x') {
        free(o.s);
        return false;
    }
    for (size_t k = 1; k + 1 < o.n && o.s[k] != ' '; k += 2) {
        unsigned v;
        char h[3] = {o.s[k], o.s[k + 1], 0};
        if (sscanf(h, "%2x", &v) != 1) {
            ERREUR = true;
            break;
        }
        b_c(res, (uint8_t)v);
    }
    free(o.s);
    return true;
}

static void encode_frame(buf_t *dst, const uint8_t *p, size_t n)
{
    uint8_t f[GC_MAX_FRAME];
    size_t len = 0;
    if (gc_encode_frame(p, n, f, sizeof f, &len) != GC_OK) {
        ERREUR = true;
        len = 0;
    }
    b_put(dst, f, len);
}

/* BitWriter de l'oracle (tampon assez grand pour toutes les trames générées ici). */
typedef struct {
    uint8_t buf[4096];
    gc_bitwriter w;
} bw_t;
static void bw_init(bw_t *b) { gc_bw_init(&b->w, b->buf, sizeof b->buf); }
static void bw_bytes(bw_t *b, buf_t *dst)
{
    if (b->w.overflow) ERREUR = true;
    b_clear(dst);
    b_put(dst, b->buf, gc_bw_len_bytes(&b->w));
}

/* ======================================================================================== */
/* basic.rs : bits */
static size_t bits_n(rng_t *r)
{
    static const size_t v[] = {0, 1, 7, 8, 9, 63, 64, 65, 70, 1000};
    if (below(r, 6) == 0) return PICK(r, v);
    return (size_t)below(r, 40);
}

static void g_bits(void)
{
    rng_t r = {1};
    buf_t d = {0};
    sb_t in = {0};
    for (int c = 0; c < 4000; c++) {
        reset(&in);
        size_t len = (size_t)below(&r, 14);
        b_bytes(&d, &r, len);
        sb_x(&in, d.p, d.n);
        uint64_t nops = below(&r, 14);
        for (uint64_t k = 0; k < nops; k++) {
            switch (below(&r, 7)) {
            case 0: {
                size_t n = bits_n(&r);
                sb_tok(&in, "u");
                sb_u(&in, n);
                break;
            }
            case 1: {
                size_t n = bits_n(&r);
                sb_tok(&in, "i");
                sb_u(&in, n);
                break;
            }
            case 2: sb_tok(&in, "b"); break;
            case 3: {
                uint64_t n = below(&r, 120);
                sb_tok(&in, "s");
                sb_u(&in, n);
                break;
            }
            case 4: {
                uint64_t n = below(&r, 8);
                sb_tok(&in, "y");
                sb_u(&in, n);
                break;
            }
            case 5: sb_tok(&in, "p"); break;
            default: sb_tok(&in, "r"); break;
            }
        }
        cas("br", &in);
    }
    for (int c = 0; c < 4000; c++) {
        reset(&in);
        uint64_t nops = below(&r, 12);
        for (uint64_t k = 0; k < nops; k++) {
            size_t n = bits_n(&r);
            if (n > 64) n = 64;
            switch (below(&r, 3)) {
            case 0: {
                uint64_t v = chance(&r, 1, 2) ? rn(&r) : below(&r, 1u << 12);
                sb_tok(&in, "u");
                sb_u(&in, v);
                sb_u(&in, n);
                break;
            }
            case 1: {
                static const int64_t ex[] = {INT64_MIN, INT64_MAX, -1, 0, 1};
                int64_t v;
                switch (below(&r, 4)) {
                case 0: v = PICK(&r, ex); break;
                case 1: v = (int64_t)rn(&r); break;
                default: v = range_i(&r, -5000, 5000); break;
                }
                sb_tok(&in, "i");
                sb_i(&in, v);
                sb_u(&in, n);
                break;
            }
            default:
                sb_tok(&in, "b");
                sb_b(&in, chance(&r, 1, 2));
                break;
            }
        }
        cas("bw", &in);
    }
    b_free(&d);
    free(in.s);
}

/* basic.rs : frame */
static void g_frame(void)
{
    rng_t r = {2};
    size_t lens[14 + 300] = {0, 1, 2, 3, 5, 6, 7, 100, 1022, 1023, 1024, 1025, 2047, 3000};
    for (size_t k = 14; k < 314; k++) lens[k] = (size_t)below(&r, 1100);
    buf_t d = {0}, f = {0};
    for (size_t k = 0; k < 314; k++) {
        if (k == 3) {
            b_clear(&d);
            b_s(&d, "123456789");
        } else
            b_bytes(&d, &r, lens[k]);
        cas_x("crc", d.p, d.n);
        cas_x("try_encode_frame", d.p, d.n);
        cas_x("encode_frame", d.p, d.n);
    }
    for (int k = 0; k < 500; k++) {
        size_t n = (size_t)below(&r, 5);
        b_bytes(&d, &r, n);
        cas_x("msg_type", d.p, d.n);
    }
    for (int k = 0; k < 800; k++) {
        if (k % 2 == 0) {
            size_t n = (size_t)below(&r, 14);
            b_bytes(&d, &r, n);
            cas_x("frame_payload", d.p, d.n);
        } else {
            size_t n = (size_t)below(&r, 40);
            b_bytes(&d, &r, n);
            b_clear(&f);
            encode_frame(&f, d.p, d.n);
            cas_x("frame_payload", f.p, f.n);
        }
    }
    b_free(&d);
    b_free(&f);
}

/* basic.rs : stream, framer_case, framer */
static void stream(rng_t *r, size_t nparts, buf_t *s)
{
    buf_t p = {0}, f = {0};
    b_clear(s);
    for (size_t i = 0; i < nparts; i++) {
        switch (below(r, 8)) {
        case 0:
        case 1:
        case 2: {
            size_t n = chance(r, 1, 20) ? 1023 : (size_t)below(r, 300);
            b_bytes(&p, r, n);
            if (chance(r, 1, 3))
                for (size_t k = 0; k < p.n; k += 7) p.p[k] = 0xD3;
            encode_frame(s, p.p, p.n);
            break;
        }
        case 3: {
            size_t n = (size_t)below(r, 200);
            b_bytes(&p, r, n);
            b_put(s, p.p, p.n);
            break;
        }
        case 4: {
            uint8_t a = (uint8_t)rn(r) | 0x01;
            uint8_t b = (uint8_t)rn(r);
            uint8_t t[3] = {0xD3, a, b};
            b_put(s, t, 3);
            break;
        }
        case 5: {
            size_t n = (size_t)below(r, 100);
            b_bytes(&p, r, n);
            b_clear(&f);
            encode_frame(&f, p.p, p.n);
            size_t k = (size_t)below(r, f.n);
            f.p[k] ^= (uint8_t)(1u << below(r, 8));
            b_put(s, f.p, f.n);
            break;
        }
        case 6: {
            size_t n = (size_t)below(r, 100);
            b_bytes(&p, r, n);
            b_clear(&f);
            encode_frame(&f, p.p, p.n);
            size_t k = (size_t)below(r, f.n);
            b_put(s, f.p, k);
            break;
        }
        default: {
            uint64_t n = below(r, 20);
            for (uint64_t k = 0; k < n; k++) b_c(s, 0xD3);
            break;
        }
        }
    }
    b_free(&p);
    b_free(&f);
}

static void framer_case(rng_t *r, const uint8_t *data, size_t len, size_t max_chunk)
{
    sb_t in = {0};
    size_t pos = 0;
    while (pos < len) {
        size_t n = 1 + (size_t)below(r, max_chunk);
        if (n > len - pos) n = len - pos;
        sb_tok(&in, "P");
        sb_x(&in, data + pos, n);
        pos += n;
        switch (below(r, 4)) {
        case 0: sb_tok(&in, "N"); break;
        case 1:
        case 2: sb_tok(&in, "D"); break;
        default: break;
        }
    }
    sb_tok(&in, "D");
    cas("framer", &in);
    free(in.s);
}

static void g_framer(void)
{
    rng_t r = {3};
    buf_t s = {0};
    for (int k = 0; k < 400; k++) {
        size_t parts = 1 + (size_t)below(&r, k < 300 ? 30 : 200);
        stream(&r, parts, &s);
        static const size_t mc[] = {1, 3, 50, 733, 5000, 100000};
        size_t max_chunk = PICK(&r, mc);
        framer_case(&r, s.p, s.n, max_chunk);
    }
    b_clear(&s);
    for (uint32_t k = 0; k < 400; k++) {
        uint8_t p[604];
        p[0] = 0x43;
        p[1] = 0x50;
        p[2] = (uint8_t)(k >> 8);
        p[3] = (uint8_t)k;
        memset(p + 4, 0xD3, 600);
        encode_frame(&s, p, sizeof p);
    }
    framer_case(&r, s.p, s.n, s.n);
    b_clear(&s);
    for (int k = 0; k < 300 * 1024; k++) b_c(&s, 0x55);
    framer_case(&r, s.p, s.n, 300 * 1024);
    stream(&r, 2000, &s);
    framer_case(&r, s.p, s.n, s.n);
    framer_case(&r, nullptr, 0, 1);
    b_free(&s);
}

/* basic.rs : gga_string, nmea */
static void gga_string(rng_t *r, buf_t *out)
{
    static const piece_t pieces[] = {
        PC("4807.038"), PC("01131.000"), PC("9000.000"), PC("18000.000"), PC("4875.000"), PC("01199.000"),
        PC("48inf"), PC("011NaN"), PC("481e99"), PC("-807.038"), PC("+807.038"), PC("4807"), PC("48"),
        PC("4."), PC(".."), PC("48..1"), PC("4807.0.3"), PC("1\xC3\xA9" "07.038"), PC("0113\xC3\xA9.000"),
        PC(""), PC(".5"), PC("0000.000"), PC("8959.9999999"), PC("17959.99999"), PC("1"),
        PC("12345678901234567890.5"), PC("4807.038 ")};
    static const piece_t nums[] = {PC("1"), PC("4"), PC("08"), PC("+5"), PC("-0"), PC("256"), PC("255"),
                                   PC(""), PC("abc"), PC("12"), PC("0"), PC("1e2"), PC("\xD9\xA3")};
    static const piece_t floats[] = {PC("0.9"), PC("545.4"), PC("nan"), PC("inf"), PC("-inf"), PC("Infinity"),
                                     PC("-NaN"), PC("1e3"), PC(".5"), PC("5."), PC("."), PC("1_0"),
                                     PC("0x10"), PC(" 1"), PC(""), PC("+.5e-3"), PC("1e"), PC("1e+"),
                                     PC("-0.0"), PC("1E400"), PC("9.9")};
    static const piece_t nsv[] = {PC("N"), PC("S"), PC(""), PC("s"), PC("SS")};
    static const piece_t ewv[] = {PC("E"), PC("W"), PC(""), PC("w")};
    static const piece_t talkers[] = {PC("GPGGA"), PC("GNGGA"), PC("GAGGA"), PC("GGA"),
                                      PC("GPGGB"), PC("GPRMC"), PC("gpgga"), PC("XGGA")};
    piece_t f[16];
    piece_t lat = PICK(r, pieces), lon = PICK(r, pieces);
    piece_t ns = PICK(r, nsv), ew = PICK(r, ewv), talker = PICK(r, talkers);
    piece_t q = PICK(r, nums), ns_ = PICK(r, nums);
    piece_t hdop = PICK(r, floats), alt = PICK(r, floats);
    size_t nf = 0;
    f[nf++] = talker;
    f[nf++] = (piece_t)PC("123519");
    f[nf++] = lat;
    f[nf++] = ns;
    f[nf++] = lon;
    f[nf++] = ew;
    f[nf++] = q;
    f[nf++] = ns_;
    f[nf++] = hdop;
    f[nf++] = alt;
    f[nf++] = (piece_t)PC("M");
    f[nf++] = (piece_t)PC("46.9");
    f[nf++] = (piece_t)PC("M");
    f[nf++] = (piece_t)PC("");
    f[nf++] = (piece_t)PC("");
    uint64_t cut = below(r, 4);
    if (cut == 0) {
        size_t k = (size_t)below(r, nf);
        nf = k;
    } else if (cut == 1)
        f[nf++] = (piece_t)PC("extra");
    buf_t body = {0};
    for (size_t k = 0; k < nf; k++) {
        if (k) b_c(&body, ',');
        b_put(&body, f[k].s, f[k].n);
    }
    uint8_t cs = 0;
    for (size_t k = 0; k < body.n; k++) cs ^= body.p[k];
    char tail[32];
    switch (below(r, 12)) {
    case 0: tail[0] = 0; break;
    case 1: snprintf(tail, sizeof tail, "*%02x", cs); break;
    case 2: snprintf(tail, sizeof tail, "*%02X", (unsigned)(cs ^ 1)); break;
    case 3: snprintf(tail, sizeof tail, "*%X", (unsigned)(cs & 0x0F)); break;
    case 4: snprintf(tail, sizeof tail, "*+%X", (unsigned)(cs & 0x0F)); break;
    case 5: snprintf(tail, sizeof tail, "*"); break;
    case 6: snprintf(tail, sizeof tail, "*\xC3\xA9"); break;
    case 7: snprintf(tail, sizeof tail, "*%02X*%02X", cs, cs); break;
    case 8: snprintf(tail, sizeof tail, "*%02XZZ", cs); break;
    case 9: snprintf(tail, sizeof tail, "*G0"); break;
    default: snprintf(tail, sizeof tail, "*%02X", cs); break;
    }
    static const piece_t leads[] = {PC(""),           PC(""),           PC(" "),
                                    PC("\t"),         PC("\xC2\xA0"),     PC("\xE3\x80\x80"),
                                    PC("\xE2\x80\x8B"), PC("\xC2\x85"), PC("\n")};
    static const piece_t trails[] = {PC(""),           PC("\r\n"),         PC("\r\n"),        PC(" "),
                                     PC("\xE2\x80\xA8"), PC("\xEF\xBB\xBF"), PC("\xE1\x9A\x80")};
    piece_t lead = PICK(r, leads), trail = PICK(r, trails);
    bool sans_dollar = chance(r, 1, 15);
    b_clear(out);
    b_put(out, lead.s, lead.n);
    if (!sans_dollar) b_c(out, '$');
    b_put(out, body.p, body.n);
    b_s(out, tail);
    b_put(out, trail.s, trail.n);
    b_free(&body);
}

static double pick_f(rng_t *r, const double *pool, size_t n)
{
    if (chance(r, 1, 2)) return pool[below(r, n)];
    return f64_any(r);
}

static void g_nmea(void)
{
    rng_t r = {4};
    const double lats[16] = {43.949317, -4.805528, 43.9999999999, -4.9999999999, 90.0, -90.0, 180.0, 0.0,
                             -0.0,      59.999999999, 1e10,        1e300,         F_NAN, F_INF, F_NINF, 4.29e9};
    const double secs[12] = {0.0, 3.0, 9.995, 59.999, 59.995, 1.125, -1.0, -0.001, 1e20, F_NAN, F_INF, 123.456};
    static const uint32_t hs[] = {0, 9, 23, 99, 100, 12345, UINT32_MAX};
    static const uint32_t ms[] = {0, 5, 59, 60, 1000, UINT32_MAX};
    static const uint8_t nsats[] = {0, 5, 12, 99, 100, 255};
    sb_t in = {0}, o = {0};
    for (int k = 0; k < 3000; k++) {
        double lat = pick_f(&r, lats, 16);
        double lon = pick_f(&r, lats, 16);
        double alt = pick_f(&r, secs, 12);
        uint32_t h = PICK(&r, hs);
        uint32_t m = PICK(&r, ms);
        double s = pick_f(&r, secs, 12);
        reset(&in);
        sb_f(&in, lat);
        sb_f(&in, lon);
        sb_f(&in, alt);
        sb_u(&in, h);
        sb_u(&in, m);
        sb_f(&in, s);
        cas("build_gga", &in);
        /* Relecture de la phrase construite : la sortie de build_gga (« x… ») est l'entrée. */
        if (!gel_appeler("build_gga", in.s, in.n, &o)) ERREUR = true;
        cas("parse_gga", &o);
        uint8_t quality = (uint8_t)rn(&r);
        uint8_t nsat = PICK(&r, nsats);
        double hdop = pick_f(&r, secs, 12);
        bool has_age = chance(&r, 1, 2);
        double age = has_age ? pick_f(&r, secs, 12) : 0.0;
        reset(&in);
        sb_f(&in, lat);
        sb_f(&in, lon);
        sb_f(&in, alt);
        sb_u(&in, h);
        sb_u(&in, m);
        sb_f(&in, s);
        sb_u(&in, quality);
        sb_u(&in, nsat);
        sb_f(&in, hdop);
        sb_of(&in, has_age, age);
        cas("build_gga_full", &in);
    }
    static const char *fixed[] = {"$GPGGA,123519,4807.038,N,01131.000,E,4,08,0.9,545.4,M,46.9,M,,*42",
                                  "$GPGGA,123519,4807.038,N,01131.000,E,4,08,0.9,545.4,M,46.9,M,,*00",
                                  "",
                                  "$",
                                  "$*",
                                  "$GPGGA",
                                  "   "};
    for (size_t k = 0; k < 7; k++) cas_x("parse_gga", fixed[k], strlen(fixed[k]));
    buf_t line = {0};
    for (int k = 0; k < 8000; k++) {
        gga_string(&r, &line);
        cas_x("parse_gga", line.p, line.n);
    }
    b_free(&line);
    free(in.s);
    free(o.s);
}

/* basic.rs : geo.
 * Quand llh_to_ecef rend un NaN (entrées spéciales, k multiple de 5), le signe de ce NaN dépend
 * de l'ordre des opérandes choisi par chaque compilateur (tolérance `fc` du README) : la sortie
 * comparée est la même, mais l'oracle relit SES bits comme entrée d'ecef_to_llh. Les 18 entrées
 * où le NaN du C diffère de celui du Rust sont donc figées ici telles que l'oracle Rust les a
 * écrites (corpus du 16/12/2026) ; les autres NaN du C sont ceux du Rust. */
static const struct {
    int k;
    uint64_t x, y, z;
} NAN_RUST[] = {
    {150, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {170, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {230, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0xfff8000000000000ull},
    {265, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {370, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {550, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0xfff8000000000000ull},
    {605, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {720, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {860, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {905, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {1060, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {1125, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0xfff8000000000000ull},
    {1560, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {1725, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0xfff8000000000000ull},
    {2260, 0x7ff8000000000000ull, 0x7ff8000000000000ull, 0xfff8000000000000ull},
    {2525, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull},
    {2650, 0x7ff8000000000000ull, 0xfff8000000000000ull, 0xfff8000000000000ull},
    {2840, 0xfff8000000000000ull, 0x7ff8000000000000ull, 0x7ff8000000000000ull}};

static void g_geo(void)
{
    rng_t r = {5};
    const double sp[10] = {0.0, -0.0, 90.0, -90.0, 180.0, -180.0, F_NAN, F_INF, 1e7, 6378137.0};
    sb_t in = {0};
    for (int k = 0; k < 3000; k++) {
        gc_llh llh;
        if (k % 5 == 0) {
            llh.lat = PICK(&r, sp);
            llh.lon = PICK(&r, sp);
            llh.h = PICK(&r, sp);
        } else if (k % 5 == 1) {
            llh.lat = f64_any(&r);
            llh.lon = f64_any(&r);
            llh.h = f64_any(&r);
        } else {
            llh.lat = f64_in(&r, 90.0);
            llh.lon = f64_in(&r, 180.0);
            llh.h = f64_in(&r, 10000.0);
        }
        gc_ecef e = gc_llh_to_ecef(llh);
        reset(&in);
        sb_f(&in, llh.lat);
        sb_f(&in, llh.lon);
        sb_f(&in, llh.h);
        cas("llh_to_ecef", &in);
        gc_ecef p;
        if (k % 7 == 0) {
            p.x = f64_any(&r);
            p.y = f64_any(&r);
            p.z = f64_any(&r);
        } else if (k % 7 == 1) {
            p.x = PICK(&r, sp);
            p.y = PICK(&r, sp);
            p.z = PICK(&r, sp);
        } else {
            p = e;
            if (isnan(e.x) || isnan(e.y) || isnan(e.z)) {
                size_t j = 0, nj = sizeof NAN_RUST / sizeof NAN_RUST[0];
                while (j < nj && NAN_RUST[j].k != k) j++;
                /* Sans entrée : le NaN du C est celui du Rust (vérifié par les sommes). */
                if (j < nj) {
                    p.x = f64_bits(NAN_RUST[j].x);
                    p.y = f64_bits(NAN_RUST[j].y);
                    p.z = f64_bits(NAN_RUST[j].z);
                }
            }
        }
        reset(&in);
        sb_f(&in, p.x);
        sb_f(&in, p.y);
        sb_f(&in, p.z);
        cas("ecef_to_llh", &in);
        gc_ecef q;
        if (k % 3 == 0) {
            q.x = f64_any(&r);
            q.y = f64_any(&r);
            q.z = f64_any(&r);
        } else {
            q.x = p.x + f64_in(&r, 100.0);
            q.y = p.y + f64_in(&r, 100.0);
            q.z = p.z + f64_in(&r, 100.0);
        }
        reset(&in);
        sb_f(&in, p.x);
        sb_f(&in, p.y);
        sb_f(&in, p.z);
        sb_f(&in, q.x);
        sb_f(&in, q.y);
        sb_f(&in, q.z);
        cas("ecef_distance", &in);
        cas("enu_delta", &in);
        double a, b, c, d;
        if (k % 4 == 0) {
            a = f64_any(&r);
            b = f64_any(&r);
            c = f64_any(&r);
            d = f64_any(&r);
        } else {
            a = f64_in(&r, 90.0);
            b = f64_in(&r, 180.0);
            c = f64_in(&r, 90.0);
            d = f64_in(&r, 180.0);
        }
        reset(&in);
        sb_f(&in, a);
        sb_f(&in, b);
        sb_f(&in, c);
        sb_f(&in, d);
        cas("haversine_km", &in);
        double x = f64_any(&r);
        reset(&in);
        sb_f(&in, x);
        cas("to_degrees", &in);
        cas("to_radians", &in);
    }
    free(in.s);
}

/* basic.rs : time */
static void g_time(void)
{
    rng_t r = {6};
    const int64_t NOW = 1793437200000;
    static const int64_t extremes[] = {INT64_MIN, INT64_MIN + 1, -1, 0, 1, INT64_MAX, INT64_MAX - 1, 315964800000,
                                       1793437200000};
    static const int64_t t1[] = {2208988800, 19};
    static const int64_t t2[] = {2208988800, 19, 1483228800, 18, 2208988800, 17};
    static const int64_t t3[] = {-5, -3, INT64_MIN, INT64_MAX, INT64_MAX, INT64_MIN};
    static const int64_t t4[] = {1793437200, 20, 1793437199, 21, 1793437201, 22};
    const int64_t *tables[5] = {nullptr, t1, t2, t3, t4};
    const size_t ntab[5] = {0, 1, 3, 3, 3};
    sb_t in = {0};
    for (size_t t = 0; t < 5; t++) {
        reset(&in);
        sb_u(&in, ntab[t]);
        for (size_t k = 0; k < ntab[t]; k++) {
            sb_i(&in, tables[t][2 * k]);
            sb_i(&in, tables[t][2 * k + 1]);
        }
        cas("set_leaps", &in);
        for (int k = 0; k < 600; k++) {
            int64_t ms;
            switch (k % 4) {
            case 0: ms = PICK(&r, extremes); break;
            case 1: ms = NOW + range_i(&r, -10000000000, 10000000000); break;
            case 2: ms = (int64_t)rn(&r); break;
            default: {
                int64_t base = ntab[t] ? (int64_t)((uint64_t)tables[t][0] * 1000u) : NOW;
                ms = (int64_t)((uint64_t)base + (uint64_t)range_i(&r, -2000, 2000));
                break;
            }
            }
            reset(&in);
            sb_i(&in, ms);
            cas("gps_utc_leap_s", &in);
            cas("gps_tow_ms", &in);
            cas("gps_week", &in);
            uint64_t kind, a, b = 0;
            uint64_t sorte = below(&r, 3);
            if (sorte < 2) {
                kind = sorte;
                a = chance(&r, 1, 2) ? (uint32_t)rn(&r) : (uint32_t)below(&r, 604800000);
            } else {
                kind = 2;
                a = chance(&r, 1, 3) ? (uint8_t)rn(&r) : (uint8_t)below(&r, 8);
                b = chance(&r, 1, 3) ? (uint32_t)rn(&r) : (uint32_t)below(&r, 86400000);
            }
            reset(&in);
            sb_u(&in, kind);
            sb_u(&in, a);
            sb_u(&in, b);
            sb_i(&in, ms);
            cas("latency_ms", &in);
        }
    }
    cas_u("set_leaps", 0);
    free(in.s);
}

/* basic.rs : sat */
static uint32_t ch(rng_t *r)
{
    for (;;) {
        uint32_t cp;
        switch (below(r, 4)) {
        case 0: cp = (uint32_t)below(r, 128); break;
        case 1: cp = (uint32_t)below(r, 0x800); break;
        case 2: cp = (uint32_t)below(r, 0x10000); break;
        default: cp = (uint32_t)below(r, 0x110000); break;
        }
        if (cp < 0xD800 || (cp > 0xDFFF && cp <= 0x10FFFF)) return cp;
    }
}

static void g_sat(void)
{
    rng_t r = {7};
    static const piece_t P[] = {PC("G"),   PC("R"),  PC("E"),  PC("C"),  PC("J"),     PC("S"),
                                PC("I"),   PC("X"),  PC("g"),  PC("L"),  PC("D"),     PC("0"),
                                PC("1"),   PC("5"),  PC("05"), PC("9"),  PC("+"),     PC("-"),
                                PC(" "),   PC("\xE3\x80\x80"), PC("\xC2\xA0"), PC("\t"), PC("\xC3\xA9"),
                                PC("\xEF\xBC\x91"), PC("\xF0\x9F\x98\x80"), PC("W"), PC("Q"), PC("255"),
                                PC("256"), PC("\xE2\x80\x8B")};
    buf_t s = {0};
    sb_t in = {0};
    for (int k = 0; k < 4000; k++) {
        rand_str(&s, &r, P, sizeof P / sizeof P[0], 5);
        cas_x("sat_parse", s.p, s.n);
        cas_x("signal_parse", s.p, s.n);
    }
    for (int k = 0; k < 1500; k++) {
        uint64_t as = rn(&r) % 7;
        uint8_t ap = (uint8_t)rn(&r);
        uint64_t bs = rn(&r) % 7;
        uint8_t bp = chance(&r, 1, 3) ? ap : (uint8_t)rn(&r);
        reset(&in);
        sb_u(&in, as);
        sb_u(&in, ap);
        cas("sat_display", &in);
        sb_u(&in, bs);
        sb_u(&in, bp);
        cas("sat_cmp", &in);
        uint8_t b1 = (uint8_t)rn(&r);
        uint32_t a1 = ch(&r);
        uint8_t b2 = chance(&r, 1, 2) ? b1 : (uint8_t)rn(&r);
        uint32_t a2 = chance(&r, 1, 2) ? a1 : ch(&r);
        reset(&in);
        sb_u(&in, b1);
        sb_u(&in, a1);
        cas("signal_display", &in);
        sb_u(&in, b2);
        sb_u(&in, a2);
        cas("signal_cmp", &in);
    }
    for (uint64_t k = 0; k < 7; k++) cas_u("sys_letter", k);
    for (uint32_t cp = 0; cp < 200; cp++) cas_u("sys_from_letter", cp);
    cas_u("sys_from_letter", 0xE9);
    cas_u("sys_from_letter", 0x1F600);
    cas_u("sys_from_letter", 0x10FFFF);
    static const int chn[7] = {1000, -128, -7, -1, 0, 6, 127}; /* 1000 : None */
    for (uint64_t k = 0; k < 7; k++)
        for (uint64_t band = 0; band <= 12; band++)
            for (int c = 0; c < 7; c++) {
                reset(&in);
                sb_u(&in, k);
                sb_u(&in, band);
                if (chn[c] == 1000)
                    sb_none(&in);
                else
                    sb_i(&in, chn[c]);
                cas("frequency", &in);
                cas("wavelength", &in);
            }
    b_free(&s);
    free(in.s);
}

/* basic.rs : build_msm, msm */
static void build_msm(rng_t *r, uint16_t t, buf_t *out)
{
    bw_t b;
    bw_init(&b);
    gc_bw_u(&b.w, t, 12);
    gc_bw_u(&b.w, below(r, 4096), 12);
    gc_bw_u(&b.w, rn(r) & 0x3FFFFFFF, 30);
    gc_bw_u(&b.w, below(r, 2), 1);
    gc_bw_u(&b.w, rn(r), 18);
    static const uint32_t nsats[] = {0, 1, 2, 5, 8, 12, 20, 64};
    static const uint32_t nsigs[] = {0, 1, 2, 3, 4, 5, 8, 32};
    uint32_t nsat = PICK(r, nsats);
    uint32_t nsig = PICK(r, nsigs);
    uint64_t sm = 0, gm = 0;
    for (uint32_t k = 0; k < nsat; k++) sm |= 1ull << below(r, 64);
    for (uint32_t k = 0; k < nsig; k++) gm |= 1ull << below(r, 32);
    gc_bw_u(&b.w, sm, 64);
    gc_bw_u(&b.w, gm, 32);
    unsigned n = (unsigned)(__builtin_popcountll(sm) * __builtin_popcountll(gm));
    if (n > 64) n = 64;
    gc_bw_u(&b.w, rn(r), n);
    size_t extra = (size_t)below(r, 10);
    gc_bw_u(&b.w, rn(r), extra);
    bw_bytes(&b, out);
}

static void cuts_x(const char *nom, const buf_t *p, bool tous)
{
    if (tous)
        for (size_t c = 0; c <= p->n; c++) cas_x(nom, p->p, c);
    else
        cas_x(nom, p->p, p->n);
}

static void g_msm(void)
{
    rng_t r = {8};
    sb_t in = {0};
    for (uint64_t k = 0; k < 7; k++) cas_u("constellation_code", k);
    for (uint32_t t = 0; t <= 4200; t++) cas_u("msm_kind", t);
    cas_u("msm_kind", 65535);
    cas_u("msm_kind", 8191);
    cas_u("msm_kind", 4095);
    for (uint64_t k = 0; k < 7; k++) {
        for (unsigned s = 0; s <= 42; s++) {
            unsigned v = s <= 40 ? s : (s == 41 ? 64 : 255);
            reset(&in);
            sb_u(&in, k);
            sb_u(&in, v);
            cas("signal_band", &in);
        }
    }
    buf_t p = {0};
    for (int k = 0; k < 3000; k++) {
        uint16_t t = k % 10 == 0 ? (uint16_t)below(&r, 4096) : (uint16_t)(1071 + below(&r, 67));
        build_msm(&r, t, &p);
        cuts_x("decode_msm_header", &p, k % 20 == 0);
    }
    b_free(&p);
    free(in.s);
}

/* basic.rs : station */
static double rand_coord(rng_t *r)
{
    static const double v[] = {13743895.3471, -13743895.3472, 13743895.3472, 1e15, -0.00005, 0.00005};
    switch (below(r, 4)) {
    case 0: return f64_any(r);
    case 1: return PICK(r, v);
    default: return f64_in(r, 7000000.0);
    }
}

static void rand_ri_string(rng_t *r, buf_t *b)
{
    static const piece_t P[] = {PC("SEPCHOKE_B3E6"), PC(" "),  PC("NONE"), PC("\xC3\xA9"), PC("\xE3\x80\x80"),
                                PC("\xC2\xA0"),      {"\0", 1}, PC("a"),    PC("MOSAIC-X5"), PC("4.14.4"),
                                PC("\xF0\x9F\x98\x80"), PC("\t"), PC("0123456789"), PC("\xEF\xBF\xBD")};
    rand_str(b, r, P, sizeof P / sizeof P[0], 10);
}

static void flip_bit(rng_t *r, buf_t *p)
{
    size_t b = (size_t)below(r, (uint64_t)p->n * 8);
    p->p[b / 8] ^= (uint8_t)(0x80u >> (b % 8));
}

static void g_station(void)
{
    rng_t r = {9};
    sb_t in = {0}, ri = {0};
    buf_t enc = {0};
    static const double hts[] = {1.2345, 6.5535, 6.55355, 7.0, -0.2, -0.00004, 0.0, 1e300, 0.0, 0.0};
    for (int k = 0; k < 3000; k++) {
        uint16_t msg_type = (uint16_t)rn(&r);
        uint16_t station_id = (uint16_t)rn(&r);
        uint8_t itrf = (uint8_t)rn(&r);
        bool gps = chance(&r, 1, 2), glo = chance(&r, 1, 2), gal = chance(&r, 1, 2);
        bool np = chance(&r, 1, 2), so = chance(&r, 1, 2);
        uint8_t qc = (uint8_t)rn(&r);
        double x = rand_coord(&r), y = rand_coord(&r), z = rand_coord(&r);
        bool has_h = chance(&r, 1, 2);
        double h = 0.0;
        if (has_h) {
            double tab[10];
            memcpy(tab, hts, sizeof tab);
            tab[6] = F_NAN;
            tab[7] = F_INF;
            tab[8] = 0.0;
            tab[9] = 1e300;
            h = PICK(&r, tab);
        }
        reset(&in);
        sb_u(&in, msg_type);
        sb_u(&in, station_id);
        sb_u(&in, itrf);
        sb_b(&in, gps);
        sb_b(&in, glo);
        sb_b(&in, gal);
        sb_b(&in, np);
        sb_b(&in, so);
        sb_u(&in, qc);
        sb_f(&in, x);
        sb_f(&in, y);
        sb_f(&in, z);
        sb_of(&in, has_h, h);
        cas("encode_1005", &in);
        if (!appel_x("encode_1005", &in, &enc)) ERREUR = true;
        if (k % 3 == 0) flip_bit(&r, &enc);
        if (k % 5 == 0) {
            size_t n = (size_t)below(&r, 25);
            b_bytes(&enc, &r, n);
        }
        size_t c0 = k % 25 == 0 ? 0 : enc.n;
        for (size_t c = c0; c <= enc.n; c++) {
            cas_x("decode_1005", enc.p, c);
            double a = rand_coord(&r), b = rand_coord(&r), cc = rand_coord(&r);
            reset(&in);
            sb_x(&in, enc.p, c);
            sb_f(&in, a);
            sb_f(&in, b);
            sb_f(&in, cc);
            cas("rewrite_1005", &in);
        }
    }
    buf_t s[5] = {0};
    for (int k = 0; k < 2000; k++) {
        uint16_t sid = (uint16_t)rn(&r);
        rand_ri_string(&r, &s[0]);
        uint8_t setup = (uint8_t)rn(&r);
        rand_ri_string(&r, &s[1]);
        rand_ri_string(&r, &s[2]);
        rand_ri_string(&r, &s[3]);
        rand_ri_string(&r, &s[4]);
        reset(&ri);
        sb_u(&ri, sid);
        sb_x(&ri, s[0].p, s[0].n);
        sb_u(&ri, setup);
        sb_x(&ri, s[1].p, s[1].n);
        sb_x(&ri, s[2].p, s[2].n);
        sb_x(&ri, s[3].p, s[3].n);
        sb_x(&ri, s[4].p, s[4].n);
        cas("encode_1033", &ri);
        if (!appel_x("encode_1033", &ri, &enc)) ERREUR = true;
        if (k % 4 == 1) {
            static const uint64_t oct[] = {0x20, 0x41, 0x00, 0x80, 0xC3, 0xA9, 0xE0, 0xED, 0xF0, 0xF4, 0xFF, 0xBF, 0x9F, 0x90};
            bw_t b;
            bw_init(&b);
            gc_bw_u(&b.w, 1033, 12);
            gc_bw_u(&b.w, below(&r, 4096), 12);
            for (int f = 0; f < 6; f++) {
                if (f == 1) {
                    gc_bw_u(&b.w, below(&r, 256), 8);
                    continue;
                }
                uint64_t n = chance(&r, 1, 10) ? 255 : below(&r, 12);
                gc_bw_u(&b.w, n, 8);
                for (uint64_t j = 0; j < n; j++) gc_bw_u(&b.w, PICK(&r, oct), 8);
            }
            bw_bytes(&b, &enc);
        }
        cuts_x("decode_1033", &enc, k % 30 == 0);
    }
    for (int k = 0; k < 5; k++) b_free(&s[k]);
    for (int k = 0; k < 2000; k++) {
        uint16_t sid = (uint16_t)rn(&r);
        bool aligned = chance(&r, 1, 2);
        bool has[4];
        double v[4];
        for (int j = 0; j < 4; j++) {
            has[j] = chance(&r, 1, 2);
            v[j] = 0.0;
            if (has[j]) {
                static const double tab[] = {0.5, -1.26, 0.0, 655.34, 655.35, -655.36, -655.37, 0.01, -0.01, 0.03};
                switch (below(&r, 3)) {
                case 0: v[j] = f64_any(&r); break;
                case 1: v[j] = PICK(&r, tab); break;
                default: v[j] = f64_in(&r, 700.0); break;
                }
            }
        }
        reset(&in);
        sb_u(&in, sid);
        sb_b(&in, aligned);
        for (int j = 0; j < 4; j++) sb_of(&in, has[j], v[j]);
        cas("encode_1230", &in);
        if (!appel_x("encode_1230", &in, &enc)) ERREUR = true;
        if (k % 3 == 0) {
            size_t n = (size_t)below(&r, 14);
            b_bytes(&enc, &r, n);
            if (enc.n >= 2 && chance(&r, 1, 2)) {
                enc.p[0] = 0x4C;
                enc.p[1] = (uint8_t)((enc.p[1] & 0x0F) | 0xE0);
            }
        }
        cuts_x("decode_1230", &enc, k % 20 == 0);
    }
    b_free(&enc);
    free(in.s);
    free(ri.s);
}

/* basic.rs : classify, eph, crs */
static void g_classify(void)
{
    for (uint32_t t = 0; t <= 4200; t++) cas_u("family", t);
    cas_u("family", 65535);
    cas_u("family", 4096);
    cas_u("family", 4095);
}

static void g_eph(void)
{
    rng_t r = {10};
    for (uint32_t t = 0; t <= 1302; t++) {
        uint32_t v = t <= 1300 ? t : (t == 1301 ? 4076 : 65535);
        cas_u("is_ephemeris", v);
        cas_u("validity_s", v);
    }
    static const uint16_t types[] = {1019, 1020, 1041, 1042, 1044, 1045, 1046, 1005, 1077};
    buf_t p = {0};
    for (int k = 0; k < 3000; k++) {
        uint16_t t = PICK(&r, types);
        bw_t b;
        bw_init(&b);
        gc_bw_u(&b.w, t, 12);
        uint64_t n = below(&r, 600);
        for (uint64_t j = 0; j < n; j++) gc_bw_u(&b.w, below(&r, 2), 1);
        bw_bytes(&b, &p);
        cuts_x("ephemeris_id", &p, k % 10 == 0);
    }
    b_free(&p);
}

static void g_crs(void)
{
    rng_t r = {11};
    static const char igs[] = "516fa4a3a999180000000000000000000000000000000000000000000000000000"
                              "009254d3cb9254d3cb80";
    buf_t *pl = calloc(3001, sizeof *pl);
    if (!pl) exit(2);
    for (size_t k = 0; k + 1 < sizeof igs; k += 2) {
        unsigned v;
        char h[3] = {igs[k], igs[k + 1], 0};
        if (sscanf(h, "%2x", &v) != 1) ERREUR = true;
        b_c(&pl[0], (uint8_t)v);
    }
    for (int k = 0; k < 3000; k++) {
        static const uint64_t ts[] = {1300, 1302, 1300, 1302, 1301, 1021};
        static const uint64_t sp[] = {0x20, 0x7E, 0x7F, 0x09, 0x0A, 0xE9, 0xFF, 0x21, 0x1F};
        bw_t b;
        bw_init(&b);
        gc_bw_u(&b.w, PICK(&r, ts), 12);
        uint64_t n = below(&r, 32);
        gc_bw_u(&b.w, n, 5);
        for (uint64_t j = 0; j < n; j++) {
            uint64_t v;
            switch (below(&r, 5)) {
            case 0: v = 0; break;
            case 1: v = PICK(&r, sp); break;
            default: v = 0x41 + below(&r, 26); break;
            }
            gc_bw_u(&b.w, v, 8);
        }
        gc_bw_u(&b.w, rn(&r), 16 + (size_t)(k % 7));
        bw_bytes(&b, &pl[k + 1]);
    }
    for (size_t k = 0; k < 3001; k++) {
        cuts_x("decode_crs", &pl[k], k % 15 == 0);
        b_free(&pl[k]);
    }
    free(pl);
    static const piece_t P[] = {PC("IGS20"),     PC("igs20"),  PC("IGb14"),   PC("itrf"),   PC("ITRF-2020"),
                                PC("ITRF2014"),  PC("ETRF2000"), PC("etrs89"), PC("RGF93"),  PC("rgf-93"),
                                PC("WGS84"),     PC(" "),      PC("\xC3\xA9"), PC("\xF0\x9F\x98\x80"), PC("_"),
                                PC("2"),         PC("0"),      PC("IG"),      PC("S20"),    PC("\xC4\xB1"),
                                PC("\xEF\xAC\x80")};
    buf_t name = {0};
    sb_t in = {0};
    for (int k = 0; k < 3000; k++) {
        rand_str(&name, &r, P, sizeof P / sizeof P[0], 6);
        cas_x("crs_family", name.p, name.n);
        uint16_t ep = (uint16_t)rn(&r);
        reset(&in);
        sb_x(&in, name.p, name.n);
        sb_u(&in, ep);
        cas("encode_service_crs", &in);
    }
    b_free(&name);
    free(in.s);
}

/* ======================================================================================== */
/* transfo_gen.rs */
#define SEC (1.0 / 3600.0)

static double fv(rng_t *r, unsigned bits, bool signe, double res, double decalage, double min, double max)
{
    double lo, hi;
    if (signe) {
        double m = (double)((1ull << (bits - 1)) - 1) * res;
        lo = fmax(-m, min);
        hi = fmin(m, max);
    } else {
        lo = fmax(decalage, min);
        hi = fmin(decalage + (double)((1ull << bits) - 1) * res, max);
    }
    switch (below(r, 14)) {
    case 0: return f64_any(r);
    case 1: {
        const double t[3] = {F_NAN, F_INF, F_NINF};
        return PICK(r, t);
    }
    case 2: return hi;
    case 3: return hi + res;
    case 4: return lo;
    case 5: return lo - res;
    case 6: return hi + res * 0.49;
    case 7: return lo - res * 0.51;
    case 8: return decalage;
    default: return lo + ((double)rn(r) / (double)UINT64_MAX) * (hi - lo);
    }
}

static void tname(rng_t *r, buf_t *s)
{
    static const piece_t P[] = {PC("ITRF2014"), PC("RGF93"), PC(" "), PC("\xC3\xA9"), PC("\xC3\xBF"), PC("\xC4\x80"),
                                PC("\xE2\x82\xAC"), PC("\xF0\x9F\x98\x80"), PC("a"), {"\0", 1}, PC("ETRS89"), PC("x")};
    b_clear(s);
    uint64_t n = chance(r, 1, 10) ? 40 : below(r, 6);
    for (uint64_t k = 0; k < n; k++) {
        const piece_t *x = &P[below(r, sizeof P / sizeof P[0])];
        b_put(s, x->s, x->n);
    }
    if (chance(r, 1, 8)) {
        size_t m = 30 + (size_t)below(r, 3);
        if (m > 31) m = 31;
        b_clear(s);
        b_put(s, "abcdefghijklmnopqrstuvwxyz01234", m);
    }
}

static uint64_t tuint(rng_t *r, unsigned bits, uint64_t max)
{
    switch (below(r, 5)) {
    case 0: return max;
    case 1: return (1ull << bits) - 1;
    case 2: return (1ull << bits) < max ? (1ull << bits) : max;
    default: return below(r, max + 1);
    }
}

static double free_(rng_t *r, unsigned bits, bool signe, double res)
{
    return fv(r, bits, signe, res, 0.0, F_NINF, F_INF);
}
static double lat_(rng_t *r) { return fv(r, 34, true, 1.1e-8, 0.0, -90.0, 90.0); }
static double lon_(rng_t *r) { return fv(r, 35, true, 1.1e-8, 0.0, -180.0, 180.0); }
static double echelle(rng_t *r) { return fv(r, 30, false, 0.00001, 993000.0, F_NINF, F_INF); }
static double est(rng_t *r) { return fv(r, 36, false, 0.001, 0.0, F_NINF, F_INF); }
static double nord(rng_t *r) { return fv(r, 35, true, 0.001, 0.0, F_NINF, F_INF); }

/* `mostly(r, valid, gen)` : le générateur n'est appelé qu'une fois sur douze. */
#define MOSTLY(r, valid, gen) (chance((r), 1, 12) ? (gen) : (valid))

static void t_decode_cases(rng_t *r, const buf_t *p, bool all_cuts)
{
    buf_t pl = {0};
    b_put(&pl, p->p, p->n);
    if (chance(r, 1, 4) && pl.n) flip_bit(r, &pl);
    size_t c0 = all_cuts ? 0 : pl.n;
    for (size_t c = c0; c <= pl.n; c++) {
        cas_x("decode_1021", pl.p, c);
        cas_x("decode_1023", pl.p, c);
        cas_x("decode_1025", pl.p, c);
        cas_x("decode_1026", pl.p, c);
        cas_x("decode_1027", pl.p, c);
        cas_x("decode_transfo", pl.p, c);
    }
    b_free(&pl);
}

/* Encodage par le gestionnaire du C ; décodages si l'encodage a réussi (`if let Ok(p) = e`). */
static void t_encode(rng_t *r, const char *nom, const sb_t *in, bool all_cuts)
{
    cas(nom, in);
    buf_t p = {0};
    if (appel_x(nom, in, &p)) t_decode_cases(r, &p, all_cuts);
    b_free(&p);
}

static void g_transfo(void)
{
    rng_t r = {12};
    sb_t in = {0};
    buf_t sn = {0}, tn = {0};
    for (int k = 0; k < 2500; k++) {
        bool own_s = chance(&r, 1, 4);
        if (own_s)
            tname(&r, &sn);
        else {
            b_clear(&sn);
            b_s(&sn, "ITRF2014");
        }
        bool own_t = chance(&r, 1, 4);
        if (own_t)
            tname(&r, &tn);
        else {
            b_clear(&tn);
            b_s(&tn, "RGF93 v2b");
        }
        uint8_t system_id = (uint8_t)rn(&r);
        uint16_t um = chance(&r, 1, 6) ? (uint16_t)tuint(&r, 10, 65535) : (uint16_t)below(&r, 1024);
        uint8_t plate = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 5, 255) : (uint8_t)below(&r, 32);
        uint8_t comp = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 4, 255) : (uint8_t)below(&r, 16);
        uint8_t hi = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 2, 255) : (uint8_t)below(&r, 4);
        double f[11];
        f[0] = MOSTLY(&r, 46.0, fv(&r, 19, true, 2.0 * SEC, 0.0, -90.0, 90.0));
        f[1] = MOSTLY(&r, 2.5, fv(&r, 20, true, 2.0 * SEC, 0.0, -180.0, 180.0));
        f[2] = MOSTLY(&r, 6.0, free_(&r, 14, false, 2.0 * SEC));
        f[3] = MOSTLY(&r, 0.0, free_(&r, 14, false, 2.0 * SEC));
        f[4] = MOSTLY(&r, 0.0521, free_(&r, 23, true, 0.001));
        f[5] = MOSTLY(&r, -0.0493, free_(&r, 23, true, 0.001));
        f[6] = MOSTLY(&r, -0.0585, free_(&r, 23, true, 0.001));
        f[7] = MOSTLY(&r, 0.000891, free_(&r, 32, true, 0.00002));
        f[8] = MOSTLY(&r, -0.00539, free_(&r, 32, true, 0.00002));
        f[9] = MOSTLY(&r, 0.008712, free_(&r, 32, true, 0.00002));
        f[10] = MOSTLY(&r, -0.00134, free_(&r, 25, true, 0.00001));
        bool hsa = chance(&r, 1, 2);
        double sa = hsa ? fv(&r, 24, false, 0.001, 6370000.0, F_NINF, F_INF) : 0.0;
        bool hsb = chance(&r, 1, 2);
        double sb = hsb ? fv(&r, 25, false, 0.001, 6350000.0, F_NINF, F_INF) : 0.0;
        bool hta = chance(&r, 1, 2);
        bool htb = chance(&r, 1, 3);
        uint8_t hq = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 3, 255) : (uint8_t)below(&r, 8);
        uint8_t vq = (uint8_t)below(&r, 9);
        reset(&in);
        sb_x(&in, sn.p, sn.n);
        sb_x(&in, tn.p, tn.n);
        sb_u(&in, system_id);
        sb_u(&in, um);
        sb_u(&in, plate);
        sb_u(&in, comp);
        sb_u(&in, hi);
        for (int j = 0; j < 11; j++) sb_f(&in, f[j]);
        sb_of(&in, hsa, sa);
        sb_of(&in, hsb, sb);
        sb_of(&in, hta, 6378137.0);
        sb_of(&in, htb, 6356752.314);
        sb_u(&in, hq);
        sb_u(&in, vq);
        t_encode(&r, "encode_1021", &in, k % 40 == 0);
    }
    for (int k = 0; k < 2500; k++) {
        double pts[GC_POINTS_GRILLE][3];
        for (int j = 0; j < GC_POINTS_GRILLE; j++) {
            double a = f64_in(&r, 0.0076), b = f64_in(&r, 0.0076), h = f64_in(&r, 0.255);
            pts[j][0] = MOSTLY(&r, a, free_(&r, 9, true, 0.00003));
            pts[j][1] = MOSTLY(&r, b, free_(&r, 9, true, 0.00003));
            pts[j][2] = MOSTLY(&r, h, free_(&r, 9, true, 0.001));
        }
        uint8_t system_id = (uint8_t)rn(&r);
        bool hs = chance(&r, 1, 2), vs = chance(&r, 1, 2);
        double f[7];
        f[0] = MOSTLY(&r, 46.5, fv(&r, 21, true, 0.5 * SEC, 0.0, -90.0, 90.0));
        f[1] = MOSTLY(&r, 2.25, fv(&r, 22, true, 0.5 * SEC, 0.0, -180.0, 180.0));
        f[2] = MOSTLY(&r, 0.1, free_(&r, 12, false, 0.5 * SEC));
        f[3] = MOSTLY(&r, 0.1, free_(&r, 12, false, 0.5 * SEC));
        f[4] = MOSTLY(&r, 0.012, free_(&r, 8, true, 0.001));
        f[5] = MOSTLY(&r, -0.05, free_(&r, 8, true, 0.001));
        f[6] = MOSTLY(&r, 51.23, free_(&r, 15, true, 0.01));
        uint8_t hint = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 2, 255) : (uint8_t)below(&r, 4);
        uint8_t vint = (uint8_t)below(&r, 5);
        uint8_t hq = (uint8_t)below(&r, 8);
        uint8_t vq = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 3, 255) : (uint8_t)below(&r, 8);
        uint16_t mjd = (uint16_t)rn(&r);
        reset(&in);
        sb_u(&in, system_id);
        sb_b(&in, hs);
        sb_b(&in, vs);
        for (int j = 0; j < 7; j++) sb_f(&in, f[j]);
        for (int j = 0; j < GC_POINTS_GRILLE; j++)
            for (int q = 0; q < 3; q++) sb_f(&in, pts[j][q]);
        sb_u(&in, hint);
        sb_u(&in, vint);
        sb_u(&in, hq);
        sb_u(&in, vq);
        sb_u(&in, mjd);
        t_encode(&r, "encode_1023", &in, k % 40 == 0);
    }
    for (int k = 0; k < 2500; k++) {
        uint8_t st = (uint8_t)rn(&r);
        uint8_t pt = chance(&r, 1, 6) ? (uint8_t)tuint(&r, 6, 255) : (uint8_t)below(&r, 64);
        double m5[5], m6[6], m7[7];
        m5[0] = MOSTLY(&r, 46.5, lat_(&r));
        m5[1] = MOSTLY(&r, 3.0, lon_(&r));
        m5[2] = MOSTLY(&r, 999600.0, echelle(&r));
        m5[3] = MOSTLY(&r, 700000.0, est(&r));
        m5[4] = MOSTLY(&r, 6600000.0, nord(&r));
        m6[0] = MOSTLY(&r, 46.5, lat_(&r));
        m6[1] = MOSTLY(&r, 3.0, lon_(&r));
        m6[2] = MOSTLY(&r, 49.0, lat_(&r));
        m6[3] = MOSTLY(&r, 44.0, lat_(&r));
        m6[4] = MOSTLY(&r, 700000.0, est(&r));
        m6[5] = MOSTLY(&r, 6600000.0, nord(&r));
        bool rect = chance(&r, 1, 2);
        m7[0] = MOSTLY(&r, 4.0, lat_(&r));
        m7[1] = MOSTLY(&r, 115.0, lon_(&r));
        m7[2] = MOSTLY(&r, 53.315820472, fv(&r, 35, false, 1.1e-8, 0.0, 0.0, 360.0));
        m7[3] = MOSTLY(&r, -36.868989694, free_(&r, 26, true, 1.1e-8));
        m7[4] = MOSTLY(&r, 999840.0, echelle(&r));
        m7[5] = MOSTLY(&r, 590476.87, est(&r));
        m7[6] = MOSTLY(&r, -442857.65, nord(&r));
        reset(&in);
        sb_u(&in, st);
        sb_u(&in, pt);
        for (int j = 0; j < 5; j++) sb_f(&in, m5[j]);
        t_encode(&r, "encode_1025", &in, k % 60 == 0);
        reset(&in);
        sb_u(&in, st);
        sb_u(&in, pt);
        for (int j = 0; j < 6; j++) sb_f(&in, m6[j]);
        t_encode(&r, "encode_1026", &in, k % 60 == 1);
        reset(&in);
        sb_u(&in, st);
        sb_u(&in, pt);
        sb_b(&in, rect);
        for (int j = 0; j < 7; j++) sb_f(&in, m7[j]);
        t_encode(&r, "encode_1027", &in, k % 60 == 2);
    }
    buf_t p = {0};
    for (int k = 0; k < 1500; k++) {
        size_t n = (size_t)below(&r, 130);
        b_bytes(&p, &r, n);
        if (p.n >= 2 && chance(&r, 3, 4)) {
            static const uint16_t ts[] = {1021, 1023, 1025, 1026, 1027, 1022, 1005};
            uint16_t t = PICK(&r, ts);
            p.p[0] = (uint8_t)(t >> 4);
            p.p[1] = (uint8_t)((p.p[1] & 0x0F) | ((t & 0x0F) << 4));
        }
        t_decode_cases(&r, &p, false);
    }
    b_free(&p);
    b_free(&sn);
    b_free(&tn);
    free(in.s);
}

/* ======================================================================================== */
/* ssr_gen.rs. Les constellations sont des indices (0 GPS, 1 GLONASS, 2 Galileo, 3 SBAS, 4 QZSS,
 * 5 BeiDou, 6 NavIC ; -1 : aucune) ; les sortes, kind_i (0 Orbit … 7 Vtec, ordre de KINDS). */
static bool CLEAN;

static bool bad(rng_t *r, uint64_t n) { return !CLEAN && chance(r, 1, n); }

static double val(rng_t *r, double lsb, unsigned bits)
{
    double lim = (double)((1ll << (bits - 1)) - 1) * lsb;
    if (CLEAN) {
        switch (below(r, 10)) {
        case 0: return lim;
        case 1: return -lim;
        default: return f64_in(r, lim);
        }
    }
    switch (below(r, 30)) {
    case 0: return f64_any(r);
    case 1: return lim;
    case 2: return -lim;
    case 3: return lim + lsb * 0.6;
    case 4: return -lim - lsb * 0.6;
    case 5: return lim + lsb * 0.4;
    default: return f64_in(r, lim * 0.5);
    }
}

static uint8_t sprn(rng_t *r, int c)
{
    static const uint8_t sp[] = {0, 15, 16, 19, 20, 21, 31, 32, 63, 64, 82, 83, 255};
    if (below(r, CLEAN ? 1000000 : 12) == 0) return PICK(r, sp);
    switch (c) {
    case 3: return (uint8_t)(120 + below(r, 39));
    case 4: return (uint8_t)(1 + below(r, 10));
    case 1: return (uint8_t)(1 + below(r, 24));
    default: return (uint8_t)(1 + below(r, 36));
    }
}

/* Signal tiré, écrit comme sig_out (bande, attribut ; « ~ » si absent). */
static void rsig(rng_t *r, int c, bool *has, gc_signal *s)
{
    switch (below(r, 4)) {
    case 0: *has = false; return;
    case 1: {
        static const uint32_t at[] = {'C', 'W', 'Q', 'X', 'I', 'Z', 0xE9};
        uint8_t band = (uint8_t)below(r, 10);
        s->band = band;
        s->attr = PICK(r, at);
        *has = true;
        return;
    }
    default: {
        int cc = c < 0 ? 0 : c;
        uint8_t i = (uint8_t)below(r, 26);
        int k = chance(r, 1, 2) ? gc_rtcm_signal((gc_constellation)cc, i, s) : gc_igs_signal((gc_constellation)cc, i, s);
        if (k != GC_OK && k != GC_NONE) ERREUR = true;
        *has = k == GC_OK;
        return;
    }
    }
}
static void sig_tok(sb_t *o, bool has, gc_signal s)
{
    if (!has) {
        sb_none(o);
        return;
    }
    sb_u(o, s.band);
    sb_u(o, s.attr);
}

static size_t nbias(rng_t *r)
{
    switch (below(r, 15)) {
    case 0: return 31;
    case 1: return CLEAN ? 31 : 32;
    case 2: return 0;
    default: return 1 + (size_t)below(r, 4);
    }
}

/* orbit(r, c), écrit comme orbit_out ; rend le prn. */
static uint8_t orbit(rng_t *r, int c, sb_t *o)
{
    uint8_t prn = sprn(r, c);
    static const uint32_t iods[] = {255, 256, 511, 512, 1023, 1024, UINT32_MAX};
    uint32_t iod = below(r, CLEAN ? 1000000 : 10) == 0 ? PICK(r, iods) : (uint32_t)below(r, 256);
    bool has_ex;
    uint32_t ex = 0;
    uint64_t sorte = below(r, 4);
    if (sorte == 0)
        has_ex = false;
    else if (sorte == 1 && !CLEAN) {
        static const uint32_t exs[] = {0, 0xFFFFFF, 0x1000000, UINT32_MAX};
        has_ex = true;
        ex = PICK(r, exs);
    } else {
        has_ex = true;
        ex = (uint32_t)below(r, 1u << 24);
    }
    double v[6];
    v[0] = val(r, 1e-4, 22);
    v[1] = val(r, 4e-4, 20);
    v[2] = val(r, 4e-4, 20);
    v[3] = val(r, 1e-6, 21);
    v[4] = val(r, 4e-6, 19);
    v[5] = val(r, 4e-6, 19);
    sb_u(o, prn);
    sb_u(o, iod);
    sb_ou(o, has_ex, ex);
    for (int k = 0; k < 6; k++) sb_f(o, v[k]);
    return prn;
}

static void sclock(rng_t *r, uint8_t p, sb_t *o)
{
    double c0 = val(r, 1e-4, 22);
    double c1 = val(r, 1e-6, 21);
    double c2 = val(r, 2e-8, 27);
    sb_u(o, p);
    sb_f(o, c0);
    sb_f(o, c1);
    sb_f(o, c2);
}

static void rows(rng_t *r, size_t n, size_t m, sb_t *o)
{
    size_t nr, nc;
    if (below(r, CLEAN ? 1000000 : 6) == 0) {
        nr = (size_t)below(r, n + 3);
        nc = (size_t)below(r, m + 3);
    } else {
        nr = n + 1;
        nc = m + 1;
    }
    sb_u(o, nr);
    for (size_t i = 0; i < nr; i++) {
        size_t k = bad(r, 10) ? (size_t)below(r, nc + 1) : nc;
        sb_u(o, k);
        for (size_t j = 0; j < k; j++) sb_f(o, val(r, 0.005, 16));
    }
}

static void vtec(rng_t *r, sb_t *o)
{
    size_t nl;
    if (below(r, CLEAN ? 1000000 : 10) == 0) {
        static const size_t v[] = {0, 5};
        nl = PICK(r, v);
    } else
        nl = 1 + (size_t)below(r, 4);
    sb_t layers = {0};
    for (size_t l = 0; l < nl; l++) {
        uint8_t degree, order;
        if (bad(r, 10)) {
            static const uint8_t v[] = {0, 17, 255};
            degree = PICK(r, v);
        } else {
            uint64_t m = chance(r, 1, 5) ? 16 : 4;
            degree = (uint8_t)(1 + below(r, m));
        }
        if (bad(r, 10)) {
            static const uint8_t v[] = {0, 17, 16};
            order = PICK(r, v);
        } else {
            uint64_t d = degree < 1 ? 1 : (degree > 16 ? 16 : degree);
            order = (uint8_t)(1 + below(r, d));
        }
        size_t n = degree < 18 ? degree : 18, m = order < 18 ? order : 18;
        double height;
        if (below(r, CLEAN ? 1000000 : 8) == 0) {
            const double v[] = {-5.1, -4.9, 2550.0, 2554.9, 2555.0, F_NAN, F_INF};
            height = PICK(r, v);
        } else {
            double a = (double)below(r, 256) * 10.0;
            height = a + f64_in(r, 4.0);
        }
        sb_f(&layers, height);
        sb_u(&layers, degree);
        sb_u(&layers, order);
        rows(r, n, m, &layers);
        rows(r, n, m, &layers);
    }
    double q = below(r, CLEAN ? 1000000 : 6) == 0 ? f64_any(r) : (double)below(r, 600) * 0.05;
    sb_f(o, q);
    sb_u(o, nl);
    if (layers.n) sb_tok(o, layers.s);
    free(layers.s);
}

static size_t nsat(rng_t *r)
{
    static const size_t v[] = {15, 16, 63, 64};
    switch (below(r, 20)) {
    case 0: return 0;
    case 1: return PICK(r, v);
    case 2: return 20 + (size_t)below(r, 40);
    default: return 1 + (size_t)below(r, 6);
    }
}

static void bias_entries(rng_t *r, int c, size_t n, bool big, bool phase, sb_t *o)
{
    for (size_t e = 0; e < n; e++) {
        uint8_t prn = sprn(r, c);
        sb_u(o, prn);
        if (phase) {
            double yaw;
            switch (below(r, 8)) {
            case 0: yaw = f64_any(r); break;
            case 1: {
                const double v[] = {-0.0, 359.99, 360.0, -360.0, 720.5, -0.35, 0.35};
                yaw = PICK(r, v);
                break;
            }
            default: yaw = f64_in(r, 360.0) + 360.0 * 0.5; break;
            }
            double yr = val(r, 180.0 / 8192.0, 8);
            sb_f(o, yaw);
            sb_f(o, yr);
        }
        size_t nb = big ? 5 + (size_t)below(r, 27) : nbias(r);
        sb_u(o, nb);
        for (size_t b = 0; b < nb; b++) {
            uint8_t ind = bad(r, 10) ? (uint8_t)(31 + below(r, 10)) : (uint8_t)below(r, 20);
            bool has;
            gc_signal s = {0};
            rsig(r, c, &has, &s);
            sb_u(o, ind);
            sig_tok(o, has, s);
            if (phase) {
                bool ii = chance(r, 1, 2);
                uint8_t wl = bad(r, 10) ? (uint8_t)(4 + below(r, 10)) : (uint8_t)below(r, 4);
                uint8_t dc = (uint8_t)rn(r);
                double bias = val(r, 1e-4, 20);
                sb_b(o, ii);
                sb_u(o, wl);
                sb_u(o, dc);
                sb_f(o, bias);
            } else
                sb_f(o, val(r, 0.01, 14));
        }
    }
}

/* gen_msg : message écrit comme msg_out ; *nsats = body.n_satellites(). */
static void gen_msg(rng_t *r, bool big, sb_t *msg, size_t *nsats)
{
    CLEAN = chance(r, 1, 2);
    bool igs = !chance(r, 1, 2);
    unsigned version = 0;
    if (igs) {
        static const uint8_t v[] = {0, 7, 8, 255};
        version = bad(r, 8) ? PICK(r, v) : 1;
    }
    int c;
    switch (below(r, 12)) {
    case 0: c = -1; break;
    case 1: c = 6; break;
    default: c = (int)below(r, 6); break;
    }
    int kind = (int)below(r, 8);
    size_t n = big ? 20 + (size_t)below(r, 50) : nsat(r);
    sb_t body = {0};
    sb_u(&body, (uint64_t)kind);
    switch (kind) {
    case 0:
        sb_u(&body, n);
        for (size_t k = 0; k < n; k++) (void)orbit(r, c, &body);
        break;
    case 1:
        sb_u(&body, n);
        for (size_t k = 0; k < n; k++) {
            uint8_t p = sprn(r, c);
            sclock(r, p, &body);
        }
        break;
    case 3:
        sb_u(&body, n);
        for (size_t k = 0; k < n; k++) {
            uint8_t op = orbit(r, c, &body);
            uint8_t p = chance(r, 1, 10) ? sprn(r, c) : op;
            sclock(r, p, &body);
        }
        break;
    case 2:
        sb_u(&body, n);
        bias_entries(r, c, n, big, false, &body);
        break;
    case 6:
        sb_u(&body, n);
        bias_entries(r, c, n, big, true, &body);
        break;
    case 4:
        sb_u(&body, n);
        for (size_t k = 0; k < n; k++) {
            uint8_t raw = bad(r, 10) ? (uint8_t)(64 + below(r, 192)) : (uint8_t)below(r, 64);
            uint8_t prn = sprn(r, c);
            double ura = f64_any(r);
            sb_u(&body, prn);
            sb_u(&body, raw);
            sb_f(&body, ura);
        }
        break;
    case 5:
        sb_u(&body, n);
        for (size_t k = 0; k < n; k++) {
            uint8_t prn = sprn(r, c);
            double d = val(r, 1e-4, 22);
            sb_u(&body, prn);
            sb_f(&body, d);
        }
        break;
    default: vtec(r, &body); break;
    }
    *nsats = kind == 7 ? 0 : n;
    int hk = chance(r, 1, 10) ? (int)below(r, 8) : kind;
    static const uint32_t eps[] = {86399, 131071, 131072, 604799, 1048575, 1048576, UINT32_MAX};
    uint32_t epoch = below(r, CLEAN ? 1000000 : 10) == 0 ? PICK(r, eps) : (uint32_t)below(r, 131072);
    bool tod = chance(r, 1, 2);
    uint8_t ui = bad(r, 10) ? (uint8_t)(16 + below(r, 240)) : (uint8_t)below(r, 16);
    bool mm = chance(r, 1, 2);
    bool has_rc = chance(r, 1, 2);
    bool rc = has_rc ? chance(r, 1, 2) : false;
    uint8_t iod = bad(r, 10) ? (uint8_t)(16 + below(r, 240)) : (uint8_t)below(r, 16);
    uint16_t provider = (uint16_t)rn(r);
    uint8_t sol = bad(r, 10) ? (uint8_t)(16 + below(r, 240)) : (uint8_t)below(r, 16);
    bool has_d = chance(r, 1, 2);
    bool d = has_d ? chance(r, 1, 2) : false;
    bool has_mw = chance(r, 1, 2);
    bool mw = has_mw ? chance(r, 1, 2) : false;
    CLEAN = false;
    reset(msg);
    sb_u(msg, igs ? 1 : 0);
    sb_u(msg, version);
    sb_u(msg, (uint64_t)hk);
    sb_i(msg, c);
    sb_u(msg, epoch);
    sb_b(msg, tod);
    sb_u(msg, ui);
    sb_b(msg, mm);
    sb_ob(msg, has_rc, rc);
    sb_u(msg, iod);
    sb_u(msg, provider);
    sb_u(msg, sol);
    sb_ob(msg, has_d, d);
    sb_ob(msg, has_mw, mw);
    sb_tok(msg, body.s);
    free(body.s);
}

static void s_decode_cases(rng_t *r, const buf_t *p, bool all_cuts)
{
    buf_t pl = {0};
    b_put(&pl, p->p, p->n);
    if (chance(r, 1, 4) && pl.n) flip_bit(r, &pl);
    size_t cuts[2];
    size_t nc;
    if (all_cuts)
        nc = 0;
    else if (chance(r, 1, 5) && pl.n) {
        cuts[0] = pl.n;
        cuts[1] = (size_t)below(r, pl.n);
        nc = 2;
    } else {
        cuts[0] = pl.n;
        nc = 1;
    }
    if (all_cuts) {
        for (size_t c = 0; c <= pl.n; c++) {
            cas_x("decode_ssr", pl.p, c);
            cas_x("decode_igs_ssr_header", pl.p, c);
        }
    } else
        for (size_t k = 0; k < nc; k++) {
            cas_x("decode_ssr", pl.p, cuts[k]);
            cas_x("decode_igs_ssr_header", pl.p, cuts[k]);
        }
    b_free(&pl);
}

static void msg_cases(rng_t *r, const sb_t *m, size_t n, int k)
{
    cas("encode_ssr_rtcm", m);
    cas("encode_ssr_igs", m);
    cas("encode_ssr_rtcm_split", m);
    cas("encode_ssr_igs_split", m);
    buf_t er = {0}, ei = {0};
    bool ok_r = appel_x("encode_ssr_rtcm", m, &er);
    bool ok_i = appel_x("encode_ssr_igs", m, &ei);
    sb_t si = {0};
    sb_tok(&si, m->s);
    uint64_t ni = below(r, 6);
    sb_u(&si, ni);
    for (uint64_t j = 0; j < ni; j++) sb_u(&si, below(r, (uint64_t)n + 3));
    cas("body_select", &si);
    reset(&si);
    sb_tok(&si, m->s);
    sb_u(&si, below(r, (uint64_t)n + 2));
    cas("body_info", &si);
    if (ok_r) s_decode_cases(r, &er, k % 50 == 0);
    if (ok_i) s_decode_cases(r, &ei, k % 50 == 0);
    free(si.s);
    b_free(&er);
    b_free(&ei);
}

static void g_ssr(void)
{
    rng_t r = {13};
    sb_t in = {0};
    for (uint32_t t = 1000; t <= 1300; t++) cas_u("rtcm_ssr_kind", t);
    cas_u("rtcm_ssr_kind", 0);
    cas_u("rtcm_ssr_kind", 4076);
    cas_u("rtcm_ssr_kind", 4095);
    cas_u("rtcm_ssr_kind", 65535);
    for (int c = -1; c < 7; c++)
        for (uint64_t k = 0; k < 8; k++) {
            reset(&in);
            sb_i(&in, c);
            sb_u(&in, k);
            cas("rtcm_ssr_msg", &in);
            cas("igs_ssr_subtype", &in);
        }
    for (uint32_t s = 0; s <= 255; s++) {
        cas_u("igs_ssr_kind", s);
        cas_u("update_interval_s", s);
        cas_u("ssr_ura_m", s);
    }
    for (int k = 0; k < 3000; k++) {
        double x;
        switch (k % 4) {
        case 0: x = f64_any(&r); break;
        case 1: {
            double a = gc_update_interval_s((uint8_t)below(&r, 16));
            x = a + f64_in(&r, 100.0);
            break;
        }
        case 2: x = gc_ssr_ura_m((uint8_t)below(&r, 64)); break;
        default: x = f64_in(&r, 6.0); break;
        }
        reset(&in);
        sb_f(&in, x);
        cas("update_interval_index", &in);
        cas("ssr_ura_index", &in);
    }
    for (uint64_t k = 0; k < 7; k++) {
        for (unsigned i = 0; i <= 41; i++) {
            reset(&in);
            sb_u(&in, k);
            sb_u(&in, i <= 40 ? i : 255);
            cas("rtcm_signal", &in);
            cas("igs_signal", &in);
        }
        for (int j = 0; j < 150; j++) {
            bool has;
            gc_signal s = {0};
            rsig(&r, (int)k, &has, &s);
            if (!has) s = (gc_signal){.band = 1, .attr = 'C'};
            reset(&in);
            sb_u(&in, k);
            sb_u(&in, s.band);
            sb_u(&in, s.attr);
            cas("rtcm_signal_indicator", &in);
            cas("igs_signal_indicator", &in);
        }
    }
    static const char *qzss[] = {"4de1515d03000000897401513ffe3f003d50000900010fffb26ba01086000040028280007ffff27ffe10eff3",
                                 "4df1515d0600000117f4f780000000000007fdaa0800000000000072", "4e21515d0600000112c698",
                                 "4e31515d0600000110000006000000f1"};
    buf_t raw = {0};
    for (int q = 0; q < 4; q++) {
        b_clear(&raw);
        for (size_t k = 0; qzss[q][k] && qzss[q][k + 1]; k += 2) {
            unsigned v;
            char h[3] = {qzss[q][k], qzss[q][k + 1], 0};
            if (sscanf(h, "%2x", &v) != 1) ERREUR = true;
            b_c(&raw, (uint8_t)v);
        }
        s_decode_cases(&r, &raw, true);
    }
    sb_t m = {0};
    for (int k = 0; k < 6000; k++) {
        size_t n;
        gen_msg(&r, k % 10 == 9, &m, &n);
        msg_cases(&r, &m, n, k);
    }
    static const uint16_t ts[] = {1057, 1058, 1059, 1060, 1061, 1062, 1063, 1066, 1240,
                                  1246, 1250, 1252, 1258, 1263, 1264, 1265, 1270, 1271};
    for (int k = 0; k < 3000; k++) {
        size_t n = (size_t)below(&r, 80);
        b_bytes(&raw, &r, n);
        if (raw.n >= 2) {
            uint16_t t = chance(&r, 1, 3) ? 4076 : PICK(&r, ts);
            raw.p[0] = (uint8_t)(t >> 4);
            raw.p[1] = (uint8_t)((raw.p[1] & 0x0F) | ((t & 0x0F) << 4));
        }
        s_decode_cases(&r, &raw, false);
    }
    b_free(&raw);
    free(m.s);
    free(in.s);
}

/* ======================================================================================== */
int gel_generer(FILE *f)
{
    OUT = f;
    NCAS = 0;
    ERREUR = false;
    g_bits();
    g_frame();
    g_framer();
    g_nmea();
    g_geo();
    g_time();
    g_sat();
    g_msm();
    g_station();
    g_classify();
    g_eph();
    g_crs();
    g_transfo();
    g_ssr();
    fprintf(stderr, "générateur du codec : %llu cas écrits%s\n", NCAS, ERREUR ? " (avec erreurs)" : "");
    return ERREUR ? 1 : 0;
}
