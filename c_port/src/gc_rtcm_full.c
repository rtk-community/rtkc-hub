/* SPDX-License-Identifier: AGPL-3.0-or-later
 * Copyright (C) 2024-2026 RTK Community */
/*
 * Port de `classify::decode_full_json` (voir gnss_codec/gc_rtcm_full.h). Décodeur piloté par
 * les tables de gc_rtcm_tables.h, qui reprennent les macros de rtcm-rs 0.11.0 :
 *
 *  - `Parser::parse` (df/parser.rs) : `len` bits à partir de `offset`, erreur si la charge n'en
 *    a pas assez, signe complété (I*) ou signe et valeur absolue (SM*) ;
 *  - `df!` (df/mod.rs) : `value as dt * res`, puis `+= bias`, `None` si la valeur brute est la
 *    valeur invalide ;
 *  - fragments : structure (`msg!`), longueur au milieu (`msg_len_middle!`), suites
 *    (`frag_vec!`, `frag_vec_with_len!`), grille de 16 (`frag_grid16p!`), MSM (masques de
 *    satellites, de signaux et de cellules, `cell_mask_id_vec`) ;
 *  - champs écrits à la main : chaîne UTF-8 du 1029, biais 1059, 1065 et 1230.
 *
 * Toute erreur de décodage d'un message connu donne "Corrupt" (Message::Corrupt). La profondeur
 * de récursion est bornée par les tables (quatre niveaux au plus), jamais par la donnée.
 */
#include "gnss_codec/gc_rtcm_full.h"

#include <stdlib.h>
#include <string.h>

typedef enum {
    GC_IT_U8,
    GC_IT_U16,
    GC_IT_U32,
    GC_IT_U64,
    GC_IT_I8,
    GC_IT_I16,
    GC_IT_I32,
    GC_IT_I64,
    GC_IT_SM8,
    GC_IT_SM16,
    GC_IT_SM32
} gc_rr_it;

typedef enum {
    GC_DT_F64,
    GC_DT_F32,
    GC_DT_U8,
    GC_DT_U16,
    GC_DT_U32,
    GC_DT_I8,
    GC_DT_I16,
    GC_DT_USIZE
} gc_rr_dt;

typedef enum {
    GC_FR_DF,
    GC_FR_STR88591,
    GC_FR_UTF8,
    GC_FR_B1059,
    GC_FR_B1065,
    GC_FR_B1230,
    GC_FR_STRUCT,
    GC_FR_VEC,
    GC_FR_VECL,
    GC_FR_GRID16,
    GC_FR_MSAT,
    GC_FR_MSIG,
    GC_FR_MSEG
} gc_rr_kind;

typedef enum { GC_CH_FIELD, GC_CH_LEN, GC_CH_VEC } gc_rr_role;

typedef struct {
    uint8_t id;
    uint8_t band;
    char attr;
} gc_rr_sig;

typedef struct {
    const char *name;
    uint16_t first, count;
} gc_rr_gnss;

typedef struct {
    const char *name;
    gc_rr_role role;
    uint16_t frag;
} gc_rr_field;

typedef struct {
    gc_rr_kind kind;
    gc_rr_it it;
    gc_rr_dt dt;
    uint16_t len; /* bits du champ, ou bits de la longueur (suite, chaîne) */
    uint16_t cap;
    uint16_t elem, elem2;
    uint16_t first, count;
    uint16_t gnss;
    bool has_res, has_bias, has_inv;
    double res64, bias64;
    float res32, bias32;
    int64_t res_i, bias_i;
    int64_t inv;
} gc_rr_frag;

typedef struct {
    uint16_t number;
    const char *variant;
    uint16_t frag;
} gc_rr_msg;

#include "gc_rtcm_tables.h"

enum { NFRAGS = (int)(sizeof GC_RR_FRAGS / sizeof GC_RR_FRAGS[0]) };

/* ------------------------------------------------------------------------- lecture des bits */

typedef struct {
    const uint8_t *data;
    size_t len;  /* octets */
    size_t off;  /* bits */
    bool nomem;  /* allocation impossible : rien à voir avec la donnée */
    bool panic;  /* le Rust panique ici */
} gc_par;

/* `Parser::parse` sans le complément de signe : faux si la charge n'a pas `len` bits (ou si
 * `len` > 64, cas où le Rust rend une valeur sans objet qui est toujours rejetée ensuite). */
static bool par_bits(gc_par *p, size_t len, uint64_t *out)
{
    size_t fin;
    if (ckd_add(&fin, p->off, len) || p->len > SIZE_MAX / 8 || p->len * 8 < fin)
        return false;
    if (len > 64)
        return false;
    uint64_t v = 0;
    for (size_t i = 0; i < len; i++) {
        size_t b = p->off + i;
        v = (v << 1) | (((uint64_t)p->data[b / 8] >> (7 - b % 8)) & 1u);
    }
    p->off = fin;
    *out = v;
    return true;
}

static unsigned it_bits(gc_rr_it it)
{
    switch (it) {
    case GC_IT_U8: case GC_IT_I8: case GC_IT_SM8: return 8;
    case GC_IT_U16: case GC_IT_I16: case GC_IT_SM16: return 16;
    case GC_IT_U32: case GC_IT_I32: case GC_IT_SM32: return 32;
    case GC_IT_U64: case GC_IT_I64: return 64;
    }
    return 64;
}

/* Valeur lue, signe traité comme `BitValue::sign_fix` (toujours dans la plage du type). */
static bool par_value(gc_par *p, gc_rr_it it, size_t len, int64_t *sv, uint64_t *uv)
{
    uint64_t raw;
    if (!par_bits(p, len, &raw))
        return false;
    *uv = raw;
    *sv = 0;
    switch (it) {
    case GC_IT_U8: case GC_IT_U16: case GC_IT_U32: case GC_IT_U64:
        *sv = (int64_t)(raw & INT64_MAX);
        break;
    case GC_IT_I8: case GC_IT_I16: case GC_IT_I32: case GC_IT_I64:
        if (len > 0 && len < it_bits(it) && ((raw >> (len - 1)) & 1u))
            *sv = (int64_t)(raw | (UINT64_MAX << len));
        else if (len == 64)
            *sv = (int64_t)raw;
        else if (len == it_bits(it)) {
            /* largeur entière du type : complément à deux du type */
            uint64_t sign = 1ull << (len - 1);
            *sv = (raw & sign) ? (int64_t)(raw | (UINT64_MAX << len)) : (int64_t)raw;
        } else
            *sv = (int64_t)raw;
        break;
    case GC_IT_SM8: case GC_IT_SM16: case GC_IT_SM32:
        if (len > 0 && ((raw >> (len - 1)) & 1u))
            *sv = -(int64_t)(raw & ((1ull << (len - 1)) - 1u));
        else
            *sv = (int64_t)raw;
        break;
    }
    return true;
}

static bool it_signed(gc_rr_it it)
{
    return !(it == GC_IT_U8 || it == GC_IT_U16 || it == GC_IT_U32 || it == GC_IT_U64);
}

/* ------------------------------------------------------------------------- JSON */

static json_t *jint(gc_par *p, int64_t v)
{
    json_t *j = json_integer((json_int_t)v);
    if (!j)
        p->nomem = true;
    return j;
}

static json_t *jreal(gc_par *p, double v)
{
    json_t *j = json_real(v);
    if (!j)
        j = json_null(); /* serde_json : réel non fini → null (jamais atteint : produits finis) */
    if (!j)
        p->nomem = true;
    return j;
}

static bool put(gc_par *p, json_t *o, const char *k, json_t *v)
{
    if (!v)
        return false;
    if (json_object_set_new(o, k, v) != 0) {
        p->nomem = true;
        return false;
    }
    return true;
}

static bool push(gc_par *p, json_t *a, json_t *v)
{
    if (!v)
        return false;
    if (json_array_append_new(a, v) != 0) {
        p->nomem = true;
        return false;
    }
    return true;
}

/* SigId(band, attr) : tuple sérialisé en tableau [band, "A"]. */
static json_t *jsig(gc_par *p, uint8_t band, char attr)
{
    char s[2] = {attr, 0};
    json_t *a = json_array();
    if (!a || !push(p, a, jint(p, band)) || !push(p, a, json_string(s))) {
        p->nomem = true;
        json_decref(a);
        return nullptr;
    }
    return a;
}

/* ------------------------------------------------------------------------- champs */

/* `df!` : valeur décodée (nullptr si erreur de lecture ou mémoire). */
static json_t *dec_df(gc_par *p, const gc_rr_frag *f)
{
    int64_t sv;
    uint64_t uv;
    if (!par_value(p, f->it, f->len, &sv, &uv))
        return nullptr;
    int64_t raw = it_signed(f->it) ? sv : (int64_t)uv;
    if (f->has_inv && raw == f->inv) {
        json_t *n = json_null();
        if (!n)
            p->nomem = true;
        return n;
    }
    switch (f->dt) {
    case GC_DT_F64: {
        double d = it_signed(f->it) ? (double)sv : (double)uv;
        if (f->has_res)
            d = d * f->res64;
        if (f->has_bias)
            d = d + f->bias64;
        return jreal(p, d);
    }
    case GC_DT_F32: {
        float d = it_signed(f->it) ? (float)sv : (float)uv;
        if (f->has_res)
            d = d * f->res32;
        if (f->has_bias)
            d = d + f->bias32;
        return jreal(p, (double)d);
    }
    case GC_DT_U8: case GC_DT_U16: case GC_DT_U32: case GC_DT_I8: case GC_DT_I16: case GC_DT_USIZE: {
        /* `value as dt` : conversion entière (les champs de rtcm-rs restent dans la plage du
         * type cible, sauf i8 depuis U8 sur 4–5 bits : sans effet). */
        int64_t v = raw;
        switch (f->dt) {
        case GC_DT_U8: v = (int64_t)(uint8_t)(uint64_t)v; break;
        case GC_DT_U16: v = (int64_t)(uint16_t)(uint64_t)v; break;
        case GC_DT_U32: v = (int64_t)(uint32_t)(uint64_t)v; break;
        case GC_DT_I8: v = (int64_t)(int8_t)(uint8_t)(uint64_t)v; break;
        case GC_DT_I16: v = (int64_t)(int16_t)(uint16_t)(uint64_t)v; break;
        default: break;
        }
        if (f->has_res)
            v = v * f->res_i;
        if (f->has_bias)
            v = v + f->bias_i;
        return jint(p, v);
    }
    }
    return nullptr;
}

/* Chaîne ISO 8859-1 avec sa longueur (`df_88591_string_with_len!`) : octet nul lu comme 0xA4,
 * puis sérialisée par `ArrayString<cap>` : caractères ajoutés tant que l'UTF-8 tient dans
 * `cap` octets. */
static json_t *dec_str88591(gc_par *p, const gc_rr_frag *f)
{
    uint64_t n;
    if (!par_bits(p, f->len, &n) || n > f->cap)
        return nullptr;
    char out[2 * 255 + 1];
    size_t o = 0;
    bool plein = false;
    for (uint64_t i = 0; i < n; i++) {
        uint64_t c;
        if (!par_bits(p, 8, &c))
            return nullptr;
        if (c == 0)
            c = 0xa4;
        size_t w = c < 0x80 ? 1 : 2;
        if (plein || o + w > f->cap) {
            plein = true;
            continue;
        }
        if (w == 1)
            out[o++] = (char)c;
        else {
            out[o++] = (char)(0xc0 | (c >> 6));
            out[o++] = (char)(0x80 | (c & 0x3f));
        }
    }
    json_t *s = json_stringn(out, o);
    if (!s)
        p->nomem = true;
    return s;
}

/* `core::str::from_utf8` : UTF-8 strict (pas de surrogat, pas de forme longue, ≤ U+10FFFF). */
static bool utf8_strict(const uint8_t *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        uint8_t c = s[i];
        if (c < 0x80) {
            i++;
            continue;
        }
        size_t k;
        uint32_t cp;
        if (c >= 0xc2 && c <= 0xdf) {
            k = 1;
            cp = c & 0x1fu;
        } else if (c >= 0xe0 && c <= 0xef) {
            k = 2;
            cp = c & 0x0fu;
        } else if (c >= 0xf0 && c <= 0xf4) {
            k = 3;
            cp = c & 0x07u;
        } else
            return false;
        if (n - i <= k)
            return false;
        for (size_t j = 1; j <= k; j++) {
            if ((s[i + j] & 0xc0) != 0x80)
                return false;
            cp = (cp << 6) | (s[i + j] & 0x3fu);
        }
        if ((k == 2 && (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))) || (k == 3 && (cp < 0x10000 || cp > 0x10ffff)))
            return false;
        i += k + 1;
    }
    return true;
}

/* df_msg1029_utf8_str : nombre de caractères (7 bits, ignoré), nombre d'octets (8 bits), puis
 * les octets lus à partir de l'octet `offset / 8` (`Parser::data`, sans tenir compte des bits
 * déjà lus dans cet octet), comme rtcm-rs. */
static json_t *dec_utf8(gc_par *p)
{
    uint64_t skip, n;
    if (!par_bits(p, 7, &skip) || !par_bits(p, 8, &n))
        return nullptr;
    size_t start = p->off / 8;
    if (p->len - start < n)
        return nullptr;
    const uint8_t *d = p->data + start;
    p->off += (size_t)n * 8;
    if (!utf8_strict(d, (size_t)n))
        return nullptr;
    json_t *s = json_stringn((const char *)d, (size_t)n);
    if (!s)
        p->nomem = true;
    return s;
}

static const gc_rr_sig *sig_of(uint16_t gnss, uint64_t id)
{
    const gc_rr_gnss *g = &GC_RR_GNSS[gnss];
    for (uint16_t i = 0; i < g->count; i++)
        if (GC_RR_SIGS[g->first + i].id == id)
            return &GC_RR_SIGS[g->first + i];
    return nullptr;
}

/* Biais de code SSR (1059 : GPS, satellite sur 6 bits ; 1065 : GLONASS, 5 bits) : un signal
 * inconnu ne consomme pas ses 14 bits de biais (comme rtcm-rs). Au-delà de 390 entrées, le
 * Rust panique (ArrayVec plein). */
static json_t *dec_bias(gc_par *p, bool glo)
{
    static const struct {
        uint8_t id, band;
        char attr;
    } gps[] = {{0, 1, 'C'}, {1, 1, 'P'}, {2, 1, 'W'}, {5, 2, 'C'},  {6, 2, 'D'},  {7, 2, 'S'},
               {8, 2, 'L'}, {9, 2, 'X'}, {10, 2, 'P'}, {11, 2, 'W'}, {14, 5, 'I'}, {15, 5, 'Q'}},
      gl[] = {{0, 1, 'C'}, {1, 1, 'P'}, {2, 2, 'C'}, {3, 2, 'P'}};
    uint64_t nsat;
    json_t *a = json_array();
    if (!a) {
        p->nomem = true;
        return nullptr;
    }
    size_t count = 0;
    if (!par_bits(p, 6, &nsat))
        goto err;
    for (uint64_t s = 0; s < nsat; s++) {
        uint64_t sat, nb;
        if (!par_bits(p, glo ? 5 : 6, &sat) || !par_bits(p, 5, &nb))
            goto err;
        for (uint64_t b = 0; b < nb; b++) {
            uint64_t sid;
            if (!par_bits(p, 5, &sid))
                goto err;
            int k = -1;
            if (glo) {
                for (size_t i = 0; i < sizeof gl / sizeof gl[0]; i++)
                    if (gl[i].id == sid)
                        k = (int)i;
            } else {
                for (size_t i = 0; i < sizeof gps / sizeof gps[0]; i++)
                    if (gps[i].id == sid)
                        k = (int)i;
            }
            if (k < 0)
                continue;
            int64_t sv;
            uint64_t uv;
            if (!par_value(p, GC_IT_I16, 14, &sv, &uv))
                goto err;
            if (count == 390) {
                p->panic = true;
                goto err;
            }
            count++;
            float bias = (float)sv;
            json_t *o = json_object();
            if (!o) {
                p->nomem = true;
                goto err;
            }
            if (!push(p, a, o) || !put(p, o, "satellite_id", jint(p, (int64_t)sat)) ||
                !put(p, o, "signal_id",
                     glo ? jsig(p, gl[k].band, gl[k].attr) : jsig(p, gps[k].band, gps[k].attr)) ||
                !put(p, o, "bias_m", jreal(p, (double)(bias * 0.01f))))
                goto err;
        }
    }
    return a;
err:
    json_decref(a);
    return nullptr;
}

/* df_msg1230_biases : masque de 4 signaux, biais de 16 bits × 0,02 (f32). */
static json_t *dec_b1230(gc_par *p)
{
    static const struct {
        uint8_t band;
        char attr;
    } s[4] = {{1, 'C'}, {1, 'P'}, {2, 'C'}, {2, 'P'}};
    uint64_t mask;
    json_t *a = json_array();
    if (!a) {
        p->nomem = true;
        return nullptr;
    }
    if (!par_bits(p, 4, &mask))
        goto err;
    for (unsigned i = 0; i < 4; i++) {
        if (!(mask & (1u << (3 - i))))
            continue;
        int64_t sv;
        uint64_t uv;
        if (!par_value(p, GC_IT_I16, 16, &sv, &uv))
            goto err;
        float b = (float)sv * 0.02f;
        json_t *o = json_object();
        if (!o) {
            p->nomem = true;
            goto err;
        }
        if (!push(p, a, o) || !put(p, o, "signal_id", jsig(p, s[i].band, s[i].attr)) ||
            !put(p, o, "bias_m", jreal(p, (double)b)))
            goto err;
    }
    return a;
err:
    json_decref(a);
    return nullptr;
}

static json_t *dec_frag(gc_par *p, uint16_t fi, uint64_t vec_len);

/* Structure : champs dans l'ordre ; la longueur d'un `msg_len_middle!` est gardée pour la
 * suite qui la suit. */
static json_t *dec_struct(gc_par *p, const gc_rr_frag *f)
{
    json_t *o = json_object();
    if (!o) {
        p->nomem = true;
        return nullptr;
    }
    uint64_t len = 0;
    for (uint16_t i = 0; i < f->count; i++) {
        const gc_rr_field *c = &GC_RR_FIELDS[f->first + i];
        if (c->role == GC_CH_LEN) {
            int64_t sv;
            if (!par_value(p, GC_RR_FRAGS[c->frag].it, GC_RR_FRAGS[c->frag].len, &sv, &len))
                goto err;
            continue;
        }
        if (!put(p, o, c->name, dec_frag(p, c->frag, len)))
            goto err;
    }
    return o;
err:
    json_decref(o);
    return nullptr;
}

static json_t *dec_seq(gc_par *p, uint16_t elem, uint64_t n)
{
    json_t *a = json_array();
    if (!a) {
        p->nomem = true;
        return nullptr;
    }
    for (uint64_t i = 0; i < n; i++)
        if (!push(p, a, dec_frag(p, elem, 0))) {
            json_decref(a);
            return nullptr;
        }
    return a;
}

/* Masque → numéros (1…) des bits posés, du bit de poids fort au bit de poids faible. */
static size_t mask_ids(uint64_t mask, unsigned bits, uint8_t *ids)
{
    size_t n = 0;
    for (unsigned i = 0; i < bits; i++)
        if ((mask >> (bits - 1 - i)) & 1u)
            ids[n++] = (uint8_t)(i + 1);
    return n;
}

/* Satellites, puis signaux d'un MSM : chaque champ pour tous les éléments, champ après champ. */
static json_t *dec_msm_part(gc_par *p, const gc_rr_frag *f, size_t n, const uint8_t *sat,
                            const gc_rr_sig *const *sig)
{
    json_t *a = json_array();
    if (!a) {
        p->nomem = true;
        return nullptr;
    }
    for (size_t i = 0; i < n; i++) {
        json_t *o = json_object();
        if (!o) {
            p->nomem = true;
            goto err;
        }
        if (!push(p, a, o) || !put(p, o, "satellite_id", jint(p, sat[i])))
            goto err;
        if (sig && !put(p, o, "signal_id", jsig(p, sig[i]->band, sig[i]->attr)))
            goto err;
    }
    for (uint16_t k = 0; k < f->count; k++) {
        const gc_rr_field *c = &GC_RR_FIELDS[f->first + k];
        for (size_t i = 0; i < n; i++)
            if (!put(p, json_array_get(a, i), c->name, dec_frag(p, c->frag, 0)))
                goto err;
    }
    return a;
err:
    json_decref(a);
    return nullptr;
}

static json_t *dec_mseg(gc_par *p, const gc_rr_frag *f)
{
    uint64_t sat_mask, sig_mask, cell_mask;
    uint8_t sats[64], sigs[32], csat[64];
    const gc_rr_sig *csig[64];
    if (!par_bits(p, 64, &sat_mask) || !par_bits(p, 32, &sig_mask))
        return nullptr;
    size_t ns = mask_ids(sat_mask, 64, sats), ng = mask_ids(sig_mask, 32, sigs);
    if (!par_bits(p, ns * ng, &cell_mask))
        return nullptr;
    size_t cells = ns * ng;
    if (cells > 64 || cells == 0)
        return nullptr; /* InvalidSatelliteSignalCount */
    size_t nc = 0;
    const gc_rr_frag *sigf = &GC_RR_FRAGS[f->elem2];
    for (size_t i = 0; i < cells; i++)
        if ((cell_mask >> (cells - 1 - i)) & 1u) {
            csat[nc] = sats[i / ng];
            csig[nc] = nullptr;
            const gc_rr_sig *s = sig_of(sigf->gnss, sigs[i % ng]);
            csig[nc++] = s;
        }
    /* les signaux sont nommés avant de lire les champs des satellites ? Non : rtcm-rs lit les
     * satellites d'abord, puis nomme les signaux (InvalidSignalId) et lit leurs champs. */
    json_t *o = json_object();
    if (!o) {
        p->nomem = true;
        return nullptr;
    }
    if (!put(p, o, "satellite_data", dec_msm_part(p, &GC_RR_FRAGS[f->elem], ns, sats, nullptr)))
        goto err;
    for (size_t i = 0; i < nc; i++)
        if (!csig[i])
            goto err; /* InvalidSignalId */
    if (!put(p, o, "signal_data", dec_msm_part(p, sigf, nc, csat, csig)))
        goto err;
    return o;
err:
    json_decref(o);
    return nullptr;
}

static json_t *dec_frag(gc_par *p, uint16_t fi, uint64_t vec_len)
{
    const gc_rr_frag *f = &GC_RR_FRAGS[fi];
    switch (f->kind) {
    case GC_FR_DF:
        return dec_df(p, f);
    case GC_FR_STR88591:
        return dec_str88591(p, f);
    case GC_FR_UTF8:
        return dec_utf8(p);
    case GC_FR_B1059:
        return dec_bias(p, false);
    case GC_FR_B1065:
        return dec_bias(p, true);
    case GC_FR_B1230:
        return dec_b1230(p);
    case GC_FR_STRUCT:
        return dec_struct(p, f);
    case GC_FR_VEC:
        if (vec_len > f->cap)
            return nullptr; /* CapacityExceeded */
        return dec_seq(p, f->elem, vec_len);
    case GC_FR_VECL: {
        uint64_t n;
        if (!par_bits(p, f->len, &n) || n > f->cap)
            return nullptr;
        return dec_seq(p, f->elem, n);
    }
    case GC_FR_GRID16:
        return dec_seq(p, f->elem, 16);
    case GC_FR_MSEG:
        return dec_mseg(p, f);
    case GC_FR_MSAT:
    case GC_FR_MSIG:
        break; /* lus par dec_mseg seulement */
    }
    return nullptr;
}

/* ------------------------------------------------------------------------- trame */

static uint32_t crc24q(const uint8_t *d, size_t n)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)d[i] << 16;
        for (int b = 0; b < 8; b++) {
            crc <<= 1;
            if (crc & 0x1000000u)
                crc ^= 0x1864cfbu;
        }
    }
    return crc & 0xffffffu;
}

static json_t *wrap(const char *k, json_t *v)
{
    if (!v)
        return nullptr;
    json_t *o = json_object();
    if (!o || json_object_set_new(o, k, v) != 0) {
        json_decref(o);
        return nullptr;
    }
    return o;
}

/* ssr::decode_igs_ssr_header (BitReader de gnss-codec). */
static json_t *igs_header(const uint8_t *pl, size_t n, bool *ok)
{
    static const char *const cons[] = {"gps", "glonass", "galileo", "qzss", "beidou", "sbas"};
    static const char *const kinds[] = {"orbit", "clock", "orbit_clock", "high_rate_clock",
                                        "code_bias", "phase_bias", "ura"};
    gc_par p = {.data = pl, .len = n};
    uint64_t t, version, subtype, epoch, ui, mm, rc = 0, iod, prov, sol, dbc = 0, mw = 0, nsat = 0;
    *ok = false;
    if (!par_bits(&p, 12, &t) || t != 4076 || !par_bits(&p, 3, &version) || !par_bits(&p, 8, &subtype))
        return nullptr;
    const char *con = nullptr, *kind;
    bool vtec = false;
    if (subtype == 201) {
        kind = "vtec";
        vtec = true;
    } else {
        uint64_t c = subtype / 20, k = subtype % 20;
        if (c < 1 || c > 6 || k < 1 || k > 7)
            return nullptr;
        con = cons[c - 1];
        kind = kinds[k - 1];
    }
    bool orbit = !strcmp(kind, "orbit") || !strcmp(kind, "orbit_clock");
    bool phase = !strcmp(kind, "phase_bias");
    if (!par_bits(&p, 20, &epoch) || !par_bits(&p, 4, &ui) || !par_bits(&p, 1, &mm))
        return nullptr;
    if (orbit && !par_bits(&p, 1, &rc))
        return nullptr;
    if (!par_bits(&p, 4, &iod) || !par_bits(&p, 16, &prov) || !par_bits(&p, 4, &sol))
        return nullptr;
    if (phase && (!par_bits(&p, 1, &dbc) || !par_bits(&p, 1, &mw)))
        return nullptr;
    if (!vtec && !par_bits(&p, 6, &nsat))
        return nullptr;
    *ok = true;
    json_t *o = json_pack("{s:I, s:I, s:o, s:s, s:I, s:I, s:b, s:o, s:I, s:I, s:I, s:o, s:o, s:o}",
                          "version", (json_int_t)version, "subtype", (json_int_t)subtype, "constellation",
                          con ? json_string(con) : json_null(), "kind", kind, "epoch_s", (json_int_t)epoch,
                          "update_interval", (json_int_t)ui, "multiple_message", (int)mm, "regional_crs",
                          orbit ? json_boolean(rc) : json_null(), "iod_ssr", (json_int_t)iod, "provider_id",
                          (json_int_t)prov, "solution_id", (json_int_t)sol, "dispersive_bias_consistency",
                          phase ? json_boolean(dbc) : json_null(), "mw_consistency",
                          phase ? json_boolean(mw) : json_null(), "n_satellites",
                          vtec ? json_null() : json_integer((json_int_t)nsat));
    return o;
}

json_t *gc_decode_full_json(const uint8_t *frame, size_t n, int *notes)
{
    if (notes)
        *notes = 0;
    if (n > 6) {
        const uint8_t *pl = frame + 3;
        size_t pn = n - 6;
        if (pn >= 2 && (((unsigned)pl[0] << 4) | ((unsigned)pl[1] >> 4)) == 4076) {
            bool ok;
            json_t *h = igs_header(pl, pn, &ok);
            if (ok)
                return wrap("IgsSsr", h);
            return wrap("Unsupported", json_integer(4076));
        }
    }
    /* MessageFrame::new */
    const char *err = nullptr;
    size_t length = 0;
    if (n < 6)
        err = "Incomplete";
    else if (frame[0] != 0xd3)
        err = "NotValid";
    else {
        length = ((size_t)(frame[1] & 3u) << 8) | frame[2];
        if (n < length + 6)
            err = "Incomplete";
        else {
            uint32_t crc = ((uint32_t)frame[length + 3] << 16) | ((uint32_t)frame[length + 4] << 8) |
                           frame[length + 5];
            if (crc != crc24q(frame, length + 3))
                err = "NotValid";
        }
    }
    if (err)
        return wrap("error", json_string(err));
    if (n < 8)
        return json_string("Empty");
    uint16_t number = (uint16_t)(((unsigned)frame[3] << 4) | ((unsigned)frame[4] >> 4));
    const gc_rr_msg *m = nullptr;
    for (size_t i = 0; i < sizeof GC_RR_MSGS / sizeof GC_RR_MSGS[0]; i++)
        if (GC_RR_MSGS[i].number == number)
            m = &GC_RR_MSGS[i];
    if (!m) {
        json_t *o = json_pack("{s:{s:I}}", "MsgNotSupported", "message_number", (json_int_t)number);
        return o;
    }
    gc_par p = {.data = frame + 3, .len = length, .off = 12};
    json_t *v = dec_frag(&p, m->frag, 0);
    if (!v) {
        if (p.nomem)
            return nullptr;
        if (p.panic && notes)
            *notes = GC_FULL_RUST_PANIC;
        return json_string("Corrupt");
    }
    return wrap(m->variant, v);
}
