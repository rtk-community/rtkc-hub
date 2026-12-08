/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Lecture TOML à la manière de toml_edit 0.22.27 (voir rv_toml.h) : transcription de
 * parser/{document,trivia,key,table,value,strings,numbers,datetime,array,inline_table,state}.rs.
 * Chaque règle rend OK, BT (retour en arrière de winnow) ou CUT (erreur définitive). */
#include "rover/rv_toml.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnss_codec/gc_rs.h"
#include "rover/rv_json.h"

enum { OK = 0, BT = -1, CUT = -2 };
#define LIMIT 80

typedef struct {
    const uint8_t *p;
    size_t n, i;
    int depth;
    const char *why; /* message de la dernière erreur */
    size_t at;
} tp;

static int fail(tp *t, int kind, const char *why)
{
    if (kind == CUT || !t->why) {
        t->why = why;
        t->at = t->i;
    }
    return kind;
}

static int peek(const tp *t) { return t->i < t->n ? t->p[t->i] : -1; }
static int peek_at(const tp *t, size_t k) { return t->i + k < t->n ? t->p[t->i + k] : -1; }

/* ---- Valeurs et tables : mémoire ---------------------------------------------------------- */
static void tv_free(tv *v);

static void tt_free(tt *t)
{
    if (!t) return;
    for (size_t i = 0; i < t->n; i++) {
        free(t->kv[i].k);
        tv_free(&t->kv[i].v);
    }
    free(t->kv);
    free(t);
}

static void tv_free(tv *v)
{
    free(v->s);
    for (size_t i = 0; i < v->n_items; i++) tv_free(&v->items[i]);
    free(v->items);
    tt_free(v->t);
    memset(v, 0, sizeof *v);
}

static tt *tt_new(void)
{
    tt *t = rv_xmalloc(sizeof *t);
    memset(t, 0, sizeof *t);
    return t;
}

static void push_item(tv *arr, tv v)
{
    if (arr->n_items == arr->cap_items) {
        arr->cap_items = arr->cap_items ? arr->cap_items * 2 : 4;
        arr->items = rv_xrealloc(arr->items, arr->cap_items * sizeof *arr->items);
    }
    arr->items[arr->n_items++] = v;
}

static tkv *tt_find(tt *t, const char *k, size_t kn)
{
    for (size_t i = 0; i < t->n; i++)
        if (t->kv[i].kn == kn && memcmp(t->kv[i].k, k, kn) == 0) return &t->kv[i];
    return nullptr;
}

static tkv *tt_insert(tt *t, const char *k, size_t kn, tspan ks, tv v)
{
    if (t->n == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 8;
        t->kv = rv_xrealloc(t->kv, t->cap * sizeof *t->kv);
    }
    t->kv[t->n] = (tkv){rv_xstrndup(k, kn), kn, ks, v};
    return &t->kv[t->n++];
}

/* `shift_remove` : rend la valeur (la clé est libérée). */
static bool tt_remove(tt *t, const char *k, size_t kn, tv *out)
{
    for (size_t i = 0; i < t->n; i++)
        if (t->kv[i].kn == kn && memcmp(t->kv[i].k, k, kn) == 0) {
            *out = t->kv[i].v;
            free(t->kv[i].k);
            memmove(t->kv + i, t->kv + i + 1, (t->n - i - 1) * sizeof *t->kv);
            t->n--;
            return true;
        }
    return false;
}

/* ---- Trivia ------------------------------------------------------------------------------ */
static void ws(tp *t)
{
    while (t->i < t->n && (t->p[t->i] == ' ' || t->p[t->i] == '\t')) t->i++;
}

static bool non_eol(uint8_t c) { return c == 0x09 || (c >= 0x20 && c <= 0x7E) || c >= 0x80; }

static int newline(tp *t)
{
    int c = peek(t);
    if (c == '\n') {
        t->i++;
        return OK;
    }
    if (c == '\r' && peek_at(t, 1) == '\n') {
        t->i += 2;
        return OK;
    }
    return fail(t, BT, "fin de ligne attendue");
}

static void comment(tp *t)
{
    t->i++; /* # */
    while (t->i < t->n && non_eol(t->p[t->i])) t->i++;
}

static int line_ending(tp *t)
{
    if (t->i >= t->n) return OK;
    return newline(t);
}

static int line_trailing(tp *t)
{
    ws(t);
    if (peek(t) == '#') comment(t);
    if (line_ending(t) != OK) return fail(t, CUT, "fin de ligne ou commentaire attendus");
    return OK;
}

/* ws_comment_newline */
static void ws_comment_newline(tp *t)
{
    for (;;) {
        size_t start = t->i;
        ws(t);
        int c = peek(t);
        if (c == '#') {
            comment(t);
            if (newline(t) != OK) {
                t->i = start; /* (comment, newline) a échoué : sortie de la boucle au point courant */
                ws(t);
                comment(t);
                return;
            }
        } else if (c == '\n' || c == '\r') {
            if (newline(t) != OK) return;
        } else
            return;
        if (t->i == start) return;
    }
}

/* ---- Chaînes ------------------------------------------------------------------------------- */
static bool basic_unescaped(uint8_t c) { return c == ' ' || c == '\t' || c == 0x21 || (c >= 0x23 && c <= 0x5B) || (c >= 0x5D && c <= 0x7E) || c >= 0x80; }
static bool literal_char(uint8_t c) { return c == 0x09 || (c >= 0x20 && c <= 0x26) || (c >= 0x28 && c <= 0x7E) || c >= 0x80; }
static bool hexdig(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

static void push_cp(ge_ds *d, uint32_t cp)
{
    uint8_t b[4];
    size_t k = gc_utf8_encode(cp, b);
    ge_ds_catn(d, (const char *)b, k);
}

/* Après « \ » : séquence d'échappement. */
static int escape_seq(tp *t, ge_ds *out)
{
    if (t->i >= t->n) return fail(t, BT, "échappement incomplet");
    uint8_t c = t->p[t->i++];
    switch (c) {
    case 'b': ge_ds_ch(out, '\b'); return OK;
    case 'f': ge_ds_ch(out, '\f'); return OK;
    case 'n': ge_ds_ch(out, '\n'); return OK;
    case 'r': ge_ds_ch(out, '\r'); return OK;
    case 't': ge_ds_ch(out, '\t'); return OK;
    case '\\': ge_ds_ch(out, '\\'); return OK;
    case '"': ge_ds_ch(out, '"'); return OK;
    case 'u':
    case 'U': {
        size_t want = c == 'u' ? 4 : 8, k = 0;
        uint32_t v = 0;
        while (k < want && hexdig(peek(t))) {
            int h = peek(t);
            v = v * 16 + (uint32_t)(h <= '9' ? h - '0' : (h | 32) - 'a' + 10);
            t->i++;
            k++;
        }
        if (k != want) return fail(t, CUT, "échappement unicode incomplet");
        if (v > 0x10FFFF || (v >= 0xD800 && v <= 0xDFFF)) return fail(t, CUT, "point de code hors limites");
        push_cp(out, v);
        return OK;
    }
    default:
        return fail(t, CUT, "séquence d'échappement invalide");
    }
}

static int basic_string(tp *t, ge_ds *out)
{
    if (peek(t) != '"') return fail(t, BT, "chaîne attendue");
    t->i++;
    for (;;) {
        size_t s = t->i;
        while (t->i < t->n && basic_unescaped(t->p[t->i])) t->i++;
        ge_ds_catn(out, (const char *)t->p + s, t->i - s);
        if (t->i > s) continue;
        if (peek(t) == '\\') {
            size_t save = t->i;
            t->i++;
            int r = escape_seq(t, out);
            if (r == CUT) return r;
            if (r == BT) {
                t->i = save;
                break;
            }
            continue;
        }
        break;
    }
    if (peek(t) != '"') return fail(t, CUT, "chaîne non terminée");
    t->i++;
    return OK;
}

static int literal_string(tp *t, ge_ds *out)
{
    if (peek(t) != '\'') return fail(t, BT, "chaîne attendue");
    t->i++;
    size_t s = t->i;
    while (t->i < t->n && literal_char(t->p[t->i])) t->i++;
    ge_ds_catn(out, (const char *)t->p + s, t->i - s);
    if (peek(t) != '\'') return fail(t, CUT, "chaîne littérale non terminée");
    t->i++;
    return OK;
}

/* mlb_content : vrai si quelque chose a été lu (OK), BT sinon, CUT en erreur. */
static int mlb_content(tp *t, ge_ds *out)
{
    size_t s = t->i;
    while (t->i < t->n && basic_unescaped(t->p[t->i])) t->i++;
    if (t->i > s) {
        ge_ds_catn(out, (const char *)t->p + s, t->i - s);
        return OK;
    }
    if (peek(t) == '\\') {
        /* mlb_escaped_nl : repeat(1.., ('\\', ws, ws_newlines)) */
        size_t k = 0;
        for (;;) {
            size_t save = t->i;
            if (peek(t) != '\\') break;
            t->i++;
            ws(t);
            if (newline(t) != OK) {
                t->i = save;
                break;
            }
            for (;;) {
                size_t s2 = t->i;
                if (newline(t) == OK) continue;
                ws(t);
                if (t->i == s2) break;
            }
            k++;
        }
        t->why = nullptr;
        if (k) return OK;
        size_t save = t->i;
        t->i++;
        int r = escape_seq(t, out);
        if (r == BT) t->i = save;
        return r;
    }
    if (newline(t) == OK) {
        ge_ds_ch(out, '\n');
        return OK;
    }
    t->why = nullptr;
    return BT;
}

/* mlb_quotes(term) : « "" » ou « " » suivis de term (sans le consommer). */
static int mlb_quotes(tp *t, bool term_is_delim, char q, const char **qi)
{
    for (int len = 2; len >= 1; len--) {
        bool ok = true;
        for (int k = 0; k < len; k++)
            if (peek_at(t, (size_t)k) != q) ok = false;
        if (!ok) continue;
        size_t after = t->i + (size_t)len;
        bool term;
        if (term_is_delim)
            term = after + 2 < t->n + 0 && t->p[after] == q && t->p[after + 1] == q && t->p[after + 2] == q;
        else
            term = after < t->n && t->p[after] != (uint8_t)q;
        if (term) {
            t->i = after;
            *qi = len == 2 ? (q == '"' ? "\"\"" : "''") : (q == '"' ? "\"" : "'");
            return OK;
        }
    }
    return BT;
}

static int ml_basic_string(tp *t, ge_ds *out)
{
    if (!(peek(t) == '"' && peek_at(t, 1) == '"' && peek_at(t, 2) == '"')) return fail(t, BT, "chaîne attendue");
    t->i += 3;
    if (newline(t) != OK) t->why = nullptr;
    int r;
    while ((r = mlb_content(t, out)) == OK) {}
    if (r == CUT) return r;
    const char *qi;
    while (mlb_quotes(t, false, '"', &qi) == OK) {
        ge_ds tmp = {0};
        r = mlb_content(t, &tmp);
        if (r == CUT) {
            ge_ds_free(&tmp);
            return r;
        }
        if (r != OK) {
            ge_ds_free(&tmp);
            break;
        }
        ge_ds_cat(out, qi);
        ge_ds_catn(out, tmp.s, tmp.len);
        ge_ds_free(&tmp);
        while ((r = mlb_content(t, out)) == OK) {}
        if (r == CUT) return r;
    }
    if (mlb_quotes(t, true, '"', &qi) == OK) ge_ds_cat(out, qi);
    if (!(peek(t) == '"' && peek_at(t, 1) == '"' && peek_at(t, 2) == '"')) return fail(t, CUT, "chaîne multiligne non terminée");
    t->i += 3;
    return OK;
}

static int mll_content(tp *t)
{
    if (t->i < t->n && literal_char(t->p[t->i])) {
        t->i++;
        return OK;
    }
    return newline(t) == OK ? OK : BT;
}

static int ml_literal_string(tp *t, ge_ds *out)
{
    if (!(peek(t) == '\'' && peek_at(t, 1) == '\'' && peek_at(t, 2) == '\'')) return fail(t, BT, "chaîne attendue");
    t->i += 3;
    if (newline(t) != OK) t->why = nullptr;
    size_t s = t->i;
    while (mll_content(t) == OK) {}
    for (;;) {
        size_t save = t->i;
        const char *qi;
        if (mlb_quotes(t, false, '\'', &qi) != OK) break;
        if (mll_content(t) != OK) {
            t->i = save;
            break;
        }
        while (mll_content(t) == OK) {}
    }
    const char *qi;
    (void)mlb_quotes(t, true, '\'', &qi);
    size_t e = t->i;
    t->why = nullptr;
    if (!(peek(t) == '\'' && peek_at(t, 1) == '\'' && peek_at(t, 2) == '\'')) return fail(t, CUT, "chaîne littérale multiligne non terminée");
    t->i += 3;
    for (size_t k = s; k < e; k++) {
        if (t->p[k] == '\r' && k + 1 < e && t->p[k + 1] == '\n') continue;
        ge_ds_ch(out, (char)t->p[k]);
    }
    return OK;
}

static int string(tp *t, ge_ds *out)
{
    size_t save = t->i;
    int r = ml_basic_string(t, out);
    if (r != BT) return r;
    t->i = save;
    r = basic_string(t, out);
    if (r != BT) return r;
    t->i = save;
    r = ml_literal_string(t, out);
    if (r != BT) return r;
    t->i = save;
    return literal_string(t, out);
}

/* ---- Clés --------------------------------------------------------------------------------- */
typedef struct {
    char *k;
    size_t kn;
    tspan sp;
} tkey;

typedef struct {
    tkey *v;
    size_t n, cap;
} tpath;

static void path_free(tpath *p)
{
    for (size_t i = 0; i < p->n; i++) free(p->v[i].k);
    free(p->v);
    memset(p, 0, sizeof *p);
}

static bool unquoted(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-'; }

static int simple_key(tp *t, tkey *k)
{
    size_t s = t->i;
    ge_ds d = {0};
    int r;
    int c = peek(t);
    if (c == '"')
        r = basic_string(t, &d);
    else if (c == '\'')
        r = literal_string(t, &d);
    else {
        while (unquoted(peek(t))) t->i++;
        if (t->i == s) return fail(t, BT, "clé attendue");
        ge_ds_catn(&d, (const char *)t->p + s, t->i - s);
        r = OK;
    }
    if (r != OK) {
        ge_ds_free(&d);
        return r;
    }
    k->k = rv_ds_take(&d, &k->kn);
    k->sp = (tspan){true, s, t->i};
    return OK;
}

static int key(tp *t, tpath *path)
{
    memset(path, 0, sizeof *path);
    for (;;) {
        size_t save = t->i;
        if (path->n > 0) {
            if (peek(t) != '.') break;
            t->i++;
        }
        ws(t);
        tkey k;
        int r = simple_key(t, &k);
        if (r == CUT) {
            path_free(path);
            return r;
        }
        if (r == BT) {
            t->i = save;
            if (path->n == 0) return BT;
            break;
        }
        ws(t);
        if (path->n == path->cap) {
            path->cap = path->cap ? path->cap * 2 : 4;
            path->v = rv_xrealloc(path->v, path->cap * sizeof *path->v);
        }
        path->v[path->n++] = k;
    }
    if (path->n >= LIMIT) {
        path_free(path);
        return fail(t, BT, "clé trop profonde");
    }
    return OK;
}

/* ---- Nombres et dates ----------------------------------------------------------------------- */
static bool digit(int c) { return c >= '0' && c <= '9'; }

/* dec_int : BT ou CUT, sinon OK. */
static int dec_int(tp *t)
{
    size_t s = t->i;
    if (peek(t) == '+' || peek(t) == '-') t->i++;
    int c = peek(t);
    if (c >= '1' && c <= '9') {
        t->i++;
        for (;;) {
            if (digit(peek(t)))
                t->i++;
            else if (peek(t) == '_') {
                t->i++;
                if (!digit(peek(t))) return fail(t, CUT, "chiffre attendu");
                t->i++;
            } else
                break;
        }
        return OK;
    }
    if (digit(c)) {
        t->i++;
        return OK;
    }
    t->i = s;
    return fail(t, BT, "entier attendu");
}

static int zp_int(tp *t)
{
    if (!digit(peek(t))) return fail(t, CUT, "chiffre attendu");
    t->i++;
    for (;;) {
        if (digit(peek(t)))
            t->i++;
        else if (peek(t) == '_') {
            t->i++;
            if (!digit(peek(t))) return fail(t, CUT, "chiffre attendu");
            t->i++;
        } else
            break;
    }
    return OK;
}

static int expo(tp *t)
{
    if (peek(t) != 'e' && peek(t) != 'E') return BT;
    t->i++;
    if (peek(t) == '+' || peek(t) == '-') t->i++;
    return zp_int(t);
}

static char *strip_us(const uint8_t *p, size_t n, size_t *m)
{
    char *s = rv_xmalloc(n + 1);
    size_t k = 0;
    for (size_t i = 0; i < n; i++)
        if (p[i] != '_') s[k++] = (char)p[i];
    s[k] = 0;
    *m = k;
    return s;
}

static int float_(tp *t, double *out)
{
    size_t s = t->i;
    int r = dec_int(t);
    if (r != OK) return r;
    r = expo(t);
    if (r == BT) {
        if (peek(t) == '.') {
            t->i++;
            r = zp_int(t);
            if (r != OK) return r;
            r = expo(t);
            if (r == CUT) return r;
        } else {
            t->i = s;
            return fail(t, BT, "flottant attendu");
        }
    } else if (r == CUT)
        return r;
    size_t m;
    char *txt = strip_us(t->p + s, t->i - s, &m);
    double v;
    bool ok = gc_parse_f64(txt, m, &v);
    free(txt);
    if (!ok || v == INFINITY) return fail(t, CUT, "flottant hors limites");
    *out = v;
    return OK;
}

static int special_float(tp *t, double *out)
{
    size_t s = t->i;
    int sign = 0;
    if (peek(t) == '+' || peek(t) == '-') {
        sign = peek(t) == '-';
        t->i++;
    }
    if (t->n - t->i >= 3 && memcmp(t->p + t->i, "inf", 3) == 0) {
        t->i += 3;
        *out = sign ? -INFINITY : INFINITY;
        return OK;
    }
    if (t->n - t->i >= 3 && memcmp(t->p + t->i, "nan", 3) == 0) {
        t->i += 3;
        *out = sign ? -copysign(NAN, 1.0) : copysign(NAN, 1.0);
        return OK;
    }
    t->i = s;
    return fail(t, BT, "flottant attendu");
}

static int floatv(tp *t, double *out)
{
    size_t s = t->i;
    int r = float_(t, out);
    if (r != BT) return r;
    t->i = s;
    return special_float(t, out);
}

static int radix_int(tp *t, unsigned radix, int64_t *out)
{
    t->i += 2;
    size_t s = t->i;
    int c = peek(t);
    int d = hexdig(c) ? (c <= '9' ? c - '0' : (c | 32) - 'a' + 10) : -1;
    if (d < 0 || (unsigned)d >= radix) return fail(t, CUT, "chiffre attendu");
    t->i++;
    for (;;) {
        c = peek(t);
        d = hexdig(c) ? (c <= '9' ? c - '0' : (c | 32) - 'a' + 10) : -1;
        if (d >= 0 && (unsigned)d < radix)
            t->i++;
        else if (c == '_') {
            t->i++;
            c = peek(t);
            d = hexdig(c) ? (c <= '9' ? c - '0' : (c | 32) - 'a' + 10) : -1;
            if (d < 0 || (unsigned)d >= radix) return fail(t, CUT, "chiffre attendu");
            t->i++;
        } else
            break;
    }
    uint64_t v = 0;
    for (size_t k = s; k < t->i; k++) {
        c = t->p[k];
        if (c == '_') continue;
        d = c <= '9' ? c - '0' : (c | 32) - 'a' + 10;
        if (v > ((uint64_t)INT64_MAX - (uint64_t)d) / radix) return fail(t, CUT, "entier hors limites");
        v = v * radix + (uint64_t)d;
    }
    *out = (int64_t)v;
    return OK;
}

static int integer(tp *t, int64_t *out)
{
    if (peek(t) == '0' && peek_at(t, 1) == 'x') return radix_int(t, 16, out);
    if (peek(t) == '0' && peek_at(t, 1) == 'o') return radix_int(t, 8, out);
    if (peek(t) == '0' && peek_at(t, 1) == 'b') return radix_int(t, 2, out);
    size_t s = t->i;
    int r = dec_int(t);
    if (r != OK) return r;
    size_t m;
    char *txt = strip_us(t->p + s, t->i - s, &m);
    int64_t v;
    bool ok = ge_parse_int(ge_sv_of(txt, m), INT64_MIN, INT64_MAX, &v);
    free(txt);
    if (!ok) return fail(t, CUT, "entier hors limites");
    *out = v;
    return OK;
}

/* Chiffres exactement (take_while(k..=k) : au plus k, au moins k). */
static bool ndigits(tp *t, size_t k, unsigned *v)
{
    size_t c = 0;
    unsigned x = 0;
    while (c < k && digit(peek_at(t, c))) {
        x = x * 10 + (unsigned)(peek_at(t, c) - '0');
        c++;
    }
    if (c < k) return false;
    t->i += k;
    *v = x;
    return true;
}

static int partial_time(tp *t)
{
    size_t s = t->i;
    unsigned h, m, sec;
    if (!ndigits(t, 2, &h) || h > 23 || peek(t) != ':') {
        t->i = s;
        return fail(t, BT, "heure attendue");
    }
    t->i++;
    if (!ndigits(t, 2, &m) || m > 59) return fail(t, CUT, "minute invalide");
    if (peek(t) != ':') return fail(t, CUT, "« : » attendu");
    t->i++;
    if (!ndigits(t, 2, &sec) || sec > 60) return fail(t, CUT, "seconde invalide");
    if (peek(t) == '.' && digit(peek_at(t, 1))) {
        t->i++;
        while (digit(peek(t))) t->i++;
    }
    return OK;
}

static int date_time(tp *t)
{
    size_t s = t->i;
    unsigned y, mo, d;
    if (ndigits(t, 4, &y) && peek(t) == '-') {
        t->i++;
        if (!ndigits(t, 2, &mo) || mo < 1 || mo > 12) return fail(t, CUT, "mois invalide");
        if (peek(t) != '-') return fail(t, CUT, "« - » attendu");
        t->i++;
        if (!ndigits(t, 2, &d) || d < 1 || d > 31) return fail(t, CUT, "jour invalide");
        bool leap = (y % 4 == 0) && ((y % 100 != 0) || (y % 400 == 0));
        unsigned maxd = mo == 2 ? (leap ? 29 : 28) : (mo == 4 || mo == 6 || mo == 9 || mo == 11) ? 30 : 31;
        if (d > maxd) return fail(t, CUT, "jour hors du mois");
        size_t save = t->i;
        int c = peek(t);
        if (c == 'T' || c == 't' || c == ' ') {
            t->i++;
            int r = partial_time(t);
            if (r == CUT) return r;
            if (r == BT) {
                t->i = save;
                t->why = nullptr;
                return OK;
            }
            c = peek(t);
            if (c == 'Z' || c == 'z')
                t->i++;
            else if (c == '+' || c == '-') {
                t->i++;
                unsigned oh, om;
                if (!ndigits(t, 2, &oh) || oh > 23) return fail(t, CUT, "décalage invalide");
                if (peek(t) != ':') return fail(t, CUT, "« : » attendu");
                t->i++;
                if (!ndigits(t, 2, &om) || om > 59) return fail(t, CUT, "décalage invalide");
            }
        }
        return OK;
    }
    t->i = s;
    return partial_time(t);
}

/* ---- Valeurs ------------------------------------------------------------------------------- */
static int value(tp *t, tv *out);

static int array(tp *t, tv *out)
{
    out->k = TV_ARRAY;
    t->i++; /* [ */
    size_t save = t->i;
    ws_comment_newline(t);
    if (peek(t) == ']') {
        t->i++;
        return OK;
    }
    t->i = save;
    bool first = true;
    for (;;) {
        size_t before = t->i;
        if (!first) {
            if (peek(t) != ',') break;
            t->i++;
        }
        ws_comment_newline(t);
        if (peek(t) == ']' || peek(t) < 0) {
            t->i = before;
            break;
        }
        tv v = {0};
        int r = value(t, &v);
        if (r != OK) {
            tv_free(&v);
            return r == CUT ? r : fail(t, CUT, "valeur attendue");
        }
        push_item(out, v);
        ws_comment_newline(t);
        first = false;
    }
    if (out->n_items && peek(t) == ',') t->i++;
    ws_comment_newline(t);
    if (peek(t) != ']') return fail(t, CUT, "« ] » attendu");
    t->i++;
    return OK;
}

static int descend_inline(tp *t, tt *table, const tpath *path, tt **res)
{
    for (size_t i = 0; i < path->n; i++) {
        tkv *e = tt_find(table, path->v[i].k, path->v[i].kn);
        if (!e) {
            tv nv = {.k = TV_ITABLE};
            nv.t = tt_new();
            nv.t->implicit = true;
            nv.t->dotted = true;
            e = tt_insert(table, path->v[i].k, path->v[i].kn, path->v[i].sp, nv);
        } else if (e->v.k == TV_ITABLE) {
            if (!e->v.t->implicit) return fail(t, CUT, "clé en double");
        } else
            return fail(t, CUT, "la clé n'est pas une table");
        table = e->v.t;
    }
    *res = table;
    return OK;
}

static int inline_table(tp *t, tv *out)
{
    out->k = TV_ITABLE;
    out->t = tt_new();
    t->i++; /* { */
    ws(t);
    if (peek(t) != '}') {
        for (;;) {
            tpath p;
            int r = key(t, &p);
            if (r != OK) return r == CUT ? r : fail(t, CUT, "clé attendue");
            if (peek(t) != '=') {
                path_free(&p);
                return fail(t, CUT, "« = » attendu");
            }
            t->i++;
            ws(t);
            tv v = {0};
            r = value(t, &v);
            if (r != OK) {
                tv_free(&v);
                path_free(&p);
                return r == CUT ? r : fail(t, CUT, "valeur attendue");
            }
            ws(t);
            tkey last = p.v[--p.n];
            tt *tab;
            r = descend_inline(t, out->t, &p, &tab);
            if (r == OK && tab->dotted == (p.n == 0)) r = fail(t, CUT, "clé en double");
            if (r == OK && tt_find(tab, last.k, last.kn)) r = fail(t, CUT, "clé en double");
            if (r != OK) {
                free(last.k);
                tv_free(&v);
                path_free(&p);
                return r;
            }
            tt_insert(tab, last.k, last.kn, last.sp, v);
            free(last.k);
            path_free(&p);
            if (peek(t) != ',') break;
            t->i++;
        }
        ws(t);
    }
    if (peek(t) != '}') return fail(t, CUT, "« } » attendu");
    t->i++;
    return OK;
}

static int value(tp *t, tv *out)
{
    size_t s = t->i;
    int c = peek(t), r;
    memset(out, 0, sizeof *out);
    if (c == '"' || c == '\'') {
        ge_ds d = {0};
        r = string(t, &d);
        if (r != OK) {
            ge_ds_free(&d);
            return r;
        }
        out->k = TV_STR;
        out->s = rv_ds_take(&d, &out->n);
    } else if (c == '[' || c == '{') {
        if (++t->depth >= LIMIT) return fail(t, CUT, "imbrication trop profonde");
        r = c == '[' ? array(t, out) : inline_table(t, out);
        t->depth--;
        if (r != OK) return r;
    } else if (c == '+' || c == '-' || digit(c)) {
        r = date_time(t);
        if (r == OK) {
            out->k = TV_DATETIME;
        } else if (r == CUT)
            return r;
        else {
            t->i = s;
            r = floatv(t, &out->f);
            if (r == OK)
                out->k = TV_FLOAT;
            else if (r == CUT)
                return r;
            else {
                t->i = s;
                r = integer(t, &out->i);
                if (r != OK) return r;
                out->k = TV_INT;
            }
        }
    } else if (c == '_') {
        return fail(t, BT, "chiffre initial attendu");
    } else if (c == '.') {
        return fail(t, BT, "chiffre initial attendu");
    } else if (c == 't' || c == 'f') {
        const char *w = c == 't' ? "true" : "false";
        size_t wl = strlen(w);
        if (t->n - t->i < wl || memcmp(t->p + t->i, w, wl) != 0) return fail(t, CUT, "booléen attendu");
        t->i += wl;
        out->k = TV_BOOL;
        out->b = c == 't';
    } else if (c == 'i' || c == 'n') {
        r = special_float(t, &out->f);
        if (r != OK) return r;
        out->k = TV_FLOAT;
    } else
        return fail(t, BT, "valeur attendue");
    out->span = (tspan){true, s, t->i};
    return OK;
}

/* ---- État du document (state.rs) ---------------------------------------------------------- */
typedef struct {
    tt *root;
    tt *cur;
    bool cur_is_array;
    tpath cur_path;
} tstate;

static int descend(tp *t, tt *table, const tkey *path, size_t n, bool dotted, tt **res)
{
    for (size_t i = 0; i < n; i++) {
        tkv *e = tt_find(table, path[i].k, path[i].kn);
        if (!e) {
            tv nv = {.k = TV_TABLE};
            nv.t = tt_new();
            nv.t->implicit = true;
            nv.t->dotted = dotted;
            e = tt_insert(table, path[i].k, path[i].kn, path[i].sp, nv);
            table = e->v.t;
        } else if (e->v.k == TV_AOT) {
            if (e->v.n_items == 0) return fail(t, CUT, "tableau de tables vide");
            table = e->v.items[e->v.n_items - 1].t;
        } else if (e->v.k == TV_TABLE) {
            if (dotted && !e->v.t->implicit) return fail(t, CUT, "clé en double");
            table = e->v.t;
        } else
            return fail(t, CUT, "la clé n'est pas une table");
    }
    *res = table;
    return OK;
}

static int on_keyval(tp *t, tstate *st, tpath *p, tv *v)
{
    if (st->cur->span.has && v->span.has) st->cur->span.b = v->span.b;
    tkey last = p->v[--p->n];
    tt *tab;
    int r = descend(t, st->cur, p->v, p->n, true, &tab);
    if (r == OK && tab->dotted == (p->n == 0)) r = fail(t, CUT, "clé en double");
    if (r == OK && tt_find(tab, last.k, last.kn)) r = fail(t, CUT, "clé en double");
    if (r == OK) {
        tt_insert(tab, last.k, last.kn, last.sp, *v);
        memset(v, 0, sizeof *v);
    }
    free(last.k);
    return r;
}

static int finalize(tp *t, tstate *st)
{
    tt *table = st->cur;
    st->cur = tt_new();
    tpath path = st->cur_path;
    memset(&st->cur_path, 0, sizeof st->cur_path);
    int r = OK;
    if (path.n == 0) {
        tt_free(st->root);
        st->root = table;
        table = nullptr;
    } else {
        tt *parent;
        r = descend(t, st->root, path.v, path.n - 1, false, &parent);
        const tkey *k = &path.v[path.n - 1];
        if (r == OK && st->cur_is_array) {
            tkv *e = tt_find(parent, k->k, k->kn);
            if (!e) e = tt_insert(parent, k->k, k->kn, k->sp, (tv){.k = TV_AOT});
            if (e->v.k != TV_AOT)
                r = fail(t, CUT, "clé en double");
            else {
                tv el = {.k = TV_TABLE, .span = table->span, .t = table};
                table = nullptr;
                push_item(&e->v, el);
                tspan a = e->v.items[0].t->span, b = e->v.items[e->v.n_items - 1].t->span;
                e->v.span = (a.has && b.has) ? (tspan){true, a.a, b.b} : (tspan){false, 0, 0};
            }
        } else if (r == OK) {
            tkv *e = tt_find(parent, k->k, k->kn);
            if (e) {
                if (e->v.k == TV_TABLE && e->v.t->implicit) {
                    tt *old = e->v.t;
                    e->v.t = table;
                    e->v.span = table->span;
                    table = old;
                } else
                    r = fail(t, CUT, "clé en double");
            } else {
                tv nv = {.k = TV_TABLE, .span = table->span, .t = table};
                table = nullptr;
                tt_insert(parent, k->k, k->kn, k->sp, nv);
            }
        }
    }
    tt_free(table);
    path_free(&path);
    return r;
}

static int start_table(tp *t, tstate *st, tpath *p, tspan span, bool array)
{
    tt *parent;
    int r = descend(t, st->root, p->v, p->n - 1, false, &parent);
    if (r != OK) return r;
    const tkey *k = &p->v[p->n - 1];
    if (array) {
        tkv *e = tt_find(parent, k->k, k->kn);
        if (!e) e = tt_insert(parent, k->k, k->kn, k->sp, (tv){.k = TV_AOT});
        if (e->v.k != TV_AOT) return fail(t, CUT, "clé en double");
    } else {
        tv old;
        if (tt_remove(parent, k->k, k->kn, &old)) {
            if (old.k == TV_TABLE && old.t->implicit && !old.t->dotted) {
                tt_free(st->cur);
                st->cur = old.t;
                old.t = nullptr;
                tv_free(&old);
            } else {
                tv_free(&old);
                return fail(t, CUT, "clé en double");
            }
        }
    }
    st->cur->implicit = false;
    st->cur->dotted = false;
    st->cur->span = span;
    st->cur_is_array = array;
    st->cur_path = *p;
    memset(p, 0, sizeof *p);
    return OK;
}

static int table_header(tp *t, tstate *st)
{
    size_t s = t->i;
    bool array = peek_at(t, 1) == '[';
    t->i += array ? 2 : 1;
    tpath p;
    int r = key(t, &p);
    if (r != OK) return fail(t, CUT, "clé de table attendue");
    if (array ? !(peek(t) == ']' && peek_at(t, 1) == ']') : peek(t) != ']') {
        path_free(&p);
        return fail(t, CUT, array ? "« ]] » attendu" : "« ] » attendu");
    }
    t->i += array ? 2 : 1;
    tspan span = {true, s, t->i};
    r = line_trailing(t);
    if (r == OK) r = finalize(t, st);
    if (r == OK) r = start_table(t, st, &p, span, array);
    path_free(&p);
    return r;
}

static int keyval(tp *t, tstate *st)
{
    tpath p;
    int r = key(t, &p);
    if (r != OK) return fail(t, CUT, "clé attendue");
    if (peek(t) != '=') {
        path_free(&p);
        return fail(t, CUT, "« = » attendu");
    }
    t->i++;
    ws(t);
    tv v;
    r = value(t, &v);
    if (r != OK) {
        tv_free(&v);
        path_free(&p);
        return r == CUT ? r : fail(t, CUT, "valeur attendue");
    }
    r = line_trailing(t);
    if (r == OK) r = on_keyval(t, st, &p, &v);
    tv_free(&v);
    path_free(&p);
    return r;
}

bool rv_toml_parse(const char *s, size_t n, tdoc *doc, ge_ds *err)
{
    memset(doc, 0, sizeof *doc);
    if (!ge_utf8_valid(s, n)) {
        if (err) ge_ds_cat(err, "texte UTF-8 invalide");
        return false;
    }
    tp t = {(const uint8_t *)s, n, 0, 0, nullptr, 0};
    tstate st = {tt_new(), tt_new(), false, {0}};
    st.cur->span = (tspan){true, 0, 0};
    if (n >= 3 && memcmp(s, "\xEF\xBB\xBF", 3) == 0) t.i = 3;
    ws(&t);
    int r = OK;
    while (t.i < t.n) {
        int c = peek(&t);
        if (c == '#') {
            comment(&t);
            if (line_ending(&t) != OK) {
                r = fail(&t, CUT, "fin de ligne attendue après le commentaire");
                break;
            }
        } else if (c == '[') {
            r = table_header(&t, &st);
            if (r != OK) break;
        } else if (c == '\n' || c == '\r') {
            if (newline(&t) != OK) {
                r = fail(&t, CUT, "fin de ligne invalide");
                break;
            }
        } else {
            r = keyval(&t, &st);
            if (r != OK) break;
        }
        ws(&t);
    }
    if (r == OK) r = finalize(&t, &st);
    tt_free(st.cur);
    path_free(&st.cur_path);
    if (r != OK) {
        tt_free(st.root);
        if (err) {
            size_t line = 1, col = 1;
            for (size_t k = 0; k < t.at && k < n; k++) {
                if (s[k] == '\n') {
                    line++;
                    col = 1;
                } else
                    col++;
            }
            ge_ds_cat(err, "TOML : erreur de syntaxe ligne ");
            ge_ds_uint(err, line, 0, false);
            ge_ds_cat(err, ", colonne ");
            ge_ds_uint(err, col, 0, false);
            ge_ds_cat(err, " : ");
            ge_ds_cat(err, t.why ? t.why : "erreur");
        }
        return false;
    }
    doc->root = st.root;
    doc->raw = s;
    doc->raw_n = n;
    return true;
}

void rv_toml_free(tdoc *doc)
{
    tt_free(doc->root);
    memset(doc, 0, sizeof *doc);
}

/* ---- Rendu (error.rs) ------------------------------------------------------------------------ */
static void translate(const char *raw, size_t n, size_t index, size_t *line, size_t *col)
{
    if (n == 0) {
        *line = 0;
        *col = index;
        return;
    }
    size_t safe = index < n - 1 ? index : n - 1;
    size_t off = index - safe;
    index = safe;
    size_t ls = 0;
    for (size_t k = index; k-- > 0;)
        if (raw[k] == '\n') {
            ls = k + 1;
            break;
        }
    size_t l = 0;
    for (size_t k = 0; k < ls; k++) l += raw[k] == '\n';
    size_t c;
    if (ge_utf8_valid(raw + ls, index - ls + 1))
        c = ge_sv_chars((ge_sv){raw + ls, index - ls + 1}) - 1;
    else
        c = index - ls;
    *line = l;
    *col = c + off;
}

void rv_toml_render(ge_ds *out, const char *raw, size_t n, tspan span, const char *msg, size_t msg_n)
{
    if (span.has) {
        size_t line, column;
        translate(raw, n, span.a, &line, &column);
        size_t line_num = line + 1, col_num = column + 1;
        char g[32];
        int gutter = snprintf(g, sizeof g, "%zu", line_num);
        /* raw.split('\n').nth(line) */
        size_t a = 0, k = 0;
        while (k < line && a <= n) {
            const char *nl = memchr(raw + a, '\n', n - a);
            if (!nl) {
                a = n + 1;
                break;
            }
            a = (size_t)(nl - raw) + 1;
            k++;
        }
        size_t cl = 0;
        if (a <= n) {
            const char *nl = memchr(raw + a, '\n', n - a);
            cl = nl ? (size_t)(nl - raw) - a : n - a;
        }
        size_t hl = span.b - span.a;
        size_t lim = cl > column ? cl - column : 0;
        if (hl > lim) hl = lim;
        ge_ds_cat(out, "TOML parse error at line ");
        ge_ds_uint(out, line_num, 0, false);
        ge_ds_cat(out, ", column ");
        ge_ds_uint(out, col_num, 0, false);
        ge_ds_ch(out, '\n');
        ge_ds_rep(out, ' ', (size_t)gutter + 1);
        ge_ds_cat(out, "|\n");
        ge_ds_cat(out, g);
        ge_ds_cat(out, " | ");
        if (a <= n) ge_ds_catn(out, raw + a, cl);
        ge_ds_ch(out, '\n');
        ge_ds_rep(out, ' ', (size_t)gutter + 1);
        ge_ds_ch(out, '|');
        ge_ds_rep(out, ' ', column + 1);
        ge_ds_ch(out, '^');
        if (hl > 1) ge_ds_rep(out, '^', hl - 1);
        ge_ds_ch(out, '\n');
    }
    ge_ds_catn(out, msg, msg_n);
    ge_ds_ch(out, '\n');
}
