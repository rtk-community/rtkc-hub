/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/* Messages d'erreur de serde_json pour le fichier de vérité (`NetworkTruth::from_json`,
 * `serde_json::from_slice`), au mot près : texte, ligne et colonne.
 *
 * C'est une transcription de serde_json 1.0.154 (`de.rs`, `read.rs` : SliceRead, sans
 * `float_roundtrip` ni `arbitrary_precision`) et du code que `#[derive(Deserialize)]` produit
 * pour les types du fichier de vérité. Elle ne construit aucune valeur : elle dit seulement si
 * serde_json accepterait le texte, et sinon avec quel message. La lecture proprement dite reste
 * celle du moteur (`ge_network_truth_from_json`). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gnet.h"

/* ---- Schéma des types ---- */
typedef enum { T_STR, T_F64, T_I64, T_U64, T_BOOL, T_V3, T_STRUCT, T_VEC, T_MAP_I64, T_ENUM, T_OPT } tkind;

typedef struct ty ty;
typedef struct {
    const char *name;
    const ty *t;
} field;
typedef struct {
    const char *name;
    size_t n;
    const field *f;
} sdesc;
typedef struct {
    size_t n;
    const char *const *v;
} edesc;
struct ty {
    tkind k;
    const sdesc *s;
    const ty *elem;
    const edesc *e;
};

static const ty TSTR = {T_STR, nullptr, nullptr, nullptr};
static const ty TF64 = {T_F64, nullptr, nullptr, nullptr};
static const ty TI64 = {T_I64, nullptr, nullptr, nullptr};
static const ty TU64 = {T_U64, nullptr, nullptr, nullptr};
static const ty TBOOL = {T_BOOL, nullptr, nullptr, nullptr};
static const ty TV3 = {T_V3, nullptr, nullptr, nullptr};
static const ty TAMB = {T_MAP_I64, nullptr, nullptr, nullptr};

static const char *const ROLE_V[] = {"base", "rover"};
static const edesc ROLE_E = {2, ROLE_V};
static const ty TROLE = {T_ENUM, nullptr, nullptr, &ROLE_E};
static const char *const RAYS_V[] = {"shell", "parallel"};
static const edesc RAYS_E = {2, RAYS_V};
static const ty TRAYS = {T_ENUM, nullptr, nullptr, &RAYS_E};

#define STRUCT(id, label, ...)                                                                    \
    static const field id##_F[] = {__VA_ARGS__};                                                 \
    static const sdesc id##_S = {label, sizeof id##_F / sizeof id##_F[0], id##_F};               \
    static const ty id = {T_STRUCT, &id##_S, nullptr, nullptr}

STRUCT(TSAT, "SatRecord", {"sat", &TSTR}, {"az_deg", &TF64}, {"el_deg", &TF64}, {"stec_tecu", &TF64},
       {"vtec_tecu", &TF64}, {"tropo_m", &TF64}, {"range_m", &TF64}, {"sat_clock_m", &TF64},
       {"orbit_m", &TF64}, {"windup_cycles", &TF64}, {"amb", &TAMB});
static const ty TSATS = {T_VEC, nullptr, &TSAT, nullptr};
STRUCT(TEREC, "EpochRecord", {"t_s", &TF64}, {"ecef", &TV3}, {"clock_s", &TF64}, {"zhd_m", &TF64},
       {"zwd_m", &TF64}, {"sats", &TSATS});
static const ty TERECS = {T_VEC, nullptr, &TEREC, nullptr};
STRUCT(TRT, "ReceiverTruth", {"name", &TSTR}, {"role", &TROLE}, {"obs", &TSTR}, {"lat_deg", &TF64},
       {"lon_deg", &TF64}, {"h_m", &TF64}, {"ecef", &TV3}, {"east_km", &TF64}, {"north_km", &TF64},
       {"arp_h_m", &TF64}, {"receiver_seed", &TU64}, {"moving", &TBOOL}, {"epochs", &TERECS});
static const ty TRTS = {T_VEC, nullptr, &TRT, nullptr};
STRUCT(TCENTER, "Center", {"lat_deg", &TF64}, {"lon_deg", &TF64}, {"h_m", &TF64});
STRUCT(TGEO, "Geodetic", {"lat", &TF64}, {"lon", &TF64}, {"h", &TF64});
STRUCT(TEPOCH, "Epoch", {"sec", &TI64}, {"frac", &TF64});
STRUCT(TBUMP, "IonoBump", {"amplitude_tecu", &TF64}, {"east_km", &TF64}, {"north_km", &TF64},
       {"radius_km", &TF64}, {"speed_east_kmh", &TF64}, {"speed_north_kmh", &TF64});
STRUCT(TWAVE, "IonoWave", {"amplitude_tecu", &TF64}, {"wavelength_km", &TF64}, {"period_s", &TF64},
       {"azimuth_deg", &TF64});
static const ty TOBUMP = {T_OPT, nullptr, &TBUMP, nullptr};
static const ty TOWAVE = {T_OPT, nullptr, &TWAVE, nullptr};
STRUCT(TIONO, "IonoField", {"shell_km", &TF64}, {"vtec_tecu", &TF64}, {"grad_east", &TF64},
       {"grad_north", &TF64}, {"drift_tecu_h", &TF64}, {"bump", &TOBUMP}, {"wave", &TOWAVE},
       {"rays", &TRAYS});
STRUCT(TTROPO, "TropoField", {"zwd_m", &TF64}, {"grad_east", &TF64}, {"grad_north", &TF64},
       {"zwd_amplitude", &TF64}, {"zwd_period_s", &TF64}, {"wet_scale_height_m", &TF64},
       {"pressure_hpa", &TF64}, {"pressure_east", &TF64}, {"pressure_north", &TF64},
       {"gradient_north_m", &TF64}, {"gradient_east_m", &TF64});
STRUCT(TATMO, "Atmosphere", {"origin", &TGEO}, {"t0", &TEPOCH}, {"iono", &TIONO}, {"tropo", &TTROPO});
STRUCT(TNT, "NetworkTruth", {"format", &TSTR}, {"start_utc", &TSTR}, {"start_gps_week", &TI64},
       {"start_gps_tow", &TF64}, {"duration_s", &TF64}, {"interval_s", &TF64}, {"seed", &TU64},
       {"orbit_errors", &TBOOL}, {"noise_code_m", &TF64}, {"noise_phase_m", &TF64},
       {"center", &TCENTER}, {"plane_radius_km", &TF64}, {"atmosphere", &TATMO}, {"nav", &TSTR},
       {"receivers", &TRTS});

/* ---- Lecteur (SliceRead) et erreurs ---- */
typedef struct {
    const uint8_t *p;
    size_t n, i;
    bool failed, positioned, oom;
    size_t pos;
    ge_ds msg;
} sj;

/* `ErrorCode` */
#define EOF_LIST "EOF while parsing a list"
#define EOF_OBJECT "EOF while parsing an object"
#define EOF_STRING "EOF while parsing a string"
#define EOF_VALUE "EOF while parsing a value"
#define EXP_COLON "expected `:`"
#define EXP_LIST_COMMA "expected `,` or `]`"
#define EXP_OBJ_COMMA "expected `,` or `}`"
#define EXP_IDENT "expected ident"
#define EXP_VALUE "expected value"
#define INV_ESCAPE "invalid escape"
#define INV_NUMBER "invalid number"
#define OUT_OF_RANGE "number out of range"
#define INV_CODEPOINT "invalid unicode code point"
#define CTRL_CHAR "control character (\\u0000-\\u001F) found while parsing a string"
#define KEY_STRING "key must be a string"
#define LONE_SURROGATE "lone leading surrogate in hex escape"
#define TRAILING_COMMA "trailing comma"
#define TRAILING_CHARS "trailing characters"
#define END_HEX "unexpected end of hex escape"

static bool fail_at(sj *j, const char *code, size_t at)
{
    j->failed = true;
    j->positioned = true;
    j->pos = at;
    ge_ds_cat(&j->msg, code);
    return false;
}

/* `error` : position de l'octet suivant à lire ; `peek_error` : un octet plus loin. */
static bool err(sj *j, const char *code) { return fail_at(j, code, j->i); }
static bool peek_err(sj *j, const char *code) { return fail_at(j, code, j->i + 1 < j->n ? j->i + 1 : j->n); }

/* `Error::custom` : sans position, fixée plus tard par `fix_position`. */
static bool custom(sj *j)
{
    j->failed = true;
    j->positioned = false;
    return false;
}

static bool fix(sj *j)
{
    if (j->failed && !j->positioned) {
        j->positioned = true;
        j->pos = j->i;
    }
    return false;
}

static int peek(const sj *j) { return j->i < j->n ? j->p[j->i] : -1; }
static int peek0(const sj *j) { return j->i < j->n ? j->p[j->i] : 0; }

static int ws(sj *j)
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

static bool parse_ident(sj *j, const char *rest)
{
    for (const char *q = rest; *q; q++) {
        if (j->i >= j->n) return err(j, EOF_VALUE);
        if (j->p[j->i++] != (uint8_t)*q) return err(j, EXP_IDENT);
    }
    return true;
}

/* ---- Nombres (`parse_integer` et la suite, sans float_roundtrip) ---- */
typedef enum { N_U64, N_I64, N_F64 } nkind;
typedef struct {
    nkind k;
    uint64_t u;
    int64_t i;
    double f;
} pnum;

static bool ovf_u64(uint64_t a, uint64_t b) { return a >= UINT64_MAX / 10 && (a > UINT64_MAX / 10 || b > UINT64_MAX % 10); }
static bool ovf_i32(int32_t a, int32_t b) { return a >= INT32_MAX / 10 && (a > INT32_MAX / 10 || b > INT32_MAX % 10); }

static double pow10_of(int64_t e)
{
    char b[24];
    snprintf(b, sizeof b, "1e%lld", (long long)e);
    return strtod(b, nullptr);
}

static bool f64_from_parts(sj *j, bool positive, uint64_t sig, int32_t exponent, double *out)
{
    double f = (double)sig;
    for (;;) {
        /* `POW10.get(exponent.wrapping_abs() as usize)` */
        int64_t a = exponent == INT32_MIN ? (int64_t)INT32_MIN : exponent < 0 ? -(int64_t)exponent : exponent;
        if (a >= 0 && a <= 308) {
            double pw = pow10_of(a);
            if (exponent >= 0) {
                f *= pw;
                if (isinf(f)) return err(j, OUT_OF_RANGE);
            } else {
                f /= pw;
            }
            break;
        }
        if (f == 0.0) break;
        if (exponent >= 0) return err(j, OUT_OF_RANGE);
        f /= 1e308;
        exponent += 308;
    }
    *out = positive ? f : -f;
    return true;
}

static int32_t sat_add(int32_t a, int64_t b)
{
    int64_t r = (int64_t)a + b;
    return r > INT32_MAX ? INT32_MAX : r < INT32_MIN ? INT32_MIN : (int32_t)r;
}

static int32_t wrap_add(int32_t a, int32_t b) { return (int32_t)(uint32_t)((uint32_t)a + (uint32_t)b); }

static bool parse_exponent(sj *j, bool positive, uint64_t sig, int32_t starting, double *out)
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
    if (j->i >= j->n) return err(j, EOF_VALUE);
    c = j->p[j->i++];
    if (c < '0' || c > '9') return err(j, INV_NUMBER);
    int32_t exp = c - '0';
    while ((c = peek0(j)) >= '0' && c <= '9') {
        j->i++;
        int32_t dg = c - '0';
        if (ovf_i32(exp, dg)) {
            /* parse_exponent_overflow */
            if (sig != 0 && pos_exp) return err(j, OUT_OF_RANGE);
            while ((c = peek0(j)) >= '0' && c <= '9') j->i++;
            *out = positive ? 0.0 : -0.0;
            return true;
        }
        exp = exp * 10 + dg;
    }
    int32_t fin = pos_exp ? sat_add(starting, exp) : sat_add(starting, -(int64_t)exp);
    return f64_from_parts(j, positive, sig, fin, out);
}

static bool parse_decimal(sj *j, bool positive, uint64_t sig, int32_t before, double *out)
{
    j->i++;
    int32_t after = 0;
    int c;
    while ((c = peek0(j)) >= '0' && c <= '9') {
        uint64_t dg = (uint64_t)(c - '0');
        if (ovf_u64(sig, dg)) {
            /* parse_decimal_overflow */
            int32_t e = wrap_add(before, after);
            while ((c = peek0(j)) >= '0' && c <= '9') j->i++;
            c = peek0(j);
            if (c == 'e' || c == 'E') return parse_exponent(j, positive, sig, e, out);
            return f64_from_parts(j, positive, sig, e, out);
        }
        j->i++;
        sig = sig * 10 + dg;
        after--;
    }
    if (after == 0) return peek(j) >= 0 ? peek_err(j, INV_NUMBER) : peek_err(j, EOF_VALUE);
    int32_t e = wrap_add(before, after);
    c = peek0(j);
    if (c == 'e' || c == 'E') return parse_exponent(j, positive, sig, e, out);
    return f64_from_parts(j, positive, sig, e, out);
}

static bool parse_long_integer(sj *j, bool positive, uint64_t sig, double *out)
{
    int32_t e = 0;
    for (;;) {
        int c = peek0(j);
        if (c >= '0' && c <= '9') {
            j->i++;
            e = wrap_add(e, 1);
        } else if (c == '.')
            return parse_decimal(j, positive, sig, e, out);
        else if (c == 'e' || c == 'E')
            return parse_exponent(j, positive, sig, e, out);
        else
            return f64_from_parts(j, positive, sig, e, out);
    }
}

static bool parse_number(sj *j, bool positive, uint64_t sig, pnum *out)
{
    int c = peek0(j);
    if (c == '.') {
        out->k = N_F64;
        return parse_decimal(j, positive, sig, 0, &out->f);
    }
    if (c == 'e' || c == 'E') {
        out->k = N_F64;
        return parse_exponent(j, positive, sig, 0, &out->f);
    }
    if (positive) {
        out->k = N_U64;
        out->u = sig;
    } else {
        int64_t neg = (int64_t)(0 - sig);
        if (neg >= 0) {
            out->k = N_F64;
            out->f = -(double)sig;
        } else {
            out->k = N_I64;
            out->i = neg;
        }
    }
    return true;
}

static bool parse_integer(sj *j, bool positive, pnum *out)
{
    if (j->i >= j->n) return err(j, EOF_VALUE);
    int c = j->p[j->i++];
    if (c == '0') {
        int d = peek0(j);
        if (d >= '0' && d <= '9') return peek_err(j, INV_NUMBER);
        return parse_number(j, positive, 0, out);
    }
    if (c < '1' || c > '9') return err(j, INV_NUMBER);
    uint64_t sig = (uint64_t)(c - '0');
    for (;;) {
        int d = peek0(j);
        if (d >= '0' && d <= '9') {
            uint64_t dg = (uint64_t)(d - '0');
            if (ovf_u64(sig, dg)) {
                out->k = N_F64;
                return parse_long_integer(j, positive, sig, &out->f);
            }
            j->i++;
            sig = sig * 10 + dg;
        } else
            return parse_number(j, positive, sig, out);
    }
}

/* ---- Chaînes ---- */
static int hexval(uint8_t c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static bool decode_hex(sj *j, uint32_t *v)
{
    if (j->n - j->i < 4) {
        j->i = j->n;
        return err(j, EOF_STRING);
    }
    int r = 0;
    bool bad = false;
    for (int k = 0; k < 4; k++) {
        int h = hexval(j->p[j->i + (size_t)k]);
        if (h < 0) bad = true;
        r = r * 16 + (h < 0 ? 0 : h);
    }
    j->i += 4;
    if (bad) return err(j, INV_ESCAPE);
    *v = (uint32_t)r;
    return true;
}

static void push_cp(ge_ds *d, uint32_t cp)
{
    ge_ds_cp(d, cp);
}

/* `parse_unicode_escape` (validate = true). */
static bool parse_unicode_escape(sj *j, ge_ds *s)
{
    uint32_t n;
    if (!decode_hex(j, &n)) return false;
    if (n >= 0xDC00 && n <= 0xDFFF) return err(j, LONE_SURROGATE);
    if (n < 0xD800 || n > 0xDBFF) {
        push_cp(s, n);
        return true;
    }
    uint32_t n1 = n;
    if (j->i >= j->n) return err(j, EOF_STRING);
    if (j->p[j->i] != '\\') {
        j->i++;
        return err(j, END_HEX);
    }
    j->i++;
    if (j->i >= j->n) return err(j, EOF_STRING);
    if (j->p[j->i] != 'u') {
        j->i++;
        return err(j, END_HEX);
    }
    j->i++;
    uint32_t n2;
    if (!decode_hex(j, &n2)) return false;
    if (n2 < 0xDC00 || n2 > 0xDFFF) return err(j, LONE_SURROGATE);
    push_cp(s, (((n1 - 0xD800) << 10) | (n2 - 0xDC00)) + 0x10000);
    return true;
}

static bool parse_escape(sj *j, ge_ds *s)
{
    if (j->i >= j->n) return err(j, EOF_STRING);
    uint8_t c = j->p[j->i++];
    switch (c) {
    case '"': ge_ds_ch(s, '"'); return true;
    case '\\': ge_ds_ch(s, '\\'); return true;
    case '/': ge_ds_ch(s, '/'); return true;
    case 'b': ge_ds_ch(s, '\b'); return true;
    case 'f': ge_ds_ch(s, '\f'); return true;
    case 'n': ge_ds_ch(s, '\n'); return true;
    case 'r': ge_ds_ch(s, '\r'); return true;
    case 't': ge_ds_ch(s, '\t'); return true;
    case 'u': return parse_unicode_escape(j, s);
    default: return err(j, INV_ESCAPE);
    }
}

/* Longueur du plus long préfixe UTF-8 valide (`Utf8Error::valid_up_to`). */
static size_t utf8_valid_up_to(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        size_t len;
        uint32_t min;
        if (c < 0x80) {
            i++;
            continue;
        } else if (c >= 0xC2 && c <= 0xDF) {
            len = 2;
            min = 0x80;
        } else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            min = 0x800;
        } else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            min = 0x10000;
        } else
            return i;
        if (n - i < len) return i;
        uint32_t cp = c & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
        for (size_t k = 1; k < len; k++) {
            if ((s[i + k] & 0xC0) != 0x80) return i;
            cp = (cp << 6) | (s[i + k] & 0x3F);
        }
        if (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return i;
        i += len;
    }
    return n;
}

/* Colonne de `position_of_index`. */
static void position_of(const sj *j, size_t at, size_t *line, size_t *col)
{
    size_t start = 0, l = 1;
    for (size_t k = 0; k < at; k++)
        if (j->p[k] == '\n') {
            l++;
            start = k + 1;
        }
    *line = l;
    *col = at - start;
}

/* `parse_str` (après le guillemet ouvrant) : la chaîne décodée dans `s`. */
static bool parse_str(sj *j, ge_ds *s)
{
    for (;;) {
        size_t start = j->i;
        while (j->i < j->n && j->p[j->i] != '"' && j->p[j->i] != '\\' && j->p[j->i] >= 0x20) j->i++;
        ge_ds_catn(s, (const char *)j->p + start, j->i - start);
        if (j->i == j->n) return err(j, EOF_STRING);
        uint8_t c = j->p[j->i];
        if (c == '"') {
            j->i++;
            break;
        }
        if (c == '\\') {
            j->i++;
            if (!parse_escape(j, s)) return false;
            continue;
        }
        j->i++;
        return err(j, CTRL_CHAR);
    }
    if (s->oom) {
        j->oom = true;
        return custom(j);
    }
    /* `as_str` : la colonne recule du nombre d'octets qui suivent la partie valide */
    size_t ok = utf8_valid_up_to((const uint8_t *)(s->s ? s->s : ""), s->len);
    if (ok < s->len) {
        size_t line, col;
        position_of(j, j->i, &line, &col);
        size_t back = s->len - ok;
        /* position fixée telle quelle : on la recalcule à l'affichage depuis (ligne, colonne) */
        j->failed = true;
        j->positioned = true;
        j->pos = j->i - (col < back ? col : back);
        ge_ds_cat(&j->msg, INV_CODEPOINT);
        return false;
    }
    return true;
}

static bool ignore_escape(sj *j)
{
    if (j->i >= j->n) return err(j, EOF_STRING);
    uint8_t c = j->p[j->i++];
    switch (c) {
    case '"':
    case '\\':
    case '/':
    case 'b':
    case 'f':
    case 'n':
    case 'r':
    case 't': return true;
    case 'u': {
        uint32_t v;
        return decode_hex(j, &v);
    }
    default: return err(j, INV_ESCAPE);
    }
}

static bool ignore_str(sj *j)
{
    for (;;) {
        while (j->i < j->n && j->p[j->i] != '"' && j->p[j->i] != '\\' && j->p[j->i] >= 0x20) j->i++;
        if (j->i == j->n) return err(j, EOF_STRING);
        uint8_t c = j->p[j->i];
        if (c == '"') {
            j->i++;
            return true;
        }
        if (c == '\\') {
            j->i++;
            if (!ignore_escape(j)) return false;
            continue;
        }
        return err(j, CTRL_CHAR);
    }
}

/* ---- Valeurs ignorées (`ignore_value`, itératif) ---- */
static bool ignore_integer(sj *j)
{
    int c = j->i < j->n ? j->p[j->i++] : 0;
    if (c == '0') {
        int d = peek0(j);
        if (d >= '0' && d <= '9') return peek_err(j, INV_NUMBER);
    } else if (c >= '1' && c <= '9') {
        while ((c = peek0(j)) >= '0' && c <= '9') j->i++;
    } else {
        /* next_char_or_null : rien de consommé en fin de texte */
        return err(j, INV_NUMBER);
    }
    c = peek0(j);
    if (c == '.') {
        j->i++;
        bool one = false;
        while ((c = peek0(j)) >= '0' && c <= '9') {
            j->i++;
            one = true;
        }
        if (!one) return peek_err(j, INV_NUMBER);
        c = peek0(j);
    }
    if (c == 'e' || c == 'E') {
        j->i++;
        c = peek0(j);
        if (c == '+' || c == '-') j->i++;
        c = j->i < j->n ? j->p[j->i++] : 0;
        if (c < '0' || c > '9') return err(j, INV_NUMBER);
        while ((c = peek0(j)) >= '0' && c <= '9') j->i++;
    }
    return true;
}

static bool ignore_value(sj *j)
{
    uint8_t *stack = nullptr;
    size_t depth = 0, cap = 0;
    int enclosing = 0; /* 0 : aucun */
    bool ok = true;
    for (;;) {
        int c = ws(j);
        if (c < 0) {
            ok = peek_err(j, EOF_VALUE);
            break;
        }
        int frame = 0;
        if (c == 'n') {
            j->i++;
            ok = parse_ident(j, "ull");
        } else if (c == 't') {
            j->i++;
            ok = parse_ident(j, "rue");
        } else if (c == 'f') {
            j->i++;
            ok = parse_ident(j, "alse");
        } else if (c == '-') {
            j->i++;
            ok = ignore_integer(j);
        } else if (c >= '0' && c <= '9') {
            ok = ignore_integer(j);
        } else if (c == '"') {
            j->i++;
            ok = ignore_str(j);
        } else if (c == '[' || c == '{') {
            if (enclosing) {
                if (depth == cap) {
                    size_t nc = cap ? cap * 2 : 16;
                    uint8_t *q = realloc(stack, nc);
                    if (!q) {
                        j->oom = true;
                        ok = custom(j);
                        break;
                    }
                    stack = q;
                    cap = nc;
                }
                stack[depth++] = (uint8_t)enclosing;
                enclosing = 0;
            }
            j->i++;
            frame = c;
        } else {
            ok = peek_err(j, EXP_VALUE);
            break;
        }
        if (!ok) break;
        bool accept_comma;
        if (frame) {
            accept_comma = false;
        } else if (enclosing) {
            accept_comma = true;
            frame = enclosing;
            enclosing = 0;
        } else if (depth) {
            accept_comma = true;
            frame = stack[--depth];
        } else
            break; /* fini */
        bool done = false;
        for (;;) {
            int d = ws(j);
            if (d == ',' && accept_comma) {
                j->i++;
                break;
            }
            if ((d == ']' && frame == '[') || (d == '}' && frame == '{')) {
                /* fin du conteneur */
            } else if (d >= 0) {
                if (accept_comma) {
                    ok = peek_err(j, frame == '[' ? EXP_LIST_COMMA : EXP_OBJ_COMMA);
                    done = true;
                }
                break;
            } else {
                ok = peek_err(j, frame == '[' ? EOF_LIST : EOF_OBJECT);
                done = true;
                break;
            }
            j->i++;
            if (!depth) {
                done = true;
                frame = 0;
                break;
            }
            frame = stack[--depth];
            accept_comma = true;
        }
        if (done) break;
        if (frame == '{') {
            int d = ws(j);
            if (d == '"')
                j->i++;
            else {
                ok = d >= 0 ? peek_err(j, KEY_STRING) : peek_err(j, EOF_OBJECT);
                break;
            }
            if (!ignore_str(j)) {
                ok = false;
                break;
            }
            d = ws(j);
            if (d == ':')
                j->i++;
            else {
                ok = d >= 0 ? peek_err(j, EXP_COLON) : peek_err(j, EOF_OBJECT);
                break;
            }
        }
        enclosing = frame;
    }
    free(stack);
    return ok;
}

/* ---- Textes de serde ---- */

/* `{:?}` d'une chaîne : les échappements de Rust pour l'ASCII ; hors ASCII, les contrôles
 * C1, le trait d'union conditionnel et les diacritiques combinants (U+0300–U+036F) en \u{x},
 * le reste tel quel. */
static void debug_str(ge_ds *d, const char *s, size_t n)
{
    ge_ds_ch(d, '"');
    for (size_t i = 0; i < n;) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            switch (c) {
            case '"': ge_ds_cat(d, "\\\""); break;
            case '\\': ge_ds_cat(d, "\\\\"); break;
            case '\n': ge_ds_cat(d, "\\n"); break;
            case '\r': ge_ds_cat(d, "\\r"); break;
            case '\t': ge_ds_cat(d, "\\t"); break;
            case 0: ge_ds_cat(d, "\\0"); break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    char b[16];
                    snprintf(b, sizeof b, "\\u{%x}", c);
                    ge_ds_cat(d, b);
                } else
                    ge_ds_ch(d, (char)c);
            }
            i++;
            continue;
        }
        size_t len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
        if (len > n - i) len = n - i;
        uint32_t cp = c & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
        for (size_t k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3F);
        if ((cp >= 0x80 && cp <= 0x9F) || cp == 0xAD || (cp >= 0x300 && cp <= 0x36F)) {
            char b[16];
            snprintf(b, sizeof b, "\\u{%x}", (unsigned)cp);
            ge_ds_cat(d, b);
        } else
            ge_ds_catn(d, s + i, len);
        i += len;
    }
    ge_ds_ch(d, '"');
}

/* f64 comme zmij (le format des flottants dans les messages de serde_json) : chiffres les plus
 * courts, notation fixe pour un exposant décimal de −5 à 15, scientifique sinon. */
void gnet_zmij(ge_ds *d, double v)
{
    if (isnan(v)) {
        ge_ds_cat(d, "NaN");
        return;
    }
    if (isinf(v)) {
        ge_ds_cat(d, v < 0 ? "-inf" : "inf");
        return;
    }
    if (signbit(v)) ge_ds_ch(d, '-');
    v = fabs(v);
    if (v == 0.0) {
        ge_ds_cat(d, "0.0");
        return;
    }
    char b[40];
    for (int prec = 0; prec < 17; prec++) {
        snprintf(b, sizeof b, "%.*e", prec, v);
        if (strtod(b, nullptr) == v) break;
    }
    /* b : d[.ddd]e±XX */
    char digits[24];
    size_t nd = 0;
    const char *q = b;
    for (; *q && *q != 'e'; q++)
        if (*q >= '0' && *q <= '9') digits[nd++] = *q;
    int e = atoi(q + 1);
    while (nd > 1 && digits[nd - 1] == '0') nd--;
    if (e >= -5 && e <= 15) {
        if ((int)nd - 1 <= e) {
            ge_ds_catn(d, digits, nd);
            ge_ds_rep(d, '0', (size_t)(e + 1) - nd);
            ge_ds_cat(d, ".0");
        } else if (e >= 0) {
            ge_ds_catn(d, digits, (size_t)e + 1);
            ge_ds_ch(d, '.');
            ge_ds_catn(d, digits + e + 1, nd - (size_t)e - 1);
        } else {
            ge_ds_cat(d, "0.");
            ge_ds_rep(d, '0', (size_t)(-e - 1));
            ge_ds_catn(d, digits, nd);
        }
        return;
    }
    ge_ds_ch(d, digits[0]);
    if (nd > 1) {
        ge_ds_ch(d, '.');
        ge_ds_catn(d, digits + 1, nd - 1);
    }
    ge_ds_ch(d, 'e');
    ge_ds_ch(d, e < 0 ? '-' : '+');
    ge_ds_int(d, e < 0 ? -e : e, 0, false);
}

static void unexp_num(ge_ds *d, const pnum *x)
{
    if (x->k == N_U64) {
        ge_ds_cat(d, "integer `");
        ge_ds_uint(d, x->u, 0, false);
    } else if (x->k == N_I64) {
        ge_ds_cat(d, "integer `");
        ge_ds_int(d, x->i, 0, false);
    } else {
        ge_ds_cat(d, "floating point `");
        gnet_zmij(d, x->f);
    }
    ge_ds_ch(d, '`');
}

static void expected(ge_ds *d, const ty *t)
{
    switch (t->k) {
    case T_STR: ge_ds_cat(d, "a string"); break;
    case T_F64: ge_ds_cat(d, "f64"); break;
    case T_I64: ge_ds_cat(d, "i64"); break;
    case T_U64: ge_ds_cat(d, "u64"); break;
    case T_BOOL: ge_ds_cat(d, "a boolean"); break;
    case T_V3: ge_ds_cat(d, "an array of length 3"); break;
    case T_VEC: ge_ds_cat(d, "a sequence"); break;
    case T_MAP_I64: ge_ds_cat(d, "a map"); break;
    case T_STRUCT:
        ge_ds_cat(d, "struct ");
        ge_ds_cat(d, t->s->name);
        break;
    case T_ENUM: ge_ds_cat(d, "unit"); break; /* `()` de la variante */
    case T_OPT: ge_ds_cat(d, "option"); break;
    }
}

/* `peek_invalid_type` : lit la valeur fautive, puis « invalid type: …, expected … ». */
static bool peek_invalid_type(sj *j, const ty *t)
{
    ge_ds u = {0};
    int c = peek0(j);
    bool ok = true;
    if (c == 'n') {
        j->i++;
        ok = parse_ident(j, "ull");
        ge_ds_cat(&u, "null");
    } else if (c == 't' || c == 'f') {
        j->i++;
        ok = parse_ident(j, c == 't' ? "rue" : "alse");
        ge_ds_cat(&u, c == 't' ? "boolean `true`" : "boolean `false`");
    } else if (c == '-' || (c >= '0' && c <= '9')) {
        if (c == '-') j->i++;
        pnum x;
        ok = parse_integer(j, c != '-', &x);
        if (ok) unexp_num(&u, &x);
    } else if (c == '"') {
        j->i++;
        ge_ds s = {0};
        ok = parse_str(j, &s);
        if (ok) {
            ge_ds_cat(&u, "string ");
            debug_str(&u, s.s ? s.s : "", s.len);
        }
        ge_ds_free(&s);
    } else if (c == '[') {
        ge_ds_cat(&u, "sequence");
    } else if (c == '{') {
        ge_ds_cat(&u, "map");
    } else {
        ge_ds_free(&u);
        return peek_err(j, EXP_VALUE);
    }
    if (ok) {
        ge_ds_cat(&j->msg, "invalid type: ");
        ge_ds_catn(&j->msg, u.s ? u.s : "", u.len);
        ge_ds_cat(&j->msg, ", expected ");
        expected(&j->msg, t);
        custom(j);
    }
    ge_ds_free(&u);
    fix(j);
    return false;
}

/* ---- Désérialisation typée ---- */
static bool de(sj *j, const ty *t);

static bool de_number(sj *j, const ty *t)
{
    int c = ws(j);
    if (c < 0) return peek_err(j, EOF_VALUE);
    pnum x;
    if (c == '-') {
        j->i++;
        if (!parse_integer(j, false, &x)) return false;
    } else if (c >= '0' && c <= '9') {
        if (!parse_integer(j, true, &x)) return false;
    } else
        return peek_invalid_type(j, t);
    /* visiteurs de serde */
    if (t->k == T_F64) return true;
    if (t->k == T_U64) {
        if (x.k == N_U64) return true;
        ge_ds_cat(&j->msg, x.k == N_I64 ? "invalid value: " : "invalid type: ");
    } else {
        if (x.k == N_I64 || (x.k == N_U64 && x.u <= (uint64_t)INT64_MAX)) return true;
        ge_ds_cat(&j->msg, x.k == N_U64 ? "invalid value: " : "invalid type: ");
    }
    unexp_num(&j->msg, &x);
    ge_ds_cat(&j->msg, ", expected ");
    expected(&j->msg, t);
    custom(j);
    return fix(j);
}

static bool de_str(sj *j, const ty *t)
{
    int c = ws(j);
    if (c < 0) return peek_err(j, EOF_VALUE);
    if (c != '"') return peek_invalid_type(j, t);
    j->i++;
    ge_ds s = {0};
    bool ok = parse_str(j, &s);
    ge_ds_free(&s);
    return ok;
}

static bool de_bool(sj *j, const ty *t)
{
    int c = ws(j);
    if (c < 0) return peek_err(j, EOF_VALUE);
    if (c == 't') {
        j->i++;
        return parse_ident(j, "rue");
    }
    if (c == 'f') {
        j->i++;
        return parse_ident(j, "alse");
    }
    return peek_invalid_type(j, t);
}

/* `SeqAccess::has_next_element` : 1 élément, 0 fin, -1 erreur. */
static int has_next_element(sj *j, bool *first)
{
    int c = ws(j);
    if (c < 0) return peek_err(j, EOF_LIST), -1;
    if (c == ']') return 0;
    if (*first) {
        *first = false;
        return 1;
    }
    if (c == ',') {
        j->i++;
        int d = ws(j);
        if (d == ']') return peek_err(j, TRAILING_COMMA), -1;
        if (d < 0) return peek_err(j, EOF_VALUE), -1;
        return 1;
    }
    return peek_err(j, EXP_LIST_COMMA), -1;
}

/* `MapAccess::has_next_key`. */
static int has_next_key(sj *j, bool *first)
{
    int c = ws(j);
    if (c < 0) return peek_err(j, EOF_OBJECT), -1;
    if (c == '}') return 0;
    if (*first) {
        *first = false;
        if (c == '"') return 1;
        return peek_err(j, KEY_STRING), -1;
    }
    if (c == ',') {
        j->i++;
        int d = ws(j);
        if (d == '"') return 1;
        if (d == '}') return peek_err(j, TRAILING_COMMA), -1;
        if (d < 0) return peek_err(j, EOF_VALUE), -1;
        return peek_err(j, KEY_STRING), -1;
    }
    return peek_err(j, EXP_OBJ_COMMA), -1;
}

static bool parse_object_colon(sj *j)
{
    int c = ws(j);
    if (c == ':') {
        j->i++;
        return true;
    }
    return c >= 0 ? peek_err(j, EXP_COLON) : peek_err(j, EOF_OBJECT);
}

/* `end_seq` et `end_map`, appelés même après une erreur du visiteur : seule la position
 * compte alors (la première erreur l'emporte). */
static bool end_seq(sj *j, bool report)
{
    int c = ws(j);
    if (c == ']') {
        j->i++;
        return true;
    }
    if (!report) {
        if (c == ',') {
            j->i++;
            (void)ws(j);
        }
        return false;
    }
    if (c == ',') {
        j->i++;
        return ws(j) == ']' ? peek_err(j, TRAILING_COMMA) : peek_err(j, TRAILING_CHARS);
    }
    return c >= 0 ? peek_err(j, TRAILING_CHARS) : peek_err(j, EOF_LIST);
}

static bool end_map(sj *j, bool report)
{
    int c = ws(j);
    if (c == '}') {
        j->i++;
        return true;
    }
    if (!report) return false;
    if (c == ',') return peek_err(j, TRAILING_COMMA);
    return c >= 0 ? peek_err(j, TRAILING_CHARS) : peek_err(j, EOF_OBJECT);
}

static void invalid_length(sj *j, size_t k, const ty *t)
{
    ge_ds_cat(&j->msg, "invalid length ");
    ge_ds_uint(&j->msg, k, 0, false);
    ge_ds_cat(&j->msg, ", expected ");
    if (t->k == T_STRUCT) {
        ge_ds_cat(&j->msg, "struct ");
        ge_ds_cat(&j->msg, t->s->name);
        ge_ds_cat(&j->msg, " with ");
        ge_ds_uint(&j->msg, t->s->n, 0, false);
        ge_ds_cat(&j->msg, t->s->n == 1 ? " element" : " elements");
    } else
        expected(&j->msg, t);
    custom(j);
}

/* Séquences : Vec<T>, [f64; 3] et une structure écrite en tableau. */
static bool visit_seq(sj *j, const ty *t)
{
    bool first = true;
    if (t->k == T_VEC) {
        for (;;) {
            int h = has_next_element(j, &first);
            if (h < 0) return false;
            if (h == 0) return true;
            if (!de(j, t->elem)) return false;
        }
    }
    size_t n = t->k == T_V3 ? 3 : t->s->n;
    for (size_t k = 0; k < n; k++) {
        int h = has_next_element(j, &first);
        if (h < 0) return false;
        if (h == 0) {
            invalid_length(j, k, t);
            return false;
        }
        if (!de(j, t->k == T_V3 ? &TF64 : t->s->f[k].t)) return false;
    }
    return true;
}

static bool de_seq(sj *j, const ty *t)
{
    j->i++; /* [ */
    bool ok = visit_seq(j, t);
    bool end = end_seq(j, ok);
    if (ok && end) return true;
    return fix(j);
}

/* Clé : `MapKey::deserialize_any` (le guillemet est vu, pas encore consommé). */
static bool map_key(sj *j, ge_ds *key)
{
    j->i++;
    return parse_str(j, key);
}

static bool visit_struct_map(sj *j, const ty *t)
{
    const sdesc *s = t->s;
    bool seen[32] = {false};
    bool first = true;
    for (;;) {
        int h = has_next_key(j, &first);
        if (h < 0) return false;
        if (h == 0) break;
        ge_ds key = {0};
        if (!map_key(j, &key)) {
            ge_ds_free(&key);
            return false;
        }
        size_t idx = s->n;
        for (size_t k = 0; k < s->n; k++)
            if (strlen(s->f[k].name) == key.len && memcmp(s->f[k].name, key.s ? key.s : "", key.len) == 0) {
                idx = k;
                break;
            }
        ge_ds_free(&key);
        if (idx == s->n) {
            if (!parse_object_colon(j)) return false;
            if (!ignore_value(j)) return false;
            continue;
        }
        if (seen[idx]) {
            ge_ds_cat(&j->msg, "duplicate field `");
            ge_ds_cat(&j->msg, s->f[idx].name);
            ge_ds_ch(&j->msg, '`');
            return custom(j);
        }
        if (!parse_object_colon(j)) return false;
        if (!de(j, s->f[idx].t)) return false;
        seen[idx] = true;
    }
    for (size_t k = 0; k < s->n; k++)
        if (!seen[k] && s->f[k].t->k != T_OPT) {
            ge_ds_cat(&j->msg, "missing field `");
            ge_ds_cat(&j->msg, s->f[k].name);
            ge_ds_ch(&j->msg, '`');
            return custom(j);
        }
    return true;
}

static bool visit_amb(sj *j)
{
    bool first = true;
    for (;;) {
        int h = has_next_key(j, &first);
        if (h < 0) return false;
        if (h == 0) return true;
        ge_ds key = {0};
        bool ok = map_key(j, &key);
        ge_ds_free(&key);
        if (!ok) return false;
        if (!parse_object_colon(j)) return false;
        if (!de(j, &TI64)) return false;
    }
}

static bool de_map(sj *j, const ty *t)
{
    j->i++; /* { */
    bool ok = t->k == T_MAP_I64 ? visit_amb(j) : visit_struct_map(j, t);
    bool end = end_map(j, ok);
    if (ok && end) return true;
    return fix(j);
}

/* Identifiant de variante (après lecture de la chaîne). */
static bool variant_name(sj *j, const edesc *e, const ge_ds *name)
{
    for (size_t k = 0; k < e->n; k++)
        if (strlen(e->v[k]) == name->len && memcmp(e->v[k], name->s ? name->s : "", name->len) == 0) return true;
    ge_ds_cat(&j->msg, "unknown variant `");
    ge_ds_catn(&j->msg, name->s ? name->s : "", name->len);
    ge_ds_cat(&j->msg, "`, expected ");
    if (e->n == 1) {
        ge_ds_ch(&j->msg, '`');
        ge_ds_cat(&j->msg, e->v[0]);
        ge_ds_ch(&j->msg, '`');
    } else if (e->n == 2) {
        ge_ds_ch(&j->msg, '`');
        ge_ds_cat(&j->msg, e->v[0]);
        ge_ds_cat(&j->msg, "` or `");
        ge_ds_cat(&j->msg, e->v[1]);
        ge_ds_ch(&j->msg, '`');
    } else {
        ge_ds_cat(&j->msg, "one of ");
        for (size_t k = 0; k < e->n; k++) {
            if (k) ge_ds_cat(&j->msg, ", ");
            ge_ds_ch(&j->msg, '`');
            ge_ds_cat(&j->msg, e->v[k]);
            ge_ds_ch(&j->msg, '`');
        }
    }
    custom(j);
    return fix(j);
}

static bool de_enum(sj *j, const ty *t)
{
    int c = ws(j);
    if (c == '"') {
        /* UnitVariantAccess : deserialize_identifier → deserialize_str */
        j->i++;
        ge_ds s = {0};
        bool ok = parse_str(j, &s) && variant_name(j, t->e, &s);
        ge_ds_free(&s);
        return ok;
    }
    if (c != '{') return c >= 0 ? peek_err(j, EXP_VALUE) : peek_err(j, EOF_VALUE);
    j->i++;
    /* VariantAccess::variant_seed */
    c = ws(j);
    if (c == '}') return peek_err(j, EXP_VALUE);
    if (c < 0) return peek_err(j, EOF_OBJECT);
    if (c != '"') return peek_err(j, KEY_STRING);
    ge_ds s = {0};
    bool ok = map_key(j, &s) && variant_name(j, t->e, &s);
    ge_ds_free(&s);
    if (!ok) return fix(j);
    if (!parse_object_colon(j)) return false;
    /* unit_variant : `()` attendu */
    c = ws(j);
    if (c < 0) return peek_err(j, EOF_VALUE);
    if (c != 'n') return peek_invalid_type(j, t);
    j->i++;
    if (!parse_ident(j, "ull")) return false;
    c = ws(j);
    if (c == '}') {
        j->i++;
        return true;
    }
    return c >= 0 ? err(j, EXP_VALUE) : err(j, EOF_OBJECT);
}

static bool de(sj *j, const ty *t)
{
    switch (t->k) {
    case T_STR: return de_str(j, t);
    case T_F64:
    case T_I64:
    case T_U64: return de_number(j, t);
    case T_BOOL: return de_bool(j, t);
    case T_OPT: {
        int c = ws(j);
        if (c == 'n') {
            j->i++;
            return parse_ident(j, "ull");
        }
        return de(j, t->elem);
    }
    case T_ENUM: return de_enum(j, t);
    case T_V3:
    case T_VEC: {
        int c = ws(j);
        if (c < 0) return peek_err(j, EOF_VALUE);
        if (c != '[') return peek_invalid_type(j, t);
        return de_seq(j, t);
    }
    case T_MAP_I64: {
        int c = ws(j);
        if (c < 0) return peek_err(j, EOF_VALUE);
        if (c != '{') return peek_invalid_type(j, t);
        return de_map(j, t);
    }
    case T_STRUCT: {
        int c = ws(j);
        if (c < 0) return peek_err(j, EOF_VALUE);
        if (c == '[') return de_seq(j, t);
        if (c == '{') return de_map(j, t);
        return peek_invalid_type(j, t);
    }
    }
    return false;
}

int gnet_truth_serde_check(const uint8_t *b, size_t n, ge_ds *msg)
{
    sj j = {b ? b : (const uint8_t *)"", b ? n : 0, 0, false, false, false, 0, {0}};
    bool ok = de(&j, &TNT);
    if (ok && ws(&j) >= 0) ok = peek_err(&j, TRAILING_CHARS);
    if (ok) {
        ge_ds_free(&j.msg);
        return 0;
    }
    if (j.oom || j.msg.oom) {
        ge_ds_free(&j.msg);
        return -2;
    }
    ge_ds_catn(msg, j.msg.s ? j.msg.s : "", j.msg.len);
    if (j.positioned) {
        size_t line, col;
        position_of(&j, j.pos, &line, &col);
        ge_ds_cat(msg, " at line ");
        ge_ds_uint(msg, line, 0, false);
        ge_ds_cat(msg, " column ");
        ge_ds_uint(msg, col, 0, false);
    }
    ge_ds_free(&j.msg);
    return -1;
}
