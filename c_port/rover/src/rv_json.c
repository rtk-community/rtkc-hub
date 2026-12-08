/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Valeur JSON à la manière de serde_json 1.0.154 (voir rv_json.h). La lecture suit
 * `Deserializer<StrRead>` (de.rs, read.rs) instruction par instruction : mêmes erreurs, mêmes
 * positions, même lecture des nombres (`f64_from_parts` sans `float_roundtrip`). */
#include "rover/rv_json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../engine/src/ge_json.h"

/* ---- Mémoire ---------------------------------------------------------------------------- */
void *rv_xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) {
        fputs("mémoire épuisée\n", stderr);
        abort();
    }
    return p;
}

void *rv_xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) {
        fputs("mémoire épuisée\n", stderr);
        abort();
    }
    return q;
}

char *rv_xstrndup(const char *p, size_t n)
{
    char *s = rv_xmalloc(n + 1);
    if (n) memcpy(s, p, n);
    s[n] = 0;
    return s;
}

char *rv_ds_take(ge_ds *d, size_t *len)
{
    if (d->oom) {
        fputs("mémoire épuisée\n", stderr);
        abort();
    }
    char *s = d->s ? d->s : rv_xstrndup("", 0);
    if (len) *len = d->len;
    d->s = nullptr;
    d->len = d->cap = 0;
    return s;
}

/* ---- Construction ----------------------------------------------------------------------- */
rj rj_null(void) { return (rj){.k = RJ_NULL}; }
rj rj_bool(bool b) { return (rj){.k = RJ_BOOL, .b = b}; }
rj rj_u64(uint64_t u) { return (rj){.k = RJ_U64, .u = u}; }
rj rj_i64(int64_t i)
{
    if (i >= 0) return rj_u64((uint64_t)i);
    return (rj){.k = RJ_I64, .i = i};
}
rj rj_f64(double f)
{
    if (!isfinite(f)) return rj_null();
    return (rj){.k = RJ_F64, .f = f};
}
rj rj_strn(const char *p, size_t n)
{
    rj v = {.k = RJ_STR};
    v.s.p = rv_xstrndup(p, n);
    v.s.n = n;
    return v;
}
rj rj_str(const char *s) { return rj_strn(s, strlen(s)); }
rj rj_arr(void) { return (rj){.k = RJ_ARR}; }
rj rj_obj(void) { return (rj){.k = RJ_OBJ}; }

void rj_push(rj *arr, rj v)
{
    if (arr->a.n == arr->a.cap) {
        arr->a.cap = arr->a.cap ? arr->a.cap * 2 : 4;
        arr->a.v = rv_xrealloc(arr->a.v, arr->a.cap * sizeof *arr->a.v);
    }
    arr->a.v[arr->a.n++] = v;
}

static int keycmp(const char *a, size_t an, const char *b, size_t bn)
{
    size_t m = an < bn ? an : bn;
    int c = m ? memcmp(a, b, m) : 0;
    if (c) return c;
    return an < bn ? -1 : an > bn ? 1 : 0;
}

/* Position de la clé (trouvée) ou d'insertion. */
static size_t find(const rj *o, const char *k, size_t kn, bool *found)
{
    size_t lo = 0, hi = o->o.n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = keycmp(o->o.kv[mid].k, o->o.kv[mid].kn, k, kn);
        if (c == 0) {
            *found = true;
            return mid;
        }
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    *found = false;
    return lo;
}

void rj_setn(rj *obj, const char *key, size_t kn, rj v)
{
    bool found;
    size_t at = find(obj, key, kn, &found);
    if (found) {
        rj_free(&obj->o.kv[at].v);
        obj->o.kv[at].v = v;
        return;
    }
    if (obj->o.n == obj->o.cap) {
        obj->o.cap = obj->o.cap ? obj->o.cap * 2 : 4;
        obj->o.kv = rv_xrealloc(obj->o.kv, obj->o.cap * sizeof *obj->o.kv);
    }
    memmove(obj->o.kv + at + 1, obj->o.kv + at, (obj->o.n - at) * sizeof *obj->o.kv);
    obj->o.kv[at] = (rj_kv){rv_xstrndup(key, kn), kn, v};
    obj->o.n++;
}

void rj_set(rj *obj, const char *key, rj v) { rj_setn(obj, key, strlen(key), v); }

bool rj_remove(rj *obj, const char *key, size_t kn)
{
    if (obj->k != RJ_OBJ) return false;
    bool found;
    size_t at = find(obj, key, kn, &found);
    if (!found) return false;
    free(obj->o.kv[at].k);
    rj_free(&obj->o.kv[at].v);
    memmove(obj->o.kv + at, obj->o.kv + at + 1, (obj->o.n - at - 1) * sizeof *obj->o.kv);
    obj->o.n--;
    return true;
}

rj rj_clone(const rj *v)
{
    switch (v->k) {
    case RJ_STR:
        return rj_strn(v->s.p, v->s.n);
    case RJ_ARR: {
        rj a = rj_arr();
        if (v->a.n) {
            a.a.v = rv_xmalloc(v->a.n * sizeof *a.a.v);
            a.a.cap = v->a.n;
            for (size_t i = 0; i < v->a.n; i++) a.a.v[i] = rj_clone(&v->a.v[i]);
            a.a.n = v->a.n;
        }
        return a;
    }
    case RJ_OBJ: {
        rj o = rj_obj();
        if (v->o.n) {
            o.o.kv = rv_xmalloc(v->o.n * sizeof *o.o.kv);
            o.o.cap = v->o.n;
            for (size_t i = 0; i < v->o.n; i++)
                o.o.kv[i] = (rj_kv){rv_xstrndup(v->o.kv[i].k, v->o.kv[i].kn), v->o.kv[i].kn, rj_clone(&v->o.kv[i].v)};
            o.o.n = v->o.n;
        }
        return o;
    }
    default:
        return *v;
    }
}

void rj_free(rj *v)
{
    if (!v) return;
    switch (v->k) {
    case RJ_STR:
        free(v->s.p);
        break;
    case RJ_ARR:
        for (size_t i = 0; i < v->a.n; i++) rj_free(&v->a.v[i]);
        free(v->a.v);
        break;
    case RJ_OBJ:
        for (size_t i = 0; i < v->o.n; i++) {
            free(v->o.kv[i].k);
            rj_free(&v->o.kv[i].v);
        }
        free(v->o.kv);
        break;
    default:
        break;
    }
    *v = rj_null();
}

/* ---- Lecture ------------------------------------------------------------------------------ */
static const rj NUL = {.k = RJ_NULL};

const rj *rj_getn(const rj *v, const char *key, size_t kn)
{
    if (!v || v->k != RJ_OBJ) return &NUL;
    bool found;
    size_t at = find(v, key, kn, &found);
    return found ? &v->o.kv[at].v : &NUL;
}

const rj *rj_get(const rj *v, const char *key) { return rj_getn(v, key, strlen(key)); }

bool rj_is_null(const rj *v) { return !v || v->k == RJ_NULL; }

bool rj_as_f64(const rj *v, double *out)
{
    switch (v->k) {
    case RJ_U64: *out = (double)v->u; return true;
    case RJ_I64: *out = (double)v->i; return true;
    case RJ_F64: *out = v->f; return true;
    default: return false;
    }
}

bool rj_as_u64(const rj *v, uint64_t *out)
{
    if (v->k != RJ_U64) return false;
    *out = v->u;
    return true;
}

bool rj_as_i64(const rj *v, int64_t *out)
{
    if (v->k == RJ_U64 && v->u <= (uint64_t)INT64_MAX) {
        *out = (int64_t)v->u;
        return true;
    }
    if (v->k == RJ_I64) {
        *out = v->i;
        return true;
    }
    return false;
}

bool rj_as_bool(const rj *v, bool *out)
{
    if (v->k != RJ_BOOL) return false;
    *out = v->b;
    return true;
}

bool rj_as_str(const rj *v, const char **p, size_t *n)
{
    if (v->k != RJ_STR) return false;
    *p = v->s.p;
    *n = v->s.n;
    return true;
}

bool rj_eq(const rj *a, const rj *b)
{
    if (a->k != b->k) return false;
    switch (a->k) {
    case RJ_NULL: return true;
    case RJ_BOOL: return a->b == b->b;
    case RJ_U64: return a->u == b->u;
    case RJ_I64: return a->i == b->i;
    case RJ_F64: return a->f == b->f;
    case RJ_STR: return a->s.n == b->s.n && memcmp(a->s.p, b->s.p, a->s.n) == 0;
    case RJ_ARR:
        if (a->a.n != b->a.n) return false;
        for (size_t i = 0; i < a->a.n; i++)
            if (!rj_eq(&a->a.v[i], &b->a.v[i])) return false;
        return true;
    case RJ_OBJ:
        if (a->o.n != b->o.n) return false;
        for (size_t i = 0; i < a->o.n; i++)
            if (keycmp(a->o.kv[i].k, a->o.kv[i].kn, b->o.kv[i].k, b->o.kv[i].kn) || !rj_eq(&a->o.kv[i].v, &b->o.kv[i].v))
                return false;
        return true;
    }
    return false;
}

/* ---- Écriture ----------------------------------------------------------------------------- */
void rj_write_str(ge_ds *d, const char *p, size_t n) { ge_json_str(d, p, n); }

void rj_write_f64(ge_ds *d, double f) { ge_json_f64(d, f); }

void rj_write(ge_ds *d, const rj *v)
{
    switch (v->k) {
    case RJ_NULL: ge_ds_cat(d, "null"); break;
    case RJ_BOOL: ge_ds_cat(d, v->b ? "true" : "false"); break;
    case RJ_U64: ge_ds_uint(d, v->u, 0, false); break;
    case RJ_I64: ge_ds_int(d, v->i, 0, false); break;
    case RJ_F64: ge_json_f64(d, v->f); break;
    case RJ_STR: ge_json_str(d, v->s.p, v->s.n); break;
    case RJ_ARR:
        ge_ds_ch(d, '[');
        for (size_t i = 0; i < v->a.n; i++) {
            if (i) ge_ds_ch(d, ',');
            rj_write(d, &v->a.v[i]);
        }
        ge_ds_ch(d, ']');
        break;
    case RJ_OBJ:
        ge_ds_ch(d, '{');
        for (size_t i = 0; i < v->o.n; i++) {
            if (i) ge_ds_ch(d, ',');
            ge_json_str(d, v->o.kv[i].k, v->o.kv[i].kn);
            ge_ds_ch(d, ':');
            rj_write(d, &v->o.kv[i].v);
        }
        ge_ds_ch(d, '}');
        break;
    }
}

static void indent(ge_ds *d, size_t lvl)
{
    for (size_t i = 0; i < lvl; i++) ge_ds_cat(d, "  ");
}

static void write_pretty(ge_ds *d, const rj *v, size_t lvl)
{
    switch (v->k) {
    case RJ_ARR:
        if (v->a.n == 0) {
            ge_ds_cat(d, "[]");
            break;
        }
        ge_ds_ch(d, '[');
        for (size_t i = 0; i < v->a.n; i++) {
            ge_ds_cat(d, i ? ",\n" : "\n");
            indent(d, lvl + 1);
            write_pretty(d, &v->a.v[i], lvl + 1);
        }
        ge_ds_ch(d, '\n');
        indent(d, lvl);
        ge_ds_ch(d, ']');
        break;
    case RJ_OBJ:
        if (v->o.n == 0) {
            ge_ds_cat(d, "{}");
            break;
        }
        ge_ds_ch(d, '{');
        for (size_t i = 0; i < v->o.n; i++) {
            ge_ds_cat(d, i ? ",\n" : "\n");
            indent(d, lvl + 1);
            ge_json_str(d, v->o.kv[i].k, v->o.kv[i].kn);
            ge_ds_cat(d, ": ");
            write_pretty(d, &v->o.kv[i].v, lvl + 1);
        }
        ge_ds_ch(d, '\n');
        indent(d, lvl);
        ge_ds_ch(d, '}');
        break;
    default: rj_write(d, v); break;
    }
}

void rj_write_pretty(ge_ds *d, const rj *v) { write_pretty(d, v, 0); }

char *rj_to_string(const rj *v, size_t *len)
{
    ge_ds d = {0};
    rj_write(&d, v);
    return rv_ds_take(&d, len);
}

/* ---- Lecture du texte (de.rs, read.rs) ----------------------------------------------------- */
typedef enum {
    E_EOF_LIST,
    E_EOF_OBJECT,
    E_EOF_STRING,
    E_EOF_VALUE,
    E_COLON,
    E_LIST_COMMA,
    E_OBJECT_COMMA,
    E_IDENT,
    E_VALUE,
    E_ESCAPE,
    E_NUMBER,
    E_RANGE,
    E_CONTROL,
    E_KEY_STRING,
    E_LONE_SURROGATE,
    E_TRAILING_COMMA,
    E_TRAILING_CHARS,
    E_END_HEX,
    E_RECURSION,
} ecode;

static const char *const EMSG[] = {
    "EOF while parsing a list",
    "EOF while parsing an object",
    "EOF while parsing a string",
    "EOF while parsing a value",
    "expected `:`",
    "expected `,` or `]`",
    "expected `,` or `}`",
    "expected ident",
    "expected value",
    "invalid escape",
    "invalid number",
    "number out of range",
    "control character (\\u0000-\\u001F) found while parsing a string",
    "key must be a string",
    "lone leading surrogate in hex escape",
    "trailing comma",
    "trailing characters",
    "unexpected end of hex escape",
    "recursion limit exceeded",
};

typedef struct {
    const uint8_t *p;
    size_t n, i;
    int depth; /* remaining_depth */
    bool failed;
    ecode code;
    size_t line, col;
    ge_ds scratch;
} jp;

static void pos_of(const jp *j, size_t i, size_t *line, size_t *col)
{
    size_t sol = 0, l = 1;
    for (size_t k = 0; k < i; k++)
        if (j->p[k] == '\n') {
            sol = k + 1;
            l++;
        }
    *line = l;
    *col = i - sol;
}

/* `error` : position courante. */
static bool err(jp *j, ecode c)
{
    j->failed = true;
    j->code = c;
    pos_of(j, j->i, &j->line, &j->col);
    return false;
}

/* `peek_error` : position du caractère suivant. */
static bool perr(jp *j, ecode c)
{
    j->failed = true;
    j->code = c;
    pos_of(j, j->i + 1 < j->n ? j->i + 1 : j->n, &j->line, &j->col);
    return false;
}

static int peek(const jp *j) { return j->i < j->n ? j->p[j->i] : -1; }
static int peek0(const jp *j) { return j->i < j->n ? j->p[j->i] : 0; }

static int ws(jp *j)
{
    while (j->i < j->n) {
        uint8_t c = j->p[j->i];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r')
            j->i++;
        else
            return c;
    }
    return -1;
}

static bool ident(jp *j, const char *rest)
{
    for (const char *q = rest; *q; q++) {
        if (j->i >= j->n) return err(j, E_EOF_VALUE);
        if (j->p[j->i++] != (uint8_t)*q) return err(j, E_IDENT);
    }
    return true;
}

/* ---- Nombres ---- */
static bool ovf_u64(uint64_t a, uint64_t b) { return a >= UINT64_MAX / 10 && (a > UINT64_MAX / 10 || b > UINT64_MAX % 10); }
static bool ovf_i32(int32_t a, int32_t b) { return a >= INT32_MAX / 10 && (a > INT32_MAX / 10 || b > INT32_MAX % 10); }

static double pow10_at(int e)
{
    char b[16];
    snprintf(b, sizeof b, "1e%d", e);
    return strtod(b, nullptr);
}

static bool f64_parts(jp *j, bool positive, uint64_t sig, int32_t exponent, double *out)
{
    double f = (double)sig;
    for (;;) {
        uint64_t a = exponent < 0 ? (uint64_t)(-(int64_t)exponent) : (uint64_t)exponent;
        if (a <= 308) {
            double pw = pow10_at((int)a);
            if (exponent >= 0) {
                f *= pw;
                if (isinf(f)) return err(j, E_RANGE);
            } else {
                f /= pw;
            }
            break;
        }
        if (f == 0.0) break;
        if (exponent >= 0) return err(j, E_RANGE);
        f /= 1e308;
        exponent += 308;
    }
    *out = positive ? f : -f;
    return true;
}

static int32_t sat_add32(int32_t a, int64_t b)
{
    int64_t r = (int64_t)a + b;
    return r > INT32_MAX ? INT32_MAX : r < INT32_MIN ? INT32_MIN : (int32_t)r;
}

static bool exponent_overflow(jp *j, bool positive, bool zero_sig, bool pos_exp, double *out)
{
    if (!zero_sig && pos_exp) return err(j, E_RANGE);
    while (peek0(j) >= '0' && peek0(j) <= '9') j->i++;
    *out = positive ? 0.0 : -0.0;
    return true;
}

static bool parse_exponent(jp *j, bool positive, uint64_t sig, int32_t starting, double *out)
{
    j->i++;
    bool pos_exp = true;
    int c = peek0(j);
    if (c == '+')
        j->i++;
    else if (c == '-') {
        j->i++;
        pos_exp = false;
    }
    if (j->i >= j->n) return err(j, E_EOF_VALUE);
    c = j->p[j->i++];
    if (c < '0' || c > '9') return err(j, E_NUMBER);
    int32_t e = c - '0';
    while ((c = peek0(j)) >= '0' && c <= '9') {
        j->i++;
        int32_t dg = c - '0';
        if (ovf_i32(e, dg)) return exponent_overflow(j, positive, sig == 0, pos_exp, out);
        e = e * 10 + dg;
    }
    int32_t fin = pos_exp ? sat_add32(starting, e) : sat_add32(starting, -(int64_t)e);
    return f64_parts(j, positive, sig, fin, out);
}

static bool decimal_overflow(jp *j, bool positive, uint64_t sig, int32_t exponent, double *out)
{
    while (peek0(j) >= '0' && peek0(j) <= '9') j->i++;
    int c = peek0(j);
    if (c == 'e' || c == 'E') return parse_exponent(j, positive, sig, exponent, out);
    return f64_parts(j, positive, sig, exponent, out);
}

static bool parse_decimal(jp *j, bool positive, uint64_t sig, int32_t before, double *out)
{
    j->i++;
    int32_t after = 0;
    int c;
    while ((c = peek0(j)) >= '0' && c <= '9') {
        uint64_t dg = (uint64_t)(c - '0');
        if (ovf_u64(sig, dg)) return decimal_overflow(j, positive, sig, (int32_t)((uint32_t)before + (uint32_t)after), out);
        j->i++;
        sig = sig * 10 + dg;
        after--;
    }
    if (after == 0) {
        if (peek(j) >= 0) return perr(j, E_NUMBER);
        return perr(j, E_EOF_VALUE);
    }
    int32_t e = (int32_t)((uint32_t)before + (uint32_t)after);
    c = peek0(j);
    if (c == 'e' || c == 'E') return parse_exponent(j, positive, sig, e, out);
    return f64_parts(j, positive, sig, e, out);
}

static bool parse_long_integer(jp *j, bool positive, uint64_t sig, double *out)
{
    int32_t e = 0;
    for (;;) {
        int c = peek0(j);
        if (c >= '0' && c <= '9') {
            j->i++;
            e = (int32_t)((uint32_t)e + 1u);
        } else if (c == '.')
            return parse_decimal(j, positive, sig, e, out);
        else if (c == 'e' || c == 'E')
            return parse_exponent(j, positive, sig, e, out);
        else
            return f64_parts(j, positive, sig, e, out);
    }
}

static bool parse_number(jp *j, bool positive, uint64_t sig, rj *out)
{
    int c = peek0(j);
    double f;
    if (c == '.') {
        if (!parse_decimal(j, positive, sig, 0, &f)) return false;
        *out = (rj){.k = RJ_F64, .f = f};
        return true;
    }
    if (c == 'e' || c == 'E') {
        if (!parse_exponent(j, positive, sig, 0, &f)) return false;
        *out = (rj){.k = RJ_F64, .f = f};
        return true;
    }
    if (positive) {
        *out = rj_u64(sig);
        return true;
    }
    int64_t neg = (int64_t)(0 - sig);
    if (neg >= 0)
        *out = (rj){.k = RJ_F64, .f = -(double)sig};
    else
        *out = (rj){.k = RJ_I64, .i = neg};
    return true;
}

static bool parse_integer(jp *j, bool positive, rj *out)
{
    if (j->i >= j->n) return err(j, E_EOF_VALUE);
    int c = j->p[j->i++];
    if (c == '0') {
        int d = peek0(j);
        if (d >= '0' && d <= '9') return perr(j, E_NUMBER);
        return parse_number(j, positive, 0, out);
    }
    if (c < '1' || c > '9') return err(j, E_NUMBER);
    uint64_t sig = (uint64_t)(c - '0');
    for (;;) {
        int d = peek0(j);
        if (d >= '0' && d <= '9') {
            uint64_t dg = (uint64_t)(d - '0');
            if (ovf_u64(sig, dg)) {
                double f;
                if (!parse_long_integer(j, positive, sig, &f)) return false;
                *out = (rj){.k = RJ_F64, .f = f};
                return true;
            }
            j->i++;
            sig = sig * 10 + dg;
        } else
            return parse_number(j, positive, sig, out);
    }
}

/* ---- Chaînes ---- */
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool hex4(jp *j, uint16_t *out)
{
    if (j->n - j->i < 4) {
        j->i = j->n;
        return err(j, E_EOF_STRING);
    }
    int v = 0;
    bool ok = true;
    for (int k = 0; k < 4; k++) {
        int h = hexval(j->p[j->i + (size_t)k]);
        if (h < 0) ok = false;
        v = v * 16 + (h < 0 ? 0 : h);
    }
    j->i += 4;
    if (!ok) return err(j, E_ESCAPE);
    *out = (uint16_t)v;
    return true;
}

static void push_cp(ge_ds *s, uint32_t n)
{
    char b[4];
    size_t k;
    if (n < 0x80) {
        b[0] = (char)n;
        k = 1;
    } else if (n < 0x800) {
        b[0] = (char)(0xC0 | (n >> 6));
        b[1] = (char)(0x80 | (n & 0x3F));
        k = 2;
    } else if (n < 0x10000) {
        b[0] = (char)(0xE0 | (n >> 12));
        b[1] = (char)(0x80 | ((n >> 6) & 0x3F));
        b[2] = (char)(0x80 | (n & 0x3F));
        k = 3;
    } else {
        b[0] = (char)(0xF0 | (n >> 18));
        b[1] = (char)(0x80 | ((n >> 12) & 0x3F));
        b[2] = (char)(0x80 | ((n >> 6) & 0x3F));
        b[3] = (char)(0x80 | (n & 0x3F));
        k = 4;
    }
    ge_ds_catn(s, b, k);
}

static bool next_or_eof(jp *j, uint8_t *c)
{
    if (j->i >= j->n) return err(j, E_EOF_STRING);
    *c = j->p[j->i++];
    return true;
}

static bool parse_escape(jp *j, ge_ds *s);

static bool unicode_escape(jp *j, ge_ds *s)
{
    uint16_t n;
    if (!hex4(j, &n)) return false;
    if (n >= 0xDC00 && n <= 0xDFFF) return err(j, E_LONE_SURROGATE);
    for (;;) {
        if (n < 0xD800 || n > 0xDBFF) {
            push_cp(s, n);
            return true;
        }
        uint16_t n1 = n;
        if (j->i >= j->n) return err(j, E_EOF_STRING);
        if (j->p[j->i] == '\\')
            j->i++;
        else {
            j->i++;
            return err(j, E_END_HEX);
        }
        if (j->i >= j->n) return err(j, E_EOF_STRING);
        if (j->p[j->i] == 'u')
            j->i++;
        else {
            j->i++;
            return err(j, E_END_HEX);
        }
        uint16_t n2;
        if (!hex4(j, &n2)) return false;
        if (n2 < 0xDC00 || n2 > 0xDFFF) return err(j, E_LONE_SURROGATE);
        push_cp(s, ((((uint32_t)n1 - 0xD800) << 10) | ((uint32_t)n2 - 0xDC00)) + 0x10000);
        return true;
    }
}

static bool parse_escape(jp *j, ge_ds *s)
{
    uint8_t c = 0;
    if (!next_or_eof(j, &c)) return false;
    switch (c) {
    case '"': ge_ds_ch(s, '"'); break;
    case '\\': ge_ds_ch(s, '\\'); break;
    case '/': ge_ds_ch(s, '/'); break;
    case 'b': ge_ds_ch(s, '\b'); break;
    case 'f': ge_ds_ch(s, '\f'); break;
    case 'n': ge_ds_ch(s, '\n'); break;
    case 'r': ge_ds_ch(s, '\r'); break;
    case 't': ge_ds_ch(s, '\t'); break;
    case 'u': return unicode_escape(j, s);
    default: return err(j, E_ESCAPE);
    }
    return true;
}

/* Après le `"` d'ouverture. */
static bool parse_str(jp *j, rj *out)
{
    ge_ds s = {0};
    size_t start = j->i;
    for (;;) {
        while (j->i < j->n && j->p[j->i] != '"' && j->p[j->i] != '\\' && j->p[j->i] >= 0x20) j->i++;
        if (j->i == j->n) {
            ge_ds_free(&s);
            return err(j, E_EOF_STRING);
        }
        uint8_t c = j->p[j->i];
        if (c == '"') {
            ge_ds_catn(&s, (const char *)j->p + start, j->i - start);
            j->i++;
            size_t n;
            char *p = rv_ds_take(&s, &n);
            *out = (rj){.k = RJ_STR};
            out->s.p = p;
            out->s.n = n;
            return true;
        }
        if (c == '\\') {
            ge_ds_catn(&s, (const char *)j->p + start, j->i - start);
            j->i++;
            if (!parse_escape(j, &s)) {
                ge_ds_free(&s);
                return false;
            }
            start = j->i;
            continue;
        }
        j->i++;
        ge_ds_free(&s);
        return err(j, E_CONTROL);
    }
}

/* ---- Valeurs ---- */
static bool value(jp *j, rj *out);

static bool end_seq(jp *j)
{
    int c = ws(j);
    if (c == ']') {
        j->i++;
        return true;
    }
    if (c == ',') {
        j->i++;
        if (ws(j) == ']') return perr(j, E_TRAILING_COMMA);
        return perr(j, E_TRAILING_CHARS);
    }
    if (c >= 0) return perr(j, E_TRAILING_CHARS);
    return perr(j, E_EOF_LIST);
}

static bool end_map(jp *j)
{
    int c = ws(j);
    if (c == '}') {
        j->i++;
        return true;
    }
    if (c == ',') return perr(j, E_TRAILING_COMMA);
    if (c >= 0) return perr(j, E_TRAILING_CHARS);
    return perr(j, E_EOF_OBJECT);
}

static bool seq(jp *j, rj *out)
{
    *out = rj_arr();
    bool first = true;
    for (;;) {
        int c = ws(j);
        if (c < 0) return perr(j, E_EOF_LIST);
        if (c == ']') return true;
        if (first)
            first = false;
        else if (c == ',') {
            j->i++;
            int d = ws(j);
            if (d == ']') return perr(j, E_TRAILING_COMMA);
            if (d < 0) return perr(j, E_EOF_VALUE);
        } else
            return perr(j, E_LIST_COMMA);
        rj v;
        if (!value(j, &v)) {
            rj_free(&v);
            return false;
        }
        rj_push(out, v);
    }
}

static bool map(jp *j, rj *out)
{
    *out = rj_obj();
    bool first = true;
    for (;;) {
        int c = ws(j);
        if (c < 0) return perr(j, E_EOF_OBJECT);
        if (c == '}') return true;
        if (first) {
            first = false;
            if (c != '"') return perr(j, E_KEY_STRING);
        } else if (c == ',') {
            j->i++;
            int d = ws(j);
            if (d == '}') return perr(j, E_TRAILING_COMMA);
            if (d < 0) return perr(j, E_EOF_VALUE);
            if (d != '"') return perr(j, E_KEY_STRING);
        } else
            return perr(j, E_OBJECT_COMMA);
        j->i++; /* " */
        rj key;
        if (!parse_str(j, &key)) return false;
        int d = ws(j);
        if (d != ':') {
            rj_free(&key);
            return perr(j, d < 0 ? E_EOF_OBJECT : E_COLON);
        }
        j->i++;
        rj v;
        if (!value(j, &v)) {
            rj_free(&v);
            rj_free(&key);
            return false;
        }
        rj_setn(out, key.s.p, key.s.n, v);
        rj_free(&key);
    }
}

static bool value(jp *j, rj *out)
{
    *out = rj_null();
    int c = ws(j);
    if (c < 0) return perr(j, E_EOF_VALUE);
    switch (c) {
    case 'n':
        j->i++;
        return ident(j, "ull");
    case 't':
        j->i++;
        if (!ident(j, "rue")) return false;
        *out = rj_bool(true);
        return true;
    case 'f':
        j->i++;
        if (!ident(j, "alse")) return false;
        *out = rj_bool(false);
        return true;
    case '-':
        j->i++;
        return parse_integer(j, false, out);
    case '"':
        j->i++;
        return parse_str(j, out);
    case '[':
    case '{': {
        if (--j->depth == 0) return perr(j, E_RECURSION);
        j->i++;
        bool ok = c == '[' ? seq(j, out) : map(j, out);
        j->depth++;
        if (!ok) return false;
        return c == '[' ? end_seq(j) : end_map(j);
    }
    default:
        if (c >= '0' && c <= '9') return parse_integer(j, true, out);
        return perr(j, E_VALUE);
    }
}

bool rj_parse(const char *p, size_t n, rj *out, ge_ds *e)
{
    jp j = {.p = (const uint8_t *)p, .n = n, .depth = 128};
    rj v;
    bool ok = value(&j, &v);
    if (ok && ws(&j) >= 0) ok = perr(&j, E_TRAILING_CHARS);
    if (!ok) {
        rj_free(&v);
        *out = rj_null();
        if (e) {
            ge_ds_cat(e, EMSG[j.code]);
            ge_ds_cat(e, " at line ");
            ge_ds_uint(e, j.line, 0, false);
            ge_ds_cat(e, " column ");
            ge_ds_uint(e, j.col, 0, false);
        }
        return false;
    }
    *out = v;
    return true;
}

/* ---- Désérialisation typée ------------------------------------------------------------------ */
/* `{:?}` d'une chaîne (str::escape_debug) : guillemets, \t \r \n \\ \" \0, \u{…} pour les
 * contrôles ; les autres caractères tels quels (voir l'écart du README pour les caractères
 * Unicode non imprimables, que Rust écrit en \u{…}). */
static void debug_str(ge_ds *d, const char *p, size_t n)
{
    ge_ds_ch(d, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        switch (c) {
        case '\t': ge_ds_cat(d, "\\t"); break;
        case '\r': ge_ds_cat(d, "\\r"); break;
        case '\n': ge_ds_cat(d, "\\n"); break;
        case '\\': ge_ds_cat(d, "\\\\"); break;
        case '"': ge_ds_cat(d, "\\\""); break;
        case 0: ge_ds_cat(d, "\\0"); break;
        default:
            if (c < 0x20 || c == 0x7f) {
                char b[16];
                snprintf(b, sizeof b, "\\u{%x}", c);
                ge_ds_cat(d, b);
            } else
                ge_ds_ch(d, (char)c);
        }
    }
    ge_ds_ch(d, '"');
}

void rj_unexpected(ge_ds *d, const rj *v)
{
    switch (v->k) {
    case RJ_NULL: ge_ds_cat(d, "null"); break;
    case RJ_BOOL: ge_ds_cat(d, v->b ? "boolean `true`" : "boolean `false`"); break;
    case RJ_U64:
        ge_ds_cat(d, "integer `");
        ge_ds_uint(d, v->u, 0, false);
        ge_ds_ch(d, '`');
        break;
    case RJ_I64:
        ge_ds_cat(d, "integer `");
        ge_ds_int(d, v->i, 0, false);
        ge_ds_ch(d, '`');
        break;
    case RJ_F64:
        ge_ds_cat(d, "floating point `");
        ge_json_f64(d, v->f);
        ge_ds_ch(d, '`');
        break;
    case RJ_STR:
        ge_ds_cat(d, "string ");
        debug_str(d, v->s.p, v->s.n);
        break;
    case RJ_ARR: ge_ds_cat(d, "sequence"); break;
    case RJ_OBJ: ge_ds_cat(d, "map"); break;
    }
}

static bool invalid_type(const rj *v, const char *exp, ge_ds *e)
{
    ge_ds_cat(e, "invalid type: ");
    rj_unexpected(e, v);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, exp);
    return false;
}

bool rj_de_f64(const rj *v, double *out, ge_ds *e)
{
    if (rj_as_f64(v, out)) return true;
    return invalid_type(v, "f64", e);
}

bool rj_de_uint(const rj *v, uint64_t max, const char *ty, uint64_t *out, ge_ds *e)
{
    if (v->k == RJ_U64) {
        if (v->u <= max) {
            *out = v->u;
            return true;
        }
    } else if (v->k != RJ_I64)
        return invalid_type(v, ty, e);
    ge_ds_cat(e, "invalid value: ");
    rj_unexpected(e, v);
    ge_ds_cat(e, ", expected ");
    ge_ds_cat(e, ty);
    return false;
}

bool rj_de_bool(const rj *v, bool *out, ge_ds *e)
{
    if (rj_as_bool(v, out)) return true;
    return invalid_type(v, "a boolean", e);
}

bool rj_de_str(const rj *v, const char **p, size_t *n, ge_ds *e)
{
    if (rj_as_str(v, p, n)) return true;
    return invalid_type(v, "a string", e);
}
